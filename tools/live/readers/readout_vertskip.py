"""readout_vertskip.py (2026-12-23, before any flight): the verdict of fly-r12-vertskip.ps1, by research H\\TONIGHT.md.
  py -3 -I readout_vertskip.py --run <round>            writes readout-vertskip.json / readout-leanskip.json and .md; exit 0 with any verdict
  py -3 -I readout_vertskip.py --early --arm <run>/early   the gate after 90 s: exit 3 = the part does not act, or took itself out; stop
Per scene: lines '<vert|lean> split ... net=' (32 frames with, 32 without). Lines follow each other every 5 s and are not independent: averaged by list and by 30 s first.
GO: lower 95 % bound (one-sided) of the mean net above 0, no KILLED and no 'off for this session' line, slow 2 s windows not proven more with than without (slow:
beyond the 90th percentile of the frame time without; proven: one-sided 95 %, two shares; both shares are printed. A plain 'more' would refuse half of all equal cases by chance). NO-GO: upper bound at or below 0. STOPPED: it took itself out, the line is quoted. OPEN: else, with its number. NO DATA: under 4 such averages. INVALID (lean): left_out differs between the sides."""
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
OUT = re.compile(r'KILLED|third class: off for this session')


def sec(s):
    h, m, x = s.split(':')
    return int(h) * 3600 + int(m) * 60 + float(x)


def log(arm):
    p = os.path.join(arm, 'DcsQvCull.log')
    for l in open(p, encoding='utf-8', errors='replace') if os.path.exists(p) else ():
        if re.match(r'\d\d:\d\d:\d\d\.\d', l):
            yield sec(l[:12]), l.rstrip()


def judge(arm):
    n, by, out, left, t0 = 0, {}, [], [], None
    M = [l.rstrip('\r\n').split('\t') for l in open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig')][1:]
    M = [(sec(m[0].split('T')[1][:12]), m[2]) for m in M if len(m) == 3]
    P, first = {'with': [], 'without': []}, M[0][0] if M else 0
    day = lambda t: t + 86400 if t < first - 43200 else t  # noqa: E731  over midnight
    M = [(day(t), l) for t, l in M]
    for t, l in log(arm):
        t = day(t)
        if re.search(r'empty items lever: list \d+ .*made', l):
            n += 1
        m = re.search(r'empty items skip: (?:vert|lean) split .*?net=([+-]?[\d.]+) left_out=([\d.]+)/([\d.]+)', l)
        if m:
            t0 = t if t0 is None else t0
            by.setdefault((n, int((t - t0) // 30)), []).append(float(m[1]))
            left.append((float(m[2]), float(m[3])))
        if OUT.search(l) and 'empty items' in l:
            out.append(l[:260])
        m = re.search(r'perf: fps=([\d.]+)', l)
        if m and float(m[1]):
            k = [x for a, x in M if a + 2 <= t][-1:]
            if k and k[0] in ('vs with', 'vs without'):
                P[k[0][3:]].append(1000 / float(m[1]))
    v = [st.fmean(x) for _, x in sorted(by.items())]
    w, o = P['with'], sorted(P['without'])
    slow = None
    if len(w) >= 20 and len(o) >= 20:
        q = o[int(.9 * len(o))]
        slow = (sum(x > q for x in w) / len(w), sum(x > q for x in o) / len(o))
    more = bool(slow) and slow[0] - slow[1] > 1.645 * math.sqrt(sum(slow) / 2 * (1 - sum(slow) / 2) * (1 / len(w) + 1 / len(o)))
    if len(v) < 4:
        return dict(verdict='STOPPED' if out else 'NO DATA', why='%d averages of split lines%s' % (len(v), '; ' + out[0] if out else ''))
    m, h = st.fmean(v), T[max(k for k in T if k <= len(v) - 1)] * st.stdev(v) / math.sqrt(len(v))
    a, b = (st.fmean(x[i] for x in left) for i in (0, 1))
    why = 'net %.3f ms a frame [%.3f, %.3f], %d averages of %d lines; left out %.0f with, %.0f without; slow windows %s' % (
        m, m - h, m + h, len(v), len(left), a, b, '%.0f %% with, %.0f %% without' % (100 * slow[0], 100 * slow[1]) if slow else 'not measured') + (', proven more' if more else '')
    lean = any(' lean split ' in l for _, l in log(arm))
    if out:
        r = 'STOPPED'
        why += '; ' + out[0]
    elif lean and abs(a - b) > .01 * max(a, b, 1):
        r = 'INVALID'
    elif m + h <= 0:
        r = 'NO-GO'
    else:
        r = 'GO' if m - h > 0 and slow and not more else 'OPEN'
    return dict(verdict=r, why=why, net=m, lo=m - h, hi=m + h, each=v)


def early(arm, rest):
    import subprocess
    here = os.path.dirname(os.path.abspath(__file__))
    if subprocess.run([sys.executable, '-I', os.path.join(here, 'early_generic.py'), '--early', '--arm', arm] + rest).returncode == 3:
        return 3
    L = [l for _, l in log(arm) if 'empty items' in l]
    gone = [l for l in L if OUT.search(l)]
    lean = [float(x) for l in L for x in re.findall(r'lean frames=\d+ textures_again=([\d.]+)', l)]
    left = [float(x) for l in L for x in re.findall(r'vert frames=.*?left_out=([\d.]+)', l)]
    proven = [int(x) for l in L for x in re.findall(r'third class: records=\d+ proven=(\d+)', l)]
    split = sum(' split frames=' in l for l in L)
    print('early: third class: proven %s, left out %s; lean: textures again %s; %d split lines' % (max(proven or [0]), max(left or [0]), max(lean or [0]), split))
    if gone or not (max(lean or [0]) > 0 or max(left or [0]) > 0 and max(proven or [0]) > 0):
        said = [l for l in L if 'not installed' in l or 'lever: ' in l][-1:]
        print('EARLY ABORT: ' + (gone[0] if gone else 'it leaves nothing out' + ('; last said: ' + said[0][:200] if said else '')))
        return 3
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run')
    p.add_argument('--early', action='store_true')
    p.add_argument('--arm')
    a, rest = p.parse_known_args()
    if a.early:
        return early(a.arm, rest)
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', '*skip*_*', 'marks.tsv')))
    R = {('low' if '_low_' in os.path.basename(x) else 'heavy'): judge(x) for x in A}
    v = ', '.join('%s %s' % (k, r['verdict']) for k, r in R.items()) or 'NO DATA'
    n = 'leanskip' if any(os.path.basename(x).startswith('lean') for x in A) else 'vertskip'
    why = '; '.join('%s: %s' % (k, r['why']) for k, r in R.items())
    json.dump(dict(verdict='%s. %s' % (v, why), arms=R), open(os.path.join(a.run, 'readout-%s.json' % n), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-%s.md' % n), 'w', encoding='utf-8').write('# %s: %s\n\n%s\n' % (n, v, why))
    print('VERDICT %s: %s. %s' % (n, v, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
