"""Tests of readout_smallex.py on synthetic starts (test_readout_rtfi.py's builder). py -3 -I test_readout_smallex.py"""
import datetime as dt
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_readout_rtfi as tb  # noqa: E402
import readout_smallex as sx  # noqa: E402

ok = bad = 0


def check(c, what, extra=''):
    global ok, bad
    ok, bad = ok + bool(c), bad + (not c)
    print(('PASS ' if c else 'FAIL ') + what + ('' if c else '\n' + str(extra)[:1500]))


def start(tag, vdiff=0, checked=5000, kept=1000.0, read=10.0, tail=True, **kw):
    run, rig = tb.new_run(tag)
    d = tb.make_arm(rig, 'smallex', 'sx', 'fr', n=48, **kw)
    t = max(s for _l, s in tb.schedule(48)) + 5
    if tail:
        with open(os.path.join(d, 'marks.tsv'), 'a', encoding='utf-8') as fh:
            for lab, s in (('lean verify', t), ('lean on', t + 90), ('lean off', t + 150), ('lean end', t + 210)):
                fh.write(f'{tb.iso(s)}\t{int(s * 1e7)}\t{lab}\n')
        ln = lambda s, x: dt.datetime.fromisoformat(tb.iso(s)).strftime('%H:%M:%S.%f')[:-3] + ' ' + x + '\n'
        cen = ('dlss masks: replay census (10 s, 400 frames) | emitter: OMGetRenderTargets %.1f/f, aborted 0.0/f, replays 1010.0/f; '
               'all same 60.0 %%; targets kept %.1f/f, moved 0.0/f, unwatched 0.0/f')
        with open(tb_log(d), 'a', encoding='utf-8') as fh:
            fh.write(ln(t + 30, 'dlss masks: replay verify (30 s, reuse on): 900 blends checked, 0 differ; 80 glass pixel shaders '
                                f'checked, 0 differ; {checked} kept targets checked, {vdiff} differ; differences {vdiff}'))
            fh.write(ln(t + 120, cen % (read, kept)))
            fh.write(ln(t + 121, 'dlss repair cost by replay class: render-thread CPU: emitter 9 replays 0.40 us each'))
    return run


def tb_log(d):
    for r, _d, f in os.walk(d):
        if 'DcsQvCull.log' in f:
            return os.path.join(r, 'DcsQvCull.log')
    raise SystemExit('no log in the fake arm')


def read(run):
    sx.rename()
    return tb.read(sx, run)


for tag, kw, want in (
        ('sxgo', dict(eff=-0.3), 'GO'), ('sxpass', dict(eff=0.0, noise=0.03), 'PASS'), ('sxkill', dict(eff=0.5), 'KILL'),
        ('sxdiff', dict(eff=-0.3, vdiff=1), 'NO-GO ReplayLean'), ('sxnone', dict(eff=-0.3, checked=0), 'INVALID (mask'),
        ('sxnotail', dict(eff=-0.3, tail=False), 'INVALID (mask'), ('sxidle', dict(eff=-0.3, kept=10.0, read=1000.0), 'INVALID (mask'),
        ('sxnopark', dict(eff=-0.3, fr_parked=0.0), 'INVALID'), ('sxdraws', dict(eff=-0.3, fr_spread=7), 'NO-GO (visible loss')):
    j, md = read(start(tag, **kw))
    check(j['verdict'].startswith(want), f'{tag}: {want}', j['verdict'] + '\n' + md)
print(f'\n{ok} passed, {bad} failed')
sys.exit(1 if bad else 0)
