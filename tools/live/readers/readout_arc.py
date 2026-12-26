r"""readout_arc.py: the turn ("arc") prediction of [D3D] EmptyItemSkipFlight, commit e408b92a (fly-r12-arc.ps1).
  py -3 -I readout_arc.py --run <round>                writes readout-arc.json and .md; exit 0 with any verdict
  py -3 -I readout_arc.py --early --arm <run>\early    the gates. 1 (parked): the lever is on, has made a list, and the list's line names a turn. 2 (45 s into the turn at 30 fps): in the last 25 s
                                                       a list for a turn of 4 to 8 deg/s and LEFT items a frame or more left out. Exit 3 ends the flight
  py -3 -I readout_arc.py --net <arm folder> --mark <regex> [--bin 30]     the same sums on any earlier round, for a comparison
  py -3 -I readout_arc.py --selftest
PRE-REGISTERED 2026-12-24, before any flight with the arc.
No key switches the arc alone off (eiway::WayAhead has it on; EmptyItemSkipAhead still gives an arc). So "with" is the lever with the arc, "without" is DCS's own calls; what the arc adds to the
straight way is only a comparison with earlier rounds and never decides.
Net     ms a frame of render thread. From each line 'split frames=' (32 frames left out, 32 DCS's own, so a frame cap and frame generation are the same on both sides): saved - watch - 0.02 us for each
        item left out (the engine's line lacks it, docs/MEASUREMENTS.md). Averaged over 30 s of the clock (15 s parked and low) by time; time in which a new list is checked with none in use costs the
        watch, time in which the lever is quiet counts 0; the checks' own render_ms is taken off. A line beyond 5 ms either way is a hitch inside one arm: dropped and counted. One-sided 95 % by t.
        Not in it: the recordings (some 1 to 3 ms, once each) and the worker threads.
Engaged in a turn: a list made for 4 to 8 deg/s, and LEFT = 200 items a frame or more left out in at least half of the counted time (straight way, same circle: 0; replay with the arc: about 2,300).
Leg     GO lower bound above 0. NO-GO upper bound at or below 0, and engaged. NOT ENGAGED; OPEN else, with the seconds that would settle a gain of the size seen. turn30 is INVALID outside 27 to 33 fps.
Slow    with minus without, whole stretches of the same circle at the same rate, 2 s 'perf:' windows. Slow = frame time over 1.05 times the median without. More slow windows = Fisher one-sided p < 0.05,
        or more than 10 points. Frame time and its p95: paired by sixth of the circle, worse only if proven (95 % for the figures together).
Before  parked and straight (low) against the figures of the last rounds of the same scene, by this reader: worse only if the upper bound now is under the lower bound then.
VERDICT NO-GO  a compare that differed or KILLED anywhere, or a turn leg NO-GO.
        GO     both turn legs GO, calls compared in the turn, no more slow windows, frame time not worse, parked and low not worse than before.
        OPEN   else, with the reason. INVALID the lever did not engage at 30 fps: this says nothing about the gain.
CHANGED 2026-12-24 after round 20261224-0521: nothing above. Added, before any flight of it, the item 'arcfree' (fly-r12-arc.ps1 -Free; --item arcfree with --run and --early), with rules of its own:
FREE    The turn without a cap, lever off and on over the same whole circles: 1 off, 2 3 on, 4 5 off, 6 7 on, 8 off. Pairs 1-2, 4-3, 5-6, 8-7, two with the lever later and two with it earlier. From the
        2 s 'perf:' windows: frame time, and render thread (busy % x frame time). A lap = the mean over the 30 degree pieces of the circle that all eight have, 10 of 12 at least. Gain = off minus on, ms a
        frame, by least squares over the eight laps with a steady drift taken out (0521 drifted by 0.4 ms within a minute); the laps are the repeats, not the windows; one-sided 95 % by t, 5 degrees of
        freedom. The pairs, and two laps of the same state one after the other, are shown beside it. Forecast: laps scatter by about 0.1 ms, so 0.15 ms and more is proven; the split foretells 0.2 to 0.4.
  INVALID  fewer than four pairs; at work (LEFT items or more left out) in less than half of laps 2 3 6 7, no list for the turn, or no call compared; or the render thread is not the limit: median busy
           under 90 %, more than 25 % of the windows 'GPU' by the engine's word, or more than 10 % capped
  NO-GO    a compare that differed or KILLED; or frame time proven longer with it (upper bound of the gain under 0)
  GO       frame time proven shorter (lower bound above 0), the render thread shorter on average, and no more slow windows: as 'Slow', but over 1.05 times the
           median of the laps without it in the same 30 degrees (the scene's own change along the circle is as large as that line)
  OPEN     else, with the most the gain can be and the number of pairs that would settle it
        Beside it, no part of the verdict: the inner account (saved, watch, checks) from the split's 30 s before lap 2, items and checks of the laps with the lever.
        Gate, once, behind the split's 30 s: as gate 2, and the same three limits on the render thread over the last 60 s."""
import argparse
import glob
import json
import math
import os
import re
import statistics as st
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from readout_cascskip import log, sec, tq  # noqa: E402

LEFT, HITCH, APPLY, SURE, RATE = 200, 5.0, 0.02e-3, 1.35, 5.977
# mean and lower one-sided 95 % bound, by --net on the last rounds of the same scene (0427 'fp [23] on', 0230 'itemsflight \d+ on')
BEFORE = dict(parked=(1.184, 0.972, '20261223-0427'), low=(0.253, 0.172, '20261223-0230'))
LEGS = dict(parked=15, turn30=30, free=30, low=15)
NAME = dict(parked='parked', turn30='turn at 30 fps', free='turn, no cap', low='straight and low')
BAD = re.compile(r' (diff|order|rows_other|blind|targets_blind|end_fixed)=([1-9]\d*)')
RUN = re.compile(r'empty items skip: run frames=(\d+) list=\d+ .*?interval_ms=([\d.]+) .*? left_out=([\d.]+)')
OWN = re.compile(r'empty items skip: own frames=\d+ watch_ms=([\d.]+)')
SPLIT = re.compile(r'empty items skip: split frames=\d+/\d+ .*?saved=(-?[\d.]+) watch_ms=([\d.]+) net=-?[\d.]+ left_out=([\d.]+)/')
COST = re.compile(r'empty items skip: check cost list=\d+ (through|given up|left behind) .*?frames=(\d+) calls_made=(\d+) render_ms=([\d.]+)')
MADE = re.compile(r'(?:check done|check ended|check given up).*? made=(\d+) left_out=(\d+)')
LIST = re.compile(r'empty items lever: list \d+ along the way made in .*?speed=([\d.]+) m/s(?:.*? turn=(-?[\d.]+) deg/s)?')
PERF = re.compile(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+).*?busy=(\d+)%.*?\(dcs (\d+)%\).*?verdict=([^(]*)')
PAIRS = ((1, 2), (4, 3), (5, 6), (8, 7))  # arcfree: laps off, on


class Arm:
    def __init__(self, arm):
        M = [l.rstrip('\r\n').split('\t') for l in open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig')][1:]
        M = [(sec(m[0].split('T')[1][:12]), m[2]) for m in M if len(m) == 3]
        first = M[0][0] if M else 0
        day = lambda t: t + 86400 if t < first - 43200 else t  # noqa: E731  over midnight
        self.marks = sorted((day(t), l) for t, l in M)
        self.lines, self.cost, self.made, self.lists, self.perf, self.quiet, self.bad, self.on = [], [], [], [], [], [], [], ''
        self.calls = 0
        for t, l in log(arm):
            t = day(t)
            if 'empty items' in l:
                m = RUN.search(l)
                if m:
                    d = int(m[1]) * float(m[2]) / 1000 if float(m[2]) < 500 else 0.0  # a line across a mission change
                    self.lines.append(dict(a=t - d, b=t, left=float(m[3]), v=None, watch=None))
                m = OWN.search(l)
                if m and self.lines and self.lines[-1]['b'] == t:
                    self.lines[-1]['watch'] = float(m[1])
                m = SPLIT.search(l)
                if m and self.lines and self.lines[-1]['b'] == t:
                    self.lines[-1].update(v=float(m[1]) - float(m[2]) - APPLY * float(m[3]), left=float(m[3]))
                m = COST.search(l)
                if m:
                    self.cost.append((t, int(m[2]), float(m[4])))
                m = MADE.search(l)
                if m:
                    self.made.append((t, int(m[1]), int(m[2])))
                m = LIST.search(l)
                if m:
                    self.lists.append((t, float(m[1]), None if m[2] is None else float(m[2])))
                if re.search(r'lever: quiet: ', l):
                    self.quiet.append([t, float('inf'), l[13:260]])
                if re.search(r'lever: (back after|a mission event|on, )', l) and self.quiet:
                    self.quiet[-1][1] = min(self.quiet[-1][1], t)
                if 'lever: on, ' in l:
                    self.on = l
                if re.search(r'skip: (check|control) phase=', l):
                    self.calls += 1
                    if BAD.search(l):
                        self.bad.append(l[:300])
                if 'KILLED' in l and 'the line KILLED' not in l:
                    self.bad.append(l[:300])
            m = PERF.search(l)
            if m and float(m[1]):
                ms = 1000 / float(m[1])
                self.perf.append((t, ms, float(m[3]), m[6].strip(), int(m[4]) / 100 * ms, int(m[5]) / 100 * ms))

    def window(self, rx):
        """The stretches of the marks that match; one ends at the next mark."""
        return [(t, self.marks[i + 1][0] if i + 1 < len(self.marks) else t) for i, (t, l) in enumerate(self.marks) if re.search(rx, l)]

    def frame(self, a, b):
        return [p for p in self.perf if a + 1.9 <= p[0] <= b]

    def net(self, W, size):
        """(averages, share of the time with LEFT items left out, mean items, hitches dropped, seconds of split, checks ms a frame)."""
        out, held, all_, items, hit, split, chk = [], 0.0, 0.0, 0.0, 0, 0.0, []
        for a0, b0 in W:
            hit += sum(1 for x in self.lines if x['v'] is not None and abs(x['v']) > HITCH and a0 < x['b'] <= b0)
            for k in range(max(1, int((b0 - a0 + 1) // size))):
                a, b = a0 + k * size, min(b0, a0 + (k + 1) * size)
                f = self.frame(a, b)
                if not f or b - a < size / 2:
                    continue
                ms = st.fmean(x[1] for x in f)
                over = lambda x, y: max(0.0, min(b, y) - max(a, x))  # noqa: E731
                watch = [x['watch'] for x in self.lines if x['watch'] and over(x['a'], x['b'])] or [x['watch'] for x in self.lines if x['watch']] or [0.0]
                s = w = run = known = 0.0
                for x in self.lines:
                    o = over(x['a'], x['b'])
                    run += o
                    held += o * (x['left'] >= LEFT)
                    items += o * x['left']
                    if x['v'] is not None and abs(x['v']) <= HITCH:
                        s, w, known = s + o * x['v'], w + o, known + o
                    elif x['v'] is None and x['left'] < 1:
                        s, w, known = s - o * (x['watch'] or st.fmean(watch)), w + o, known + o
                rest = min(b - a, sum(over(x, y) for x, y, _ in self.quiet))
                none = max(0.0, b - a - run - rest)
                none = none if none > 1.5 else 0.0  # the worker writes a line up to a second late
                all_ += b - a
                split += known
                if known + none + rest < size / 2:
                    continue
                c = sum(r * over(t - n * ms / 1000, t) / max(n * ms / 1000, .1) for t, n, r in self.cost) / ((b - a) * 1000 / ms)
                chk.append(c)
                out.append((s - none * st.fmean(watch)) / (w + none + rest) - c)
        return out, min(1.0, held / all_) if all_ else 0.0, items / all_ if all_ else 0.0, hit, split, st.fmean(chk) if chk else 0.0


def bounds(v):
    m = st.fmean(v)
    sd = st.stdev(v)
    h = tq(len(v) - 1) * sd / math.sqrt(len(v))
    return m, m - h, m + h, sd


def fisher(a, n, b, m):
    """P of a or more slow of n with, when a + b of n + m are slow."""
    k = a + b
    return sum(math.comb(n, i) * math.comb(m, k - i) for i in range(a, min(n, k) + 1) if k - i <= m) / math.comb(n + m, k)


def turned(A, a, b):
    return [x for t, _, x in A.lists if a - 40 <= t <= b and x is not None and 4 <= abs(x) <= 8]


def leg(A, name):
    W = A.window(r'^arc %s on$' % name)
    if not W:
        return dict(verdict='NO DATA', why='not flown')
    v, held, items, hit, split, chk = A.net(W, LEGS[name])
    f = [x for a, b in W for x in A.frame(a, b)]
    fps = 1000 / st.median(x[1] for x in f) if f else 0
    why = '%.0f fps (%s); %.0f items a frame left out, at work %.0f %% of the time' % (fps, st.mode(x[3] for x in f) if f else '-', items, 100 * held)
    d = dict(fps=fps, held=held, items=items, each=v, checks=chk)
    q = [x[2] for x in A.quiet if any(x[0] < b and x[1] > a for a, b in W)]
    why += ('; went ' + q[0]) if q else ''
    if name in ('turn30', 'free'):
        T = [x for a, b in W for x in turned(A, a, b)]
        n = sum(m for t, m, l in A.made if l and any(a - 40 <= t <= b for a, b in W))
        d.update(lists=len(T), compared=n)
        why += '; %d lists for the turn%s, %d calls compared' % (len(T), ' (%.1f deg/s)' % st.median(T) if T else '', n)
        if not T or held < .5:
            return dict(d, verdict='NOT ENGAGED', why=why)
        if name == 'turn30' and not 27 <= fps <= 33:
            return dict(d, verdict='INVALID', why=why + '; not 30 real frames a second')
    if len(v) < 3:
        return dict(d, verdict='NO DATA', why=why + '; %d averages of split lines' % len(v))
    m, lo, hi, sd = bounds(v)
    d.update(net=m, lo=lo, hi=hi, sd=sd)
    why = 'net %.3f ms a frame [%.3f, %.3f], %d averages, sd %.3f, checks %.3f in it, %d hitch lines dropped; ' % (m, lo, hi, len(v), sd, chk, hit) + why
    if name in BEFORE:
        b, blo, r = BEFORE[name]
        why += '; before (%s) %.3f, lower bound %.3f' % (r, b, blo)
        return dict(d, verdict='WORSE THAN BEFORE' if hi < blo else 'NOT WORSE', why=why)
    if lo > 0:
        return dict(d, verdict='GO', why=why)
    if hi <= 0:
        return dict(d, verdict='NO-GO', why=why)
    need = next((k for k in range(3, 400) if tq(k - 1) * sd / math.sqrt(k) < m), None) if m > 0 else None
    return dict(d, verdict='OPEN', why=why + ('; about %d s would settle it' % (need * LEGS[name]) if need else '; no gain seen'))


def stretches(A, name):
    """([what is worse] or None when not measured, words)."""
    t0 = next((t for t, l in A.marks if l.startswith('orbit seq') and l.endswith(' circle')), 0)
    X = [[x for a, b in A.window(r'^arc %s %s$' % (name, w)) for x in A.frame(a, b)] for w in ('on', 'off')]
    on, off = X
    if len(on) < 20 or len(off) < 20:
        return None, '%s: whole stretches not measured (%d and %d windows)' % (NAME[name], len(on), len(off))
    bad, say, line = [], [], 1.05 * st.median(x[1] for x in off)
    a, b = (sum(x[1] > line for x in y) for y in X)
    more = 100 * (a / len(on) - b / len(off))
    p = fisher(a, len(on), b, len(off))
    w = a / len(on) > b / len(off) and (p < .05 or more > 10)
    say.append('slow windows %d of %d with, %d of %d without (p %.2f)%s' % (a, len(on), b, len(off), p, ' MORE' if w else ''))
    bad += ['slow windows'] if w else []
    six = lambda t: int(((t - 1 - t0) * RATE / 60) % 6)  # noqa: E731
    for n, i in (('frame time', 1), ('its p95', 2)):
        g = [{}, {}]
        for k, y in enumerate(X):
            for x in y:
                g[k].setdefault(six(x[0]), []).append(x[i])
        D = [st.fmean(g[0][s]) - st.fmean(g[1][s]) for s in g[0] if s in g[1]]
        if len(D) < 4:
            continue
        m, h = st.fmean(D), tq(len(D) - 1) * st.stdev(D) / math.sqrt(len(D))
        sure = m > 0 and m > SURE * h
        say.append('%s %+.2f ms [%+.2f, %+.2f]%s' % (n, m, m - h, m + h, ' PROVEN WORSE' if sure else ''))
        bad += [n] if sure else []
    return bad, '%s, with minus without: %s' % (NAME[name], '; '.join(say))


def limit(f):
    """(why the render thread is not the limit of these windows or '', words)."""
    if not f:
        return 'no perf lines', 'no perf lines'
    busy = 100 * st.median(x[4] / x[1] for x in f)
    gpu, cap = (100 * sum(x[3].startswith(w) for x in f) / len(f) for w in ('GPU', 'capped'))
    say = '%.1f fps, render thread %.0f %% busy, DCS %.0f %% of the card, %.0f %% of the windows limited by the card, %.0f %% capped' % (1000 / st.fmean(x[1] for x in f), busy, 100 * st.fmean(x[5] / x[1] for x in f), gpu, cap)
    return ('the render thread is not the limit (%s)' % say if busy < 90 or gpu > 25 or cap > 10 else ''), say


def steady(X):
    """X: (time, with the lever, ms) of the laps. Off minus on by least squares beside a steady drift: (gain, lower, upper, scatter of a lap)."""
    T, S, Y = ([float(x[i]) for x in X] for i in range(3))
    t = [x - st.fmean(T) for x in T]
    rest = lambda v: [x - st.fmean(v) - sum(a * b for a, b in zip(t, v)) / sum(a * a for a in t) * u for x, u in zip(v, t)]  # noqa: E731
    s, y = rest(S), rest(Y)
    q = sum(a * a for a in s)
    c = sum(a * b for a, b in zip(s, y)) / q
    sd = math.sqrt(sum((b - c * a) ** 2 for a, b in zip(s, y)) / (len(X) - 3))
    h = tq(len(X) - 3) * sd / math.sqrt(q)
    return -c, -c - h, -c + h, sd


def free(A):
    t0 = next((t for t, l in A.marks if l.startswith('orbit seq') and l.endswith(' circle')), 0)
    lap, F = {}, {}
    for n in range(1, 9):
        W = A.window(r'^arcfree %d (on|off)$' % n)
        if W:
            lap[n] = W[-1]
            F[n] = A.frame(*W[-1])

    at = lambda z: int(((z[0] - 1 - t0) * RATE % 360) // 30)  # noqa: E731  the piece of the circle

    def by(n, i):
        g = {}
        for x in F.get(n, []):
            g.setdefault(at(x), []).append(x[i])
        return {k: st.fmean(v) for k, v in g.items()}

    both = set.intersection(*[set(by(n, 1)) for n in F]) if F else set()  # the pieces of the circle every lap has
    mean = lambda n, i: st.fmean(by(n, i)[k] for k in both)  # noqa: E731
    less = lambda a, b, i: mean(a, i) - mean(b, i) if a in F and b in F and len(both) >= 10 else None  # noqa: E731
    P = [(a, b, less(a, b, 1), less(a, b, 4), less(a, b, 2), less(a, b, 5)) for a, b in PAIRS]
    P = [p for p in P if None not in p]
    why, no = [], []
    for a, b, ms, rt, p95, gpu in P:
        why.append('laps %d and %d: frame %+.2f ms, render thread %+.2f, p95 %+.2f, card %+.2f (positive: less with it)' % (a, b, ms, rt, p95, gpu))
    same = [(a, b, less(a, b, 1), less(a, b, 4)) for a, b in ((4, 5), (2, 3), (6, 7), (1, 8))]
    why.append('the same state twice, first minus second: ' + ', '.join('laps %d %d frame %+.2f, render thread %+.2f' % x for x in same if None not in x))
    on = [lap[b] for _, b in PAIRS if b in lap]
    _, held, items, _, _, _ = A.net(on, 60) if on else ([], 0, 0, 0, 0, 0)
    T = [x for a, b in on for x in turned(A, a, b)]
    calls = sum(m for t, m, l in A.made if l and any(a - 40 <= t <= b for a, b in on))
    n = sum((b - a) * 1000 / st.fmean(x[1] for x in A.frame(a, b)) for a, b in on if A.frame(a, b))
    chk = sum(r for t, _, r in A.cost if any(a < t <= b for a, b in on)) / n if n else 0
    watch = [x['watch'] for x in A.lines if x['watch'] and any(a < x['b'] <= b for a, b in on)]
    why.append('the laps with it: %.0f items a frame left out, at work %.0f %% of the time, %d lists for the turn, %d calls compared; watch %.2f and checks %.2f ms a frame' % (items, 100 * held, len(T), calls, st.fmean(watch) if watch else 0, chk))
    S = A.window(r'^arcfree split on$')
    v = A.net(S, 15)[0] if S else []
    why.append('inner account of the split (render thread, no part of the verdict): ' + ('net %+.2f ms a frame' % st.fmean(v) if v else 'none'))
    all_ = [x for y in F.values() for x in y]
    lim, say = limit(all_)
    why.append('all laps: ' + say)
    quiet = [x[2] for x in A.quiet if any(x[0] < b and x[1] > a for a, b in on)]
    d = dict(pairs=[dict(off=p[0], on=p[1], ms=p[2], rt=p[3], p95=p[4], gpu=p[5]) for p in P], held=held, items=items, inner=v, calls=calls)
    if A.bad:
        return 'NO-GO. a compare differed or the lever ended itself: ' + A.bad[0], why, d
    if len(P) < 4:
        no.append('%d of 4 pairs' % len(P))
    if held < .5 or not T:
        no.append('the lever was not at work in the turn (%.0f %% of the time)%s' % (100 * held, '; went ' + quiet[0] if quiet else ''))
    elif not calls:
        no.append('no call was compared')
    no += [lim] if lim else []
    if no:
        return 'INVALID. ' + '; '.join(no), why, d
    x, y = [[x for a, b in PAIRS for x in F[(a, b)[k]] if at(x) in both] for k in (0, 1)]
    line = {k: 1.05 * st.median(z[1] for z in x if at(z) == k) for k in both}
    a, b = (sum(z[1] > line[at(z)] for z in w) for w in (y, x))
    p = fisher(a, len(y), b, len(x))
    more = a / len(y) > b / len(x) and (p < .05 or 100 * (a / len(y) - b / len(x)) > 10)
    why.append('slow windows %d of %d with it, %d of %d without (p %.2f)%s' % (a, len(y), b, len(x), p, ' MORE' if more else ''))
    gain = lambda i: steady([(lap[n][0], n in (2, 3, 6, 7), mean(n, i)) for n in lap])  # noqa: E731
    m, lo, hi, sd = gain(1)
    r, rlo, rhi, _ = gain(4)
    d.update(ms=(m, lo, hi, sd), rt=(r, rlo, rhi))
    head = 'frame time %+.2f ms less with it [%+.2f, %+.2f], render thread %+.2f [%+.2f, %+.2f], four pairs of laps' % (m, lo, hi, r, rlo, rhi)
    if hi < 0:
        return 'NO-GO. proven slower: ' + head, why, d
    if lo > 0 and r > 0 and not more:
        return 'GO. ' + head, why, d
    need = next((k for k in range(5, 200) if tq(2 * k - 3) * sd / math.sqrt(k / 2) < m), None) if m > 0 else None
    say = ['more slow windows with it'] if more else []
    say += ['the render thread does not gain'] if lo > 0 and r <= 0 else []
    say += ['the gain is at most %.2f ms%s' % (hi, ', about %d pairs would settle one of this size' % need if need else '')] if lo <= 0 else []
    return 'OPEN. %s: %s' % ('; '.join(say), head), why, d


def report_free(run, arm):
    A = Arm(arm)
    v, why, d = free(A)
    why.append('%d compare lines, %d with a difference or KILLED%s' % (A.calls, len(A.bad), ''.join('\n' + x for x in A.bad[:5])))
    f = os.path.join(run, 'readout-arcfree')
    json.dump(dict(verdict=v, why=why, **d), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# arcfree: %s\n\n%s\n' % (v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT arcfree: ' + v)
    return v, d


def result(A):
    R = {k: leg(A, k) for k in LEGS}
    S = {k: stretches(A, k) for k in ('turn30', 'free')}
    t, f = R['turn30'], R['free']
    no, stop = [], []
    for k in ('turn30', 'free'):
        if R[k]['verdict'] != 'GO':
            no.append('%s %s' % (NAME[k], R[k]['verdict']))
        elif not R[k]['compared']:
            no.append('%s: no call was compared' % NAME[k])
        b, _ = S[k]
        if b is None or b:
            no.append('%s: %s' % (NAME[k], 'no whole stretches' if b is None else ', '.join(b) + ' worse with it'))
    no += ['%s %s' % (NAME[k], R[k]['verdict']) for k in ('parked', 'low') if R[k]['verdict'] != 'NOT WORSE']
    if A.bad:
        stop.append('a compare differed or the lever ended itself: ' + A.bad[0])
    stop += ['%s: engaged, and no gain' % NAME[k] for k in ('turn30', 'free') if R[k]['verdict'] == 'NO-GO']
    if stop:
        v = 'NO-GO. ' + '; '.join(stop)
    elif t['verdict'] in ('NOT ENGAGED', 'NO DATA', 'INVALID'):
        v = 'INVALID. turn at 30 fps %s: nothing is said about the gain' % t['verdict']
    elif no:
        v = 'OPEN. ' + '; '.join(no)
    else:
        v = 'GO. net %.3f ms at 30 fps, %.3f at %.0f fps' % (t['net'], f['net'], f['fps'])
    return v, R, S


def report(run, arm):
    A = Arm(arm)
    v, R, S = result(A)
    why = ['%s: **%s**. %s' % (NAME[k], r['verdict'], r['why']) for k, r in R.items()] + [s for _, s in S.values()]
    why.append('%d compare lines, %d with a difference or KILLED%s' % (A.calls, len(A.bad), ''.join('\n' + x for x in A.bad[:5])))
    why.append('Without the arc, the same circle at 30 fps (20261223-1815 and -1827): nothing left out, so the watch and the checks were a pure cost: net -0.22 and -0.41 ms by this reader. A comparison between rounds, no part of the verdict.')
    f = os.path.join(run, 'readout-arc')
    json.dump(dict(verdict=v, legs=R, stretches={k: s for k, (_, s) in S.items()}), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# arc: %s\n\n%s\n' % (v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT arc: ' + v)
    return v, R, S


def gate(arm, item='arc'):
    A = Arm(arm)
    now = max([t for t, _ in A.marks] + [x['b'] for x in A.lines])
    why = [A.bad[0]] if A.bad else []
    if 'flight=1' not in A.on:
        why.append('the lever is not on in its flight mode: ' + (A.on[:200] or 'no line'))
    if not A.lists:
        why.append('no list was made')
    elif all(x is None for _, _, x in A.lists):
        why.append('the lists name no turn: this package lacks the arc (e408b92a)')
    c = next((t for t, l in A.marks if l.startswith('orbit seq') and l.endswith(' circle')), None)
    if c is not None and not why:
        T = [x for t, _, x in A.lists if t >= c and x is not None and 4 <= abs(x) <= 8]
        got = max([x['left'] for x in A.lines if x['b'] >= now - 25] or [0])
        print('in the turn: %d lists for 4 to 8 deg/s, up to %.0f items a frame left out in the last 25 s' % (len(T), got))
        if not T:
            why.append('no list for the turn in %.0f s (turns named: %s)' % (now - c, [x for t, _, x in A.lists if t >= c]))
        if got < LEFT:
            why.append('the lever does not engage in the turn: %.0f items a frame%s' % (got, '; ' + A.quiet[-1][2] if A.quiet and A.quiet[-1][1] > now else ''))
        if item == 'arcfree':
            lim, say = limit([x for x in A.perf if x[0] >= now - 60])
            print('last 60 s: ' + say)
            why += [lim] if lim else []
    if why:
        print('EARLY ABORT: ' + '; '.join(why))
        return 3
    print('EARLY OK: gate %d' % (1 if c is None else 2))
    return 0


def early(arm, item, rest):
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'early_generic.py'), '--early', '--arm', arm, '--item', item] + rest).returncode
    return 3 if r == 3 else gate(arm, item)


def made_up(d, net30=.35, netf=.5, engaged=True, bad=False, arc=True, slow=0, low=.25, change=True, quiet=False, early_=0):
    """A flight as the rig and the engine would write it."""
    import random
    rnd, t, M, L = random.Random(5), 86400.0 - 200, [], []
    at = lambda x: '%02d:%02d:%06.3f' % (x // 3600 % 24, x // 60 % 60, x % 60)  # noqa: E731
    say = lambda x, s: L.append((x, '%s %s' % (at(x), s)))  # noqa: E731
    P = [('arc settle', 55), ('arc parked on', 45), ('orbit seq 2 circle', 0), ('arc warm', 45), ('arc turn30 on', 150), ('arc warm', 10), ('arc free on', 90), ('arc warm', 6), ('arc free off', 60), ('arc warm', 10),
         ('arc turn30 off', 60), ('mission change', 65)] + ([('arc warm', 35), ('arc low on', 60)] if change else []) + [('end', 5)]
    say(t, 'empty items lever: on, move=250 m flight=1 ahead=15 s view=1 cascade=0 build=x')
    turn, cap = False, False
    for i, (lab, s) in enumerate(P[:early_ or None]):
        M.append('2026-12-24T%s0000+01:00\t0\t%s' % (at(t), lab))
        turn = turn or 'circle' in lab
        turn = turn and lab != 'mission change'
        cap = 'turn30' in lab or (P[i - 1][0].startswith('orbit') if i else False)
        ms, off = 33.3 if cap else 11.1 if 'low' in lab else 18.0, lab.endswith('off') or lab == 'mission change'
        want = net30 if cap else netf if turn else low if 'low' in lab else 1.25
        for k in range(0, s, 2):
            x = ms * (1.2 if slow and lab == 'arc turn30 on' and k // 2 % slow == 0 else 1) + rnd.gauss(0, .1)
            say(t + k + 1.9, 'perf: fps=%.2f ft p50/p95=%.1f/%.1f ms render-thread busy=60%% gpu util=70%% (dcs 60%%) verdict=%s (0 s GPU)' % (1000 / x, x, x + 1 + rnd.gauss(0, .1), 'capped 30.0 fps = 90/3' if cap else 'CPU'))
        if off or s < 20:
            t += s
            continue
        hold = engaged or not turn
        for k in range(5, s + 1, 5):
            b, n = t + k - .2, int(5000 / ms)
            if quiet and lab == 'arc turn30 on' and k > 20:
                if k == 25:
                    say(b, 'empty items lever: quiet: 300 items left out a frame are worth 0.120 ms')
                continue
            left = (1700 if turn else 2800) if hold else 0
            say(b, 'empty items skip: run frames=%d list=3 loop_ms=8.0 interval_ms=%.4f calls=42 items=900 left_out=%.1f late=0.00' % (n, ms, left / 2))
            say(b, 'empty items skip: own frames=%d watch_ms=0.2400 writes_seen=1' % n)
            say(b, 'empty items skip: split frames=70/70 loop_ms on=7 dcs=8 saved=%.4f watch_ms=0.2400 net=0 left_out=%.1f/0.0' % ((want + .3 if hold else 0) + rnd.gauss(0, .3), left))
            if k % 10 == 0:
                say(b, 'empty items lever: list %d along the way made in 60 ms: speed=%d m/s path=3700 m proven=300 by reach 25/50/100/250/500/1000 m: 1/2/3/4/5/6%s' % (k, 250 if turn else 0, ' turn=%.1f deg/s' % (6.0 if turn else 0) if arc else ''))
                say(b, 'empty items skip: check phase=5 round=0 call=7 pass=c3 items=558 left_out=209 late=0 diff=%d order=0 blind=0 rows_other=0 targets_blind=0 end_fixed=0 end_slots=0' % (2 if bad and turn else 0))
                say(b, 'empty items skip: check done phase=5 calls=42 rounds=1 made=%d left_out=%d not_judged=0 calls_not_used=0' % ((18, 595) if hold else (0, 0)))
                say(b, 'empty items skip: check cost list=3 through beside_a_list=1 frames=235 calls_made=18 render_ms=26.00 worst_frame_ms=1')
        if quiet and lab == 'arc turn30 on':
            say(t + s, 'empty items lever: back after 125 s: another speed')
        t += s
    if early_:
        M.append('2026-12-24T%s0000+01:00\t0\tearly-now' % at(t))
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, 'marks.tsv'), 'w').write('time\tqpc\tlabel\n' + '\n'.join(M))
    open(os.path.join(d, 'DcsQvCull.log'), 'w').write('\n'.join(l for _, l in sorted(L, key=lambda x: x[0])))


def made_free(d, gain=.35, drift=.004, sd=.1, engaged=True, bad=False, slow=False, laps=8, word='CPU', busy=94, early_=False):
    """A flight of arcfree: gain in ms a frame, drift in ms a second."""
    import random
    rnd, t, M, L = random.Random(7), 86400.0 - 200, [], []
    at = lambda x: '%02d:%02d:%06.3f' % (x // 3600 % 24, x // 60 % 60, x % 60)  # noqa: E731
    say = lambda x, s: L.append((x, '%s %s' % (at(x), s)))  # noqa: E731
    P = [('arcfree settle', 20), ('orbit seq 2 circle', 0), ('arcfree warm', 10), ('arcfree 1 off', 60), ('arcfree warm +', 45), ('arcfree split on', 30)] + ([] if early_ else [
        ('arcfree warm +', 4), ('arcfree 2 on', 60), ('arcfree 3 on', 60), ('arcfree warm', 6), ('arcfree 4 off', 60), ('arcfree 5 off', 60), ('arcfree warm +', 45), ('arcfree 6 on', 60), ('arcfree 7 on', 60),
        ('arcfree warm', 6), ('arcfree 8 off', 60), ('end', 5)][:laps + 4])
    t1 = t
    for lab, s in P:
        s += .3 * (s > 0)
        M.append('2026-12-24T%s0000+01:00\t0\t%s' % (at(t), lab.replace(' +', '')))
        on = lab.endswith(('on', '+'))
        if lab == 'arcfree warm +':
            say(t + .1, 'empty items lever: on, move=250 m flight=1 ahead=15 s view=1 cascade=0 build=x')
        for k in range(0, int(s), 2):
            place = 1.5 * math.sin((t + k - t1) * RATE / 57.3)  # the same on every lap
            ms = 16 + place + drift * (t + k - t1) + rnd.gauss(0, sd) - (gain if on and engaged else 0) + (3.5 if slow and on and k % 10 == 0 else 0)
            say(t + k + 1.95, 'perf: fps=%.2f ft p50/p95=%.1f/%.1f ms render-thread busy=%d%% gpu util=70%% (dcs 60%%) verdict=%s (0 s GPU)' % (1000 / ms, ms, ms + 3, busy, word))
        for k in range(5, int(s) + 1, 5) if on and ('+' not in lab or s > 40) else ():
            b, left = t + k, 1900 if engaged and ('+' not in lab or k > 30) else 0
            say(b, 'empty items skip: run frames=300 list=3 loop_ms=8.0 interval_ms=16.6 calls=42 items=900 left_out=%.1f late=0.00' % (left / (2 if 'split' in lab else 1)))
            say(b, 'empty items skip: own frames=300 watch_ms=0.2800 writes_seen=1')
            if 'split' in lab:
                say(b, 'empty items skip: split frames=140/140 loop_ms on=7 dcs=8 saved=%.4f watch_ms=0.2800 net=0 left_out=%.1f/0.0' % (gain + .4, left))
            if k % 10 == 0:
                say(b, 'empty items lever: list %d along the way made in 60 ms: speed=250 m/s path=3700 m proven=300 by reach 25/50/100/250/500/1000 m: 1/2/3/4/5/6 turn=6.0 deg/s' % k)
                say(b, 'empty items skip: check phase=5 round=0 call=7 pass=c3 items=558 left_out=209 late=0 diff=%d order=0 blind=0 rows_other=0 targets_blind=0 end_fixed=0 end_slots=0' % (2 if bad else 0))
                say(b, 'empty items skip: check done phase=5 calls=42 rounds=1 made=%d left_out=%d not_judged=0 calls_not_used=0' % ((18, 595) if left else (0, 0)))
                say(b, 'empty items skip: check cost list=3 through beside_a_list=1 frames=310 calls_made=18 render_ms=46.00 worst_frame_ms=1')
        t += s
    M.append('2026-12-24T%s0000+01:00\t0\tearly-now' % at(t))
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, 'marks.tsv'), 'w').write('time\tqpc\tlabel\n' + '\n'.join(M))
    open(os.path.join(d, 'DcsQvCull.log'), 'w').write('\n'.join(l for _, l in sorted(L, key=lambda x: x[0])))


def selftest_free():
    for want, part, what, k in (('GO', 'frame time', 'a gain, with a drift of 2 ms', {}), ('NO-GO', 'slower', 'it costs', dict(gain=-.4)), ('OPEN', 'at most', 'no gain', dict(gain=0, sd=.6)),
                                ('NO-GO', 'differed', 'a compare that differed', dict(bad=True)), ('INVALID', 'not at work', 'not engaged', dict(engaged=False)), ('INVALID', 'of 4 pairs', 'ended after lap 5', dict(laps=5)),
                                ('INVALID', 'not the limit', 'the card limits', dict(word='GPU')), ('INVALID', 'not the limit', 'the headset caps', dict(word='capped 90.0 fps')), ('INVALID', 'not the limit', 'render thread waits', dict(busy=70)),
                                ('OPEN', 'slow windows', 'faster, with more slow windows', dict(gain=1.2, slow=True, drift=.0005))):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, 'rig', 'arcfree_turn_x')
            made_free(a, **k)
            print('--- arcfree: ' + what)
            v, r = report_free(d, a)
            assert v.startswith(want + '. ') and part in v, (what, want, part, v)
            if not k:
                assert abs(r['ms'][0] - .35) < .15 and abs(st.fmean(r['inner']) - .355) < .05 and json.load(open(os.path.join(d, 'readout-arcfree.json')))['verdict'] == v, r
    with tempfile.TemporaryDirectory() as d:
        for n, (want, k) in enumerate(((0, {}), (3, dict(engaged=False)), (3, dict(word='GPU')), (3, dict(bad=True)))):
            a = os.path.join(d, str(n))
            made_free(a, early_=True, **k)
            assert gate(a, 'arcfree') == want, (n, k)


def selftest():
    def fly(want, what, **k):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, 'rig', 'arc_arc_x')
            made_up(a, **k)
            print('--- ' + what)
            v, R, S = report(d, a)
            assert v.startswith(want), (what, want, v)
            return v, R, S
    v, R, _ = fly('GO', 'a gain at both rates')
    assert abs(R['turn30']['net'] - .35) < .15 and R['parked']['verdict'] == R['low']['verdict'] == 'NOT WORSE', R
    v, R, _ = fly('NO-GO', 'engaged, and it costs', net30=-.4)
    assert R['turn30']['verdict'] == 'NO-GO', R
    v, R, _ = fly('INVALID', 'not engaged', engaged=False)
    assert R['turn30']['verdict'] == 'NOT ENGAGED' and R['turn30']['held'] == 0, R
    v, R, _ = fly('NO-GO', 'a compare that differed, with a gain', bad=True)
    assert 'differed' in v and R['turn30']['verdict'] == 'GO', v
    v, _, _ = fly('OPEN', 'more slow windows with it', slow=5)
    assert 'slow windows' in v, v
    v, R, _ = fly('OPEN', 'straight flight worse than before', low=-.3)
    assert R['low']['verdict'] == 'WORSE THAN BEFORE', R
    v, _, _ = fly('OPEN', 'the mission change failed', change=False)
    assert 'straight and low NO DATA' in v, v
    fly('INVALID', 'quiet for most of the turn', quiet=True)
    fly('OPEN', 'a gain too small to see', net30=.02)
    with tempfile.TemporaryDirectory() as d:
        for n, want, k in ((1, 0, dict(early_=1)), (2, 3, dict(early_=1, arc=False)), (3, 0, dict(early_=4)), (4, 3, dict(early_=4, engaged=False)), (5, 3, dict(early_=4, bad=True))):
            a = os.path.join(d, str(n))
            made_up(a, **k)
            assert gate(a) == want, (n, k)
    selftest_free()
    print('SELFTEST OK')
    return 0


def main():
    p = argparse.ArgumentParser()
    for x in ('--run', '--arm', '--net', '--mark'):
        p.add_argument(x)
    p.add_argument('--item', default='arc')
    p.add_argument('--bin', type=float, default=30)
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a.arm, a.item, rest)
    if a.net:
        A = Arm(a.net)
        W = A.window(a.mark)
        v, held, items, hit, split, chk = A.net(W, a.bin)
        T = [x for x, y in W for x in turned(A, x, y)]
        print('%d stretches, %d lists for a turn of 4 to 8 deg/s, %.0f items a frame, at work %.0f %% of the time: %s' % (len(W), len(T), items, 100 * held, 'engaged' if T and held >= .5 else 'NOT ENGAGED in a turn'))
        print('checks %.3f ms a frame, %d hitch lines, %.0f s known, averages %s' % (chk, hit, split, ['%.3f' % x for x in v]))
        if len(v) > 1:
            print('net %.3f [%.3f, %.3f] sd %.3f' % bounds(v))
        return 0
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', a.item + '_*', 'marks.tsv')))
    if not A:
        print('VERDICT %s: NO DATA, no arm' % a.item)
        return 0
    (report_free if a.item == 'arcfree' else report)(a.run, A[-1])
    return 0


if __name__ == '__main__':
    sys.exit(main())
