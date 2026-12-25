"""Tests of readout_tworkers.py on synthetic log lines in terrain_workers.h's own format (its native test prints the same
lines). Standard library only, no flight folder needed. py -3 -I test_readout_tworkers.py"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_tworkers as tw  # noqa: E402

ok = bad = 0


def check(c, what, extra=''):
    global ok, bad
    ok, bad = ok + bool(c), bad + (not c)
    print(('PASS ' if c else 'FAIL ') + what + ('' if c else '\n' + str(extra)[:1500]))


def window(block, sec=10.0, frames=430, lost=0, fault=0, recfail=0, fams=None, walked=True):
    """fams: {name: overrides}; a healthy Instancer2 cascade family by default: 1,638 items a frame in 4 calls."""
    out = [f'terrain workers: block={block} sec={sec} frames={frames} lost={lost} rt_self_us=120.0 rt_hook_us=90.0 walk_us=2100 '
           f'rec_us=600 ana_us=400 lists=9.0 rec_items=1600 rec_fail={recfail} stopped=0 walk_fault={fault}']
    for fam, o in (fams if fams is not None else {'cascades_inst': {}}).items():
        d = dict(items=1638, island=1500, islands=8, unstable=4, us=0.80, ready=frames, false=0, missed=0, overdraw=0, same=400, nc=0,
                 none=0, unex=0, reqs=2, per=4)
        d.update(o)
        c, r = d['per'] * frames, d['per'] * d['ready'] if walked else 0
        out.append(f'terrain workers row: block={block} fam={fam} view=0 w=4096 frames={frames} calls={c} ready={r} '
                   f'late={c - r if walked else 0} moved=0 nowalk={0 if walked else c} lead_us=3000 lead_min_us=2100 fin_us=1400 '
                   f'fin_max_us=2600 items={d["items"] * frames} omitted=10 accepted={d["island"] * frames} '
                   f'unstable={d["unstable"] * frames} missed={d["missed"]} overdraw={d["overdraw"]} order=0 undecided=0/0/0/0/5/0/0 '
                   f'runs=100 hist=1/2/3/4/5/6/7/8 islands={d["islands"] * frames} island_items={d["island"] * frames} '
                   f'island_us={d["us"]} item_us=0.75 loop_us=0.80')
        out.append(f'terrain workers truth: block={block} fam={fam} view=0 samples={d["same"] + 100} first=50 key_changed=50 '
                   f'same={d["same"]} call=0 view_swap=1 inherited=1 false={d["false"]} false_late=0 unexplained={d["unex"]} not_comparable={d["nc"]} '
                   f'changed_after=0 call_same=0 req_seen=100 req_same=99 req_diff=1 req_none={d["none"]} reqs={100 * d["reqs"]}')
        out.append(f'terrain workers projection: block={block} fam={fam} frames={frames} frames_ready={d["ready"]} gross_us=1.0 '
                   'cost_us=1.0 net_us=0.0 exec_us=1.0 req_us=1.0 lists_us=1.0 calls_us=1.0 miss_us=1.0 hook_us=0.0500 (per frame; ...)')
    return out


def log(seen='seen', on=True, **kw):
    ls = ['10:00:00.000 something else',
          f'terrain workers: on, measure only (3 threads, ...; streaming requests {seen})' if on else
          'terrain workers: not installed: a vtable slot is hooked by another part (retried every 10 s)']
    for b in (2, 3, 5, 8):
        for i in range(4):
            ls += window(b, sec=10.0 if i < 3 else 3.0, **kw)
    return list(enumerate(ls))


v, why, f, com = tw.verdict(log())
s = f['cascades_inst']
want = (1500 * 0.75 - 1500 * (0.134 + 2 * 0.064) - 8 * 12 - 4 * 2 - 4 * 12) / 1000
check(v == 'GO' and 'cascades_inst' in why, 'a healthy cascade family: GO to its prototype', (v, why))
check(abs(s['net_ms'] - want) < 1e-9, f'net recomputed from the counters ({want:.3f} ms), not the log line', s['net_ms'])
check(com['windows'] == 8 and com['frames'] == 8 * 430, 'the first window of each block and the 3 s window are not read', com)
check(tw.total(f)[1].startswith('between'), 'the sum over the families has its own limits')


def inst(**o):
    return dict(fams={'cascades_inst': o})


for what, kw, exp in (
        ('one false hit', inst(false=1), 'NO-GO'),
        ('one unexplained mismatch', inst(unex=1), 'NO-GO'),
        ('an item DCS drew and the threads left out', inst(missed=1), 'NO-GO'),
        ('an item in the lists DCS did not draw', inst(overdraw=1), 'NO-GO'),
        ('items cheaper than their replay', inst(us=0.30), 'NO-GO'),
        ('lists ready in 70 %', inst(ready=301), 'NO-GO'),
        ('lists ready in 95 %', inst(ready=408), 'NOT RESOLVED'),
        ('net 0.2 ms', inst(island=700), 'NOT RESOLVED'),
        ('too few samples', inst(same=50), 'INVALID'),
        ('too few samples, one of them false', inst(same=50, false=1), 'NO-GO'),
        ('samples that cannot be compared', inst(nc=40), 'INVALID'),
        ('requests not captured', inst(none=500), 'INVALID'),
        ('frames lost', dict(lost=40), 'INVALID'),
        ('walk faults', dict(fault=3), 'INVALID'),
        ('no dry lists', dict(recfail=100), 'INVALID'),
        ('only another pass is good', dict(fams={'gbuffer_patch': {}, 'cascades_inst': dict(us=0.30)}), 'NOT RESOLVED'),
        ('no cascade family', dict(fams={'gbuffer_patch': {}}), 'INVALID'),
        ('one cascade family bad, the other good', dict(fams={'cascades_patch': dict(false=3), 'cascades_inst': {}}), 'GO'),
        ('one cascade family bad, the other thin', dict(fams={'cascades_patch': dict(false=3), 'cascades_inst': dict(same=50)}),
         'NOT RESOLVED'),
        ('not installed', dict(on=False), 'INVALID')):
    v, why, f, _c = tw.verdict(log(**kw))
    check(v == exp, f'{what}: {exp}', (v, why))
check(tw.verdict([])[0] == 'INVALID', 'an empty log: INVALID')

v, why, f, com = tw.verdict(log(fams={'cascades_patch': dict(false=3), 'cascades_inst': {},
                                      'gbuffer_patch': dict(items=8000, island=7600, islands=30)}))
t, text = tw.total(f)
md = tw.report(v, why, f, com, [])
check(t >= 1.5 and 'worth planning' in text and '| cascades_patch | NO-GO |' in md and 'a replay still makes every one' in md,
      'the sum leaves the wrong family out; the report names every family and calls the request share coverage', (t, md))

check(tw.early_problems(log())[0] == [], 'early: a healthy start goes on')
check('not in' in tw.early_problems(log(on=False))[0][0], 'early: the observer refused: abort')
check('not captured' in tw.early_problems(log(seen='NOT seen'))[0][0], 'early: no requests: abort')
check('persist' in tw.early_problems(log(walked=False))[0][0], 'early: nothing ever walked: abort')
print(f'\n{ok} passed, {bad} failed')
sys.exit(1 if bad else 0)
