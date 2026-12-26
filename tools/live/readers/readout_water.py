"""readout_water.py (2026-12-23, written before any flight): [Water] SkipHiddenWater 3 against 0 where the GPU limits and no water is in view (fly-r12-water.ps1), EmptyItemSkip on in both.
  py -3 -I readout_water.py --run <round or arm folder>      writes readout-water.md / .json there; exit 0 with any verdict
16 blocks 0 3 3 0 ..., 8 pairs. Each block: 20 s without a probe (frame interval, slow end p95, render-thread loop: readout_levers.py), then the engine's GPU map for 5 s (DCS's G-buffer passes and
its water passes: shore waves and mask, refraction, rivers, sea). All 3 minus 0, ms a frame, minus = 3 is better; bounds one-sided over the pairs: 97.5 % for the interval and the account (two chances, 5 % together), 95 % for the rest.
GO     the interval's upper bound is below 0, OR that of the account = G-buffer + water passes (GPU) + loop (what it costs the render thread), pair by pair.
NO-GO  no GO, and the interval's or the account's lower bound is at or above 0; or the slow end is proven worse
OPEN   else, with the pairs that would settle a gain of the size seen
INVALID fewer than 6 clean pairs. A pair counts only when: the keys stood; with 3 every view was skipped in 40 % of its frames or more and none was drawn as DCS does, with 0 none was skipped;
       EmptyItemSkip left items out and was not stopped; the GPU limited in 7 of 10 perf lines; both maps are there.
--no-map (fly-r12-water.ps1 -NoMap, 2026-12-23): the start made no map; the interval alone decides, one chance, so 95 %. Its pairs on this ramp scatter by sd 0.151 ms (round 20261222-0455).
A wave pass the map does not name is under 0.02 ms: with 3 it counts as 0.02, with 0 as nothing, so against the lever. The picture is not judged."""
import argparse
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early_water as ew  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_levers as rl  # noqa: E402
import readout_nightgains as ng  # noqa: E402

LEVER = dict(name='water', off={'Water/SkipHiddenWater': '0'}, on={'Water/SkipHiddenWater': '3'}, at={'Water/SkipHiddenWater': '3'}, rule='net', judge='interval')
ROW = re.compile(r'\s(GBufferPassData|SeaPassData|RiversPassData|RefractionPassData)\s+([\d.]+)(?:\s+[\d.]+){5}\s*$')
WAVE = re.compile(r'#\d+\s+([\d.]+) ms: .*addWaveMaskPass')
FRAMES = re.compile(r'gpu passes: (\d+) frames read')
NEED = 6
WIDER = {6: 2.571 / 2.015, 7: 2.447 / 1.943, 8: 2.365 / 1.895}   # t at 97.5 % over t at 95 %, by pairs


def gpu_map(ls, on):
    """The lines of one block's map -> (G-buffer ms, water ms) or None."""
    k = {}
    for l in ls:
        m = ROW.search(l)
        if m and m[1] not in k:
            k[m[1]] = float(m[2])
    n = [int(m[1]) for l in ls for m in [FRAMES.search(l)] if m]
    if 'GBufferPassData' not in k or not n or n[0] < 60:
        return None
    w = [float(m[1]) for l in ls for m in [WAVE.search(l)] if m][:4]
    return k['GBufferPassData'], sum(v for n, v in k.items() if n != 'GBufferPassData') + sum(w) + (0.02 * (4 - len(w)) if on else 0)


def state(tl, s, e, on):
    why = []
    w = [ew.views(l) for t, l in tl if s <= t <= e and 'water skip: per view' in l]
    if on:
        share, stock = ew.skipping(w[0], w[-1]) if len(w) > 1 else (None, None)
        if share is None or share < .4 or stock:
            why.append('water passes skipped in %s of the frames, drawn as DCS does in %s' % ('n/a' if share is None else '%.0f %%' % (100 * share), stock))
    elif len(w) > 1 and any(b[1] > a[1] for a, b in zip(w[0].values(), w[-1].values())):
        why.append('water passes skipped with 0')
    lim = [m[1] for t, l in tl if s <= t <= e for m in [re.search(r' perf: fps=.*?verdict=(\w+)', l)] if m]
    if not lim or lim.count('GPU') < .7 * len(lim):
        why.append('the GPU limits in %d of %d perf lines' % (lim.count('GPU'), len(lim)))
    if not [1 for a, b, _, left, _ in ng.runs([(t, l) for t, l in tl if 'empty items ' in l]) if a < e and b > s]:
        why.append('EmptyItemSkip left nothing out')
    return why


def judge(g, pairs, nomap=False):
    n = len(pairs)
    q = {k: ng.stats([p[k] for p in pairs]) for k in ('ft', 'p95', 'rt', 'gb', 'water', 'account')}
    if g['faults']:
        return 'NO-GO', g['faults'][0], q
    if n < NEED:
        return 'INVALID', '%d clean pairs, %d needed' % (n, NEED), q
    dec = ('ft',) if nomap else ('ft', 'account')
    for k in () if nomap else dec:
        m = q[k]['mean']
        q[k].update(up=m + (q[k]['up'] - m) * WIDER.get(n, 1.25), dn=m - (m - q[k]['dn']) * WIDER.get(n, 1.25))
    s = lambda k, name: '%s %+.3f (%+.3f to %+.3f)' % (name, q[k]['mean'], q[k]['dn'], q[k]['up'])  # noqa: E731
    said = '; '.join(s(k, x) for k, x in (('ft', 'interval'), ('account', 'account'), ('gb', 'G-buffer GPU'), ('water', 'water passes GPU'), ('rt', 'loop')) if not nomap or k in ('ft', 'rt')) + ' ms, %d pairs' % n
    if q['p95']['dn'] > 0:
        return 'NO-GO', said + '; slow end p95 proven worse by at least %.2f ms' % q['p95']['dn'], q
    if any(q[k]['up'] < 0 for k in dec):
        return 'GO', said, q
    if any(q[k]['dn'] >= 0 for k in dec):
        return 'NO-GO', said, q
    need = [int(n * ((q[k]['up'] - q[k]['mean']) / q[k]['mean']) ** 2) + 1 for k in dec if q[k]['mean'] < 0]
    return 'OPEN', said + ('; about %d pairs would settle a gain of this size' % min(need) if need else '; no gain seen'), q


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--no-map', action='store_true')
    a = ap.parse_args()
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'water_*', 'marks.tsv'))]
    r, o = dict(verdict='NO DATA'), ['# Skip hidden water, 3 minus 0', '']
    if arms:
        arm = max(arms, key=os.path.getmtime)
        tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
        g = rl.read_lever(arm, tl, [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l], mk, LEVER)
        maps, bad = {}, {}
        for i, (t, lab) in enumerate(mk):
            m = re.match(r'water (\d+) (on|off)$', lab)
            if m and i + 1 < len(mk):
                bad[int(m[1])] = state(tl, t + ng.S(ng.SETTLE), mk[i + 1][0], m[2] == 'on')
            m = re.match(r'map (\d+) (on|off)$', lab)
            if m:
                e = mk[i + 1][0] if i + 1 < len(mk) else tl[-1][0]
                maps[int(m[1])] = gpu_map([l for x, l in tl if t <= x <= e], m[2] == 'on')
        good, rows = [], []
        for p in g['pairs']:
            k = 2 * p['pair']
            why = [p['why']] if p['why'] else []
            why += ['block %d: %s' % (b, x) for b in (k - 1, k) for x in bad.get(b, ['no block']) + ([] if a.no_map or maps.get(b) else ['no GPU map'])]
            if not why and p['ft'] is not None and p['rt'] is not None and p['p95'] is not None:
                x, y = (((0, 0), (0, 0)) if a.no_map else (maps[k - 1], maps[k]))
                on, off = (x, y) if p['pair'] % 2 == 0 else (y, x)   # 0 3 3 0: the odd pairs begin with 0
                p = dict(p, gb=on[0] - off[0], water=on[1] - off[1])
                p['account'] = p['gb'] + p['water'] + p['rt']
                good.append(p)
            elif not why:
                why = ['no loop or no frame time']
            rows.append('| %d | %s | %s |' % (p['pair'], '; '.join(why) or 'clean', ' / '.join('%+.3f' % p[q] for q in ('ft', 'account', 'gb', 'water', 'rt')) if not why else '-'))
        v, why, q = judge(g, good, a.no_map)
        err = rb.run_json(arm).get('error')
        r = dict(verdict='water %s: %s%s' % (v, why, '; the rig says: %s' % err if err else ''), stats=q, pairs=good)
        o += [r['verdict'], '', '| pair | counts | interval / account / G-buffer / water passes / loop |', '|---|---|---|'] + rows
    for n, x in (('json', json.dumps(r, indent=1, default=str)), ('md', '\n'.join(o) + '\n')):
        with open(os.path.join(a.run, 'readout-water.' + n), 'w', encoding='utf-8') as fh:
            fh.write(x)
    print('\n'.join(o))
    print('VERDICT ' + r['verdict'])
    return 0


if __name__ == '__main__':
    sys.exit(main())
