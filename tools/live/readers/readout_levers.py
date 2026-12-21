"""readout_levers.py (2026-12-21): time saved by each lever of a list in one start (fly-r12-levers.ps1), frame generation off.

  py -3 -I readout_levers.py --run <round or arm folder> --plan <levers-plan.json>    writes readout-levers.md / .json there; exit 0 with any verdict

Blocks "<lever> <n> on|off", off on on off; pairs, bounds, "dirty" rule and the GO / NO-GO / OPEN reading are readout_nightgains.py's
(gain: 0.05 ms of the render-thread loop, one-sided 95 %). A block counts only when the module's own "keys changed" lines have put every key
of its lever at the block's value. NO-GO also at a KILLED line or a fault in the lever's own stretch. GPU: DCS's share of the GPU x the
frame interval, a rough number, reported and never judged. That the picture is the same is NOT judged here."""
import argparse
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import capcheck as cc  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_nightgains as ng  # noqa: E402

CHANGED = re.compile(r'config: ini reloaded at \S+ keys changed(?: \(cont\.\))?: (.*)')
KEY = re.compile(r'(\w+\.\w+) (\S+)->([^\s,]+)')
KILL = re.compile(r'KILLED: .*|latched off.*', re.I)


def same(a, b):
    try:
        return float(a) == float(b)
    except ValueError:
        return a == b


def read_lever(arm, tl, tm, mk, lv):
    name, start = lv['name'], {k.replace('/', '.'): str(v) for k, v in lv['off'].items()}
    changes = [(t, KEY.findall(m.group(1))) for t, l in tl for m in [CHANGED.search(l)] if m]
    rows = {}
    for lab, w, s, e, m in rb.block_windows(mk, r'^%s \d+ (?P<w>on|off)$' % re.escape(name), ng.SETTLE):
        now = dict(start)
        for t, c in changes:
            if t <= s:
                now.update({k: v for k, _, v in c if k in now})
        want = {k.replace('/', '.'): str(v) for k, v in lv[w].items()}
        why = ['%s is %s, wanted %s' % (k, now[k], v) for k, v in want.items() if not same(now[k], v)]
        why += list(rb2.dirty(tm, s, e, arm, m))
        p = [x for x in cc.perf_lines(tm, s + ng.S(2), e) if x['ft']]
        rt, _ = rb2.rt_in(tm, s, e)
        if len(p) < 3 or rt is None:
            why.append('%d perf lines, loop %s' % (len(p), rt))
        g = [x['dcs'] * 10.0 / x['fps'] for x in rb2.perf_in(tm, s + ng.S(2), e) if x['dcs'] is not None and x['fps']]
        k = int(lab.split()[-2])
        rows[k] = dict(k=k, w=w, rt=rt, ft=statistics.fmean(x['ft'] for x in p) if p else None, gpu=statistics.fmean(g) if g else None, why=why)
    pairs = []
    for k in range(1, len(rows) + 1, 2):
        a, b = rows.get(k), rows.get(k + 1)
        if a and b and a['w'] != b['w']:
            on, off = (a, b) if a['w'] == 'on' else (b, a)
            ok = not on['why'] and not off['why']
            d = {q: on[q] - off[q] if ok and on[q] is not None and off[q] is not None else None for q in ('rt', 'ft', 'gpu')}
            pairs.append(dict(pair=(k + 1) // 2, clean=ok, why='; '.join('block %d: %s' % (r['k'], ', '.join(r['why'])) for r in (a, b) if r['why']), **d))
    g = dict(name=name, pairs=pairs, **{q: ng.stats([p[q] for p in pairs]) for q in ('rt', 'ft', 'gpu')})
    i = next((i for i, (_, lab) in enumerate(mk) if lab == name + ' start'), None)
    bad = []
    if i is not None:
        t1 = next((t for t, lab in mk[i + 1:] if lab.endswith(' start') or lab == 'end'), mk[-1][0])
        bad = [l[:200] for t, l in tl if mk[i][0] <= t <= t1 and (KILL.search(l) or ng.FAULT.search(l))]
    g['faults'] = bad
    g['verdict'], g['why'] = ('NO-GO', bad[0]) if bad else ng.gain(g)
    return g


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--plan', required=True)
    a = ap.parse_args(argv)
    with open(a.plan, encoding='utf-8-sig') as fh:
        plan = json.load(fh)
    plan = plan if isinstance(plan, list) else [plan]
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else \
        [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'levers-*', 'marks.tsv'))]
    r, o = dict(levers=[]), ['# Levers', '']
    if arms:
        arm = max(arms, key=os.path.getmtime)
        tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
        tm = [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l]
        r['levers'] = [read_lever(arm, tl, tm, mk, lv) for lv in plan]
        r['error'] = rb.run_json(arm).get('error')
        r['verdict'] = '; '.join('%s %s' % (g['name'], g['verdict']) for g in r['levers']) + ('; the rig says: %s' % r['error'] if r['error'] else '')
        o += ['ON minus OFF, ms a frame (lower, upper: one-sided 95 %). The picture is not judged here.', '',
              '| lever | verdict | clean pairs | loop | interval | DCS GPU, rough |', '|---|---|---|---|---|---|']
        q = lambda s: '%s (%s, %s)' % (ng.f(s['mean']), ng.f(s['dn']), ng.f(s['up']))  # noqa: E731
        o += ['| %s | %s: %s | %d of %d | %s | %s | %s |' % (g['name'], g['verdict'], g['why'], g['rt']['n'], len(g['pairs']), q(g['rt']), q(g['ft']), q(g['gpu'])) for g in r['levers']]
        o += ['', '| pair | not clean |', '|---|---|'] + ['| %s %d | %s |' % (g['name'], p['pair'], p['why']) for g in r['levers'] for p in g['pairs'] if p['why']]
    else:
        r['verdict'] = 'NO DATA'
        o.append('no levers arm with marks.tsv')
    with open(os.path.join(a.run, 'readout-levers.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    with open(os.path.join(a.run, 'readout-levers.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
