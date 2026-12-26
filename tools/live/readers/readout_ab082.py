r"""readout_ab082.py (2026-12-26, written before any flight of it): did the clean-up cost frame time? The final engine module against beta 3's in ONE start of DCS (fly-r12-ab082.ps1), changed by the loader's own
hot reload; frame generation and DLSS 5 off, the view still, DCS limited by the processor. Same DCS, same mission, same settings file.
  py -3 -I -X utf8 readout_ab082.py --run <round>                       writes readout-ab082.md / .json there; exit 0 with any verdict
  py -3 -I -X utf8 readout_ab082.py --early --arm <run>\early --plan start|swap|half     the rig's looks: start and swap: exit 3 = nothing can be measured here; half: exit 3 with 'ab082:' = the answer is there
  py -3 -I -X utf8 readout_ab082.py --selftest
Blocks 'ab <n> final|beta3', 30 s each, 65 s behind a change (the loader gives unclaimed places back 60 s after a start; a warm module is wanted). Pairs 1+2, 3+4, ...: each pair straddles one change, its order turns
from pair to pair. The quantity is the frame interval (mean of the engine's perf lines, the first 2 s of a block left out), final minus beta 3; the render thread's loop and the slow end (p95) stand beside it.
PASS   one-sided 95 % upper bound below +0.15 ms (half a percent of this scene's frame; pairs of 20 s blocks scattered by 0.05 to 0.15 ms in the flights of 23 and 24 December)
FAIL   the lower bound is above 0 and the mean is +0.15 ms or more: the clean-up costs. OPEN else, also with fewer than 3 clean pairs.
A second look at 8 pairs is flown only when 4 pairs leave it open; two looks make a wrong PASS a little likelier than 5 % (about 8 %), which this question bears.
A pair counts only when: neither block is dirty (readout_block2.dirty), the frame rate is not held by the headset in half of a block's lines or more, the module that belongs to the block is the one that runs (the loader's own
lines against the changes), and both blocks have the same parts at work (their last status word)."""
import argparse
import datetime as dt
import glob
import json
import os
import re
import sys

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
import capcheck as cc  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_nightgains as ng  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_soak080 as so  # noqa: E402

LIMIT, S = 0.15, dt.timedelta(seconds=1)
RX = r'^ab \d+ (?P<w>final|beta3)$'
START = re.compile(r'loader: starting payload \S+ \(generation (\d+)\)')


def parts_at(tl, t0, t1):
    last = {}
    for t, l in tl:
        m = so.STATUS.search(l)
        if m and t0 <= t <= t1:
            last[m[1]] = m[2].split('(')[0].split(':')[0].strip()
    # words that follow the scene, not the module: a cull that stands aside or runs
    return {k: 'at work' if v in ('on', 'culling', 'idle', 'stands aside') else v for k, v in last.items()}


def blocks(arm, tl, rx=RX, swaps=True):
    tm, mk = tl, rb.marks(arm)
    starts = [t for t, l in tl if START.search(l)]
    changes = [(t, lab.split()[-1]) for t, lab in mk if lab.startswith('swap to ')]
    out = []
    for lab, w, s, e, m in rb.block_windows(mk, rx, 2):
        why = list(rb2.dirty(tm, s, e, arm, m))
        p = [x for x in cc.perf_lines(tm, s, e) if x['ft']]
        loop, _ = rb2.rt_in(tm, s, e)
        if len(p) < 5:
            why.append('%d perf lines' % len(p))
        elif sum(bool(x['capped']) for x in p) * 2 >= len(p):
            why.append('held at the headset\'s rate')
        parts = {}
        if swaps:
            c = [x for x in changes if x[0] < m]
            st = [x for x in starts if x < m]
            if not c or c[-1][1] != w:
                why.append('the last change was to %s' % (c[-1][1] if c else 'nothing'))
            elif len(st) != len(c) + 1 or st[-1] < c[-1][0]:
                why.append('%d starts of a module for %d changes' % (len(st), len(c)))
            else:
                parts = parts_at(tl, st[-1], e)
        n = int(re.search(r'\d+', lab)[0])
        out.append(dict(n=n, w=w, ft=sum(x['ft'] for x in p) / len(p) if p else None, p95=sum(x['p95'] for x in p) / len(p) if p else None, rt=loop, why=why, parts=parts))
    return out


def pairs(bl, a='final', b='beta3'):
    by, out = {x['n']: x for x in bl}, []
    for n in sorted(by):
        if n % 2 and n + 1 in by and {by[n]['w'], by[n + 1]['w']} == {a, b}:
            x, y = (by[n], by[n + 1]) if by[n]['w'] == a else (by[n + 1], by[n])
            why = ['block %d: %s' % (z['n'], ', '.join(z['why'])) for z in (by[n], by[n + 1]) if z['why']]
            if x['parts'] != y['parts']:
                why.append('parts at work differ: ' + ', '.join('%s %s/%s' % (k, x['parts'].get(k), y['parts'].get(k)) for k in sorted(set(x['parts']) | set(y['parts'])) if x['parts'].get(k) != y['parts'].get(k)))
            out.append(dict(pair=(n + 1) // 2, why=why, **{q: x[q] - y[q] if not why and None not in (x[q], y[q]) else None for q in ('ft', 'rt', 'p95')}))
    return out


def judge(P):
    g = {q: ng.stats([p[q] for p in P]) for q in ('ft', 'rt', 'p95')}
    x = g['ft']
    if x['n'] < 3:
        return 'OPEN', 'only %d clean pairs of %d' % (x['n'], len(P)), g
    say = 'frame interval, final minus beta 3: %+.3f ms (%+.3f to %+.3f, %d pairs)' % (x['mean'], x['dn'], x['up'], x['n'])
    for q, n in (('rt', 'render thread loop'), ('p95', 'slow end p95')):
        if g[q]['up'] is not None:
            say += '; %s %+.3f (%+.3f to %+.3f)' % (n, g[q]['mean'], g[q]['dn'], g[q]['up'])
    return ('PASS' if x['up'] < LIMIT else 'FAIL' if x['dn'] > 0 and x['mean'] >= LIMIT else 'OPEN'), say, g


def read(arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    bl = blocks(arm, tl)
    P = pairs(bl)
    v, say, g = judge(P)
    x = [l.strip()[:200] for _, l in tl if rc.FAULT_RX.search(l) or 'OFF for this session' in l]
    if x:
        v, say = 'FAIL', '%d fault line(s): %s; %s' % (len(x), x[0], say)
    return v, say, bl, P, g


def early(a):
    import early as ea
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    if a.plan == 'half':
        v, say, *_ = read(a.arm)
        if v in ('PASS', 'FAIL'):
            print('EARLY ABORT: ab082: %s after half of the pairs: %s' % (v, say))
            return 3
        return ea.finish([], [say])
    n = sum(bool(START.search(l)) for _, l in tl)
    want = 2 if a.plan == 'swap' else 1
    p = [x for x in cc.perf_lines(tl) if x['ft']][-8:]
    bad = [] if n == want else ['%d starts of a module in the log, want %d: the change does not work' % (n, want)]
    if len(p) >= 5 and sum(bool(x['capped']) for x in p) * 2 >= len(p):
        bad.append('the headset holds the frame rate: no cost would show')
    return ea.finish(bad, ['%d module start(s), %.1f fps' % (n, p[-1]['fps'] if p else 0)])


def selftest():
    mk = lambda d, **k: dict(dict(ft=30. + d, p95=33. + d, rt=20. + d, why=[], parts={'water skip': 'at work'}), **k)  # noqa: E731
    order = ['beta3', 'final', 'final', 'beta3'] * 2
    j = (.03, -.02, .01, -.01, .02, .0, -.03, .01)
    B = lambda d, **k: [mk(j[i] + (d if w == 'final' else 0), n=i + 1, w=w, **k) for i, w in enumerate(order)]  # noqa: E731
    assert judge(pairs(B(0)))[0] == 'PASS' and judge(pairs(B(.4)))[0] == 'FAIL' and judge(pairs(B(.16)))[0] == 'OPEN' and judge(pairs(B(-.4)))[0] == 'PASS'
    assert judge(pairs(B(0)[:4]))[0] == 'OPEN' and [p['pair'] for p in pairs(B(0))] == [1, 2, 3, 4]
    x = B(0)
    x[1]['why'], x[4]['parts'] = ['user active'], {'water skip': 'off'}
    p = pairs(x)
    assert [q['ft'] is None for q in p] == [True, False, True, False] and judge(p)[0] == 'OPEN' and 'differ' in p[2]['why'][0]
    T = dt.datetime(2026, 12, 26, 2)
    assert parts_at([(T, 'tree cull status: idle: no batch'), (T + S, 'water skip status: on'), (T + 9 * S, 'water skip status: off')], T, T + 5 * S) == {'tree cull': 'at work', 'water skip': 'at work'}
    print('selftest ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--arm-name', '--plan', '--min-fps'):
        p.add_argument(a, default='')
    for a in ('--early', '--selftest'):
        p.add_argument(a, action='store_true')
    a = p.parse_args()
    if a.selftest:
        return selftest()
    if a.early:
        return early(a)
    D = sorted(glob.glob(os.path.join(glob.escape(a.run), 'rig', 'ab082_*', 'marks.tsv')))
    v, say, bl, P, g = read(os.path.dirname(D[-1])) if D else ('OPEN', 'no start', [], [], {})
    o = ['# The final engine module against beta 3\'s: ' + v, '', say, '', '| pair | interval ms | loop ms | p95 ms | left out for |', '|---|---|---|---|---|']
    f = lambda x: '' if x is None else '%+.3f' % x  # noqa: E731
    o += ['| %d | %s | %s | %s | %s |' % (q['pair'], f(q['ft']), f(q['rt']), f(q['p95']), '; '.join(q['why'])) for q in P]
    json.dump(dict(verdict=v + ': ' + say, pairs=P, blocks=bl, stats=g), open(os.path.join(a.run, 'readout-ab082.json'), 'w', encoding='utf-8'), indent=1, default=str)
    open(os.path.join(a.run, 'readout-ab082.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
