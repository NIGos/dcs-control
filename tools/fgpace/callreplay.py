# callreplay: DCS's own frame-call timings from an OFXR flight log, replayed through OFXR's free cadence planner
# (callreplay.cpp, the real xrfg/free_cadence.hpp) - the check behind patch 0219 (round 2026-12-10 10:40, arms
# a2slots_a2_{c1,b1,b2,c2}: free cadence on locked DCS at 3X, 30 frames a second where adaptive cadence's 2X gave 45).
#
# Usage:
#   py -I callreplay.py --build <out dir> <include dir before 0219> <include dir with 0219>
#        builds callreplay_cur.exe and callreplay_fix.exe (scripts/msvc.cmd cl).
#   py -I callreplay.py --calibrate <label=flight log> ...
#        the release lead (told time less xrEndFrame's return, both arms), the layer's floor in xrEndFrame, and the
#        bound on S (display_now - now) that no late frame leaves.
#   py -I callreplay.py <out dir with the exes> <out.json> <C label=flight log> ... [--b=<label=flight log> ...]
#        [--s=MS] [--rel=MS] [--orphan=N]: per C log, the replay of adaptive cadence (must give C's measured fps:
#        validation), of the planner before 0219 (must lock at 3X as B did: validation), of 0219's planner (the
#        criteria) and of 0222's (own wait: the fix exe built with the 0222 header), with the step-0 model's (fgmodel)
#        prediction beside it. Prints the table; writes <out.json>. test_callreplay_own_wait.py: the open loop.
# Reads only flight logs (cached as <log>.calls.pkl beside nothing: in the out dir).
import json
import math
import os
import pickle
import random
import statistics as st
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import callparse  # noqa: E402
import fgparse  # noqa: E402
import fgmodel  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
MS = 1_000_000

# The layer before 0219 as flown (B arms' ini: deep pipeline, free_cadence_slots, the guard's default 1000 us; the
# planner's defaults), and 0219's settings (openxr_layer.cpp, session creation).
CURRENT = {'policy': 1, 'net': 0, 'depth': 1, 'margin': 2 * MS, 'synthesis': 1 * MS, 'slots': 1, 'min_samples': 5}
FIXED = dict(CURRENT, net=1, end_cost=1_500_000, min_samples=45, min_span=1000 * MS, settle=1000 * MS,
             stall_ratio=3, from_level=1, lead_up=2 * MS, lead_down=MS // 2, pull_after=45,
             trim_up=MS // 2, trim_back=3 * MS, trim_floor=10 * MS)
ADAPTIVE = {'policy': 0}
# DCS Control (0222): the planner naming each ready frame's own wait (Planner::own_wait; the fix exe built with the
# 0222 header). --orphan=N: DCS's waits at the start for frames it never ends (1 on every flight since 2026-12-10;
# default 0, the replays behind 0219's figures).
OWN = dict(FIXED, own_wait=1)
SKIP_S = 10.0          # seconds after a stretch's start left out of the figures (the replay's own start)


def q(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, max(0, int(math.ceil(p * len(xs))) - 1))] if xs else None


def load(path, cache_dir):
    os.makedirs(cache_dir, exist_ok=True)
    key = os.path.join(cache_dir, os.path.basename(os.path.dirname(path)) + '-' + os.path.basename(path) + '.calls.pkl')
    if os.path.exists(key) and os.path.getmtime(key) >= os.path.getmtime(path):
        with open(key, 'rb') as fh:
            return pickle.load(fh)
    fr, me = callparse.parse(path)
    with open(key, 'wb') as fh:
        pickle.dump((fr, me), fh)
    return fr, me


def stretches(fr, me):
    """Index ranges of the log's frames between loads (gaps over 250 ms), long enough to replay (60 s)."""
    cuts = [0] + list(me['gaps']) + [len(fr)]
    out = []
    for a, b in zip(cuts, cuts[1:]):
        if b - a > 2 and fr[b - 1]['eentry'] - fr[a]['eentry'] > 60000.0:
            out.append((a, b))
    return out


def calibrate(fr, me):
    """Per log: the release lead (told - xrEndFrame return, on the runtime's timeline), the floor of the layer's
    xrEndFrame (its entry to the downstream end frame), the raw sample (ready_{k+1} - wait return k), the bound on S."""
    P = me['period']
    pr = me['pred']
    gaps = set(me['gaps'])
    ok = [k for k in range(2, len(fr) - 1) if not ({k - 1, k, k + 1} & gaps)]
    rel = [fr[k]['disp'] / 1e6 - pr - fr[k]['eexit'] for k in ok]
    pre = [fr[k]['down'][0] - fr[k]['eentry'] for k in ok if fr[k]['down']]
    end = [fr[k]['eexit'] - fr[k]['eentry'] for k in ok]
    W = [fr[k]['eentry'] - fr[k]['bexit'] for k in ok]
    raw = [fr[k + 1]['eentry'] - fr[k]['wret'] for k in ok]
    cyc = [fr[k]['eentry'] - fr[k - 1]['eentry'] for k in ok]
    told_wret = [fr[k]['disp'] / 1e6 - pr - fr[k]['wret'] for k in ok]
    # S bound: a frame is not late while ready + tail + S <= told_{k-1} + P - synth (told on the mapped timeline).
    slack = [fr[k - 1]['disp'] / 1e6 - pr + P - fgmodel.SYNTH_MS - (fr[k]['eentry'] + fgmodel.TAIL_MS) for k in ok]
    return {'P': P, 'rel_p50': q(rel, .5), 'rel_p02': q(rel, .02), 'rel_p98': q(rel, .98), 'pre_p50': q(pre, .5),
            'pre_p10': q(pre, .1), 'end_p50': q(end, .5), 'W_p50': q(W, .5), 'W_p98': q(W, .98),
            'told_wret_p50': q(told_wret, .5), 'raw_p50': q(raw, .5), 'raw_p98': q(raw, .98), 'cycle_p50': q(cyc, .5), 'fps': 1000.0 / st.mean(cyc),
            'S_max_p0025': q(slack, .0025), 'S_max_p01': q(slack, .01), 'S_max_p02': q(slack, .02), 'S_max_p50': q(slack, .5), 'records40': me['records40'][:8]}


def gpu_times(path, fr, P):
    """GPU-bound frame time per frame (ms), the step-0 model's (fgmodel.free_frames: DCS's own GPU per frame over
    what a refresh leaves it), per second of the log, with its per-frame spread; 0 where the model has no second."""
    frames, seconds, meta = fgparse.parse(path)
    res = fgmodel.analyse(frames, seconds, meta)
    out = [0.0] * len(fr)
    if not res:
        return out, None
    rows = res['rows']
    times = [r['t'] for r in rows]
    import bisect
    rng = random.Random(1)
    for k, f in enumerate(fr):
        i = bisect.bisect_left(times, f['eentry'])
        if i >= len(rows) or times[i] - f['eentry'] > 1000.0:
            continue
        r = rows[i]
        tg = r['tgpu']
        if not math.isfinite(tg):
            continue
        sigma = fgmodel._lognormal_sigma(min(2.0, r['G90'] / r['G'])) if r['G'] > 0 else 0.0
        out[k] = tg * (math.exp(rng.gauss(-sigma * sigma / 2, sigma)) if sigma > 0 else 1.0)
    return out, res


def frame_inputs(fr, a, b, tg, e_cap):
    """The replay's per-frame lines (ns) for frames a..b-1: W g bd dw wd e Tg."""
    lines = []
    for k in range(a, b):
        f = fr[k]
        W = max(0.0, f['eentry'] - f['bexit'])
        g = max(0.0, f['bentry'] - fr[k - 1]['eexit']) if k > a else 0.0
        bd = max(0.0, f['bexit'] - f['bentry'])
        dw = max(0.0, f['wcall'] - fr[k - 2]['eexit']) if k >= a + 2 else 0.0
        wd = max(0.0, min(f['wret'] - f['wcall'], 1.0))   # the layer's own wait (no hold of its own past 1 ms)
        pre = (f['down'][0] - f['eentry']) if f['down'] else e_cap
        e = min(max(0.0, pre), e_cap) + 0.3
        lines.append('%d %d %d %d %d %d %d' % tuple(int(round(x * MS)) for x in (W, g, bd, dw, wd, e, tg[k])))
    return lines


def run(exe, cfg, lines):
    text = 'cfg ' + ' '.join('%s=%d' % kv for kv in cfg.items()) + '\n' + '\n'.join(lines) + '\n'
    proc = subprocess.run([exe], input=text, capture_output=True, text=True, timeout=600)
    if proc.returncode != 0:
        raise SystemExit(f'{exe} failed ({proc.returncode}): {proc.stderr[:500]}')
    rows = []
    for ln in proc.stdout.splitlines():
        if ln == 'end':
            break
        p = ln.split()
        rows.append({'k': int(p[0]), 'active': int(p[1]), 'N': int(p[2]), 'hold': int(p[3]), 'wcall': int(p[4]),
                     'wret': int(p[5]), 'bentry': int(p[6]), 'ready': int(p[7]), 'exit': int(p[8]), 'told': int(p[9]),
                     'shown': int(p[10]), 'lost': int(p[11]), 'event': int(p[12]), 'lead': int(p[13]),
                     'samples': int(p[14])})
    return rows


def summarise(rows, P_ms):
    t0 = rows[0]['ready'] + SKIP_S * 1e9
    rs = [r for r in rows if r['ready'] >= t0]
    if len(rs) < 10:
        return None
    span = (rs[-1]['ready'] - rs[0]['ready']) / 1e9
    # N as decided (the level where the planner stood aside), as fgmodel's grid counts it; slips are in late/min.
    hist = {1: 0, 2: 0, 3: 0}
    for r in rs:
        if 1 <= r['N'] <= 3:
            hist[r['N']] += 1
    tot = max(1, sum(hist.values()))
    planned = [r for r in rs if r['active']]
    activ = [r for r in rows if r['event'] == 1]
    return {
        'fps': (len(rs) - 1) / span, 'seconds': span, 'frames': len(rs),
        'share': {n: hist[n] / tot for n in hist}, 'planned': len(planned) / len(rs),
        'end_ms': st.mean((r['exit'] - r['ready']) / MS for r in rs),
        'late_per_min': 60.0 * sum(1 for r in rs if r['lost'] > 0) / span,
        'lead_p50': q([r['lead'] / MS for r in planned], .5) if planned else None,
        'told_lead_p50': q([(r['told'] - r['wret']) / MS for r in rs], .5),
        'hold_ms': st.mean(r['hold'] / MS for r in rs),
        'activation_lead': [(round(r['lead'] / MS, 1), r['samples']) for r in activ[:4]],
        'fallbacks': sum(1 for r in rows if r['event'] == 2),
    }


def main(argv):
    if argv and argv[0] == '--build':
        out_dir, cur_inc, fix_inc = argv[1:4]
        os.makedirs(out_dir, exist_ok=True)
        for name, inc in (('cur', cur_inc), ('fix', fix_inc)):
            exe = os.path.join(out_dir, f'callreplay_{name}.exe')
            cmd = [os.path.join(ROOT, 'scripts', 'msvc.cmd'), 'cl', '/nologo', '/std:c++20', '/O2', '/EHsc', '/W4',
                   '/I', inc, os.path.join(HERE, 'callreplay.cpp'), f'/Fe:{exe}', f'/Fo:{out_dir}\\']
            r = subprocess.run(cmd, capture_output=True, text=True)
            print(r.stdout[-2000:], r.stderr[-2000:])
            if r.returncode != 0:
                raise SystemExit(f'build {name} failed')
        return
    if argv and argv[0] == '--calibrate':
        cache = os.path.join(os.environ.get('TEMP', '.'), 'callreplay-cache')
        for item in argv[1:]:
            label, path = item.split('=', 1)
            fr, me = load(path, cache)
            print(label, json.dumps(calibrate(fr, me), default=str))
        return
    exe_dir, out_path = argv[0], argv[1]
    s_ms = None
    slate_ms = None
    rel_ms = None
    logs, blogs = [], []
    for a in argv[2:]:
        if a.startswith('--s='):
            s_ms = float(a[4:])
        elif a.startswith('--fix='):
            for kv in a[6:].split(','):
                k, v = kv.split('=')
                FIXED[k] = int(float(v))
        elif a.startswith('--slate='):
            slate_ms = float(a[8:])
        elif a.startswith('--rel='):
            rel_ms = float(a[6:])
        elif a.startswith('--orphan='):
            for d in (CURRENT, FIXED, OWN):
                d['orphan'] = int(a[9:])
        elif a.startswith('--b='):
            blogs.append(a[4:])
        else:
            logs.append(a)
    cache = os.path.join(exe_dir, 'cache')
    cur = os.path.join(exe_dir, 'callreplay_cur.exe')
    fix = os.path.join(exe_dir, 'callreplay_fix.exe')
    cal_b = []
    for item in blogs:
        label, path = item.split('=', 1)
        fr, me = load(path, cache)
        c = calibrate(fr, me)
        cal_b.append(c)
        print(f'{label} (B, flown): fps {c["fps"]:.1f}  end {c["end_ms" if "end_ms" in c else "end_p50"]:.1f} ms  '
              f'release lead {c["rel_p50"]:.2f}  told-wait p50 {c["told_wret_p50"]:.1f}  raw sample p50/p98 {c["raw_p50"]:.1f}/{c["raw_p98"]:.1f}  '
              f'records 40 {c["records40"]}')
    results = []
    for item in logs:
        label, path = item.split('=', 1)
        fr, me = load(path, cache)
        c = calibrate(fr, me)
        P = c['P']
        rel = rel_ms if rel_ms is not None else c['rel_p50']
        # S: the largest no late frame of C's leaves (its 2nd percentile slack), unless given.
        S = s_ms if s_ms is not None else max(0.0, c['S_max_p02'])
        tg, res = gpu_times(path, fr, P)
        e_cap = c['pre_p50']
        S_late = slate_ms if slate_ms is not None else S
        base = {'P': int(round(P * MS)), 'S': int(round(S * MS)), 'Slate': int(round(S_late * MS)), 'rel': int(round(rel * MS)),
                'tail': int(round(fgmodel.TAIL_MS * MS)), 'synth': int(round(fgmodel.SYNTH_MS * MS)), 'level': 2}
        per = {'adaptive': [], 'current': [], 'fixed': [], 'own': []}
        for a, b in stretches(fr, me):
            lines = frame_inputs(fr, a, b, tg, e_cap)
            for name, exe, cfg in (('adaptive', fix, ADAPTIVE), ('current', cur, CURRENT), ('fixed', fix, FIXED),
                                  ('own', fix, OWN)):
                s = summarise(run(exe, dict(base, **cfg), lines), P)
                if s:
                    per[name].append(s)
        measured = c['fps']
        row = {'label': label, 'P': P, 'S': S, 'S_late': S_late, 'rel': rel, 'e_cap': e_cap, 'measured_fps': measured,
               'measured_end_ms': c['end_p50'], 'told_wret': c['told_wret_p50']}
        for name, ss in per.items():
            w = sum(s['seconds'] for s in ss) or 1
            agg = {k: sum(s[k] * s['seconds'] for s in ss) / w for k in ('fps', 'end_ms', 'late_per_min', 'hold_ms',
                                                                          'planned')}
            agg['share'] = {n: sum(s['share'][n] * s['seconds'] for s in ss) / w for n in (1, 2, 3)}
            agg['lead_p50'] = q([s['lead_p50'] for s in ss if s['lead_p50'] is not None], .5)
            agg['told_lead_p50'] = q([s['told_lead_p50'] for s in ss], .5)
            agg['activation_lead'] = [x for s in ss for x in s['activation_lead']][:4]
            agg['fallbacks'] = sum(s['fallbacks'] for s in ss)
            agg['gain_pct'] = 100.0 * (agg['fps'] / measured - 1.0)
            row[name] = agg
        if res:
            s0 = None
            try:
                import step0
                s0 = step0.summarise(label, res, fgmodel.TAIL_MS)
            except Exception as exc:  # noqa: BLE001
                print('step0 summary failed:', exc)
            if s0:
                row['fgmodel'] = {k: {'gain_pct': v['gain_pct'], 'n_hist': v['n_hist'], 'late_per_min': v['late_per_min']}
                                  for k, v in s0['grid'].items() if k in (3, 'g3')}
                row['flown_late_per_min'] = s0['today_late_frames_per_min']
                row['flown_repeats_per_min'] = s0['today_repeats_per_min']
        results.append(row)
    print()
    print('| log | policy | real fps | vs C flown | 1X/2X/3X share | xrEndFrame ms | late/min | lead p50 ms | '
          'activation (lead ms, samples) | told - wait return p50 ms |')
    print('|---|---|---|---|---|---|---|---|---|---|')
    for row in results:
        print(f"| {row['label']} | C flown (adaptive 2X) | {row['measured_fps']:.1f} | - | - | "
              f"{row['measured_end_ms']:.1f} | - | - | - | {row['told_wret']:.1f} |")
        for name, title in (('adaptive', 'replay: adaptive 2X'), ('current', 'replay: planner before 0219'),
                            ('fixed', 'replay: planner 0219'), ('own', 'replay: planner 0222 (own wait)')):
            g = row[name]
            sh = g['share']
            print(f"| {row['label']} | {title} | {g['fps']:.1f} | {g['gain_pct']:+.1f} % | "
                  f"{sh[1]:.2f}/{sh[2]:.2f}/{sh[3]:.2f} | {g['end_ms']:.1f} | {g['late_per_min']:.1f} | "
                  f"{(g['lead_p50'] or 0):.1f} | {g['activation_lead']} | {g['told_lead_p50']:.1f} |")
        for k, v in (row.get('fgmodel') or {}).items():
            print(f"| {row['label']} | fgmodel grid {fgmodel_name(k)} | - | {v['gain_pct']:+.1f} % | {v['n_hist']} | - | "
                  f"{v['late_per_min']:.1f} | - | - |")
        print(f"|  | (S {row['S']:.1f} ms, late-rule S {row['S_late']:.1f} ms, release lead {row['rel']:.1f} ms, floor {row['e_cap'] + 0.3:.1f} ms) "
              f"| | | | | | | |")
        print(f"|  | (C flown: late {row.get('flown_late_per_min', float('nan')):.1f}/min, repeats "
              f"{row.get('flown_repeats_per_min', float('nan')):.1f}/min) | | | | | | | |")
    with open(out_path, 'w', encoding='utf-8') as fh:
        json.dump({'logs': results, 'b': cal_b}, fh, indent=1, default=str)


def fgmodel_name(k):
    return 'N<=3' if k == 3 else ('N<=3 guard' if k == 'g3' else str(k))


if __name__ == '__main__':
    main(sys.argv[1:])
