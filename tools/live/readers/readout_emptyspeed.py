r"""readout_emptyspeed.py: up to which speed does [D3D] EmptyItemSkip in flight mode make a frame shorter? One DCS start (fly-r12-emptyspeed.ps1).
  py -3 -I readout_emptyspeed.py --run <round> --item ewspeed | --early --arm <run>\early --item ewspeed | --selftest
PRE-REGISTERED 2026-12-24, before any flight of it. Behind it: round 20261224-2128, 250 m/s: frame time 0.77 ms LONGER with the lever [0.47, 1.06], also while its own split said +0.22.
Twice eight laps of 40 s over one line, 20 and then 60 m/s, lever 0 1 1 0 0 1 1 0, the first 12 s of a lap not counted. Gain = frame time off minus on, least squares with a steady drift taken out, one-sided 95 %.
  a speed   GAIN: lower bound above 0.   LOSS: upper bound below 0.   else NOT PROVEN (with the figure).   INVALID: fewer than four pairs, the render thread is not the limit, fewer than 200 items left out in half of the time (said with the figure; a LOSS stands all the same)
  decision  the lever rests above the speed it is not proven for: GAIN at 60: from 100 m/s; GAIN at 20 only: from 35; none: from 10. A compare that differed or KILLED: NO-GO for all."""
import argparse, glob, json, os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_emptyway as w  # noqa: E402
from readout_arc import Arm, limit  # noqa: E402
LEAD, SPEEDS = 12, (20, 60)


def speed(A, s):
    W = w.laps(A, 'es%d' % s)
    G, R, n, both, why, F = w.paired(A, W, LEAD, w.line5, 4)
    if G is None:
        return 'INVALID', why, None
    _, held, items, _, _, _ = A.net([(W[k][0] + LEAD, W[k][1]) for k in w.ON], 20)
    lim, say = limit([x for y in F.values() for x in y])
    why += ['with it: %.0f items a frame left out, at work %.0f %% of the time' % (items, 100 * held), say]
    v = 'LOSS' if G[2] < 0 else 'INVALID' if lim or held < .5 else 'GAIN' if G[1] > 0 else 'NOT PROVEN'
    return v, why, G


def report(run, arm):
    A = Arm(arm); out, why = {}, []
    for s in SPEEDS:
        v, y, G = speed(A, s); out[s] = (v, G); why += ['', '%d m/s: %s%s' % (s, v, ' %+.2f ms [%+.2f, %+.2f]' % G[:3] if G else '')] + y
    a, b = out[20][0], out[60][0]
    d = 'NO-GO. ' + A.bad[0] if A.bad else 'INVALID' if out[20][1] is None or out[60][1] is None else 'rests from %d m/s' % (100 if b == 'GAIN' else 35 if a == 'GAIN' else 10)
    v = '%s | 20 m/s %s | 60 m/s %s' % (d, *('%s%s' % (x, ' %+.2f [%+.2f, %+.2f]' % G[:3] if G else '') for x, G in out.values()))
    f = os.path.join(run, 'readout-ewspeed')
    json.dump(dict(verdict=v, why=why), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# ewspeed: %s\n%s\n' % (v, '\n'.join(why)))
    print('\n'.join(why) + '\nVERDICT ewspeed: ' + v)
    return v


def gate(arm):
    A = Arm(arm); W = w.laps(A, 'es20').get(1)
    f = A.frame(W[0] + LEAD, W[1]) if W else []
    lim, say = limit(f); print('lap 1: ' + say)
    if A.bad or not f or lim: print('EARLY ABORT: ' + (A.bad[0] if A.bad else lim or 'no frames')); return 3
    print('EARLY OK'); return 0


def selftest():
    for g20, g60, want in ((.8, .5, 'from 100'), (.8, -.6, 'from 35'), (-.7, -.7, 'from 10'), (.8, 0, 'from 35')):
        with tempfile.TemporaryDirectory() as d:
            f = w.Fake()
            for s, g in ((20, g20), (60, g60)):
                for lab, t in [('1 off', 40), ('warm', 30), ('2 on', 40), ('3 on', 40), ('4 off', 40), ('5 off', 40), ('warm', 30), ('6 on', 40), ('7 on', 40), ('8 off', 40)]:
                    f.mark('es%d %s' % (s, lab)); on = not lab.endswith('off')
                    for k in range(0, t, 2): f.perf(f.t + k + 1.95, 16 + f.r.gauss(0, .12) - (g if on else 0))
                    for k in range(5, t + 1, 5) if on else (): f.run(f.t + k, 1200)
                    f.t += t
            f.mark('end'); a = os.path.join(d, 'rig', 'ewspeed_x'); f.write(a); v = report(d, a); assert want in v, (v, want); assert gate(a) == 0
    print('SELFTEST OK'); return 0


def main():
    p = argparse.ArgumentParser()
    for x in ('--run', '--arm', '--item'): p.add_argument(x)
    p.add_argument('--early', action='store_true'); p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest: sys.exit(selftest())
    if a.early: sys.exit(3 if __import__('subprocess').run([sys.executable, '-I', os.path.join(w.HERE, 'early_generic.py'), '--early', '--arm', a.arm, '--item', a.item] + rest).returncode == 3 else gate(a.arm))
    A_ = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', a.item + '_*', 'marks.tsv')))
    print('VERDICT ewspeed: NO DATA') if not A_ else report(a.run, A_[-1])


if __name__ == '__main__':
    main()
