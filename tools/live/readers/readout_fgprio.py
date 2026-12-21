r"""readout_fgprio.py: OFXR 0262, `[ofxr] presenter_priority` 0 / 2 as blocks behind the last block of fly-r12-fgoffset.ps1 (fixed 2X, F-4E ramp).

  py -3 -I readout_fgprio.py --run <round>        writes readout-fgprio.md / .json there; exit 0 for any verdict, 2 on bad arguments

PRE-REGISTERED (written 2026-12-22, before any flight; MEASUREMENTS.md #q-new-dev-ofxr-upstream-ports with the numbers it left open).
12 blocks of 20 s, key 2 0 0 2 0 2 2 0 2 0 0 2, then 0; marks "prio <n> on|off". 6 pairs (1-2, 3-4, ...), ON minus OFF, one-sided 95 % bounds.
  late   share of the submissions over 2 ms late, % (submission_timing result=1: real and first synthetic), the first 5 s of a block left out;
         the blocks lie between the layer's own records of the key (live_settings 262; two blocks alike in a row are one stretch, halved)
  loop   the render thread's own time a frame, ms (the module's "small exact2" lines, readout_nightgains.py's windows and "dirty" rule)
INVALID: the 262 records are not the plan's, the thread did not take a value (presenter_transition 961: a = b, c = 0, one for each), not at 2x
throughout, or fewer than 4 clean pairs. IDLE: under 0.2 % late in the blocks at 0, nothing to win.
GO: late falls (upper bound < 0) and the loop does not rise (lower bound <= 0). NO-GO: the loop rises (lower bound > 0) or late does.
Else NOT RESOLVED. DCS's limit in these blocks is reported (the question is about a CPU-bound DCS)."""
import argparse
import glob
import itertools
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401
import capcheck as cc  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_fgoffset as fo  # noqa: E402
import readout_nightgains as ng  # noqa: E402

ITEM = 'fgprio'
PLAN = [2, 0, 0, 2, 0, 2, 2, 0, 2, 0, 0, 2]
OPS = ('live_settings', 'presenter_transition', 'submission_timing', 'adaptive_switch')
WANT = re.compile(r' op=(?:%s) ' % '|'.join(OPS))


def layer(ev):
    """(late % per block, why not)."""
    sw = [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == 262]
    plan = [(v, len(list(g))) for v, g in itertools.groupby(PLAN)]
    if [v for _, v in sw] != [v for v, _ in plan] + [0]:
        return [], 'the 262 records read %s' % [v for _, v in sw]
    took = [(e[4], e[5], e[6]) for e in ev if e[2] == 'presenter_transition' and e[3] == 961 and e[0] >= sw[0][0] - 1]
    if took != [(v, v, 0) for _, v in sw]:
        return [], 'the thread did not take every value: %s' % took[:4]
    if not fo.fixed_2x(ev, sw[0][0], sw[-1][0]):
        return [], 'not at 2x throughout'
    out = []
    for (_, n), (t, _), (end, _) in zip(plan, sw, sw[1:]):
        for i in range(n):
            a, b = t + i * (end - t) / n + ng.SETTLE * 1000, t + (i + 1) * (end - t) / n
            s = [e for e in ev if e[2] == 'submission_timing' and e[3] == 1 and a <= e[0] < b]
            k = sum((e[4] & 0xFFFF) + (e[4] >> 16 & 0xFFFF) for e in s)
            out.append(100.0 * sum((e[5] & 0xFFFF) + (e[5] >> 16 & 0xFFFF) for e in s) / k if k >= 300 else None)
    return out, ''


def module(arm):
    """({block: (loop ms or None, why)}, the perf lines' verdict words)."""
    tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
    tm = [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l]
    rows, words = {}, {}
    for lab, w, s, e, m in rb.block_windows(mk, r'^prio \d+ (?P<w>on|off)$', ng.SETTLE):
        rt, _ = rb2.rt_in(tm, s, e)
        rows[int(lab.split()[1])] = (rt, '; '.join(list(rb2.dirty(tm, s, e, arm, m)) + ([] if rt is not None else ['no loop time'])))
        for x in cc.perf_lines(tm, s, e):
            words[x['verdict'] or '?'] = words.get(x['verdict'] or '?', 0) + 1
    return rows, words


def judge(late, why, rows):
    if why:
        return 'INVALID', why, None, None
    dl, dr = [], []
    for k in range(0, len(PLAN), 2):
        on, off = (k, k + 1) if PLAN[k] else (k + 1, k)
        x, y = rows.get(on + 1, (None, 'no mark')), rows.get(off + 1, (None, 'no mark'))
        if not x[1] and not y[1] and late[on] is not None and late[off] is not None:
            dl.append(late[on] - late[off]), dr.append(x[0] - y[0])
    if len(dl) < 4:
        return 'INVALID', '%d clean pairs of 6: %s' % (len(dl), '; '.join('%d: %s' % (k, r[1]) for k, r in sorted(rows.items()) if r[1])[:300]), None, None
    L, R = ng.stats(dl), ng.stats(dr)
    base = statistics.fmean(v for v, p in zip(late, PLAN) if p == 0 and v is not None)
    say = 'late %.2f %% at 0, %+.2f points (%+.2f to %+.2f); loop %+.3f ms (%+.3f to %+.3f); %d pairs' % (base, L['mean'], L['dn'], L['up'], R['mean'], R['dn'], R['up'], len(dl))
    if R['dn'] > 0 or L['dn'] > 0:
        return 'NO-GO', ('the render thread pays; ' if R['dn'] > 0 else 'more late submissions; ') + say, L, R
    if base < 0.2:
        return 'IDLE', 'nothing to win; ' + say, L, R
    return ('GO' if L['up'] < 0 else 'NOT RESOLVED'), say, L, R


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    if not os.path.isdir(a.run):
        print('--run <round> is needed')
        return 2
    arms = sorted(glob.glob(os.path.join(a.run, 'rig', 'fgoffset_fgn_*')), key=os.path.getmtime)
    logs = [p for p in glob.glob(os.path.join(arms[-1], 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')] if arms else []
    words, L, R = {}, None, None
    if logs:
        ev = []
        with open(max(logs, key=os.path.getsize), encoding='utf-8', errors='replace') as fh:
            ev = sorted(fo.events((l for l in fh if WANT.search(l)), OPS), key=lambda e: e[0])
        late, why = layer(ev)
        rows, words = module(arms[-1]) if not why else ({}, {})
        v, why, L, R = judge(late, why, rows)
    else:
        v, why = 'NO DATA', 'no OFXR flight log'
    why += '; DCS in these blocks: ' + ', '.join('%s %d' % x for x in sorted(words.items())) if words else ''
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, why=why, late=L, loop=R), fh, indent=1)
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write(f'# readout {ITEM}: {v}\n\n{why}\n')
    print(f'{why}\nVERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
