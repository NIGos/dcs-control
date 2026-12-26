r"""readout_parts.py: the open parts of EmptyItemSkip, each with the other two on (fly-r12-parts.ps1): vert = third terrain class, casc = far shadow cascades, lean = the cheaper look.
  py -3 -I readout_parts.py --run <round>            writes readout-partsheavy / readout-partslow .json and .md; exit 0 with any verdict
  py -3 -I readout_parts.py --early --arm <run>\early   the gate after 90 s: exit 3 = no part acts, or the whole lever is out. A part that does not act is named, the others fly on
  py -3 -I readout_parts.py --selftest
PRE-REGISTERED 2026-12-23, before any flight of this script. Scatter it rests on: split lines averaged by 30 s, sd 0.12 ms (round 20261223-0230, 23 lists, net 0.308, bounds 0.265-0.351).
Net     lines '<vert|lean|cascade> split ... net=' inside the part's own mark, averaged by list and 30 s of the clock (an average needs 3 lines), one-sided 95 % by t. The cascade part's line charges its
        boxes and calls; the third class's and the cheaper look's have the same watch on both sides. The cheaper look's line lacks up to 0.08 ms of its own cost: its bound must pass 0.08, not 0.
Stretches   'pt all with' / 'without' (45 s, all three on / off, order 1 0 0 1, first 4 s dropped), log line 'perf:' every 2 s averaged by 10 s: frame time, its p95 and the share of 2 s windows
        beyond the 90th percentile; worse only if proven (95 % for the three together). They see what the split cannot: the lists' own cost and hitches.
GO      lower bound above the line (vert, casc 0; lean 0.08). No minimum. casc needs it parked, and slow must not be NO-GO.
NO-GO   upper bound at or below the line.
OPEN    else, with the seconds of split that would settle a gain of the size seen; also when the net is proven and the stretches are proven worse (next: that part alone in whole stretches), or were not flown.
STOPPED it took itself out, the line is quoted. NOT ACTING: it left out nothing more than without. INVALID (lean): left_out differs by over 1 %. NO DATA: under 3 averages.
low     vert only, 185 s, no stretches: GO there says the net holds in low flight; whether it ships is heavy's and low's together.
Changed 2026-12-24 after round 0430, no limit moved: K4's line carries 'focus' or 'periphery'; where the lists follow each other faster than 3 lines (the moving camera: a new one every 6 s) an average is 30 s
        whatever the list, because every line there was lost before; -VertOnly flights name themselves partsvert (third class with the cascade part on and the cheaper look off, stretches of the third class alone).
Changed 2026-12-25: the cheaper look left the engine and the flight; a round that flew it is still read.
K4      rider: ENGAGED when Quad Views logged 'Sharpened picture made: ..., one for both eyes'. Its picture and price stand on the card bench; no time is judged here."""
import argparse
import glob
import json
import math
import os
import re
import statistics as st
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from readout_cascskip import log, sec, tq, worse  # noqa: E402

NAME = dict(vert='vert', casc='cascade', lean='lean')
FULL = dict(vert='third class', casc='cascade part', lean='cheaper look')
LINE = dict(vert=0.0, casc=0.0, lean=0.08)
SPLIT = re.compile(r'empty items skip: (vert|lean|cascade) split .*?net=([+-]?[\d.]+) left_out=([\d.]+)/([\d.]+)')
DEAD = dict(vert=re.compile(r'third class: off for this session'), casc=re.compile(r'cascade part: off for this session'), lean=re.compile(r'(?!)'))
ALL = re.compile(r'empty items.*KILLED')


def read(arm):
    M = [l.rstrip('\r\n').split('\t') for l in open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig')][1:]
    M = [(sec(m[0].split('T')[1][:12]), m[2]) for m in M if len(m) == 3]
    first = M[0][0] if M else 0
    day = lambda t: t + 86400 if t < first - 43200 else t  # noqa: E731  over midnight
    M, n, S, win, out = [(day(t), l) for t, l in M], 0, {}, {'with': [], 'without': []}, []
    for t, l in log(arm):
        t = day(t)
        n += bool(re.search(r'empty items lever: list \d+ .*made', l))
        if ALL.search(l) or any(d.search(l) for d in DEAD.values()):
            out.append((t, l[:260]))
        i = max((i for i, (a, _) in enumerate(M) if a <= t), default=None)
        if i is None or not M[i][1].startswith('pt '):
            continue
        w = M[i][1].split(' ')
        if len(w) != 3:
            continue
        since = t - M[i][0]
        S.setdefault((w[1], w[2]), dict(net={}, left=[], t0=M[i][0])) if w[2] in NAME else None
        m = SPLIT.search(l)
        if m and w[2] in NAME and m[1] == NAME[w[2]]:
            r = S[w[1], w[2]]
            r['net'].setdefault((n, int(since // 30)), []).append(float(m[2]))
            r['left'].append((float(m[3]), float(m[4])))
        m = re.search(r'perf: fps=([\d.]+) ft p50/p95=([\d.]+)/([\d.]+)', l)
        if m and float(m[1]) and w[1] == 'all' and since >= 4:
            win[w[2]].append((i, int(since // 10), 1000 / float(m[1]), float(m[3])))
    return S, win, out, M


def stretches(win):
    """(what is proven worse, words) or (None, why not)."""
    W, O = win['with'], win['without']
    if len(W) < 20 or len(O) < 20:
        return None, 'whole stretches not measured (%d and %d windows)' % (len(W), len(O))

    def tens(X, f):
        g = {}
        for x in X:
            g.setdefault(x[:2], []).append(f(x))
        return [st.fmean(y) for y in g.values()]
    q, bad, say = sorted(x[2] for x in W + O)[int(.9 * len(W + O))], [], []
    for n, u, f in (('frame time', 'ms', lambda x: x[2]), ('its p95', 'ms', lambda x: x[3]), ('slow windows', 'points', lambda x: 100.0 * (x[2] > q))):
        d, sure = worse(tens(W, f), tens(O, f))
        say.append('%s %+.2f %s%s' % (n, d, u, ' PROVEN WORSE' if sure else ''))
        bad += [n] if sure else []
    return bad, 'all three on minus off: ' + ', '.join(say)


def judge(part, r, bad, dead):
    line = LINE[part]
    v = [st.fmean(x) for _, x in sorted(r['net'].items()) if len(x) >= 3] if r else []
    if r and len(v) < 3:
        g = {}
        for (_, k), x in r['net'].items():
            g.setdefault(k, []).extend(x)
        v = [st.fmean(x) for _, x in sorted(g.items()) if len(x) >= 3]
    if dead:
        return dict(verdict='STOPPED', why=dead)
    if len(v) < 3:
        return dict(verdict='NO DATA', why='%d averages of split lines' % len(v))
    m, sd = st.fmean(v), st.stdev(v)
    h = tq(len(v) - 1) * sd / math.sqrt(len(v))
    a, b = (st.fmean(x[i] for x in r['left']) for i in (0, 1))
    d = dict(net=m, lo=m - h, hi=m + h, sd=sd, each=v)
    why = 'net %.3f ms a frame [%.3f, %.3f], %d averages, sd %.3f; left out %.0f with, %.0f without' % (m, m - h, m + h, len(v), sd, a, b)
    if part == 'lean' and abs(a - b) > .01 * max(a, b, 1):
        return dict(d, verdict='INVALID', why=why)
    if part != 'lean' and a - b < 1:
        return dict(d, verdict='NOT ACTING', why=why)
    if m + h <= line:
        return dict(d, verdict='NO-GO', why=why)
    if m - h > line:
        if bad:
            return dict(d, verdict='OPEN', why=why + '; net proven, but the whole stretches are proven worse (%s): next, this part alone in whole stretches' % ', '.join(bad))
        return dict(d, verdict='GO', why=why)
    need = next((k for k in range(3, 400) if tq(k - 1) * sd / math.sqrt(k) < m - line), None) if m > line else None
    return dict(d, verdict='OPEN', why=why + ('; about %d s of split would settle it' % (30 * need) if need else '; no gain above %.2f seen' % line))


def result(arm, scene):
    S, win, out, M = read(arm)
    bad, say = stretches(win) if scene != 'low' else ([], 'no whole stretches in this start')
    R = {}
    for (where, part), r in S.items():
        end = r['t0'] + 600
        dead = next((l for t, l in out if (DEAD[part].search(l) or ALL.search(l)) and t < min([a for a, _ in M if a > r['t0']] or [end])), '')
        R[where, part] = judge(part, r, bad, dead)
        if bad is None and R[where, part]['verdict'] == 'GO' and where == 'parked':
            R[where, part].update(verdict='OPEN', why=R[where, part]['why'] + '; net proven, whole stretches missing')
    if ('parked', 'casc') in R:
        c, s = R['parked', 'casc'], R.get(('slow', 'casc'), dict(verdict='NO DATA', why='not flown'))
        if c['verdict'] == 'GO' and s['verdict'] in ('NO-GO', 'STOPPED'):
            c.update(verdict='OPEN', why=c['why'] + '; but slow: ' + s['verdict'])
    for p in {'heavy': ('vert', 'casc'), 'low': ('vert',), 'vert': ('vert',)}[scene]:
        R.setdefault(('low' if scene == 'low' else 'parked', p), dict(verdict='NO DATA', why='its scene was not flown'))
    return R, say


def k4(arm):
    q = os.path.join(arm, 'qv_Quad-Views-Foveated.log')
    if not os.path.isfile(q):
        return 'K4 NO DATA (no Quad Views log)'
    x = [l for l in open(q, encoding='utf-8', errors='replace') if re.search(r'Sharpened (?:focus |periphery )?picture made:', l)]   # the layer names which since 0046
    return 'K4 ENGAGED' if any('one for both eyes' in l for l in x) else 'K4 did not engage (%s)' % (x[-1].strip()[-120:] if x else 'no sharpened picture made')


def early(arm, rest):
    import subprocess
    here = os.path.dirname(os.path.abspath(__file__))
    if subprocess.run([sys.executable, '-I', os.path.join(here, 'early_generic.py'), '--early', '--arm', arm] + rest).returncode == 3:
        return 3
    L = [l for _, l in log(arm) if 'empty items' in l]
    f = lambda rx: max([float(x) for l in L for x in re.findall(rx, l)] or [0])  # noqa: E731
    act = dict(vert=f(r'vert frames=.*?left_out=([\d.]+)'), casc=f(r'cascade frames=.*?left_out=([\d.]+)'), lean=f(r'lean frames=\d+ textures_again=([\d.]+)'))
    gone = [l for l in L if ALL.search(l)]
    print('early: ' + ', '.join('%s %s' % (FULL[k], '%.0f a frame' % v if v else 'DOES NOT ACT') for k, v in act.items()))
    low = any(x in ' '.join(rest) for x in ('partslow', 'partsvert'))   # the third class alone is under test there
    if gone or not (act['vert'] if low else any(act.values())):
        print('EARLY ABORT: ' + (gone[0][:240] if gone else 'no part under test leaves anything out; last said: ' + (L[-1][:200] if L else 'nothing')))
        return 3
    return 0


def report(run, arm):
    scene = 'low' if '_low_' in os.path.basename(arm) or os.path.basename(arm).startswith('partslow') else 'vert' if os.path.basename(arm).startswith('partsvert') else 'heavy'
    R, say = result(arm, scene)
    v = ', '.join('%s%s %s' % (FULL[p], '' if w == 'parked' else ' (%s)' % w, r['verdict']) for (w, p), r in R.items())
    v += '; ' + k4(arm) if scene == 'heavy' else ''
    why = ['%s, %s: **%s**. %s' % (FULL[p], w, r['verdict'], r['why']) for (w, p), r in R.items()] + [say]
    f = os.path.join(run, 'readout-parts' + scene)
    json.dump(dict(verdict='%s. %s' % (v, '; '.join(why).replace('**', '')), arms={'%s %s' % k: r for k, r in R.items()}), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# parts, %s: %s\n\n%s\n' % (scene, v, '\n\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT parts %s: %s' % (scene, v))
    return R


def selftest():
    import random

    def fly(name, net, fast=0.0, dead=False, k=''):
        rnd = random.Random(7)
        d = tempfile.mkdtemp()
        arm = os.path.join(d, 'rig', name + '_pt_x')
        os.makedirs(arm)
        t, M, L = 36000.0, [], []
        at = lambda x: '%02d:%02d:%06.3f' % (x // 3600, x // 60 % 60, x % 60)  # noqa: E731
        plan = [('lists', 90)] + ([('pt low vert', 185)] if 'low' in name else [('pt parked vert', 125), ('pt warm', 8), ('pt parked casc', 125), ('pt warm', 8), ('pt parked lean', 185), ('pt all with', 45), ('pt warm', 8),
                                                                         ('pt all without', 45), ('pt all without', 45), ('pt warm', 79), ('pt all with', 45), ('pt warm', 91), ('pt slow casc', 150)]) + [('end', 5)]
        for lab, s in plan:
            M.append('2026-12-23T%s\t0\t%s' % (at(t), lab))
            p = lab.split(' ')[-1]
            for i in range(0, s, 5):
                if p in NAME:
                    a, b = (900, 900) if p == 'lean' else (900, 500)
                    bin_ = random.Random(len(lab) * 100 + i // 30).gauss(0, .12)
                    L.append('%s empty items skip: %s split frames=9/9 loop_ms on=1 without=2 net=%.4f left_out=%d/%d' % (at(t + i + 1), NAME[p], net.get(lab, net.get(p, .3)) + bin_ * net.get('sd', 1), a, b))
            for i in range(0, s, 2):
                L.append('%s perf: fps=%.2f ft p50/p95=11/%.1f ms' % (at(t + i + .5), 1000 / (11 + rnd.gauss(0, .1) + (fast if lab == 'pt all with' else 0)), 13 + rnd.gauss(0, .2)))
            if dead and lab == 'pt warm':
                L.append('%s empty items skip: cascade part: off for this session: test' % at(t + 1))
                dead = False
            t += s
        open(os.path.join(arm, 'marks.tsv'), 'w').write('at\tx\tlabel\n' + '\n'.join(M))
        open(os.path.join(arm, 'DcsQvCull.log'), 'w').write('\n'.join(L))
        if k:
            open(os.path.join(arm, 'qv_Quad-Views-Foveated.log'), 'w').write('Sharpened picture made: 9x9, %s\n' % k)
        return report(d, arm)
    v = lambda R, *k: R[k]['verdict']  # noqa: E731
    A = fly('partsheavy', dict(vert=.4, casc=.33, lean=.32), k='one for both eyes')
    assert [v(A, 'parked', p) for p in ('vert', 'casc', 'lean')] == ['GO'] * 3 and v(A, 'slow', 'casc') == 'GO', A
    B = fly('partsheavy', dict(vert=.4, casc=-.4, lean=.1), fast=1.0)
    assert v(B, 'parked', 'vert') == 'OPEN' and 'proven worse' in B['parked', 'vert']['why'] and v(B, 'parked', 'casc') == 'NO-GO' and v(B, 'parked', 'lean') == 'OPEN', B
    C = fly('partsheavy', dict(vert=.4, casc=.4, lean=.4), dead=True)
    assert v(C, 'parked', 'casc') == 'STOPPED' and v(C, 'parked', 'vert') == 'GO', C
    D = fly('partsheavy', {'vert': .4, 'casc': .4, 'lean': .4, 'pt slow casc': -.4})
    assert v(D, 'parked', 'casc') == 'OPEN' and v(D, 'slow', 'casc') == 'NO-GO', D
    V = fly('partsvert', dict(vert=.4))
    assert v(V, 'parked', 'vert') == 'GO', V
    E = fly('partslow', dict(vert=.4))
    assert E[('low', 'vert')]['verdict'] == 'GO' and len(E) == 1, E
    print('SELFTEST OK')
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run')
    p.add_argument('--arm')
    p.add_argument('--early', action='store_true')
    p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a.arm, rest)
    A = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'parts*_*', 'marks.tsv')))
    if not A:
        print('VERDICT parts: NO DATA, no arm')
        return 0
    report(a.run, A[-1])
    return 0


if __name__ == '__main__':
    sys.exit(main())
