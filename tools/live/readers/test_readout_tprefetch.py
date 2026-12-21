"""Synthetic test of readout_tprefetch.py (Q61): fake heavy ABBA starts in the real line formats (test_readout_rtfi.make_arm for the
engine's lines, the module's "terrain span:" lines added here). No flight, no DCS.  py -3 -I test_readout_tprefetch.py"""
import os, random, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_readout_rtfi as tr     # noqa: E402
import readout_tprefetch as rt     # noqa: E402

T0, AA, BS = tr.T0, tr.AA, tr.BS


def start(tag, n=32, fi=0.0, fi_noise=0.05, span=0.0, span_noise=0.02, steps=1.0, fault=False, obs='-', stuck=False, lines=True, end_at=None, seed=1, hook=2.5):
    run, rig = tr.new_run('tp' + tag)
    d = tr.make_arm(rig, rt.ITEM, rt.ARM, 'none', n=n, eff=fi, noise=fi_noise, seed=seed, end_at=end_at)
    p = os.path.join(d, 'DcsQvCull.log')
    ev = [(int(l[:2]) * 3600 + int(l[3:5]) * 60 + float(l[6:12]), l[13:]) for l in open(p, encoding='utf-8').read().splitlines()]
    sw, prev = [(0, 'off')], 'off'
    for lab, s in tr.schedule(n):
        w = lab.split()[-1]
        if lab.startswith('block') and w != prev:
            ev.append((s - 0.2, f'config: ini reloaded at x, keys changed: D3D.TerrainPrefetch {"0->1" if w == "on" else "1->0"} (1 keys, 1 engine)'))
            if not stuck:
                sw.append((s - 0.1, w))
            prev = w
    t = T0 - 30.0
    stop = end_at or tr.schedule(n)[-1][1]
    while lines and t <= stop:
        x = {w for a, w in sw if t - 5 < a <= t} | {[w for a, w in sw if a <= t - 5][-1]}
        for w in sorted(x):
            on = w == 'on'
            ms = 3.5 + (span if on else 0) + random.gauss(0, span_noise)
            ev.append((t, f'terrain span: on={int(on)} ahead={16 if on else 0} sec=5.0 frames=290 calls=11.00 items=8270.0 span_ms={ms:.4f} '
                          f'steps={8270 * steps if on else 0:.1f} asked={8000.0 if on else 0.0:.1f} lost=0 hook_ns={hook:.2f} observer={obs} fault={int(fault and on)}'))
        t += 5.0
    open(p, 'w', encoding='utf-8').write(''.join(f'{tr.ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    return run, d


def is_(what, want, run, extra=()):
    j, md = tr.read(rt, run, extra)
    tr.check(j['verdict'].startswith(want), f'{what} -> {want}', md[:600] + str(j))
    return j, md


def rule():
    """decide() on given pairs: sd exact, so the bounds are known. 16 pairs, sd s: the 97.5 % half width is 0.533 s, the 95 % one 0.438 s."""
    rb, rr = rt.load_engine(tr.HERE)
    u = [1.0, -1.0] * 8
    k = (15 / 16) ** 0.5                                  # stdev(u) = 1 / k
    ser = lambda m, s: [m + s * k * x for x in u]
    def v(gain, gs, fi=-0.5, fs=0.1, first=None, **kw):
        x = dict(run='r', engine='PASS (non-inferior)', kill=[], invalid=[], exit='', span=[-d for d in ser(gain, gs)], fi=ser(fi, fs), hook=0.02)
        x.update(kw)
        return rt.decide(([first] if first else []) + [x], rr)[0]
    for what, want, got in (
            ('lower bound 0.051 ms', 'GO', v(0.1043, 0.1)), ('lower bound 0.049 ms', 'MORE PAIRS', v(0.1023, 0.1)),
            ('above 0.05 at 95 % only', 'MORE PAIRS', v(0.098, 0.1)), ('gain above 0 but not above 0.05', 'MORE PAIRS', v(0.07, 0.1)),
            ('upper bound 0.049 ms', 'KILL (the gain', v(-0.0043, 0.1)), ('upper bound 0.051 ms', 'MORE PAIRS', v(-0.0023, 0.1)),
            ('frame slower by its mean only, bound below 0', 'GO', v(0.3, 0.1, fi=0.05, fs=0.1)),
            ('frame slower by its bound', 'KILL (the frame', v(0.3, 0.1, fi=0.055, fs=0.1)),
            ('frame far faster, span gain open', 'MORE PAIRS', v(0.05, 0.3, fi=-2.0, fs=0.01))):
        tr.check(got.startswith(want), f'rule: {what} -> {want}', got)
    tr.check(all(abs(rt.t975(d) - t) < 0.0015 for d, t in ((11, 2.2010), (15, 2.1314), (31, 2.0395), (47, 2.0117))), 't quantiles as in the tables')


if __name__ == '__main__':
    rule()
    j, md = is_('span 0.20 ms shorter, frame interval not resolved', 'GO', start('go', span=-0.20, fi_noise=0.4)[0])
    tr.check(j['pairs'] == 16 and 'mean +0.1' in j['lines'][0] and 'hook charged: 0.021 ms' in j['lines'], 'the hook (2.5 ns x 8,270 = 0.021 ms) is charged', str(j['lines']))
    is_('both shorter', 'GO', start('go2', span=-0.2, fi=-0.3)[0])
    is_('only the frame interval shorter, span open: no GO', 'MORE PAIRS', start('gofi', span=-0.05, span_noise=0.8, fi=-0.3)[0])
    is_('a small real gain, 0.04 ms before the hook', 'KILL (the gain is under', start('small', span=-0.04, span_noise=0.01, fi_noise=0.4)[0])
    is_('nothing gained', 'KILL (the gain is under', start('zero', span=-0.02, span_noise=0.04, fi_noise=0.4)[0])
    is_('a gain that only pays the hook', 'KILL', start('hook', span=-0.09, span_noise=0.005, fi_noise=0.4, hook=12.0)[0])
    is_('span longer', 'KILL', start('slow', span=0.2, fi_noise=0.4)[0])
    is_('frame interval longer', 'KILL', start('slowfi', span=-0.2, fi=0.5)[0])
    is_('a failed read', 'KILL (a read', start('fault', span=-0.2, fault=True)[0])
    one = start('open', span=-0.06, span_noise=0.9, fi_noise=0.4)[0]
    run, d = start('exit', span=-0.2, fi_noise=0.4)
    os.remove(os.path.join(run, 'rig', 'steps.log'))
    is_('a gain, but the exit is not proven clean', 'NOT RESOLVED', run)
    run, d = start('crash', span=-0.2, fi_noise=0.4)
    open(os.path.join(d, 'dcs.log'), 'a', encoding='utf-8').write('2026-12-12 13:30:00.000 INFO    EDCORE (Main): # C0000005 ACCESS_VIOLATION at 0x1 00:00000000\n')
    open(os.path.join(run, 'rig', 'steps.log'), 'w').write('')
    j, md = tr.read(rt, run)
    tr.check(not j['verdict'].startswith(('GO', 'MORE')), 'a crash in the start is no GO', str(j))
    is_('wide', 'MORE PAIRS', one)
    is_('wide twice', 'CLOSED', start('open2', span=-0.06, span_noise=0.9, fi_noise=0.4, seed=4)[0], ['--first', one])
    j, md = is_('wide, then clear', 'GO', start('open3', span=-1.5, span_noise=0.3, fi_noise=0.4, seed=4)[0], ['--first', one])
    tr.check(j['pairs'] == 32, 'the pairs of both starts are pooled', str(j))
    is_('8 pairs only', 'MORE PAIRS', start('few', n=16, span=-0.2)[0])
    j, md = is_('the lever never turns on', 'INVALID', start('stuck', span=-0.2, stuck=True)[0])
    tr.check('ON not engaged' in md, 'and the reader says why', md)
    is_('half of the items without a step', 'INVALID', start('lost', span=-0.2, steps=0.5)[0])
    is_('an observer on the hook', 'INVALID', start('obs', span=-0.2, obs='terrain items')[0])
    is_('no span line', 'INVALID', start('none', lines=False)[0])
    end = T0 + 20 + 2 * AA + 4 * BS + 5
    for tag, kw, want in (('eok', {}, 0), ('enone', dict(lines=False), 3), ('efault', dict(fault=True), 3), ('estuck', dict(stuck=True), 3)):
        code, out = tr.early(rt, start(tag, span=-0.2, end_at=end, **kw)[1], rt.ARM)
        tr.check(code == want, f'early {tag}: exit {want}', out)
    print(f'{tr.passes} passed, {tr.fails} failed')
    sys.exit(1 if tr.fails else 0)
