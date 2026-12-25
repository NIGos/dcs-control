"""readout_cascskip.py (2026-12-23, before any flight): the verdict of fly-r12-cascskip.ps1 ([D3D] EmptyItemSkipCascade), parked and slow.
  py -3 -I readout_cascskip.py --run <round>               writes readout-cascskip.json and .md; exit 0 with any verdict
  py -3 -I readout_cascskip.py --early --arm <run>/early   the gate after 90 s: exit 3 = the part does not act, or the lever took itself out; stop
Net: lines 'cascade split ... net=' (32 frames with, 32 without; the boxes' own cost and the call left out are in it) inside the marks 'cs <scene> split', the first 8 s dropped. Lines follow each other
every 5 s and are not independent: averaged by 30 s of the clock (not by list: parked there may be one or two).
Worse: from the whole stretches 'cs <scene> with' and 'without' (60 s, order 1 0 0 1, first 4 s dropped), log line 'perf:' every 2 s, averaged by 10 s; three figures, each worse only if proven
(one-sided 95 % for the three together): frame time, its p95, and the share of 2 s windows beyond the 90th percentile of all. Slow: the stretches lie on other pieces of the arc; 1 0 0 1 evens out a drift only. Frame generation is off, so a frame is lost only by being slow.
GO: lower 95 % bound of net (one-sided) above 0, mean 0.05 ms or more, none of the three proven worse. LEFT ALONE: bound above 0, mean under 0.05. NO-GO: upper bound at or below 0. WORSE: net above 0 but
one of the three proven worse. STOPPED: the lever took itself out, the line is quoted. OPEN: else. NO DATA: under 4 averages of net or no whole stretches. NOT ACTING: it left out nothing more.
Together: SHIPS ON needs GO parked and slow neither NO-GO, WORSE nor STOPPED."""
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
LEAST = 0.05
SURE = 1.35  # t of 95 % to t of 98.3 %: three figures are looked at, together 5 % by chance


def tq(k):
    return T[max(x for x in T if x <= max(1, int(k)))]


def sec(s):
    h, m, x = s.split(':')
    return int(h) * 3600 + int(m) * 60 + float(x)


def log(arm):
    p = os.path.join(arm, 'DcsQvCull.log')
    for l in open(p, encoding='utf-8', errors='replace') if os.path.exists(p) else ():
        if re.match(r'\d\d:\d\d:\d\d\.\d', l):
            yield sec(l[:12]), l.rstrip()


def worse(w, o):
    """(difference of the means, proven) for with minus without."""
    d = st.fmean(w) - st.fmean(o)
    se = math.sqrt(st.variance(w) / len(w) + st.variance(o) / len(o))
    return d, d > SURE * tq(min(len(w), len(o)) - 1) * se and d > 0


def scenes(arm):
    M = [l.rstrip('\r\n').split('\t') for l in open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig')][1:]
    M = [(sec(m[0].split('T')[1][:12]), m[2]) for m in M if len(m) == 3]
    first = M[0][0] if M else 0
    day = lambda t: t + 86400 if t < first - 43200 else t  # noqa: E731  over midnight
    M = [(day(t), l) for t, l in M]
    R = {p: dict(net={}, left=[], win={'with': [], 'without': []}, out=[]) for p in ('parked', 'slow')}
    slow0 = next((t for t, l in M if l.startswith('cs slow')), float('inf'))
    for t, l in log(arm):
        t = day(t)
        at = [i for i, (a, _) in enumerate(M) if a <= t][-1:]
        since, mark = (t - M[at[0]][0], M[at[0]][1].split(' ')) if at else (0, [''])
        if 'KILLED' in l and 'empty items' in l:
            for p in ('parked', 'slow') if t < slow0 else ('slow',):
                R[p]['out'].append(l[:260])
        if len(mark) != 3 or mark[0] != 'cs' or mark[1] not in R:
            continue
        r = R[mark[1]]
        m = re.search(r'empty items skip: cascade split .*?net=([+-]?[\d.]+) left_out=([\d.]+)/([\d.]+)', l)
        if m and mark[2] == 'split' and since >= 8:
            r['net'].setdefault(int((since - 8) // 30), []).append(float(m[1]))
            r['left'].append((float(m[2]), float(m[3])))
        m = re.search(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+)', l)
        if m and float(m[1]) and mark[2] in r['win'] and since >= 4:
            r['win'][mark[2]].append((at[0], int(since // 10), 1000 / float(m[1]), float(m[3])))
    return R


def judge(r):
    v = [st.fmean(x) for _, x in sorted(r['net'].items())]
    if r['out']:
        return dict(verdict='STOPPED', why=r['out'][0])
    if len(v) < 4:
        return dict(verdict='NO DATA', why='%d averages of split lines' % len(v))
    m, h = st.fmean(v), tq(len(v) - 1) * st.stdev(v) / math.sqrt(len(v))
    a, b = (st.fmean(x[i] for x in r['left']) for i in (0, 1))
    why = 'net %.3f ms a frame [%.3f, %.3f], %d averages of %d lines; left out %.0f with, %.0f without' % (m, m - h, m + h, len(v), len(r['left']), a, b)
    d = dict(net=m, lo=m - h, hi=m + h, each=v)
    W, O = r['win']['with'], r['win']['without']
    bad, seen = [], len(W) >= 20 and len(O) >= 20
    if seen:
        def tens(X, i):
            g = {}
            for x in X:
                g.setdefault(x[:2], []).append(x[i])
            return [st.fmean(y) for y in g.values()]
        q = sorted(x[2] for x in W + O)[int(.9 * len(W + O))]
        slow = [[(x[0], x[1], 100.0 * (x[2] > q)) for x in X] for X in (W, O)]
        for n, u, w, o in (('frame time', 'ms', tens(W, 2), tens(O, 2)), ('its p95', 'ms', tens(W, 3), tens(O, 3)), ('slow windows', 'points', tens(slow[0], 2), tens(slow[1], 2))):
            x, sure = worse(w, o)
            why += '; %s %+.2f %s%s' % (n, x, u, ' PROVEN WORSE' if sure else '')
            d[n] = x
            if sure:
                bad.append(n)
    else:
        why += '; whole stretches not measured'
    if a - b < 1:
        r_ = 'NOT ACTING'
    elif m + h <= 0:
        r_ = 'NO-GO'
    elif not seen:
        r_ = 'NO DATA'
    elif m - h > 0:
        r_ = 'WORSE' if bad else 'GO' if m >= LEAST else 'LEFT ALONE'
    else:
        r_ = 'OPEN'
    return dict(d, verdict=r_, why=why)


def early(arm, rest):
    import subprocess
    here = os.path.dirname(os.path.abspath(__file__))
    if subprocess.run([sys.executable, '-I', os.path.join(here, 'early_generic.py'), '--early', '--arm', arm] + rest).returncode == 3:
        return 3
    L = [l for _, l in log(arm) if 'empty items' in l]
    gone = [l for l in L if 'KILLED' in l]
    left = [float(x) for l in L for x in re.findall(r'cascade frames=.*?left_out=([\d.]+)', l)]
    split = sum(' cascade split frames=' in l for l in L)
    said = [l for l in L if 'cascade part:' in l or 'cascade frames=' in l][-1:]
    tail = 'left out %s a frame at most, %d split lines; last said: %s' % (max(left or [0]), split, said[0][13:273] if said else 'nothing')
    if gone or not max(left or [0]) > 0:  # the rig takes the reason from behind these two words
        off = re.findall(r'last_off=(.*?) boxes_us', said[0]) if said else []
        print('EARLY ABORT: ' + (gone[0] if gone else 'the cascade part leaves nothing out' + (' (%s)' % off[0] if off else '')) + '; ' + tail)
        return 3
    print('early: cascade part: ' + tail)
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run')
    p.add_argument('--early', action='store_true')
    p.add_argument('--arm')
    a, rest = p.parse_known_args()
    if a.early:
        return early(a.arm, rest)
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'cascskip_*', 'marks.tsv')))
    R = {k: judge(r) for k, r in scenes(A[-1]).items()} if A else {k: dict(verdict='NO DATA', why='no arm') for k in ('parked', 'slow')}
    on = R['parked']['verdict'] == 'GO' and R['slow']['verdict'] not in ('NO-GO', 'WORSE', 'STOPPED')
    v = '%s (parked %s, slow %s)' % ('SHIPS ON' if on else 'STAYS OFF', R['parked']['verdict'], R['slow']['verdict'])
    why = '; '.join('%s: %s' % (k, r['why']) for k, r in R.items())
    json.dump(dict(verdict='%s. %s' % (v, why), arms=R), open(os.path.join(a.run, 'readout-cascskip.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-cascskip.md'), 'w', encoding='utf-8').write('# cascskip: %s\n\n%s\n' % (v, '\n\n'.join('%s: **%s**. %s' % (k, r['verdict'], r['why']) for k, r in R.items())))
    print('VERDICT cascskip: %s. %s' % (v, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
