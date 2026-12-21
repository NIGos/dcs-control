"""readout_prepq22_w6.py: queue Q22 / W-6, the GPU cost of DCS's empty indirect draws (2026-12-13, prep/q22; written
before any flight, rule fixed here).

  py -3 -I readout_prepq22_w6.py --run <round or arm folder> [--out <dir>]
  py -3 -I readout_prepq22_w6.py --selftest

What is flown (fly-prep-q22w6.ps1): one start, heavy_germany_f4.miz, FG off and DLSS 5 off, HoldPose, [Governor]
Enabled 0, [D3D] BillboardVbSpread 0 and BillboardPack 0 (they own the indirect draw slot, gap_ablate.h), [GapDev]
Enable 1 in the developer ini and this plan dropped next to it in F1 and again in F2 (gap_run.h):
  out <arm>\\w6-<scene>  /  frames 300 settle 60 rounds 12  /  w2 4  /  run  /  done <arm>\\w6-<scene>\\done.txt
The W2 step ('W2 empty-indirect', spec e:1) does not issue, in its ON blocks, the DrawIndexedInstancedIndirect calls
inside passes whose InstanceCount read 0 in the last read-back frame. The picture can be wrong on purpose ('wrong'
counts the culls whose count was not 0 in that frame), so a GO here is a CEILING for a product skip, not a product.

Inputs per scene folder: blocks.csv (run,block,round,step,name,on,kind,occ,n,ms_mean,...) and w2.csv
(run,kind,kind_name,sampled_frames,draws_per_frame,empty_per_frame,empty_share,culled,wrong), as gap_run.h writes them.

Endpoint: per round, the ON block of the W2 step minus the mean of its OFF neighbours (same run), on kind -2 (passes
span: the GPU ms from the first pass's start to the last pass's end, per frame). REPORT: kind -1 (frame period) and
the per-kind rows (cascade passes) the same way.

Rule (pre-registered; per scene, F1 and F2, then the verdict of the item):
  INVALID   the scene folder lacks blocks.csv / w2.csv, fewer than 8 rounds with an ON block and both OFF neighbours,
            culled == 0 (the step never engaged), wrong / culled >= 1 %, or the ON blocks' kind -3 (draws not issued per
            frame) has mean 0.
  GO        mean delta <= -0.30 ms AND one-sided 95 % upper bound < -0.15 ms        (a ceiling worth a product proof)
  NO-GO     one-sided 95 % lower bound > -0.15 ms                                   (empty draws cost < 0.15 ms of GPU:
                                                                                     W-6 closed with evidence)
  NOT RESOLVED otherwise.
  Item: GO if any valid scene is GO; NO-GO if every scene is valid and NO-GO; INVALID if no scene is valid; else
  NOT RESOLVED. Bounds use Student's t, one-sided 95 %, df = n - 1.

Writes <out>\\readout-prepq22-w6.md / .json. Exit 0 for any verdict, 2 for bad arguments. Read only; standard library.
"""
import argparse
import csv
import json
import math
import os
import statistics
import sys
import tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812, 11: 1.796,
       12: 1.782, 13: 1.771, 14: 1.761, 15: 1.753, 16: 1.746, 17: 1.740, 18: 1.734, 19: 1.729, 20: 1.725}
STEP = 'W2 empty-indirect'
GO_MEAN, EDGE, MIN_ROUNDS, WRONG_MAX = -0.30, -0.15, 8, 0.01


def t95(df):
    return T95.get(df, 1.645 if df > 20 else float('nan'))


def load_blocks(path):
    blocks = {}
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            key = (int(r['run']), int(r['block']))
            b = blocks.setdefault(key, {'name': r['name'], 'round': int(r['round']), 'on': r['on'] == '1', 'k': {}})
            kind, occ = int(r['kind']), int(r['occ'])
            if occ == -1:
                b['k'][kind] = float(r['ms_mean'])
    return blocks


def deltas(blocks, kind):
    """One delta per ON block of STEP with an OFF neighbour on both sides (same run): ON - mean(OFF before, OFF after)."""
    out = []
    for (run, bi), b in sorted(blocks.items()):
        if not b['on'] or b['name'] != STEP or kind not in b['k']:
            continue
        prev, nxt = blocks.get((run, bi - 1)), blocks.get((run, bi + 1))
        if not prev or not nxt or prev['on'] or nxt['on'] or kind not in prev['k'] or kind not in nxt['k']:
            continue
        out.append(b['k'][kind] - 0.5 * (prev['k'][kind] + nxt['k'][kind]))
    return out


def stats(v):
    n = len(v)
    if n < 2:
        return {'n': n, 'mean': v[0] if v else float('nan'), 'sd': float('nan'), 'lower': float('nan'), 'upper': float('nan')}
    m, sd = statistics.mean(v), statistics.stdev(v)
    h = t95(n - 1) * sd / math.sqrt(n)
    return {'n': n, 'mean': m, 'sd': sd, 'lower': m - h, 'upper': m + h}


def load_w2(path):
    culled = wrong = 0
    rows = []
    with open(path, encoding='utf-8', errors='replace', newline='') as f:
        for r in csv.DictReader(f):
            culled += int(r['culled'])
            wrong += int(r['wrong'])
            rows.append(r)
    return culled, wrong, rows


def judge_scene(folder):
    res = {'folder': folder, 'why': []}
    bp, wp = os.path.join(folder, 'blocks.csv'), os.path.join(folder, 'w2.csv')
    if not os.path.isfile(bp) or not os.path.isfile(wp):
        res.update(verdict='INVALID', why=['blocks.csv or w2.csv missing'])
        return res
    blocks = load_blocks(bp)
    span = stats(deltas(blocks, -2))
    res['span'] = span
    res['period'] = stats(deltas(blocks, -1))
    kinds = sorted({k for b in blocks.values() for k in b['k'] if k >= 0})
    res['kinds'] = {str(k): stats(deltas(blocks, k)) for k in kinds}
    skips = [b['k'].get(-3, 0.0) for b in blocks.values() if b['on'] and b['name'] == STEP]
    res['skips_per_frame'] = statistics.mean(skips) if skips else 0.0
    culled, wrong, rows = load_w2(wp)
    res['culled'], res['wrong'] = culled, wrong
    res['w2_rows'] = [{k: r[k] for k in ('kind', 'kind_name', 'draws_per_frame', 'empty_per_frame', 'empty_share')} for r in rows]
    if span['n'] < MIN_ROUNDS:
        res['why'].append(f'{span["n"]} rounds < {MIN_ROUNDS}')
    if culled == 0:
        res['why'].append('culled 0 (the step never engaged)')
    elif wrong / culled >= WRONG_MAX:
        res['why'].append(f'wrong / culled {wrong / culled:.3%} >= 1 %')
    if res['skips_per_frame'] <= 0:
        res['why'].append('ON blocks: 0 draws not issued per frame')
    if res['why']:
        res['verdict'] = 'INVALID'
    elif span['mean'] <= GO_MEAN and span['upper'] < EDGE:
        res['verdict'] = 'GO'
    elif span['lower'] > EDGE:
        res['verdict'] = 'NO-GO'
    else:
        res['verdict'] = 'NOT RESOLVED'
    return res


def judge_item(scenes):
    v = [s['verdict'] for s in scenes]
    if not v or all(x == 'INVALID' for x in v):
        return 'INVALID'
    if 'GO' in v:
        return 'GO'
    if all(x == 'NO-GO' for x in v):
        return 'NO-GO'
    return 'NOT RESOLVED'


def find_scenes(run):
    found = []
    for root, dirs, files in os.walk(run):
        if os.path.basename(root).startswith('w6-') and ('blocks.csv' in files or 'done.txt' in files):
            found.append(root)
    for name in ('w6-f1', 'w6-f2'):   # a scene never written still counts (INVALID)
        if not any(os.path.basename(f) == name for f in found):
            found.append(os.path.join(run, name))
    return sorted(set(found))


def fmt(s):
    return f"n {s['n']}, mean {s['mean']:+.3f} ms, sd {s['sd']:.3f}, 95 % one-sided [{s['lower']:+.3f}, {s['upper']:+.3f}]"


def write(out, scenes, item):
    md = ['# Q22 / W-6 readout (readout_prepq22_w6.py)', '', f'**Item: {item}** (GO is a ceiling, not a product)', '']
    for s in scenes:
        md += [f"## {os.path.basename(s['folder'])}: {s['verdict']}", '']
        if s.get('why'):
            md.append('why: ' + '; '.join(s['why']))
        if 'span' in s:
            md += [f"- passes span ON - OFF: {fmt(s['span'])}", f"- frame period ON - OFF (REPORT): {fmt(s['period'])}",
                   f"- culled {s['culled']}, wrong {s['wrong']}, draws not issued per ON frame {s['skips_per_frame']:.1f}"]
            for k, st in s['kinds'].items():
                if st['n'] and abs(st['mean']) >= 0.03:
                    md.append(f'- kind {k} (REPORT): {fmt(st)}')
            for r in s['w2_rows']:
                md.append(f"- w2 kind {r['kind']} {r['kind_name']}: draws {r['draws_per_frame']}/f, empty {r['empty_per_frame']}/f ({r['empty_share']})")
        md.append('')
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'readout-prepq22-w6.md'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(md) + '\n')
    with open(os.path.join(out, 'readout-prepq22-w6.json'), 'w', encoding='utf-8') as f:
        json.dump({'item': item, 'scenes': scenes}, f, indent=1, default=str)
    print('\n'.join(md))


def selftest():
    import random
    rnd = random.Random(7)

    def make(folder, effect, culled=500, wrong=1, rounds=12, sd=0.05):
        os.makedirs(folder, exist_ok=True)
        with open(os.path.join(folder, 'blocks.csv'), 'w', newline='') as f:
            w = csv.writer(f)
            w.writerow('run,block,round,step,name,on,kind,occ,n,ms_mean,ms_sd,stat_n,ia,vs,cprims,ps,samples'.split(','))
            b = 0
            for r in range(rounds):
                for on in (0, 1):
                    span = 18.0 + rnd.gauss(0, sd) + (effect if on else 0)
                    for kind, ms in ((-1, 22.0 + rnd.gauss(0, sd)), (-2, span), (-3, 40.0 if on else 0.0), (5, 2.5 + (effect if on else 0))):
                        w.writerow([1, b, r, 0, STEP, on, kind, -1, 240, f'{ms:.5f}', 0.1, 0, 0, 0, 0, 0, 0])
                    b += 1
            for kind, ms in ((-1, 22.0), (-2, 18.0), (-3, 0.0), (5, 2.5)):
                w.writerow([1, b, rounds, 0, STEP, 0, kind, -1, 240, ms, 0.1, 0, 0, 0, 0, 0, 0])
        with open(os.path.join(folder, 'w2.csv'), 'w', newline='') as f:
            f.write('run,kind,kind_name,sampled_frames,draws_per_frame,empty_per_frame,empty_share,culled,wrong\n')
            f.write(f'1,5,"CascadeShadowPass0",900,120.0,100.0,0.83,{culled},{wrong}\n')

    ok = True
    with tempfile.TemporaryDirectory() as d:
        cases = [('go', -0.5, {}, 'GO'), ('nogo', 0.0, {}, 'NO-GO'), ('nr', -0.2, {'sd': 0.02}, 'NOT RESOLVED'),
                 ('inert', -0.5, {'culled': 0}, 'INVALID'), ('wrong', -0.5, {'culled': 100, 'wrong': 5}, 'INVALID'),
                 ('short', -0.5, {'rounds': 5}, 'INVALID')]
        for name, eff, kw, want in cases:
            make(os.path.join(d, name, 'w6-f1'), eff, **kw)
            got = judge_scene(os.path.join(d, name, 'w6-f1'))['verdict']
            print(f'selftest {name}: {got} (want {want})')
            ok &= got == want
        ok &= judge_item([{'verdict': 'NO-GO'}, {'verdict': 'INVALID'}]) == 'NOT RESOLVED'
        ok &= judge_item([{'verdict': 'NO-GO'}, {'verdict': 'NO-GO'}]) == 'NO-GO'
        ok &= judge_item([{'verdict': 'GO'}, {'verdict': 'INVALID'}]) == 'GO'
        ok &= judge_item([{'verdict': 'INVALID'}]) == 'INVALID'
        missing = judge_scene(os.path.join(d, 'none', 'w6-f2'))['verdict'] == 'INVALID'
        ok &= missing
    print('selftest', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run')
    ap.add_argument('--out')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if not a.run or not os.path.isdir(a.run):
        print('--run <folder> needed', file=sys.stderr)
        return 2
    scenes = [judge_scene(f) for f in find_scenes(a.run)]
    write(a.out or a.run, scenes, judge_item(scenes))
    return 0


if __name__ == '__main__':
    sys.exit(main())
