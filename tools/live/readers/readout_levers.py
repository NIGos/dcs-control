"""readout_levers.py (2026-12-21): time saved by each lever of a list in one start (fly-r12-levers.ps1), frame generation off.

  py -3 -I readout_levers.py --run <round or arm folder> --plan <levers-plan.json>    writes readout-levers.md / .json there; exit 0 with any verdict

Blocks "<lever> <n> on|off", off on on off; pairs, bounds, "dirty" rule and the GO / NO-GO / OPEN reading are readout_nightgains.py's
(gain: 0.05 ms of the render-thread loop, one-sided 95 %). A block counts only when the module's own "keys changed" lines have put every key
of its lever at the block's value. NO-GO also at a KILLED line or a fault in the lever's own stretch. GPU: DCS's share of the GPU x the
frame interval, a rough number, reported and never judged.
2026-12-22 (before any flight of it): a lever with judge = gbuffer is judged by the GPU time of DCS's G-buffer passes instead ("vb spread" gbuffer_ms, D3D11 timestamps;
between neighbouring 20 s blocks they moved by 0.12-0.43 ms (sd) in the low scene's flights of 12-17 and 12-21, the share x interval by 0.6-1.3). GO: the mean saves 0.10 ms
or more and the upper bound is below 0. NO-GO: at best less than 0.10 ms. OPEN: else. The loop's price stands beside it. An ON block with ComputeCull counts only when
two or more "compute cull lever window" lines inside it say that draws were replaced and none says that no draw was. A block whose value of EmptyItemSkip is 1 counts from 2 s after its list ran, as in readout_nightgains.py. That the picture is the same is NOT judged here.
Lost frames (2026-12-22): the share of slow 2 s windows on and off stands beside the gain, and readout_nightgains.py's gate applies: clearly more of them is a NO-GO; at the headset's frame
cap the loop alone gives neither a GO nor a NO-GO. With an error of the rig a GO is OPEN. A lever with rule = net keeps its own rule below; the slow windows stand beside it.
2026-12-23, rule = net (the user's rule, written before any flight with it; a lever without it is read as before): any proven net gain counts, no minimum. The deciding quantity is the loop
(default), the G-buffer's GPU time (judge gbuffer) or the frame interval (judge interval: the GPU is the limit). GO: its one-sided 95 % upper bound is below 0, and neither the interval nor the
slow end (p95 of the frame times) is proven worse (lower bound above 0). NO-GO: its lower bound is at or above 0, or one of those is proven worse. OPEN: else, with the number of pairs that
would settle a gain of the size seen. judge cost: COST with bounds, no verdict (what an option costs: ON minus OFF of interval and GPU)."""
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
GB = re.compile(r'vb spread: ([\d.]+) s .*? gpu frames=(\d+) .*?\bgbuffer_ms=([\d.]+)')
CULL = re.compile(r'compute cull lever window: v=1 mode=\d sec=([\d.]+) .*? replaced_draws=([\d.]+)')
FCULL = re.compile(r'compute cull focus window: v=1 sec=([\d.]+) .*?focus_replaced_draws=([\d.]+)')   # 2026-12-24: the focus views' own line
GPU_USEFUL = 0.10
QS = ('rt', 'ft', 'gpu', 'gb', 'p95')


def same(a, b):
    try:
        return float(a) == float(b)
    except ValueError:
        return a == b


def gpu_gain(g):
    b, r = g['gb'], g['rt']
    if b['up'] is None:
        return 'OPEN', 'fewer than 2 clean pairs'
    said = 'G-buffer GPU %+.2f ms (%+.2f to %+.2f), loop %s ms' % (b['mean'], b['dn'], b['up'], ng.f(r['mean']))
    if b['mean'] <= -GPU_USEFUL and b['up'] < 0:
        return 'GO', said
    return ('NO-GO' if b['dn'] > -GPU_USEFUL else 'OPEN'), said


def net_gain(g, judge):
    q = {'gbuffer': 'gb', 'interval': 'ft', 'cost': 'ft'}.get(judge, 'rt')
    x, name = g[q], {'gb': 'G-buffer GPU', 'ft': 'interval', 'rt': 'loop'}[q]
    if x['up'] is None:
        return 'OPEN', 'fewer than 2 clean pairs'
    said = '%s %+.3f ms (%+.3f to %+.3f, %d pairs)' % (name, x['mean'], x['dn'], x['up'], x['n'])
    if judge == 'cost':
        r = g['gpu']
        return 'COST', said + (', DCS GPU rough %+.2f (%+.2f to %+.2f)' % (r['mean'], r['dn'], r['up']) if r['up'] is not None else '')
    if judge == 'interval':   # the GPU's own time stands beside the interval that decides
        said += ''.join(', %s %+.2f (%+.2f to %+.2f)' % (n, g[k]['mean'], g[k]['dn'], g[k]['up']) for k, n in (('gpu', 'DCS GPU rough'), ('gb', 'G-buffer GPU')) if g[k]['up'] is not None)
    worse = ['%s proven worse by at least %.2f ms' % (n, g[k]['dn']) for k, n in (('ft', 'interval'), ('p95', 'slow end p95')) if g[k]['dn'] is not None and g[k]['dn'] > 0]
    if worse:
        return 'NO-GO', said + '; ' + ', '.join(worse)
    if x['up'] < 0:
        return 'GO', said
    if x['dn'] >= 0:
        return 'NO-GO', said
    need = int(x['n'] * ((x['up'] - x['mean']) / x['mean']) ** 2) + 1 if x['mean'] < 0 else None
    return 'OPEN', said + ('; about %d pairs would settle a saving of this size' % need if need else '; no saving seen')


def read_lever(arm, tl, tm, mk, lv, error=None):
    name, start = lv['name'], {k.replace('/', '.'): str(v) for k, v in (lv.get('at') or lv['off']).items()}
    ev = [(t, l) for t, l in tl if 'empty items ' in l]
    rn, es = ng.runs(ev), 'D3D/EmptyItemSkip'
    changes = [(t, KEY.findall(m.group(1))) for t, l in tl for m in [CHANGED.search(l)] if m]
    rows, blocks = {}, []
    for lab, w, s, e, m in rb.block_windows(mk, r'^%s \d+ (?P<w>on|off)$' % re.escape(name), ng.SETTLE):
        now = dict(start)
        for t, c in changes:
            if t <= s:
                now.update({k: v for k, _, v in c if k in now})
        want = {k.replace('/', '.'): str(v) for k, v in lv[w].items()}
        why = ['%s is %s, wanted %s' % (k, now[k], v) for k, v in want.items() if not same(now[k], v)]
        count = not why
        if es in lv[w]:
            s, x = ng.es_window(ev, rn, 'on' if str(lv[w][es]) == '1' else 'off', s, e)
            why += x
            k = ng.state(ev, ng.LEVER, s)
            count = count and (not x or (str(lv[w][es]) == '1' and bool(k) and k.group(1) != 'off'))   # on without a list in use counts for the lost frames
        if count and not ng.outside(arm, tm, s, e, m):
            blocks.append((w == 'on', s, e))
        if str(lv[w].get('D3D/ComputeCull', '0')) in '23':
            c = [float(x.group(2)) for t, l in tl if s < t <= e for x in [CULL.search(l)] if x and t - ng.S(float(x.group(1))) >= s]
            if len(c) < 2 or min(c) <= 0:
                why.append('the cull replaced %s draws a frame' % ('/'.join('%.0f' % x for x in c) or 'no'))
        if str(lv[w].get('D3D/ComputeCullFocus', '0')) == '1':   # without it the block says nothing about the lever
            c = [float(x.group(2)) for t, l in tl if s < t <= e for x in [FCULL.search(l)] if x and t - ng.S(float(x.group(1))) >= s]
            if len(c) < 2 or min(c) <= 0:
                why.append('the focus cull replaced %s draws a frame' % ('/'.join('%.0f' % x for x in c) or 'no'))
        why += list(rb2.dirty(tm, s, e, arm, m))
        b = [(int(x.group(2)), float(x.group(3))) for t, l in tl if s <= t <= e for x in [GB.search(l)] if x and int(x.group(2)) and t - ng.S(float(x.group(1))) >= s]
        if lv.get('judge') == 'gbuffer' and sum(n for n, _ in b) < 100:
            why.append('%d timed frames' % sum(n for n, _ in b))
        p = [x for x in cc.perf_lines(tm, s + ng.S(2), e) if x['ft']]
        rt, _ = rb2.rt_in(tm, s, e)
        if len(p) < 3 or rt is None:
            why.append('%d perf lines, loop %s' % (len(p), rt))
        g = [x['dcs'] * 10.0 / x['fps'] for x in rb2.perf_in(tm, s + ng.S(2), e) if x['dcs'] is not None and x['fps']]
        k = int(lab.split()[-2])
        rows[k] = dict(k=k, w=w, p95=statistics.fmean(x['p95'] for x in p) if p else None, rt=rt, ft=statistics.fmean(x['ft'] for x in p) if p else None, gpu=statistics.fmean(g) if g else None, gb=sum(n * v for n, v in b) / sum(n for n, _ in b) if b else None, why=why)
    pairs = []
    for k in range(1, len(rows) + 1, 2):
        a, b = rows.get(k), rows.get(k + 1)
        if a and b and a['w'] != b['w']:
            on, off = (a, b) if a['w'] == 'on' else (b, a)
            ok = not on['why'] and not off['why']
            d = {q: on[q] - off[q] if ok and on[q] is not None and off[q] is not None else None for q in QS}
            pairs.append(dict(pair=(k + 1) // 2, clean=ok, why='; '.join('block %d: %s' % (r['k'], ', '.join(r['why'])) for r in (a, b) if r['why']), **d))
    g = dict(name=name, lost=cc.lost_frames(tm, blocks), cap=cc.at_cap(tm, [(s, e) for on, s, e in blocks if not on]), pairs=pairs, **{q: ng.stats([p[q] for p in pairs]) for q in QS})
    i = next((i for i, (_, lab) in enumerate(mk) if lab == name + ' start'), None)
    bad = []
    if i is not None:
        t1 = next((t for t, lab in mk[i + 1:] if lab.endswith(' start') or lab == 'end'), mk[-1][0])
        bad = [l[:200] for t, l in tl if mk[i][0] <= t <= t1 and (KILL.search(l) or ng.FAULT.search(l))]
    g['faults'] = bad
    gpu = lv.get('judge') == 'gbuffer'
    g['verdict'], g['why'] = ('NO-GO', bad[0]) if bad else net_gain(g, lv.get('judge')) if lv.get('rule') == 'net' else ng.gate(*(gpu_gain(g) if gpu else ng.gain(g)), g, loop_only=not gpu)
    if error and g['verdict'] == 'GO':
        g['verdict'], g['why'] = 'OPEN', 'the rig says: %s; %s' % (error, g['why'])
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
        r['error'] = rb.run_json(arm).get('error')
        r['levers'] = [read_lever(arm, tl, tm, mk, lv, r['error']) for lv in plan]
        r['verdict'] = '; '.join('%s %s' % (g['name'], g['verdict']) for g in r['levers']) + ('; the rig says: %s' % r['error'] if r['error'] else '')
        o += ['ON minus OFF, ms a frame (lower, upper: one-sided 95 %). The picture is not judged here.', '', *(['The rig says: %s' % r['error'], ''] if r['error'] else []),
              '| lever | verdict | clean pairs | loop | interval | DCS GPU, rough | G-buffer GPU | slow 2 s windows |', '|---|---|---|---|---|---|---|---|']
        q = lambda s: '%s (%s, %s)' % (ng.f(s['mean']), ng.f(s['dn']), ng.f(s['up']))  # noqa: E731
        o += ['| %s | %s: %s | %d of %d | %s | %s | %s | %s | %s%s |' % (g['name'], g['verdict'], g['why'], g['rt']['n'], len(g['pairs']), q(g['rt']), q(g['ft']), q(g['gpu']), q(g['gb']), g['lost']['text'], '; ' + g['cap'] if g['cap'] else '') for g in r['levers']]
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
