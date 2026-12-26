"""Read-out of fly-r12-visor79.ps1 (GitHub #79). Rules, written before any flight:
 A. The tint alone (DCS's four views, no OFXR in it): light passed in each view = HDR after / before the overlays. DCS is at
    fault when with the visor down two views' level differs by more than 0.02, or a view's darkened part spreads by more than
    0.05 over its middle, while the reference start without Quad Views does not. Turning: the same, each traced frame.
 B. Frame generation: a middle frame's part outside the range of its two neighbours (searched +-SEARCH px), in codes, mean over
    the window's area and over the rest, and the largest step of its row / column profile. Ghost: old engine, tint on, 2X more
    than 1.5 times the larger of its tint-off 2X and tint-on native bursts, and the fixed engine within 1.2 times of them.
 py -3 -I read_visor79.py --run <round folder> | --selftest"""
import argparse, glob, json, os, re, sys
H = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [H, os.path.dirname(H)]
import numpy as np
import v79  # noqa: E402
SEARCH = 24


def around(x, r, f):
    """min / max over +-r pixels, on the half-size picture."""
    for ax in (0, 1):
        x = f([np.roll(x, s, ax) for s in range(-r, r + 1, 2)], axis=0)
    return x


def outside(p, g, n):
    p, g, n = (x.mean(-1)[::2, ::2] for x in (p, g, n))
    r = SEARCH // 2
    lo, hi = around(np.minimum(p, n), r, np.min), around(np.maximum(p, n), r, np.max)
    e = np.maximum(np.maximum(lo - g, g - hi), 0)
    return e[r:-r, r:-r]


def burst(frames):
    rows = []
    for i in range(1, len(frames) - 1):
        for eye in range(2):
            if len({frames[j][1][eye].shape for j in (i - 1, i, i + 1)}) > 1: continue   # round 20261224-0422: the burst began while 2X took over from Native, whose window has other pixels
            e = outside(*(frames[j][1][eye] for j in (i - 1, i, i + 1)))
            h, w = e.shape
            c = e[h // 5:4 * h // 5, w // 5:4 * w // 5]
            step = max(np.abs(np.diff(e.mean(a))).max() for a in (0, 1))
            rows.append((float(c.mean()), float((e.sum() - c.sum()) / max(e.size - c.size, 1)), float(step)))
    if not rows: return None
    r = np.array(rows)
    return dict(frames=len(frames), inside_p90=round(float(np.percentile(r[:, 0], 90)), 3), rest_p90=round(float(np.percentile(r[:, 1], 90)), 3),
                step_p90=round(float(np.percentile(r[:, 2], 90)), 3))


def verdict(out):
    """The rules above, and for the AH-64D: no overlay found, symbols exported, 2X within 1.5 of Native."""
    arm = {n: next((v for k, v in out.items() if f'_{n}_' in k), None) for n in ('old', 'new', 'stereo', 'ah64')}
    def b(n, tag):
        x = next((v for k, v in (arm[n] or {}).get('bursts', {}).items() if k.endswith('_' + tag)), None)
        return x and x['inside_p90']
    text = []
    v = {n: [b(n, t) for t in ('on_2x', 'off_2x', 'on_native')] for n in ('old', 'new')}
    if any(x is None for n in v for x in v[n]): head = 'NO DATA: bursts missing in the old or the new start'
    else:
        lim = {n: max(v[n][1], v[n][2], 0.05) for n in v}
        text.append(f"2X with the visor down against the larger of its references: old {v['old'][0]:.2f} / {lim['old']:.2f}, new {v['new'][0]:.2f} / {lim['new']:.2f} codes")
        if v['old'][0] <= 1.5 * lim['old']: head = 'NOT RESOLVED: the old engine shows no ghost'
        elif v['new'][0] > 1.2 * lim['new']: head = 'NO-GO: the fixed engine still shows a ghost'
        else: head = 'GO: the ghost is there with the old engine and gone with the fixed one'
    def tint(n):   # (largest difference between views, largest spread inside a view) with the visor down
        t = [fr for s in (arm[n] or {}).get('traces', [])[-2:] for fr in s['frames'].values() if fr]
        lv = [[x['level'] for x in fr.values() if x['level'] is not None] for fr in t]
        sp = [x['spread'] for fr in t for x in fr.values() if x['spread'] is not None]
        return (max(max(l) - min(l) for l in lv if l), max(sp)) if any(lv) and sp else None
    q, st = [x for x in map(tint, ('old', 'new')) if x], tint('stereo')
    if q:
        d, s = max(x[0] for x in q), max(x[1] for x in q)
        bad = d > 0.02 or s > 0.05 and not (st and st[1] > 0.05)
        text.append(f"the tint alone {'DIFFERS' if bad else 'is even'} in DCS's views (between {d:.3f}, inside {s:.3f}{f', without Quad Views {st[1]:.3f}' if st else ''})")
    else: text.append('no trace of the tint alone')
    if arm['ah64']:
        x, n = b('ah64', 'hel_2x'), b('ah64', 'hel_native')
        ok = x is not None and n is not None and x <= 1.5 * max(n, 0.05) and arm['ah64']['present'] > 0 and arm['ah64']['overlay'][1:] == [0]
        text.append(f"AH-64D symbols {'as ever' if ok else 'NOT PROVEN'} (2X {x}, Native {n}, overlays found {arm['ah64']['overlay'][1:]})")
        if not ok and head.startswith('GO'): head = 'NOT RESOLVED: ' + head[4:]
    return '; '.join([head] + text)


def selftest():
    rng = np.random.default_rng(1)
    s = np.repeat(np.repeat(rng.uniform(40, 200, (60, 90)), 8, 0), 8, 1)[..., None].repeat(3, 2).astype(np.float32)
    at = lambda k: np.roll(s, 6 * k, 1)
    clean = [(k, [at(k) * .37] * 2) for k in range(6)]
    ghost = [(k, [(at(k) * (1 if k % 2 else .37) - (at(k - 1) * .63 if k % 2 else 0)).clip(0, 255)] * 2) for k in range(6)]
    a, b = burst(clean), burst(ghost)
    assert a['inside_p90'] < 0.01 and b['inside_p90'] > 3, (a, b)
    B = lambda **k: {f'cap{i:02}_{t}': dict(inside_p90=x) for i, (t, x) in enumerate(k.items())}
    T = lambda l2: [dict(session='s', frames={'1': {'0': dict(level=.372, spread=.001), '2': dict(level=l2, spread=.001)}})]
    mk = lambda new, l2, found: {'visor79_old_x': dict(bursts=B(on_2x=9., off_2x=.2, on_native=.1), traces=T(l2)), 'visor79_new_x': dict(bursts=B(on_2x=new, off_2x=.2, on_native=.1), traces=T(l2)),
                                 'visor79_ah64_x': dict(bursts=B(hel_2x=.2, hel_native=.2), traces=[], overlay=[found, found], present=9)}
    assert verdict(mk(.2, .372, 0)).startswith('GO') and 'is even' in verdict(mk(.2, .372, 0)) and verdict(mk(5., .372, 0)).startswith('NO-GO')
    assert 'DIFFERS' in verdict(mk(.2, .5, 0)) and verdict(mk(.2, .372, 1)).startswith('NOT RESOLVED') and verdict({}).startswith('NO DATA')
    print('selftest ok', a, b)
    return 0


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--run'); ap.add_argument('--selftest', action='store_true'); a = ap.parse_args()
    if a.selftest: return selftest()
    out = {}
    for arm in sorted({os.path.dirname(p) for p in glob.glob(os.path.join(a.run, '**', 'DcsQvCull.log'), recursive=True)
                       if os.path.basename(os.path.dirname(p)) not in ('early', 'live-logs')}):
        o = out[os.path.basename(arm)] = dict(traces=[], bursts={})
        for d, fr in v79.sessions(arm):
            o['traces'].append(dict(session=os.path.basename(d), frames={str(f): {str(v): v79.tint(k) for v, x in sorted(vs.items()) for k in [v79.passed(x)] if k is not None}
                                                                        for f, vs in sorted(fr.items())}))
        for c in sorted(glob.glob(os.path.join(arm, 'tap', 'cap*'))):
            if os.path.isdir(c): o['bursts'][os.path.basename(c)] = burst(v79.capture(c))
        log = open(os.path.join(arm, 'DcsQvCull.log'), encoding='utf-8', errors='replace').read()
        o['overlay'] = [int(x) for x in (re.findall(r'scene overlays \(#79\): searches (\d+), found (\d+)', log) or [()])[-1]]
        o['present'] = max([int(x) for x in re.findall(r'symbology: \d+ commits, views present (\d+)', log)] or [0])
    res = dict(verdict=verdict(out), arms=out)
    json.dump(res, open(os.path.join(a.run, 'readout-visor79.json'), 'w', encoding='utf-8'), indent=1); print(json.dumps(res, indent=1))
    return 4 if res['verdict'].startswith('NO DATA') else 0


if __name__ == '__main__':
    sys.exit(main())
