r"""readout_emptyway.py: [D3D] EmptyItemSkip in flight mode, in straight flight and at the change to a lasting turn and back, one DCS start (fly-r12-emptyway.ps1; branch fix/empty-items-turn).
  py -3 -I readout_emptyway.py --run <round> --item ewflight    writes readout-<item>.json and .md; exit 0 with any verdict
  py -3 -I readout_emptyway.py --early --arm <run>\early --item <item>            the gates; exit 3 ends the flight
  py -3 -I readout_emptyway.py --check-cost <arm folder of an arcfree round>      the estimate X below on that round, laps 6 and 7
  py -3 -I readout_emptyway.py --selftest
PRE-REGISTERED 2026-12-24, before any flight. CHANGED 2026-12-24, still before any flight (the pilot: 52 minutes are too long): one start (ewflight) for three. ewturn is out: at rest the lever goes the way of its
key at 0 (eilever::Off), so its laps would weigh the same state twice; what stays in is one store of the camera a frame and a look a second. The course shows the rest instead, and now also asks for the line "off: at rest in
a turn", written when the hooks are out. One course, not two, with shorter straights; the uncounted flight behind each switch to on is 40 s, not 65. The counted passes, their estimates and bounds are as they were; new is that a gain proven, but
by both estimates under 0.05 ms, is a NO-GO too (it read as a GO).
The line VERDICT says both parts, the straight one first; INVALID there makes the round INVALID. Gain = without the lever minus with it, ms a frame, positive: the lever helps. All bounds one-sided 95 %.

straight     Does the lever gain in straight flight? The GO of 2026-12-23 (0.20 ms) rests on the engine's split, which does not see what a running check costs beside its own account; in a turn that was
             0.47 ms a frame while one ran (20261224-1237), and in the GO's round a check ran for a third to a half of the time. Passes 1 off, 2 3 on, 4 5 off, 6 7 on, 8 off over the same 16 km line, no cap; the first
             20 s of each 65 are not counted (the camera jumps back to the start; the lever takes that for speed, its first list there leads nowhere, the next one does). Two estimates:
    G        frame time by least squares over the eight passes with a steady drift taken out, as arcfree. Everything is in it; eight laps of 20261224-1237 gave +-0.31 ms, so it can miss 0.2 ms.
    K        inner - share * X.  inner: saved - watch - 0.02 us an item left out, from the split lines of the two split passes, 15 s averages (a running check is on both sides of it and falls out).
             X: frame time in the 2 s windows with a check running (3/4 of them or more) minus those without (1/10 or less), each less what the passes without the lever have at that place of the line (a straight fit over
             their windows within 3 s: the checks come at the same places in every pass, so whole bins would mix the two up); one value a pass with three windows of each kind, the passes are the repeats. share: of the counted time with the lever, how much had a check running. Bounds added in squares.
  INVALID    fewer than four pairs; at work (200 items a frame or more left out) in less than half of passes 2 3 6 7; no call compared; or the render thread is not the limit (arcfree's three limits)
  NO-GO      a compare that differed or KILLED; or G proven slower (upper bound under 0); or the upper bound of K under 0.05 ms and G not proven faster or its upper bound under 0.05 as well (the pilot's rule: virtually nil is left alone)
  GO         G or K proven faster (lower bound above 0), the other one not against it (K's mean not under G's interval, G's interval reaching K's mean), and no more slow windows
  OPEN       else, with both intervals
  Gate 1     behind pass 1: the render thread limits, and under 85 frames a second (the headset caps at 90). Gate 2 behind the first split pass: at work in half of its counted time, nothing differed
change       Behind the eighth pass, the lever on again: straight 70 s, a turn of 6 deg/s for 60 s, straight 60, 7 s the other way, straight 20. By the log only.
  GO         at rest within 20 s of its start and the hooks out 5 s later, back within 12 s of its end, 200 items left out again within 45 s of it; no rest for the 7 s turn; nothing differed
  NO-GO      any of that not so, with the lever at work before the turn.   INVALID  not at work before the turn, or not flown whole"""
import argparse
import glob
import json
import math
import os
import random
import re
import statistics as st
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from readout_cascskip import log, tq  # noqa: E402
from readout_arc import LEFT, RATE, Arm, bounds, fisher, limit, steady  # noqa: E402

LEAD, NIL, CAP = 20, .05, 85
ON, PAIRS = (2, 3, 6, 7), ((1, 2), (4, 3), (5, 6), (8, 7))
REST = re.compile(r'empty items lever: quiet: in a lasting turn .*every hook out')
OUT = re.compile(r'empty items lever: off: at rest in a turn')
WAKE = re.compile(r'empty items lever: (back after|on, |off$)')


def own(arm, A):
    """The lever's rests [from, to, hooks out at], in the marks' clock."""
    rest = []
    first = A.marks[0][0] if A.marks else 0
    for t, l in log(arm):
        t = t + 86400 if t < first - 43200 else t
        if REST.search(l):
            rest.append([t, float('inf'), float('inf')])
        elif OUT.search(l) and rest:
            rest[-1][2] = min(rest[-1][2], t)
        elif WAKE.search(l.rstrip()) and rest:
            rest[-1][1] = min(rest[-1][1], t)
    return rest


def over(a, b, x, y):
    return max(0.0, min(b, y) - max(a, x))


def checks(A):
    """When a check ran, from its cost line: that many frames up to it."""
    out = []
    for t, n, _ in A.cost:
        f = [x[1] for x in A.perf if t - 12 <= x[0] <= t + 2] or [16.0]
        out.append((t - n * st.fmean(f) / 1000, t))
    return out


def fit(P, x, near):
    """The value at x of a straight line through the points within `near` of it; None: fewer than four, or all on one side."""
    Q = [(p - x, v) for p, v in P if abs(p - x) <= near]
    if len(Q) < 4 or min(q[0] for q in Q) > near / 3 or max(q[0] for q in Q) < -near / 3:
        return None
    m, v = st.fmean(q[0] for q in Q), st.fmean(q[1] for q in Q)
    s = sum((q[0] - m) ** 2 for q in Q)
    return v - m * (sum((q[0] - m) * (q[1] - v) for q in Q) / s if s else 0)


def extra(A, on, off, lead, place, near):
    """X: (one value a pass, the share of the counted time with a check running). on, off: windows; place: where a window lies, continuous."""
    C = checks(A)
    P = [(place(x[0], a), x[1]) for a, b in off for x in A.frame(a + lead, b)]
    V, run, all_ = [], 0.0, 0.0
    for a, b in on:
        w, n = [], []
        for x in A.frame(a + lead, b):
            o = min(1.0, sum(over(x[0] - 2, x[0], c, d) for c, d in C) / 2)
            run, all_ = run + o, all_ + 1
            z = fit(P, place(x[0], a), near) if o >= .75 or o <= .1 else None
            if z is not None:
                (w if o >= .75 else n).append(x[1] - z)
        if len(w) >= 3 and len(n) >= 3:
            V.append(st.fmean(w) - st.fmean(n))
    return V, run / all_ if all_ else 0.0


def laps(A, pre):
    W = {}
    for n in range(1, 9):
        w = A.window(r'^%s %d (on|off)$' % (pre, n))
        if w:
            W[n] = w[-1]
    return W


def paired(A, W, lead, place, want):
    """G of eight laps by the places all of them have: (gain by frame time, by the render thread, pairs, places, words)."""
    F = {n: A.frame(a + lead, b) for n, (a, b) in W.items()}
    by = lambda n, i: {k: st.fmean(x[i] for x in F[n] if place(x[0], W[n][0]) == k) for k in {place(x[0], W[n][0]) for x in F[n]}}  # noqa: E731
    both = set.intersection(*[set(by(n, 1)) for n in F]) if F else set()
    P = [(a, b) for a, b in PAIRS if F.get(a) and F.get(b)] if len(both) >= want else []
    if len(P) < 4:
        return None, None, len(P), both, ['%d of 4 pairs, %d places that all have' % (len(P), len(both))], F
    mean = {n: {i: st.fmean(by(n, i)[k] for k in both) for i in (1, 4)} for n in F}
    say = ['laps %d and %d: frame %+.2f ms, render thread %+.2f (positive: less with it)' % (a, b, mean[a][1] - mean[b][1], mean[a][4] - mean[b][4]) for a, b in P]
    g = [steady([(W[n][0], n in ON, mean[n][i]) for n in sorted(W)]) for i in (1, 4)]
    say.append('frame time %+.2f ms less with it [%+.2f, %+.2f], a lap scatters by %.2f; render thread %+.2f [%+.2f, %+.2f]' % (g[0] + g[1][:3]))
    return g[0], g[1], 4, both, say, F


def slow(F, W, place, both):
    off, on = ([(place(x[0], W[n][0]), x[1]) for n in s for x in F[n] if place(x[0], W[n][0]) in both] for s in ((1, 4, 5, 8), ON))
    line = {k: 1.05 * st.median(m for p, m in off if p == k) for k in both}
    a, b = (sum(m > line[p] for p, m in y) for y in (on, off))
    p = fisher(a, len(on), b, len(off))
    more = a / len(on) > b / len(off) and (p < .05 or 100 * (a / len(on) - b / len(off)) > 10)
    return more, 'slow windows %d of %d with it, %d of %d without (p %.2f)%s' % (a, len(on), b, len(off), p, ' MORE' if more else '')


def along(t, a):
    return t - 1 - a


def line5(t, a):
    return int((t - 1 - a) // 5)


def straight(arm):
    A = Arm(arm)
    W = laps(A, 'ews')
    G, R, n, both, why, F = paired(A, W, LEAD, line5, 7)
    S = A.window(r'^ews split on$')
    on = [W[k] for k in ON if k in W]
    cut = [(a + LEAD, b) for a, b in on]
    _, held, items, _, _, _ = A.net(cut, 45) if cut else ([], 0, 0, 0, 0, 0)
    V, _ = extra(A, on + S, [W[k] for k in (1, 4, 5, 8) if k in W], LEAD, along, 3)
    _, share = extra(A, on, [], LEAD, along, 3)
    v, _, _, hit, _, chk = A.net([(a + LEAD, b) for a, b in S], 15) if S else ([], 0, 0, 0, 0, 0)
    v = [x + chk for x in v]
    calls = sum(m for t, m, l in A.made if l and any(a < t <= b for a, b in on + S))
    why.append('with it: %.0f items a frame left out, at work %.0f %% of the time, a check running %.0f %% of it, %d calls compared' % (items, 100 * held, 100 * share, calls))
    K = None
    if len(v) >= 3 and len(V) >= 3:
        i, x = bounds(v), bounds(V)
        k, h = i[0] - share * x[0], math.hypot(i[0] - i[1], share * (x[0] - x[1]))
        K = (k, k - h, k + h)
        why.append('inner, without what a check costs: %+.3f ms [%+.3f, %+.3f], %d averages, %d hitch lines dropped' % (i[0], i[1], i[2], len(v), hit))
        why.append('X, a running check costs %+.2f ms a frame [%+.2f, %+.2f], %d passes; the check\'s own account sees %.3f' % (x[0], x[1], x[2], len(V), sum(c[2] for c in A.cost) / max(1, sum(c[1] for c in A.cost))))
        why.append('K = inner - share * X = %+.3f ms [%+.3f, %+.3f]' % K)
    else:
        why.append('K not measured: %d averages of the split, %d passes with and without a running check' % (len(v), len(V)))
    lim, say = limit([x for y in F.values() for x in y])
    why.append('all passes: ' + say)
    d = dict(G=G, K=K, share=share, X=V, inner=v, held=held, items=items)
    if A.bad:
        return 'NO-GO. a compare differed or the lever ended itself: ' + A.bad[0], why, d
    no = (['%d of 4 pairs' % n] if G is None else []) + (['the lever was not at work (%.0f %% of the time)' % (100 * held)] if held < .5 else ['no call was compared'] if not calls else []) + ([lim] if lim else [])
    if no:
        return 'INVALID. ' + '; '.join(no), why, d
    more, say = slow(F, W, line5, both)
    why.append(say)
    text = 'frame time %+.2f [%+.2f, %+.2f]%s' % (G[:3] + (', by its parts %+.3f [%+.3f, %+.3f]' % K if K else '',))
    if G[2] < 0:
        return 'NO-GO. proven slower: ' + text, why, d
    if K and K[2] < NIL and (G[1] <= 0 or G[2] < NIL):
        return 'NO-GO. at most %.3f ms, virtually nil: %s' % (K[2], text), why, d
    good = (G[1] > 0 and (not K or K[0] >= G[1])) or (K and K[1] > 0 and G[2] >= K[0])
    if good and not more:
        return 'GO. ' + text, why, d
    odd = ['more slow windows with it'] if more else []
    odd += ['the two estimates contradict each other'] if not good and (G[1] > 0 or (K and K[1] > 0)) else []
    return 'OPEN. %s: %s' % ('; '.join(odd) or 'neither proves a gain nor rules one out', text), why, d


PATHS = {1: ((70, 0), (60, 1), (60, 0), (7, 1), (20, 0))}


def change(arm):
    A = Arm(arm)
    rest = own(arm, A)
    why, no, void = [], [], []
    left = lambda a, b: max([x['left'] for x in A.lines if a < x['b'] <= b] or [0])  # noqa: E731
    for n, segs in PATHS.items():
        w = A.window(r'^ewc path %d on$' % n)
        if not w or w[-1][1] - w[-1][0] < sum(s for s, _ in segs) - 5:
            void.append('course %d was not flown whole' % n)
            continue
        a = w[-1][0]
        t1, t2 = a + segs[0][0], a + segs[0][0] + segs[1][0]
        end = a + sum(s for s, _ in segs)
        got = left(t1 - 25, t1)
        if got < LEFT:
            void.append('course %d: not at work before the turn (%.0f items)' % (n, got))
            continue
        R = [r for r in rest if t1 <= r[0] <= t2 + 12]
        down = R[0][0] - t1 if R else None
        up = R[0][1] - t2 if R else None
        again = next((x['b'] - t2 for x in A.lines if x['b'] > t2 + max(0, up or 0) and x['left'] >= LEFT and up is not None and up < 1e6), None)
        late = [r for r in rest if t2 + 12 < r[0] <= end]
        why.append('course %d: %.0f items left out before the turn; at rest %s s behind its start, back %s s behind its end, at work again after %s s; other rests on the straights and in the short turn: %d' % (
            n, got, *('-' if x is None or x > 1e6 else '%.1f' % x for x in (down, up, again)), len(late)))
        no += ['course %d: no rest within 20 s' % n] if down is None or down > 20 else []
        no += ['course %d: the hooks were not out 5 s behind the rest' % n] if R and R[0][2] - R[0][0] > 5 else []
        no += ['course %d: not back within 12 s' % n] if down is not None and (up > 12 or up < 0) else []
        no += ['course %d: nothing left out within 45 s of the turn' % n] if again is None or again > 45 else []
        no += ['course %d: it rested where there was no lasting turn' % n] if late or [r for r in rest if a <= r[0] < t1] else []
    d = dict(faults=no)
    if A.bad:
        return 'NO-GO. a compare differed or the lever ended itself: ' + A.bad[0], why, d
    if void and not no:
        return 'INVALID. ' + '; '.join(void), why, d
    return ('NO-GO. ' + '; '.join(no) if no else 'GO. it rests in the turn, not in the short one, and is back at work after it'), why, d


def report(run, arm, item='ewflight'):
    (a, wa, da), (b, wb, db) = straight(arm), change(arm)
    v = '%sstraight %s | change %s' % ('INVALID: ' if a.startswith('INVALID') else '', a, b)
    A = Arm(arm)
    why = ['straight:'] + wa + ['change:'] + wb + ['%d compare lines, %d with a difference or KILLED%s' % (A.calls, len(A.bad), ''.join('\n' + x for x in A.bad[:5]))]
    f = os.path.join(run, 'readout-' + item)
    json.dump(dict(verdict=v, why=why, straight=da, change=db), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# %s: %s\n\n%s\n' % (item, v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT %s: %s' % (item, v))
    return (a, da), (b, db)


def gate(arm):
    A = Arm(arm)
    why = [A.bad[0]] if A.bad else []
    S = A.window(r'^ews split on$')
    if not S:
        w = laps(A, 'ews').get(1)
        f = A.frame(w[0] + LEAD, w[1]) if w else []
        lim, say = limit(f)
        fps = 1000 / st.fmean(x[1] for x in f) if f else 0
        why += [lim] if lim else ['%.0f frames a second without the lever: too near the headset\'s 90' % fps] if fps >= CAP else []
        print('pass 1: ' + say)
    else:
        W = [(S[-1][0] + LEAD, S[-1][1])]
        got = sum(over(x['a'], x['b'], *w) for x in A.lines for w in W if x['left'] >= LEFT) / sum(b - a for a, b in W)
        print('at work %.0f %% of the time' % (100 * got))
        why += [] if 'flight=1' in A.on else ['the lever is not on in its flight mode: ' + (A.on[:160] or 'no line')]
        why += [] if got >= .5 else ['the lever is not at work in straight flight (%.0f %% of the time)%s' % (100 * got, '; ' + A.quiet[-1][2] if A.quiet and A.quiet[-1][1] > S[-1][1] else '')]
    if why:
        print('EARLY ABORT: ' + '; '.join(why))
        return 3
    print('EARLY OK')
    return 0


def early(arm, item, rest):
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'early_generic.py'), '--early', '--arm', arm, '--item', item] + rest).returncode
    return 3 if r == 3 else gate(arm)


STRAIGHT = [('ews settle', 20), ('ews warm', 65), ('ews 1 off', 65), ('ews warm +', 40), ('ews split on', 65), ('ews 2 on', 65), ('ews 3 on', 65), ('ews 4 off', 65), ('ews 5 off', 65), ('ews warm +', 40), ('ews split on', 65),
            ('ews 6 on', 65), ('ews 7 on', 65), ('ews 8 off', 65), ]


class Fake:
    """A flight as the rig and the engine would write it."""
    def __init__(self, seed=7):
        self.r, self.t, self.M, self.L = random.Random(seed), 86400.0 - 200, [], []

    def at(self, x):
        return '%02d:%02d:%06.3f' % (x // 3600 % 24, x // 60 % 60, x % 60)

    def say(self, t, s):
        self.L.append((t, '%s %s' % (self.at(t), s)))

    def mark(self, l):
        self.M.append('2026-12-24T%s0000+01:00\t0\t%s' % (self.at(self.t), l))

    def perf(self, t, ms, word='CPU', busy=94):
        self.say(t, 'perf: fps=%.2f ft p50/p95=%.1f/%.1f ms render-thread busy=%d%% gpu util=70%% (dcs 60%%) verdict=%s (0 s GPU)' % (1000 / ms, ms, ms + 3, busy, word))

    def on(self, t):
        self.say(t, 'empty items lever: on, move=250 m flight=1 ahead=15 s view=1 cascade=0 build=x')

    def run(self, t, left, split=None):
        self.say(t, 'empty items skip: run frames=300 list=3 loop_ms=8.0 interval_ms=16.6 calls=42 items=900 left_out=%.1f late=0.00' % left)
        self.say(t, 'empty items skip: own frames=300 watch_ms=0.2000 writes_seen=1')
        if split is not None:
            self.say(t, 'empty items skip: split frames=140/140 loop_ms on=7 dcs=8 saved=%.4f watch_ms=0.2000 net=0 left_out=%.1f/0.0' % (split, left))

    def check(self, t, frames, bad=False):
        self.say(t, 'empty items lever: list 9 along the way made in 60 ms: speed=250 m/s path=3700 m proven=300 by reach 25/50/100/250/500/1000 m: 1/2/3/4/5/6')
        self.say(t, 'empty items skip: check phase=5 round=0 call=7 pass=c3 items=558 left_out=209 late=0 diff=%d order=0 blind=0 rows_other=0 targets_blind=0 end_fixed=0 end_slots=0' % (2 if bad else 0))
        self.say(t, 'empty items skip: check done phase=5 calls=42 rounds=1 made=18 left_out=595 not_judged=0 calls_not_used=0')
        self.say(t, 'empty items skip: check cost list=3 through beside_a_list=1 frames=%d calls_made=18 render_ms=%.2f worst_frame_ms=1' % (frames, frames * .145))

    def rest(self, t):
        self.say(t, 'empty items lever: quiet: in a lasting turn (6.0 deg/s, 26 m/s2): every hook out, DCS\'s own calls until it flies straight again')

    def write(self, d, now=False):
        if now:
            self.mark('early-now')
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, 'marks.tsv'), 'w').write('time\tqpc\tlabel\n' + '\n'.join(self.M))
        open(os.path.join(d, 'DcsQvCull.log'), 'w').write('\n'.join(l for _, l in sorted(self.L, key=lambda x: x[0])))


def made_straight(f, inner=.29, X=.15, sd=.12, items=1200, bad=False, passes=15, word='CPU', base=16.0, slow_=False, drift=.0005):
    t1 = f.t
    for lab, s in STRAIGHT[:passes]:
        f.mark(lab.replace(' +', ''))
        on, split = lab.endswith(('on', '+')), 'split' in lab
        if lab == 'ews warm +':
            f.on(f.t + .1)
        for k in range(0, s, 2):
            busy = on and k % 12 >= 6  # a check in the second half of every 12 s
            ms = base + 1.5 * math.sin(k / 9) + drift * (f.t + k - t1) + f.r.gauss(0, sd) + (X if busy else 0) - ((inner / (2 if split else 1)) if on and items >= LEFT else 0) + (3.5 if slow_ and on and k % 10 == 0 else 0)
            f.perf(f.t + k + 1.95, ms, word)
        for k in range(5, s + 1, 5) if on else ():
            f.run(f.t + k, items, inner + .2 + 2e-5 * items + f.r.gauss(0, .06) if split else None)
        for k in range(12, s + 1, 12) if on else ():
            f.check(f.t + k, int(6000 / base), bad)
        f.t += s


def made_change(f, down=13.0, up=7.0, again=25.0, before=1200, short=False, bad=False, whole=True, stay=False):
    f.on(f.t + .1)
    for n, segs in PATHS.items():
        f.mark('ewc path %d on' % n)
        a, t1 = f.t, f.t + segs[0][0]
        t2, end = t1 + segs[1][0], f.t + sum(s for s, _ in segs)
        for k in range(5, int(end - a) + 1, 5):
            t = a + k
            f.perf(t, 16)
            if t <= t1 + down or t >= t2 + again:
                f.run(t + .01, before)
        if down < 60:
            f.rest(t1 + down)
            if not stay:
                f.say(t1 + down + .2, 'empty items lever: off: at rest in a turn')
            f.say(t2 + up, 'empty items lever: back after 55 s: straight again')
            f.on(t2 + up + .1)
        if short and n == 1:
            f.rest(end - 14)
            f.say(end - 6, 'empty items lever: back after 10 s: straight again')
        f.check(t1 - 10, 200, bad)
        f.t = end + .5 if whole else t2
    f.mark('end')


def flight(d, a=None, c=None, now=False):
    f = Fake()
    made_straight(f, **(a or {}))
    if not now and (a or {}).get('passes', 99) > 14:
        made_change(f, **(c or {}))
    f.write(d, now)


def selftest():
    def fly(n, want, part, what, **k):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, 'rig', 'ewflight_x')
            flight(a, **{'ac'[n]: k})
            print('--- %s: %s' % (('straight', 'change')[n], what))
            v, r = report(d, a)[n]
            assert v.startswith(want + '. ') and part in v, (what, want, part, v)
            j = json.load(open(os.path.join(d, 'readout-ewflight.json')))['verdict']
            assert v in j and j.startswith('INVALID') == (n == 0 and want == 'INVALID'), j
            return r
    r = fly(0, 'GO', 'frame time', 'a gain of 0.29 and cheap checks')
    assert abs(st.fmean(r['X']) - .15) < .06 and abs(st.fmean(r['inner']) - .29) < .04 and abs(r['share'] - .5) < .08 and abs(r['K'][0] - .215) < .06 and abs(r['G'][0] - .215) < .1, r
    r = fly(0, 'NO-GO', 'virtually nil', 'the checks eat it', X=.6, sd=.05)
    assert abs(r['K'][0]) < .05, r
    fly(0, 'NO-GO', 'slower', 'it costs', inner=.1, X=1.2)
    fly(0, 'NO-GO', 'differed', 'a compare that differed', bad=True)
    fly(0, 'OPEN', 'frame time', 'too much scatter', inner=.2, X=.3, sd=1.2)
    fly(0, 'OPEN', 'slow windows', 'faster, with more slow windows', inner=1.2, slow_=True)
    fly(0, 'INVALID', 'not at work', 'nothing left out', items=20)
    fly(0, 'INVALID', 'of 4 pairs', 'ended after pass 5', passes=9)
    fly(0, 'INVALID', 'not the limit', 'the headset caps', word='capped 90.0 fps')
    fly(1, 'GO', 'rests in the turn', 'as made for')
    fly(1, 'NO-GO', 'no rest within', 'no rest', down=99.0)
    fly(1, 'NO-GO', 'hooks were not out', 'it says it rests, the hooks stay', stay=True)
    fly(1, 'NO-GO', 'not back', 'back too late', up=20.0, again=35.0)
    fly(1, 'NO-GO', 'nothing left out', 'not at work again', again=49.0)
    fly(1, 'NO-GO', 'no lasting turn', 'it rests for the 7 s turn', short=True)
    fly(1, 'NO-GO', 'differed', 'a compare that differed', bad=True)
    fly(1, 'INVALID', 'not at work', 'never at work', before=10)
    fly(1, 'INVALID', 'not flown whole', 'ended early', whole=False)
    with tempfile.TemporaryDirectory() as d:
        G = ((0, dict(passes=3)), (3, dict(passes=3, word='GPU')), (3, dict(passes=3, base=11.4)), (0, dict(passes=5)), (3, dict(passes=5, items=20)), (3, dict(passes=5, bad=True)))
        for n, (want, k) in enumerate(G):
            a = os.path.join(d, str(n))
            flight(a, k, now=True)
            print('gate %s' % k)
            assert gate(a) == want, (n, k)
    print('SELFTEST OK')
    return 0


def main():
    p = argparse.ArgumentParser()
    for x in ('--run', '--arm', '--check-cost'):
        p.add_argument(x)
    p.add_argument('--item', choices=['ewflight'], default='ewflight')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a.arm, a.item, rest)
    if a.check_cost:
        A = Arm(a.check_cost)
        t0 = next(t for t, l in A.marks if l.startswith('orbit seq') and l.endswith(' circle'))
        W = laps(A, 'arcfree')
        V, share = extra(A, [W[6], W[7]], [W[4], W[5], W[8]], 0, lambda t, _: (t - 1 - t0) * RATE % 360, 18)
        print('X a lap: %s; a check running %.0f %% of the time' % (['%+.2f' % x for x in V], 100 * share))
        return 0
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', a.item + '_*', 'marks.tsv')))
    if not A:
        print('VERDICT %s: NO DATA, no arm' % a.item)
        return 0
    report(a.run, A[-1], a.item)
    return 0


if __name__ == '__main__':
    sys.exit(main())
