"""readout_close080.py (2026-12-23, written before any flight of it): the one closing flight of 0.8 (fly-r12-close080.ps1). It judges faults, levers and counts; no gain.

  py -3 -I readout_close080.py --run <round> [--elevated]                 writes readout-close080.md / .json; exit 0 with any verdict
  py -3 -I readout_close080.py --early --arm <run>\\early --item close080   the rig's watchdog: 3 only when our engine module is not there
  py -3 -I readout_close080.py --fence <ofxr log> <seconds before its end>  the fence row on a stored log;  --selftest

Four parts, judged apart; none voids another. PASS of 0.8 = all four PASS. FAIL = one FAIL. Else OPEN, with the parts that are open and what to fly for them.
Changed 2026-12-23 after round 1827 (no limit moved): -Part all starts from DCS's menu and takes no pictures; -Part visor and -Part ah64 start with --mission and take them. Pictures of a start from the menu without a
sign-in are not read (DCS's sign-in window lay over them). Native's pictures are its projection layers put together (visor79/v79.py).
SOAK
 crash   DCS flew, no hole over 60 s in the log in parked and low, no exception in our log, dcs.log or Cheeky's crash log, clean exit. A mission change that the rig could not make, with DCS alive, is not a crash
 levers  the last word of every part is "on" (as readout_soak080.py), also after the mission change; no refusal, no "OFF for this session"; "recordings ended" only when a list was made again afterwards;
         (water skip may be "disabled": off by default); a "cannot run" of a cull without a "ready" behind it is a FAIL; all features on in parked
 acts    tree cull cut trees and empty items left items out in parked; frame generation made images. Only lines whose whole time lies in the scene count. Low is only told: trees, because the render thread can be the limit there and the gate
         shuts, as designed; empty items, because their list is made for a place and the camera circles at 250 m/s
 checks  empty items' own compares: none different (but for DCS's own two calls differing); the other parts' own checks without a difference. No least number: offline tests and stored flights hold those
 late    submissions over 2 ms late in parked and low (Auto): at most 1.0 % (source in readout_soak080.py)
 boost   Razer and SimHaptic on the common cores within 60 s, and back after DCS (as readout_soak080.py)
FENCE    the last 30 s of 'at 2x', flow_fence_per_eye=1 in the flown ini. PASS: refused pairs at most 1 per 100 real frames AND late at most 0.5 %. Source: 20261223-0841 in 10 s blocks: refused 6.51 to 12.72 without the
         fence, 0.00 to 0.51 with it; late 9.07 to 16.20 without, 0.00 to 0.44 with. LOAD, else OPEN and never FAIL: 2 images a real frame, 35 to 43 real frames a second (0841: 38.1 to 39.4), at least 0.8 foveated
         pairs a real frame, the GPU the limit in every perf line (1827 had two mixed lines, 8 s after the first: 36 real frames a second, GPU 93 to 94 %; from 30 s after the switch 99 %, all GPU: so 60 s at 2X now, the last 30 judged). The pair's flow wait is told, not a condition: the missing fence itself raises it (0841: 5.9 with, 8.4 ms without). Without a fault line. Unwritten images: told, not judged (0841 did not move them)
VISOR    pictures of the eye at 2X, head turning, visor down against visor up (visor79's figures: what a picture has outside the range of its two neighbours, 90th percentile, in 8-bit codes; inside = the middle, rest = around
         it, step = the largest step of its rows and columns, which a cut window's border makes). FAIL when, visor down: inside or rest over 1.2 times the figure with the visor up and more than 0.35 above it, or step over 1.2
         times and more than 1.0 above it. 0.35 is the offline test's limit for the fixed engine (visor_test.h; there it left 0.0 to 0.1; the fault made 11.8 to 14.8, its border 15.4).
         It counts only when the visor was down (its cockpit argument 1) and our module found the overlay ("a helmet indicator tints the view"); found missing with a ghost = FAIL, without one = OPEN.
         The tint must be in the picture: at most 0.85 of the brightness with the visor up, at the same head direction (it lets 0.37 of the light through, about 0.64 in codes); else OPEN. Tried: the tint command (on), then its toggle (tog)
AH-64D   from 20 s behind FLY to the end: views with symbols at least 95 % of the views looked at, at least 500 of these; no overlay taken out for the AH-64D ("found" does not rise); 2X at most 1.5 times Native's figure, or
         0.35 above it. No FLY of the AH-64D = OPEN: fly -Part ah64"""
import argparse
import datetime as dt
import glob
import json
import os
import re
import statistics
import sys

H = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [H, os.path.join(H, 'visor79')]
import readout_block1 as rb  # noqa: E402
import readout_fgfence2 as ff  # noqa: E402
import readout_rcsmoke as rc  # noqa: E402
import readout_soak080 as so  # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'close080'
S = dt.timedelta(seconds=1)
RANK = ('FAIL', 'OPEN', 'PASS')


def windows(arm):
    """{label: (start, end)}: each mark to the next one, without the time its scene needs to stand."""
    mk, skip = rb.marks(arm), {'low': 10, 'at 2x': 20, 'parked': 0, 'symbols': 0}
    return {l: (t + skip[l] * S, mk[i + 1][0]) for i, (t, l) in enumerate(mk[:-1]) if l in skip}


def crash(arm, run, tl, dl, W, part):
    bad = [] if v33.has(dl, 'rig autostart: flying') else ['DCS did not reach the cockpit']
    for k in ('parked', 'low') if part == 'all' else ():
        h = rc.hole([t for t, l in tl if 'perf: fps=' in l], *W[k]) if k in W else 'the start did not get there'
        if h:
            bad.append('%s: %s' % (k, h))
    f = [l for l in dl + [l for _, l in tl] if rc.FAULT_RX.search(l)] + rc.cheeky_crash(arm)
    if f:
        bad.append('%d fault line(s): %s' % (len(f), f[0].strip()[:160]))
    j = rb.run_json(arm)
    err = str(j.get('error') or '')
    if re.search(r'mission change: |restart: (no new FLY|not awake)|restart with a mission', err) and 'DCS is gone' not in err:
        return ('FAIL' if bad else 'OPEN'), '; '.join(bad + ['the rig did not get into the AH-64D (%s); the exit was not judged' % err[:160]])
    e = v33.exit_row(arm, run, os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))[0]
    if e[0] != 'PASS':
        bad.append('exit: ' + e[1])
    last = [l for _, l in rb.marks(arm)][-1:]
    return ('FAIL', '; '.join(bad) + ' (last scene: %s)' % ''.join(last)) if bad else ('PASS', 'no fault, %s' % e[1])


def levers(arm, tl, W):
    made = max((t for t, l in tl if re.search(r'empty items lever: list \d+ ', l)), default=None)
    keep = [(t, l) for t, l in tl if not ('empty items lever: recordings ended' in l and made and made > t)]
    v, w = so.levers(arm, keep, {'parked 1': W['parked']} if 'parked' in W else {})
    return 'OPEN' if v == 'NO DATA' else v, w


def begun(tl, w, key):
    """The counters of the lines whose whole time lies in w: a line's time is its sec=, or its frames times their interval."""
    out = []
    for t, l in tl:
        if w and key in l and t < w[1]:
            v = so.kv(l)
            if t - (v['sec'] if 'sec' in v else v.get('frames', 0) * v.get('interval_ms', 0) / 1000) * S >= w[0] - S:
                out.append(v)
    return out


def acts(tl, W, F):
    bad, none, say = [], [], []
    for k in ('parked', 'low'):
        x = begun(tl, W.get(k), 'tree cull lever window: ')
        cut, fr, shut = (sum(v.get(q, 0) for v in x) for q in ('cut_frames', 'frames', 'gate_closed'))
        if not x:
            (say if k == 'low' else none).append('no tree cull line in ' + k)
        elif cut:
            say.append('trees cut in %.0f %% of the frames of %s' % (100 * cut / max(1, fr), k))
        elif k == 'low':
            say.append('no tree cut in low (gate shut in %.0f of %.0f frames)' % (shut, fr))
        else:
            bad.append('no tree culled in parked (gate shut in %.0f of %.0f frames)' % (shut, fr))
        x = [v.get('left_out', 0) for v in begun(tl, W.get(k), 'empty items skip: run frames=')]
        if not x:
            (say if k == 'low' else none).append('no empty items line in ' + k)
        elif not max(x):
            (say if k == 'low' else bad).append('no empty item left out in ' + k)
        else:
            say.append('empty items left out in %s: %.0f a frame' % (k, statistics.median(x)))
        if not F.get(k, {}).get('gen'):
            (bad if F.get(k, {}).get('real') else none).append('no generated image in ' + k)
    return ('FAIL' if bad else 'OPEN' if none else 'PASS'), '; '.join(bad + none + say)


def checks(tl):
    v, w = so.picture(tl)
    return ('FAIL', w) if v == 'FAIL' else ('PASS', 'none different')


def late(F):
    F = {k: F[k] for k in ('parked', 'low') if F.get(k, {}).get('sent')}
    if len(F) < 2:
        return 'OPEN', 'no frame generation data of ' + ('parked or low' if not F else 'one scene')
    p = 100 * sum(x['late'] for x in F.values()) / sum(x['sent'] for x in F.values())
    return ('PASS' if p <= so.LATE else 'FAIL'), '%.2f %% (limit %.1f); %s' % (p, so.LATE, ', '.join('%s %.2f' % (k, 100 * x['late'] / x['sent']) for k, x in F.items()))


def judge_fence(w, key, gpu, faults=0):
    """w: readout_fgfence2.window with pairs_real; gpu: [is the GPU the limit] of the perf lines."""
    if not w or 'refused' not in w:
        return 'OPEN', 'no frame generation data at 2X'
    say = 'refused %.2f per 100 real frames (limit 1), late %.2f %% (limit 0.5), repeats %.1f, wait %.2f ms, %.1f real frames a second, %.2f pairs a real frame, %.0f s' % (
        w['refused'], w['late'], w['repeats'], w['wait'], w['real'], w['pairs_real'], w['sec'])
    off = [t for t, bad in (('key %s' % key, key != 1), ('x%g' % w['mult'], w['mult'] != 2), ('%.0f s only' % w['sec'], w['sec'] < 25), ('real frames', not 35 <= w['real'] <= 43), ('pairs', w['pairs_real'] < .8),
                            ('the GPU is not the limit', not gpu or not all(gpu))) if bad]
    if faults:
        return 'FAIL', '%d fault line(s) of frame generation; %s' % (faults, say)
    if key == 0:
        return 'FAIL', 'the package flew without the fence; ' + say
    if off:
        return 'OPEN', 'not the load of 0841 (%s); %s' % (', '.join(off), say)
    return ('PASS' if w['refused'] <= 1 and w['late'] <= .5 else 'FAIL'), say


def fence_window(E, a, z):
    w = ff.window(E, a, z)
    n = sum(e[2] == 'nvidia_gpu_stages' for e in E if a <= e[0] <= z)
    w['pairs_real'] = n / max(1, w['real'] * w['sec'])
    return w


def fence(arm, tl, W):
    L = [(p, t0) for p, t0 in rb.flight_logs(arm) if t0]
    if 'at 2x' not in W or not L:
        return 'OPEN', 'the start did not get to 2X' if L else 'no frame generation log'
    p, t0 = L[-1]
    a, z = ((x - t0).total_seconds() for x in W['at 2x'])
    ini = glob.glob(os.path.join(glob.escape(arm), 'live', 'ofxr', 'ofxr_bridge.ini'))
    m = re.search(r'(?m)^\s*flow_fence_per_eye=(\d)', rb.decode_bom(open(ini[0], 'rb').read())) if ini else None
    last = (max(W['at 2x'][0], W['at 2x'][1] - 30 * S), W['at 2x'][1])
    gpu = ['verdict=GPU' in l for l in so.within(tl, last) if 'perf: fps=' in l]
    bad = sum(1 for l in so.within(tl, W['at 2x']) if rc.FAULT_RX.search(l))
    v, w = judge_fence(fence_window(ff.load(p), max(a, z - 30), z), int(m[1]) if m else 0 if ini else None, gpu, bad)
    n = sum(b'op=presenter_transition result=405' in l for l in so_raw(p, a, z))
    return v, w + ', unwritten images %d (told only)' % n


def so_raw(p, a, z):
    for raw in open(p, 'rb'):
        m = re.search(rb'ms=([\d.]+) ', raw)
        if m and a <= float(m[1]) / 1000 <= z:
            yield raw


def judge_pictures(on, off, inside=.35, step=1., times=1.2):
    """[] or what is worse with the overlay."""
    return ['%s %.2f against %.2f' % (n, on[k], off[k]) for k, n, d in (('inside_p90', 'inside', inside), ('rest_p90', 'around', inside), ('step_p90', 'border', step)) if on[k] > times * off[k] and on[k] > off[k] + d]


def folder(arm, tag):
    D = [d for d in sorted(glob.glob(os.path.join(glob.escape(arm), 'tap', 'cap*'))) if os.path.isdir(d) and d.endswith('_' + tag)]
    return D[-1] if D else None


def burst(arm, tag):
    import read_visor79
    import v79
    d = folder(arm, tag)
    return read_visor79.burst(v79.capture(d)) if d else None


def covered(j):
    """'' or why no picture of this start may be read."""
    st = str(j.get('menuState') or 'nothing known')
    return '' if not j.get('menuStart') or 'sign-in ok' in st else "pictures not read: DCS's sign-in window can lie over them (start from the menu, %s)" % st


def figures(x):
    return 'inside %.2f, around %.2f, border %.2f (%d pictures)' % (x['inside_p90'], x['rest_p90'], x['step_p90'], x['frames'])


def judge_visor(on, off, down, found, light=None):
    if not on or not off or min(on['frames'], off['frames']) < 12:
        return 'OPEN', 'pictures missing: visor up %s, down %s' % (bool(off), bool(on))
    say = 'down: %s; up: %s; the module found the overlay: %s' % (figures(on), figures(off), 'yes' if found else 'no')
    if not down:
        return 'OPEN', 'the visor did not come down; ' + say
    if light is not None:
        say += '; brightness %.2f of the picture with the visor up' % light
        if light > .85:
            return 'OPEN', 'the tint did not draw: nothing was tested; ' + say
    w = judge_pictures(on, off)
    return ('FAIL', '; '.join(w) + '; ' + say) if w else ('PASS' if found else 'OPEN', say)


def visor(arm, tl, dl):
    mk = dict((l, t) for t, l in rb.marks(arm))
    if 'visor' not in mk:
        return 'OPEN', 'not in this start: -Part visor'
    why = covered(rb.run_json(arm))
    if why:
        return 'OPEN', why
    import v79
    a = [float(m[1]) for l in dl for m in [re.search(r'visor79: visor argument ([\d.]+), wanted 1', l)] if m]
    end = mk.get('mission change') or mk.get('end')
    found = any('a helmet indicator tints the view' in l for t, l in tl if t >= mk['visor'] and (not end or t < end + 2 * S))
    lit = {}
    for t in ('on', 'tog'):
        pair = next(((folder(arm, x % t), folder(arm, x % 'off')) for x in ('lum_%s', '%s_2x') if folder(arm, x % t) and folder(arm, x % 'off')), None)
        x = v79.dim(*(v79.light(d) for d in pair)) if pair else None
        if x is not None:
            lit[t] = x
    use = min(lit, key=lit.get) if lit else 'on'
    v, w = judge_visor(burst(arm, use + '_2x'), burst(arm, 'off_2x'), bool(a and a[-1] > .5), found, lit.get(use))
    return v, w + '; read: %s (%s)' % (use, ', '.join('%s %.2f' % x for x in lit.items()) or 'brightness not comparable')


def judge_ah64(x2, nat, present, window, found):
    if window < 500:
        return 'OPEN', '%d views looked at' % window
    logs = ['symbols missing'] * (present < .95 * window) + ['taken for a tinted visor'] * (found > 0)
    if not x2 or not nat:
        return 'FAIL' if logs else 'OPEN', '; '.join(logs + ['symbols in %d of %d views, overlays taken out %d; no pictures: -Part ah64' % (present, window, found)])
    say = 'symbols in %d of %d views, overlays taken out %d; 2X: %s; Native: %s' % (present, window, found, figures(x2), figures(nat))
    bad = logs + judge_pictures(x2, nat, times=1.5)
    return ('FAIL', '; '.join(bad) + '; ' + say) if bad else ('PASS', say)


def ah64(arm, tl, part):
    mk = rb.marks(arm)
    start = next((t for t, l in mk if (l.startswith('leg 2 FLY') if part == 'all' else l == 'settle')), None)
    if not start or not any(l == 'symbols' for _, l in mk):
        return 'OPEN', 'the AH-64D did not fly: -Part ah64'
    end = next((t for t, l in mk if l == 'end'), tl[-1][0])
    L = [l for t, l in tl if start + 20 * S <= t <= end]
    sy = [(int(m[1]), int(m[2])) for l in L for m in [re.search(r'symbology: \d+ commits, views present (\d+) \(window (\d+)', l)] if m]
    fo = [int(m[1]) for t, l in tl if start <= t <= end for m in [re.search(r'scene overlays \(#79\): searches \d+, found (\d+)', l)] if m]
    before = [int(m[1]) for t, l in tl if t < start for m in [re.search(r'scene overlays \(#79\): searches \d+, found (\d+)', l)] if m]
    p, w = (sy[-1][0] - sy[0][0], sy[-1][1] - sy[0][1]) if len(sy) > 1 else (0, 0)
    why = covered(rb.run_json(arm))
    v, say = judge_ah64(None if why else burst(arm, 'hel_2x'), None if why else burst(arm, 'hel_native'), p, w, (fo[-1] - (before[-1] if before else 0)) if fo else 0)
    return v, say + (' (%s)' % why if why else '')


def attempt(f, *a):
    try:
        return f(*a)
    except Exception as e:  # one part's reader must not take the others with it
        return 'OPEN', 'not read (%s: %s)' % (type(e).__name__, str(e)[:160])


def read(arm, run, elevated, part):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    W = windows(arm)
    P = {'visor': {'visor': attempt(visor, arm, tl, dl)}} if part == 'visor' else {'AH-64D': {'symbols': attempt(ah64, arm, tl, part)}}
    if part == 'all':
        F = attempt(so.ofxr, arm, {k: W[k] for k in ('parked', 'low') if k in W})
        F = F if isinstance(F, dict) else {}
        b = attempt(so.boost, os.path.join(run, 'boost-watch.tsv'), os.path.join(run, 'boost.log'), elevated)
        P = {'soak': dict(crash=attempt(crash, arm, run, tl, dl, W, part), levers=attempt(levers, arm, tl, W), acts=attempt(acts, tl, W, F), checks=attempt(checks, tl), late=attempt(late, F),
                          boost=('OPEN' if b[0] == 'NO DATA' else b[0], b[1])), 'fence': dict(fence=attempt(fence, arm, tl, W)), 'visor': dict(visor=attempt(visor, arm, tl, dl)), **P}
    else:
        next(iter(P.values()))['crash'] = attempt(crash, arm, run, tl, dl, W, part)
    vr = [m[1] for t, l in tl for m in [re.search(r'vram: DCS uses (\d+) of', l)] if m]
    legs = rb.run_json(arm).get('legs') or []
    note = ['video memory at the start %s MB, at the end %s MB' % (vr[0] if vr else '?', vr[-1] if vr else '?')] + ['mission change: %s s to FLY, awake %s' % (x.get('gapSec'), x.get('awake')) for x in legs]
    return P, note


def worst(rows):
    return next(r for r in RANK if any(v == r for v, _ in rows.values()) or r == 'PASS')


def selftest():
    f = lambda i, r, s: dict(frames=24, inside_p90=i, rest_p90=r, step_p90=s)  # noqa: E731
    up = f(.8, .9, .6)
    assert judge_visor(f(.9, 1., .8), up, True, True)[0] == 'PASS' and judge_visor(f(4., 1., .8), up, True, True)[0] == 'FAIL' and judge_visor(f(.9, 1., 6.), up, True, False)[0] == 'FAIL'
    assert judge_visor(up, up, True, False)[0] == 'OPEN' and judge_visor(f(4., 4., 4.), up, False, False)[0] == 'OPEN' and judge_visor(None, up, True, True)[0] == 'OPEN'
    assert judge_ah64(up, up, 990, 1000, 0)[0] == 'PASS' and judge_ah64(up, up, 900, 1000, 0)[0] == 'FAIL' and judge_ah64(up, up, 990, 1000, 1)[0] == 'FAIL' and judge_ah64(up, up, 0, 0, 0)[0] == 'OPEN'
    assert judge_visor(up, up, True, True, .64)[0] == 'PASS' and judge_visor(up, up, True, False, 1.)[0] == 'OPEN' and judge_ah64(None, None, 900, 1000, 0)[0] == 'FAIL' and judge_ah64(None, None, 990, 1000, 0)[0] == 'OPEN'
    assert covered({'menuStart': True, 'menuState': "menu 'ready', sign-in none (0)"}) and not covered({'menuStart': True, 'menuState': "menu 'ready', sign-in ok"}) and not covered({'menuStart': False})
    T = dt.datetime(2026, 12, 23, 12)
    ln = 'empty items skip: run frames=300 interval_ms=33.3 left_out=%d'
    assert [v['left_out'] for v in begun([(T + 5 * S, ln % 7), (T + 15 * S, ln % 3)], (T, T + 30 * S), 'empty items skip')] == [3]
    w = dict(sec=30, real=38.9, mult=2, refused=.1, late=.05, wait=5.8, repeats=31, pairs_real=1.)
    g = [True] * 15
    assert [judge_fence(dict(w, **x), k, q)[0] for x, k, q in (({}, 1, g), ({'refused': 9}, 1, g), ({'late': 5}, 1, g), ({'refused': 9, 'real': 60}, 1, g), ({}, 1, g[:-1] + [False]), ({}, 0, g), ({'mult': 3}, 1, g))] == [
        'PASS', 'FAIL', 'FAIL', 'OPEN', 'OPEN', 'FAIL', 'OPEN']
    import read_visor79
    import v79
    read_visor79.selftest()
    v79.selftest()
    assert worst({1: ('PASS', ''), 2: ('OPEN', '')}) == 'OPEN' and attempt(lambda: 1 / 0)[0] == 'OPEN'
    print('rows ok')
    return 0


def main():
    p = argparse.ArgumentParser()
    for a in ('--run', '--arm', '--item', '--arm-log'):
        p.add_argument(a, default='')
    p.add_argument('--fence', nargs=2)
    for a in ('--early', '--elevated', '--selftest'):
        p.add_argument(a, action='store_true')
    a, _ = p.parse_known_args()
    if a.selftest:
        return selftest()
    if a.fence:
        E = ff.load(a.fence[0])
        z = E[-1][0] - float(a.fence[1])
        print(*judge_fence(fence_window(E, z - 30, z), 1, [True]))
        return 0
    if a.early:
        import early
        n = len(rb.lines(rb.qvlog(a.arm)))
        return early.finish([] if n > 50 else ['our engine module wrote %d lines: it does not fly' % n], ['engine log %d lines' % n])
    D = [a.arm_log] if a.arm_log else sorted(d for q in ('all', 'visor', 'ah64') for d in glob.glob(os.path.join(glob.escape(a.run), 'rig', '%s_%s_*' % (ITEM, q))))
    run = a.run or os.path.dirname(os.path.dirname(a.arm_log))
    part = next((q for q in ('visor', 'ah64') if D and '_%s_' % q in os.path.basename(D[-1])), 'all')
    P, note = read(D[-1], run, a.elevated, part) if D else ({'soak': {'crash': ('OPEN', 'no start')}}, [])
    each = {k: worst(r) for k, r in P.items()}
    v = next(r for r in RANK if r in each.values())
    o = ['# Closing flight of 0.8: ' + v, '', ', '.join('%s %s' % x for x in each.items()), '', '| part | row | result | what the logs say |', '|---|---|---|---|'] + [
        '| %s | %s | %s | %s |' % (k, n, s, w.replace('|', '/')) for k, r in P.items() for n, (s, w) in r.items()] + [''] + ['- ' + n for n in note]
    if not a.arm_log:
        json.dump(dict(verdict=v + ': ' + ', '.join('%s %s' % x for x in each.items()), parts=P, notes=note), open(os.path.join(run, 'readout-close080.json'), 'w', encoding='utf-8'), indent=1)
        open(os.path.join(run, 'readout-close080.md'), 'w', encoding='utf-8').write('\n'.join(o) + '\n')
    print('\n'.join(o))
    return 0


if __name__ == '__main__':
    sys.exit(main())
