"""Tests of readout_plean.py on synthetic starts (test_readout_rtfi.py's builder). py -3 -I test_readout_plean.py"""
import datetime as dt
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_readout_rtfi as tb  # noqa: E402
import readout_plean as pl  # noqa: E402

ok = bad = 0


def check(c, what, extra=''):
    global ok, bad
    ok, bad = ok + bool(c), bad + (not c)
    print(('PASS ' if c else 'FAIL ') + what + ('' if c else '\n' + str(extra)[:1500]))


def stamp(s):
    return dt.datetime.fromisoformat(tb.iso(s)).strftime('%H:%M:%S.%f')[:-3] + ' '


def start(tag, gb=300, gbd=0, sh=200, shd=0, stuck=False, latch=False, stock_gbd=0, **kw):
    run, rig = tb.new_run(tag)
    d = tb.make_arm(rig, 'plean', 'pl', 'pb', n=48, **kw)
    log = next(os.path.join(r, 'DcsQvCull.log') for r, _d, f in os.walk(d) if 'DcsQvCull.log' in f)
    with open(log, encoding='utf-8') as fh:
        rows = fh.read().splitlines()
    out = []
    for l in rows:
        if 'Scene.PartitionBoost' in l:
            l = l.replace('Scene.PartitionBoost', 'D3D.PayloadLean')
            out.append(l)
            if not stuck:
                out.append(l[:13] + f'payload lean: PayloadLean={1 if "0->1" in l else 0} (hook counts per thread on, ...)')
            continue
        out.append(l)
    t = max(s for _l, s in tb.schedule(48)) + 5
    with open(os.path.join(d, 'marks.tsv'), 'a', encoding='utf-8') as fh:
        for lab, s in (('verify lean', t), ('verify stock', t + 60), ('verify end', t + 120)):
            fh.write(f'{tb.iso(s)}\t{int(s * 1e7)}\t{lab}\n')
    for s, g, dif in ((t + 30, gb, gbd), (t + 90, 300, stock_gbd)):
        if g:
            out.append(stamp(s) + f'  gbuffer recorder verify periphery verify: stock vs stock 4 (0 differ), stock vs recorded {g} ({dif} differ), {dif} of 900 texels/samples '
                       'differ; 0 not compared, 0 errors; state after Execute differs 0 of 90')
        if sh:
            out.append(stamp(s + 1) + f'  shadow recorder verify cascade 0 verify: {sh} passes compared (3 not compared: no command list executed), {shd} with differences, 0 of 9 '
                       'texels differ, 0 compare errors (format 40)')
    if latch:
        out.append(stamp(t + 32) + '  verify: differences found or a fault -> G-buffer recorder NOT SAFE, latched off for this session')
    with open(log, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(out) + '\n')
    return run


for tag, kw, want in (
        ('plgo', dict(eff=-0.3), 'GO'), ('plpass', dict(eff=0.0, noise=0.03), 'NOT RESOLVED (no loss'), ('plkill', dict(eff=0.5), 'KILL'),
        ('pldiff', dict(eff=-0.3, gbd=1), 'NO-GO (not exact'), ('plshadow', dict(eff=-0.3, shd=1), 'NO-GO (not exact'),
        ('pllatch', dict(eff=-0.3, latch=True), 'NO-GO (not exact'), ('plnone', dict(eff=-0.3, gb=0), 'INVALID (exactness'),
        ('plnosh', dict(eff=-0.3, sh=0), 'INVALID (exactness'), ('plstock', dict(eff=-0.3, stock_gbd=2), 'GO'), ('plstuck', dict(eff=-0.3, stuck=True), 'INVALID')):
    run = start(tag, **kw)
    pl.rename()
    j, md = tb.read(pl, run)
    check(j['verdict'].startswith(want), f'{tag}: {want}', j['verdict'] + '\n' + md)
print(f'\n{ok} passed, {bad} failed')
sys.exit(1 if bad else 0)
