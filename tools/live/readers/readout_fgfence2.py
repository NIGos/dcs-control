"""readout_fgfence2.py (2026-12-23, written before any flight of it, after round 20261223-0841): J1 confirmed, OFXR 0276 flow_fence_per_eye 0 / 1 (fly-r12-fgfence2.ps1).

  py -3 -I readout_fgfence2.py --run <round>       writes readout-fgfence2.md / .json; exit 0 with any verdict
  py -3 -I readout_fgfence2.py --test <round of fly-r12-fgfence.ps1>     the 2X part of the rule on the four starts of J1, and made-up starts
  py -3 -I readout_fgfence2.py --early --arm <run>\\early --item fgfence2     the rig's watchdog (3 = no optical-flow pair in the log)

Why a second flight: J1 asked for frames handed over unwritten and stayed OPEN; the refused pairs were seen afterwards. This rule was fixed before its data; J1's data are NOT pooled into it.
Each start runs Auto (foveated, adaptive cadence), then fixed 2X, then fixed 3X, by the ini keys the app's Live settings write (live_settings result=228: a = 2 Auto, 0 2X, 1 3X).
Windows: the last 40 s of Auto, the last 75 s of 2X, the last 40 s of 3X. The START is the unit (0 1 1 0; t over starts, 2 degrees of freedom).
MAIN, at 2X, per 100 real frames:
  refused   pairs refused, plus those that only a bounded wait kept (synthesis_busy 1 and 2): without refusals the runtime swapchain is given back and the next one waits instead, so 2 must count too
  repeats   slots handed to the runtime with nothing new (presenter_submission c = 0)
GUARDS, in all three modes: late (submissions over 2 ms late, % of all: submission_timing result=1, b over a), real (frames a second), wait (the pair's flow wait, ms),
  intime (new images whose GPU work was done before the next slot's hand-over, a second); in Auto and 3X refused and repeats too. A guard is broken when it is worse by a one-sided 99 % bound (18 guards)
  AND by more than its size: late 0.5 points, real 0.3, wait 0.3 ms, intime 1, refused 0.5, repeats 1.
GO       both main figures lower at 1, each with its one-sided 95 % upper bound below 0, no guard broken: on by default with foveated frame generation.
NO-GO    a main figure's lower bound at or above 0, or a guard broken.
OPEN     else, with the numbers.
INVALID  a start missing or a window under 80 % of its length; 2X or 3X not at its multiplier; over 45 real frames a second at 2X; or under 2 refused per 100 in the mean of the 0 starts at 2X
         (then the scene gave the key no work). A GO says nothing on Auto beyond "not worse": Auto refused nothing in the rounds read before (it runs 3X here)."""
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

R = re.compile(rb'ms=([\d.]+) tid=\d+ phase=(\w) op=(\w+) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)')
KEEP = {b'app_end_frame', b'submission_timing', b'presenter_submission', b'presenter_vsync_lock', b'nvidia_gpu_stages', b'live_settings', b'latency_status', b'synthesis_busy'}
MODES = {'auto': (2, 40), '2x': (0, 75), '3x': (1, 40)}
SIZE = dict(late=.5, real=.3, wait=.3, intime=1, refused=.5, repeats=1)
UP_IS_BAD = dict(late=1, real=-1, wait=1, intime=-1, refused=1, repeats=1)
T95, T99 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132}, {1: 31.821, 2: 6.965, 3: 4.541, 4: 3.747}


def load(path):
    E = []
    for raw in open(path, 'rb'):
        m = R.search(raw)
        if m and m[3] in KEEP:
            E.append((float(m[1]) / 1000, m[2], m[3].decode(), int(m[4]), int(m[5]), int(m[6]), int(m[7])))
    return E


def window(E, a, z):
    W = [e for e in E if a <= e[0] <= z]
    real = sum(o == 'app_end_frame' and p == b'B' for _, p, o, *_ in W)
    w = [(b + c) / 1000 for _, _, o, _, _, b, c in W if o == 'nvidia_gpu_stages']
    x = [r % 10 for _, _, o, r, *_ in W if o == 'latency_status']
    if not real or not w or not x:
        return dict(sec=z - a, real=real / max(1, z - a))
    f = lambda v: sum(v >> s & 0xffff for s in (0, 16, 32, 48))  # noqa: E731
    T = [(f(a_), f(b)) for _, _, o, r, a_, b, _ in W if o == 'submission_timing' and r == 1]
    done = {e[4]: e[0] for e in W if e[2] == 'presenter_vsync_lock' and e[3] == 914}
    M = [(e[0], e[4], e[6]) for e in W if e[2] == 'presenter_vsync_lock' and e[3] == 916]
    new = sum(c > 0 and v in done and done[v] <= n[0] for (_, v, c), n in zip(M, M[1:]))
    n = lambda o, q: sum(e[2] == o and e[3] in q for e in W)  # noqa: E731
    return dict(sec=z - a, real=real / (z - a), mult=st.median(x), refused=100 * n('synthesis_busy', (1, 2)) / real, kept=100 * n('synthesis_busy', (2,)) / real,
                repeats=100 * sum(e[2] == 'presenter_submission' and e[6] == 0 for e in W) / real, generated=100 * sum(e[2] == 'presenter_submission' and e[6] == 2 for e in W) / real,
                late=100 * sum(l for _, l in T) / max(1, sum(s for s, _ in T)), wait=st.fmean(w), intime=new / (z - a))


def numbers(path):
    """The three windows of a start; a mode that was never left or never reached is missing."""
    E = load(path)
    C = [(e[0], e[4]) for e in E if e[2] == 'live_settings' and e[3] == 228]
    out, begin, mode = {}, E[0][0] if E else 0, 2
    for t, to in C:
        for k, (bits, sec) in MODES.items():
            if mode == bits and k not in out and t - begin > 5:
                out[k] = window(E, max(begin + 5, t - sec), t)
        begin, mode = t, to
    return out


def diff(a, b, T=T95):
    d, k = st.fmean(b) - st.fmean(a), len(a) + len(b) - 2
    v = (sum((x - st.fmean(a)) ** 2 for x in a) + sum((x - st.fmean(b)) ** 2 for x in b)) / k
    h = T.get(k, 5) * math.sqrt(v * (1 / len(a) + 1 / len(b)))
    return d, d - h, d + h


def judge(S, modes=tuple(MODES)):
    bad = []
    for n, _, x in S:
        for k in modes:
            w = (x or {}).get(k)
            if not w or 'wait' not in w:
                bad.append('%s: no %s window' % (n, k))
            elif w['sec'] < .8 * MODES[k][1]:
                bad.append('%s: %s only %.0f s' % (n, k, w['sec']))
            elif k != 'auto' and w['mult'] != int(k[0]):
                bad.append('%s: %s ran at x%g' % (n, k, w['mult']))
            elif k == '2x' and w['real'] > 45:
                bad.append('%s: %.1f real frames a second at 2X' % (n, w['real']))
    side = lambda v, k, q: [x[k][q] for _, u, x in S if u == v]  # noqa: E731
    if not bad and min(sum(u == v for _, u, _ in S) for v in (0, 1)) < 2:
        bad.append('fewer than two starts of a value')
    if not bad and st.fmean(side(0, '2x', 'refused')) < 2:
        bad.append('only %.2f refused per 100 at 0: no work for the key' % st.fmean(side(0, '2x', 'refused')))
    if bad:
        return 'INVALID', '; '.join(bad)
    say, main, broken = [], [], []
    for k in modes:
        for q in SIZE:
            d, lo, hi = diff(side(0, k, q), side(1, k, q))
            say.append('%s %s %+.2f (%+.2f to %+.2f)' % (k, q, d, lo, hi))
            if k == '2x' and q in ('refused', 'repeats'):
                main.append((lo, hi))
                continue
            _, l9, h9 = diff(side(0, k, q), side(1, k, q), T99)
            s = UP_IS_BAD[q]
            if s * d > SIZE[q] and (l9 > 0 if s > 0 else h9 < 0):
                broken.append('%s %s' % (k, q))
    v = 'NO-GO' if broken or any(lo >= 0 for lo, _ in main) else 'GO' if all(hi < 0 for _, hi in main) else 'OPEN'
    return v, ('BROKEN: %s. ' % ', '.join(broken) if broken else '') + '; '.join(say)


def starts(run, item):
    for d in sorted(glob.glob(os.path.join(glob.escape(run), 'rig', item + '_f*_*'))):
        m = re.search(item + r'_f(\d)', os.path.basename(d))
        L = sorted(glob.glob(os.path.join(glob.escape(d), 'ofxr-bridge-flight-*.log')))
        if m:
            yield os.path.basename(d), int(m[1]), L[-1] if L else None


def test(run):
    import copy
    import random
    S = []
    for n, v, p in starts(run, 'fgfence'):
        E = load(p)
        z = [e[0] for e in E if e[2] == 'live_settings' and e[3] == 237 and e[4] == 1][-1]
        S.append((n, v, {'2x': window(E, z - 75, z)}))
        print(n[:11], ', '.join('%s %.2f' % i for i in S[-1][2]['2x'].items()))
    print('J1, 2X alone:', *judge(S, ('2x',)))
    random.seed(4)
    base = {'auto': dict(sec=40, mult=3, real=30, refused=.1, repeats=1, late=1, wait=5, intime=89), '2x': dict(sec=75, mult=2, real=38.7, refused=8, repeats=50, late=5, wait=8, intime=49),
            '3x': dict(sec=40, mult=3, real=30, refused=.1, repeats=1, late=1, wait=5, intime=89)}
    noise = dict(real=.15, refused=1, repeats=2, late=1, wait=.2, intime=1.5)

    def made(gain, harm=0.):
        out = []
        for i, v in enumerate((0, 1, 1, 0)):
            x = copy.deepcopy(base)
            for k in x:
                for q, s in noise.items():
                    x[k][q] = max(0, x[k][q] + random.gauss(0, s * (1 if k == '2x' or q in ('real', 'wait', 'late') else .2)))
            if v:
                x['2x']['refused'] *= 1 - gain
                x['2x']['repeats'] -= 20 * gain
                x['3x']['real'] -= harm
            out.append((str(i), v, x))
        return out
    for name, g, h in (('no effect', 0, 0), ('the effect of J1', 1, 0), ('half of it', .5, 0), ('J1 and 2 fps lost at 3X', 1, 2)):
        r = [judge(made(g, h))[0] for _ in range(1000)]
        print('made up, %s: %s in 1000' % (name, {k: r.count(k) for k in sorted(set(r))}))
    x = made(1)
    x[0][2]['2x']['refused'] = x[3][2]['2x']['refused'] = 1
    y = made(1)
    del y[1][2]['3x']
    print('no work:', judge(x), '| a window missing:', judge(y))
    # The windows from the mode records: J1's own frames with a 228 written into them.
    p = next(starts(run, 'fgfence'))[2]
    E, load0 = load(p), globals()['load']
    z = E[-1][0]
    E += [(z - 100 + i * 33, b'I', 'live_settings', 228, a, 0, 0) for i, a in enumerate((0, 1, 2))]
    globals()['load'] = lambda _: sorted(E, key=lambda e: e[0])
    print('windows cut by 228:', {k: '%.0f s' % w['sec'] for k, w in numbers(p).items()})
    globals()['load'] = load0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--test', '--arm', '--item'):
        p.add_argument(a, default='')
    p.add_argument('--early', action='store_true')
    a, _ = p.parse_known_args()
    if a.test:
        return test(a.test)
    if a.early:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import early
        probs, info = early.common(a.arm, None, module=True, need_marks=False)
        L = sorted(glob.glob(os.path.join(glob.escape(a.arm), 'ofxr-bridge-flight-*.log')))
        n = sum(b'op=nvidia_gpu_stages' in l for l in open(L[-1], 'rb')) if L else 0
        (info if n > 50 else probs).append('%d optical-flow pairs in the frame generation log' % n)
        return early.finish(probs, info)
    S = [(n, v, numbers(q) if q else None) for n, v, q in starts(a.run, 'fgfence2')]
    v, why = judge(S) if S else ('NO DATA', 'no start')
    o = ['# J1 confirmed, a flow fence per eye: ' + v, '', why, ''] + ['- %s (key %d), %s: %s' % (n, k, m, ', '.join('%s %.2f' % i for i in w.items())) for n, k, x in S for m, w in (x or {}).items()]
    json.dump(dict(verdict='%s: %s' % (v, why), starts=S), open(os.path.join(a.run, 'readout-fgfence2.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-fgfence2.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
