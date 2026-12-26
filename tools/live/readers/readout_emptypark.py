r"""readout_emptypark.py: does [D3D] EmptyItemSkip as the app writes it (flight mode and view part on) make a frame shorter for an aircraft that stands, and does it rest at 60 m/s and come back? One DCS start (fly-r12-emptypark.ps1).
  py -3 -I readout_emptypark.py --run <round> --item ewpark | --early --arm <run>\early --item ewpark | --selftest
PRE-REGISTERED 2026-12-24, before any flight of it. Behind it: rounds 20261224-2128 and -2219, frame time: nothing gained at 20 m/s, a loss at 60 and 250, while the engine's own split says about 1 ms. Parked it was seen in frame time on 12-21 and 12-22, with the flight mode off.
Eight stretches of 35 s in the cockpit, lever 0 1 1 0 0 1 1 0, the first 8 s of each not counted. Gain = frame time off minus on, least squares with a steady drift taken out, one-sided 95 %.
  parked  GAIN: lower bound above 0: it stays on in the app.   LOSS: upper bound below 0, or upper bound below 0.05: off in the app.   else OPEN with the figure.   INVALID: fewer than four pairs, the render thread is not the limit, 200 items left out in less than half of the time
  rest    behind it, by the log: 60 m/s for 30 s: at rest within 12 s with the hooks out; parked again: back within 15 s and at work again within 60 s"""
import argparse, glob, json, os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_emptyway as w  # noqa: E402
from readout_arc import Arm, limit  # noqa: E402
LEAD = 8


def rest(arm, A):
    m = {l: t for t, l in A.marks}; t0, t1 = m.get('ep fast'), m.get('ep back')
    if t0 is None or t1 is None: return 'INVALID, not flown', []
    first = A.marks[0][0]; L = [(t + 86400 if t < first - 43200 else t, l) for t, l in w.log(arm)]
    f = lambda rx, a, b: next((t for t, l in L if a <= t <= b and w.re.search(rx, l)), None)  # noqa: E731
    q, o = f(r'quiet: fast flight \(', t0, t1), f(r'off: at rest in fast flight', t0, t1); back = f(r'lever: back after', t1, t1 + 90)
    work = next((x['b'] for x in A.lines if x['b'] > t1 + 1 and x['left'] >= w.LEFT and back and x['b'] > back), None)
    d = ['-' if x is None else '%.1f' % x for x in (q and q - t0, o and o - t0, back and back - t1, work and work - t1)]
    good = q and q - t0 <= 12 and o and back and back - t1 <= 15 and work and work - t1 <= 60
    return 'GO' if good else 'NO-GO', ['at rest %s s behind the start of 60 m/s, hooks out %s s; back %s s behind its end, at work again %s s' % tuple(d)]


def report(run, arm):
    A = Arm(arm); W = w.laps(A, 'ep'); G, R, n, both, why, F = w.paired(A, W, LEAD, w.line5, 4)
    v = 'INVALID'
    if G is not None:
        _, held, items, _, _, _ = A.net([(W[k][0] + LEAD, W[k][1]) for k in w.ON], 20); lim, say = limit([x for y in F.values() for x in y])
        why += ['with it: %.0f items a frame left out, at work %.0f %% of the time' % (items, 100 * held), say]
        v = 'INVALID' if lim or held < .5 else 'GAIN' if G[1] > 0 else 'LOSS' if G[2] < .05 else 'OPEN'
        v += ' %+.2f ms [%+.2f, %+.2f]' % G[:3]
    if A.bad: v = 'NO-GO. ' + A.bad[0]
    r, y = rest(arm, A); why += y; v = 'parked %s | rest %s' % (v, r); v = ('INVALID: ' if 'INVALID' in v else '') + v
    f = os.path.join(run, 'readout-ewpark')
    json.dump(dict(verdict=v, why=why), open(f + '.json', 'w', encoding='utf-8'), indent=1)
    open(f + '.md', 'w', encoding='utf-8').write('# ewpark: %s\n%s\n' % (v, '\n'.join(why))); print('\n'.join(why) + '\nVERDICT ewpark: ' + v)
    return v


def gate(arm):
    A = Arm(arm); W = w.laps(A, 'ep').get(1); f = A.frame(W[0] + LEAD, W[1]) if W else []
    lim, say = limit(f); print('stretch 1: ' + say)
    if A.bad or not f or lim: print('EARLY ABORT: ' + (A.bad[0] if A.bad else lim or 'no frames')); return 3
    print('EARLY OK'); return 0


def selftest():
    for g, stay, want in ((.8, False, 'GAIN'), (-.3, False, 'LOSS'), (.8, True, 'rest NO-GO')):
        with tempfile.TemporaryDirectory() as d:
            f = w.Fake()
            for lab, t in [('1 off', 35), ('warm', 35), ('2 on', 35), ('3 on', 35), ('4 off', 35), ('5 off', 35), ('warm', 35), ('6 on', 35), ('7 on', 35), ('8 off', 35), ('warm', 35)]:
                f.mark('ep ' + lab); on = not lab.endswith('off')
                for k in range(0, t, 2): f.perf(f.t + k + 1.95, 16 + f.r.gauss(0, .12) - (g if on else 0))
                for k in range(5, t + 1, 5) if on else (): f.run(f.t + k, 2000)
                f.t += t
            f.mark('ep fast'); a = f.t
            if not stay: f.say(a + 5, 'empty items lever: quiet: fast flight (60 m/s), no gain there: every hook out'); f.say(a + 5.2, 'empty items lever: off: at rest in fast flight')
            f.t += 30; f.mark('ep back'); f.say(f.t + 7, 'empty items lever: back after 32 s: straight again, or slower'); f.run(f.t + 30, 2000); f.t += 50; f.mark('end')
            a = os.path.join(d, 'rig', 'ewpark_x'); f.write(a); v = report(d, a); assert want in v, (v, want); assert gate(a) == 0
    print('SELFTEST OK'); return 0


def main():
    p = argparse.ArgumentParser()
    for x in ('--run', '--arm', '--item'): p.add_argument(x)
    p.add_argument('--early', action='store_true'); p.add_argument('--selftest', action='store_true')
    a, rest = p.parse_known_args()
    if a.selftest: sys.exit(selftest())
    if a.early: sys.exit(3 if __import__('subprocess').run([sys.executable, '-I', os.path.join(w.HERE, 'early_generic.py'), '--early', '--arm', a.arm, '--item', a.item] + rest).returncode == 3 else gate(a.arm))
    A_ = sorted(os.path.dirname(x) for x in glob.glob(os.path.join(glob.escape(a.run), 'rig', a.item + '_*', 'marks.tsv')))
    print('VERDICT ewpark: NO DATA') if not A_ else report(a.run, A_[-1])


if __name__ == '__main__':
    main()
