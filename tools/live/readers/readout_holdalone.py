r"""readout_holdalone.py: OFXR 0239, `[ofxr] start_hold_us` 0 / 8000 alone at fixed 2X, on the F-4E ramp and in the air.

  py -3 -I readout_holdalone.py --run <round> [--dcs-logs <folder>]
  py -3 -I readout_holdalone.py --check <OFXR flight log of 20261216-1055> <of 20261216-1239> <of 20261216-2113>     (before the flight)
  py -3 -I readout_holdalone.py --early --arm <run>\early --item holdalone     (the rig's watchdog step, once in each start)

--run writes <round>\readout-holdalone.md / .json, exit 0 for any verdict, 2 on bad arguments. --check writes
holdalone\check-<sha16>.json beside this file, exit 0 PASS, 1 FAIL: fly-r12-holdalone.ps1 does not fly without a PASS of this very reader.

PRE-REGISTERED (written 2026-12-16 after round 20261216-2113 and before any flight of this item; amendments only as dated paragraphs
written before the flight they apply to).

Where it comes from. In 2113 the hold together with busy_wait_us was killed by its rule; the hold alone was only that flight's entry check
and its rule gave it no GO. It looked like this (4 pairs): pose -4.18 ms, period -0.09 ms, late -1.35 points, refused +0.07 a second.
That part is a lead, it does not count here: both scenes are flown anew.

What the pose figure is, and is not. It is the time from the xrLocateViews call to the refresh the image is shown at. The display time DCS
is told is fixed before the hold, so the hold does not move it: the same time is predicted over a shorter span (2113: 27.6 for 31.5 ms),
and the image is shown just as long after that time as before (61.5 for 61.8 ms, no difference shown). A GO says that DCS asks later and
that the other figures stayed inside their limits; it does not say that the picture follows the head with less delay. What DCS reads beside the pose (stick,
its own clock) is not in this log.

Two starts of fly-r12-holdalone.ps1, the pilot profile with DLSS 5, the frame generation key pressed once from Auto (2X), the head free:
  ramp   F-4E, Germany: the GPU limits (about 39 images a second), DCS waits for its own threads inside its frame
  air    F-16 on autopilot: full 45 images a second, DCS waits about 12-15 ms in xrEndFrame instead (20261211-0521)
Each: 18 s at 2X, a try of the hold for 8 s, the gate, blocks of 11 s, the hold 1 0 0 1 0 1 1 0, three times over on the ramp (24
blocks) and once in the air (8), busy_wait_us 0 throughout. The first 2 s of a block are left out; pairs are blocks 1-2, 3-4, ...: 12 on
the ramp, 4 in the air. The way a pose is found, the figures of a block, the entry
rules (by eight blocks) and the gate are readout_starthold.py's part A's, but for the gate's asking for refused frames: the air has none.

Judged, per scene, key 1 - key 0 by pair (t, 11 and 3 degrees of freedom; one-sided 95 %, 97.5 % where harm is looked for):
  pose      xrLocateViews' call to the image, ms
  period    between the application's xrEndFrame entries, ms
  late      real images more than two refreshes after the one before, %
  refused   pairs refused as busy, per second
  step      mean change of the pose's age from a frame to the next, ms: the judder the hold can bring. A frame after a lost slot is not
            held, so DCS's read moves when the hold stops and again when it resumes (2113: the age rises by 7.7 ms and falls by 7.3,
            each about ten times a second); if DCS takes the world's time there too, the world is drawn that much too far or too
            short. All frames, 2113: 7.32 for 6.48 ms
  reported, not judged: lag (the told display time to the image), horizon (the call to the told time), heldstart, gap1 ... gap6 (the
  real images' intervals in refreshes, %, 6 = 6 or more), gapsd (their standard deviation, ms), latency, missing, calls

INVALID (a scene)   readout_starthold.py's entry rules for part A, the busy wait on at any time, a part of the start missing or a block
                    or the try not as long as planned (1.5 s a block), the gate's rules not met when read again, more than 2 % of a block's
                    frames without a pose, another mission than the scene's, an exit not proven clean, any error of the rig; the scene
                    not what it is flown for: with the key at 0 a mean period under 23.5 ms on the ramp, off 22.2 by 0.5 ms in the air
KILL    harm shown: a 97.5 % lower bound above 0 of period, late, refused or step with a mean above its limit (refused: 1.0); or the pose is shown not
        to be 2.0 ms younger: its 97.5 % lower bound is above -2.0
GO      pose: mean at most -2.0 and 97.5 % upper bound below 0, also when every frame without a pose is taken against it; 95 % upper
        bounds: period < +0.2 ms, late < +2.0 points, refused < +0.5 a second, step < +1.5 ms
else    NOT RESOLVED
Both scenes together: KILL if one is KILL; else INVALID if one is INVALID or was not flown; GO if both are GO; else NOT RESOLVED.
A GO leaves the key off by default and gives it to the pilot to look at.

These are screening limits: a KILL says that harm is there and its mean is over the limit, not that all of the interval is.

Where the limits come from. Pose, period and late are readout_starthold.py's. Refused: under a third of what the ramp has (1.75). Step: at 20 degrees a second 1.5 ms are 0.03 degrees, about one pixel at 35 pixels a degree; it was chosen with 2113's
figure known (+0.85, upper bound about +1.26: it would have passed, narrowly).
`late` counts an interval of 3 refreshes as one of 6. Its share is the mean interval - 2 + the share of intervals of 1 - what those over 3
have beyond it: with a mean of 2.3 refreshes and only 2 and 3, 29 %; long intervals make it smaller. So a key that takes refusals away can
make `late` worse while the images come more evenly (2113, part B). Here the refusals have to be alike, so it can stay; the gaps are there to see it.

THE CHECK BEFORE THE FLIGHT (--check; criteria written before it was run). Five sets: the two halves of 1055 and of 1239 (another key;
`latency` stands in for the pose) and part A of 2113 with its own poses, 8 blocks of 20 s each. Each one's key effect is taken out of
every figure and all ways to call one side of each pair "key 1" are judged:
  entry              part A's entry rules pass, as far as the flight has the records
  nothing changed    GO in none, harm in at most 1 of 16
  the pose 4 ms younger, nothing else   GO in at least 10 of 16, KILL in at most 1 of 16
  the pose 4 ms younger, late +6 points, step +4 ms   GO in none
The air has no earlier log with frame records: what the reader makes of a steady 45 is in its test only.

AMENDMENT 2026-12-16 (1), after the first run of the check and before any flight of this item. As first written (8 blocks of 20 s a
scene, 4 pairs) it failed: a pose 4 ms younger got its GO in 5, 9, 1, 16 and 4 of 16. Hence 16 blocks of 12 s, 8 pairs, about as long.
The check follows: the judged 16 s of a flown block are cut in two, the first halves of two blocks are a pair and the second halves are,
8 pairs of 8 s; 256 ways, the criteria in the same shares (harm in at most 16, GO in at least 160, KILL in at most 16). No limit changed.

AMENDMENT 2026-12-16 (2), after the second run and before any flight. It failed once more: GO in 155, 174, 145, 213 and 99 of 256. `late`
and `period` scatter on the ramp, while the air runs at a steady 45 with hardly any scatter (no other interval than 22.2 ms over minutes
in 20261211-0521). So the same 32 blocks are shared out otherwise: 24 on the ramp, 8 in the air. The check: 12 pairs, of 1055 and of 1239
the first 12 and the last 12 of their 16 pairs of half blocks (these two sets share 8), of 2113's part A 12 pairs of thirds of blocks
(5.3 s: rougher than what is flown); 4096 ways, the same shares. No limit changed.

AMENDMENT 2026-12-16 (3), after the third run and before any flight. 1055 and 1239 pass (GO in 3629 to 4035 of 4096), 2113's part A does
not: GO in 1074. It has 128 s to judge, the ramp's start here 216 s, so it cannot say how often that one finds a GO. It is still asked
for false verdicts. How often a GO is found with the hold really switched and real poses is asked of 2113's part B instead (its busy
wait's effect goes out with the hold's), the first 12 and the last 12 of its 16 pairs of half blocks, 192 s. No limit changed.

AMENDMENT 2026-12-16 (4), after a review (Codex) and before any flight. Blocks of 11 s with 2 s left out, as many judged seconds as before:
the round has to stay within 20 minutes; in 2113 the pose was where it stays within the first second after a switch. New INVALID
rules: the lengths, the gate read again, the mission, the scene's own pace, frames without a pose. Refused is stricter, 0.5 for 1.0. The
adverse reading of missing poses has to be 2.0 ms younger too. Horizon and lag are of the same frames. The check asks part A of 2113 for
false harm after the 4 ms as well, and part B for its own entry rules. Known and left: half blocks of one block are not independent, and
taking out the mean effect leaves a scatter that comes from the hold itself.

AMENDMENT 2026-12-16 (5), after the fourth run and before any flight. With refused at 0.5 for both, part A of 2113 gave false harm in 297
of 4096 (256 allowed; 201 with 1.0). A GO keeps the stricter 0.5; harm in refused needs a mean above 1.0 again, as in (1) to (3). After a second review a stretch of two
blocks may be off by twice the 1.5 s (1239 had one 1.6 s long), and the gate is read again with the images that were still on their way.
"""
import argparse
import glob
import itertools
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_busywait as bw  # noqa: E402
import readout_starthold as sh  # noqa: E402   the part A of 2113

ITEM, SCENES = 'holdalone', ('ramp', 'air')
YOUNGER = 2.0
HARM_REFUSED = 1.0
PLANS, SKIP_MS = {'ramp': sh.PLAN_A * 3, 'air': sh.PLAN_A}, 2000.0
BLOCK_S, TRY_S, TOL_S, MAX_MISSING = 11.0, 8.0, 1.5, 2.0
MISSIONS = {'ramp': 'census_f4_germany_f2.miz', 'air': 'qvbench_i23_f16_ap_nomap.miz'}
PACE = {'ramp': (23.5, 99.0), 'air': (21.7, 22.7)}       # mean period with the key at 0, ms
T = {3: (2.353, 3.182), 11: (1.796, 2.201)}        # one-sided 95 % and 97.5 %
LIMITS = {'period': 0.2, 'late': 2.0, 'refused': 0.5, 'step': 1.5}
JUDGED = ('pose', *LIMITS)
GAPS = tuple(f'gap{k}' for k in range(1, 7))
SHOWN = ('lag', 'horizon', 'heldstart', *GAPS, 'gapsd', 'latency', 'missing', 'calls')
AGAINST = 'pose, missing against it'
NO_REFUSALS = 'nothing to take away here'      # the end of that one reason of sh.gate


def blocks(ev, plan):
    """[(key, start, start of what is judged, end)]; [] when the 238 records are not the plan's, to the last."""
    sw, want = sh.switches(ev), [(1, 0), (0, 0)] + sh.runs(plan) + [(1, 0), (0, 0)]
    if [v for _, v in sw] != [sh.HOLD_US if v else 0 for v, _ in want]:
        return []
    out = []
    for (v, n), (t, _), (end, _) in list(zip(want, sw, sw[1:]))[2:-1]:
        w = (end - t) / n
        out += [(v, t + j * w, t + j * w + SKIP_MS, t + (j + 1) * w) for j in range(n)]
    return out


def steps(ages):
    """Mean change from a frame to the next. ages: one per frame in order, None where the frame has none."""
    d = [abs(b - a) for a, b in zip(ages, ages[1:]) if a is not None and b is not None]
    return bw.mean(d)


def more(ev, bl, tab, way):
    """This item's own figures, into the blocks. way '': a flight without pose records, the latency stands in."""
    ok = sh.delivered(ev)
    slot = {e[3]: (e[4] & 0xFFFFFFFF) / 1000.0 * (-1 if e[4] >> 32 & 1 else 1) for e in ok if e[2] == 'frame_slot'}
    number = [(e[0], e[3]) for e in ev if e[2] == 'frame']
    if way:
        age = {round(t, 3): a.get(way) for t, a, *_ in sh.poses(ev)}
    else:
        age = {round(t, 3): v for t, v in bw.latencies(ok)}
    for b, (_, _, a, t1) in zip(tab, bl):
        frames = [(age.get(round(t, 3)), slot.get(n)) for t, n in number if a <= t < t1]
        b['step'] = steps([x for x, _ in frames])
        both = [(x, s) for x, s in frames if x is not None and s is not None]
        b['lag'] = bw.mean([s for _, s in both])
        b['horizon'] = bw.mean([x - s for x, s in both])
        real = [e[5] for e in ev if a <= e[0] < t1 and e[2] == 'presenter_submission' and e[6] == 1 and e[3] >= 0]
        g = [round((y - x) / 1e6 / sh.REFRESH_MS) for x, y in zip(real, real[1:])]
        for k, name in enumerate(GAPS, 1):
            b[name] = 100 * bw.mean([min(max(v, 1), 6) == k for v in g]) if g else None
        m = bw.mean(g)
        b['gapsd'] = sh.REFRESH_MS * bw.mean([(v - m) ** 2 for v in g]) ** 0.5 if g else None
    return tab


def differences(pr):
    d = {k: [o[k] - z[k] for o, z in pr] for k in JUDGED}
    if 'missing' in pr[0][0]:
        d[AGAINST] = [o['pose'] - z['pose'] + sh.REFRESH_MS * (o['missing'] + z['missing']) / 100 for o, z in pr]
    t95, t975 = ({len(pr) - 1: t} for t in T[len(pr) - 1])
    return {k: (*sh.bound(v, t95), *sh.bound(v, t975)[1:]) for k, v in d.items()}


def decide(d):
    harm = [f'{k} {d[k][0]:+.2f}' for k, lim in LIMITS.items() if d[k][3] > 0 and d[k][0] > (HARM_REFUSED if k == 'refused' else lim)]
    if harm:
        return 'KILL', [f'harm: {", ".join(harm)}']
    if d['pose'][3] > -YOUNGER:
        return 'KILL', [f'the pose is not {YOUNGER:.1f} ms younger: {d["pose"][0]:+.2f}, lower bound {d["pose"][3]:+.2f}']
    why = [f'{k} {d[k][0]:+.2f}, {-YOUNGER:+.1f} asked' for k in ('pose', AGAINST) if k in d and d[k][0] > -YOUNGER]
    why += [f'{k} upper bound {d[k][4]:+.2f}' for k in ('pose', AGAINST) if k in d and d[k][4] >= 0]
    why += [f'{k} upper bound {d[k][2]:+.2f}' for k, lim in LIMITS.items() if d[k][2] >= lim]
    return ('NOT RESOLVED', why) if why else ('GO', [])


def lengths(ev, plan):
    """What was not as long as planned: the try, each stretch of blocks."""
    sw = sh.switches(ev)
    if len(sw) < 3:
        return ['no try']
    want = [('the try', TRY_S, 1, 0)] + [(f'stretch {i + 1}', BLOCK_S * n, n, i + 2) for i, (_, n) in enumerate(sh.runs(plan))]
    return [f'{n} took {(sw[i + 1][0] - sw[i][0]) / 1000:.1f} s, {s:.0f} planned' for n, s, k, i in want if i + 1 < len(sw) and abs((sw[i + 1][0] - sw[i][0]) / 1000 - s) > TOL_S * k]


def scene(ev, name, exit_state=('PASS', ''), stopped=''):
    """(verdict, reasons, table, differences, way) of one start."""
    bl = blocks(ev, PLANS[name])
    way = sh.way_of(ev, [(a, t1) for _, _, a, t1 in bl] or [(0, 0)])
    tab = more(ev, bl, sh.table(ev, bl, way), way) if bl else []
    bad = [f'blocks {i + 1}-{i + 8}: {x}' for i in range(0, max(1, len(tab)), 8) for x in sh.entry(tab[i:i + 8], 'A', way=way)[0]]
    if any(v for _, v in sh.switches(ev, sh.BUSY)):
        bad.append('the busy wait was on')
    bad += lengths(ev, PLANS[name])
    tried = [i for i, e in enumerate(ev) if e[2] == 'live_settings' and e[3] == sh.HOLD][:3]
    bad += [f'the gate read again: {x}' for x in gate(ev[:tried[2]])[0]] if len(tried) == 3 else ['no try']
    bad += [f'block {i}: {b["missing"]:.1f} % of the frames without a pose' for i, b in enumerate(tab, 1) if b['missing'] is not None and b['missing'] > MAX_MISSING]
    pace = bw.mean([b['period'] for b in tab if not b['key'] and b['period']])
    if pace is not None and not PACE[name][0] <= pace <= PACE[name][1]:
        bad.append(f'not the scene asked for: {pace:.2f} ms a frame with the key at 0')
    bad += [f'block {i}: no step' for i, b in enumerate(tab, 1) if b['step'] is None]
    if stopped:
        bad.append(stopped)
    if exit_state[0] != 'PASS':
        bad.append(f'exit: {exit_state[1]}')
    d = differences(bw.pairs(tab)) if tab and all(b[k] is not None for b in tab for k in JUDGED) else {}
    if bad or not d:
        return 'INVALID', bad or ['no figures'], tab, d, way
    return (*decide(d), tab, d, way)


def together(verdicts):
    """verdicts: {scene: verdict} of those flown."""
    v = [verdicts.get(s, 'INVALID') for s in SCENES]
    return 'KILL' if 'KILL' in v else 'INVALID' if 'INVALID' in v else 'GO' if v == ['GO', 'GO'] else 'NOT RESOLVED'


def gate(ev):
    bad, seen = sh.gate(ev)
    return [b for b in bad if not b.endswith(NO_REFUSALS)], seen


def without_effect(pr):
    eff = {k: bw.mean([o[k] - z[k] for o, z in pr]) for k in JUDGED}
    return [(dict(o, **{k: o[k] - eff[k] for k in JUDGED}), z) for o, z in pr]


def relabelled(pr, add=None):
    """{answer: how many of all ways to call one side of each pair "key 1"}, with `add` put on that side."""
    out = {}
    for pick in itertools.product((0, 1), repeat=len(pr)):
        chosen = []
        for (x, y), s in zip(pr, pick):
            one, zero = (y, x) if s else (x, y)
            chosen.append(({k: one[k] + (add or {}).get(k, 0) for k in JUDGED}, zero))
        v, why = decide(differences([(o, {k: z[k] for k in JUDGED}) for o, z in chosen]))
        v = 'harm' if v == 'KILL' and why[0].startswith('harm') else v
        out[v] = out.get(v, 0) + 1
    return out


def check_set(pr, power=True):
    pr, rows = without_effect(pr), []
    r = relabelled(pr)
    rows.append((not r.get('GO') and r.get('harm', 0) <= 256, f'nothing changed: {r}'))
    r = relabelled(pr, {'pose': -4.0})
    rows.append(((not power or r.get('GO', 0) >= 2560) and r.get('KILL', 0) + r.get('harm', 0) <= 256, f'the pose 4 ms younger{"" if power else " (how many GO: not asked)"}: {r}'))
    r = relabelled(pr, {'pose': -4.0, 'late': 6.0, 'step': 4.0})
    rows.append((not r.get('GO'), f'the pose 4 ms younger, late +6, step +4: {r}'))
    d = differences(pr)
    rows.append((True, 'half widths (95 %): ' + ', '.join(f'{k} {d[k][2] - d[k][0]:.2f}' for k in JUDGED)))
    return rows


def cut(ev, bl, way, parts):
    """Pairs of the parts of blocks, in the order of the flight: the first parts of two blocks, the second ones, ..."""
    cuts = [[(v, t, a + i * (e - a) / parts, a + (i + 1) * (e - a) / parts) for v, t, a, e in bl] for i in range(parts)]
    tab = [more(ev, x, sh.table(ev, x, way or 'newest'), way) for x in cuts]
    if not way:
        for b in itertools.chain(*tab):
            b['pose'], b['missing'] = b['latency'], 0.0
    return [p for same in zip(*(bw.pairs(t) for t in tab)) for p in same]


def check(path, setting, on):
    ev = sh.read_events(path)
    if setting == sh.HOLD:
        bl = sh.blocks(ev, 'A')
        way = sh.way_of(ev, [(a, t1) for _, _, a, t1 in bl] or [(0, 0)])
        bad, _ = sh.entry(sh.table(ev, bl, way) if bl else [], 'A', way=way)
        sets = [('part A', cut(ev, bl, way, 3))] if bl else []
        b = sh.blocks(ev, 'B')
        way = sh.way_of(ev, [(a, t1) for _, _, a, t1 in b] or [(0, 0)])
        pr = cut(ev, b, way, 2) if b else []
        bad += sh.entry(sh.table(ev, b, way), 'B', way=way)[0] if b else ['no part B']
        sets += [('part B, first 12 pairs', pr[:12]), ('part B, last 12 pairs', pr[4:])]
    else:
        bl, way = bw.blocks(ev, setting, on), ''
        bad, _ = sh.entry(sh.table(ev, bl) if bl else [], 'A', pose=False)
        pr = cut(ev, bl, way, 2) if bl else []
        sets = [('first 12 pairs', pr[:12]), ('last 12 pairs', pr[4:])]
    rows = [(not bad and bool(bl), 'entry: ' + ('; '.join(bad) or 'every rule met'))]
    return rows + [(ok, f'{n}, {t}') for n, x in sets if x for ok, t in check_set(x, n != 'part A')]


def show(tab, d):
    f = lambda v: '-' if v is None else f'{v:.2f}'
    cols = JUDGED + SHOWN
    out = ['| block | key | frames | ' + ' | '.join(cols) + ' |', '|' + '---|' * (len(cols) + 3)]
    out += [f'| {i} | {b["key"]} | {b["frames"]} | ' + ' | '.join(f(b[k]) for k in cols) + ' |' for i, b in enumerate(tab, 1)]
    if d:
        out += ['', '| key 1 - key 0 | mean | lower | upper | lower 97.5 % | upper 97.5 % |', '|---|---|---|---|---|---|']
        out += [f'| {k} | ' + ' | '.join(f'{x:+.2f}' for x in v) + ' |' for k, v in d.items()]
        out += [f'| {k} (reported) | ' + ' | '.join(f'{x:+.2f}' for x in sh.bound([o[k] - z[k] for o, z in bw.pairs(tab)], {len(tab) // 2 - 1: T[len(tab) // 2 - 1][0]})) + ' | | |' for k in SHOWN if all(b[k] is not None for b in tab)]
    return out


def sha16():
    """Of this file and the two whose figures it judges, with LF."""
    import hashlib
    h = hashlib.sha256()
    for p in (os.path.abspath(__file__), os.path.abspath(sh.__file__), os.path.abspath(bw.__file__)):
        with open(p, 'rb') as fh:
            h.update(fh.read().replace(b'\r\n', b'\n'))
    return h.hexdigest()[:16]


def main_early(argv):
    import early as el
    a = el.args(argv)
    probs, info = el.common(a.arm, a.min_fps, module=False, need_marks=False)
    logs = sh.logs_of(a.arm)
    if not logs:
        return el.finish(probs + ['no OFXR flight log'], info)
    bad, seen = gate(sh.read_events(logs[-1]))
    return el.finish(probs + ([f'gate: {"; ".join(bad)}'] if bad else []), info + seen)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if '--early' in argv:
        import early as el
        return el.guarded(main_early, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--check', nargs=3)
    ap.add_argument('--dcs-logs', default='')
    ap.add_argument('--sha', action='store_true')
    a = ap.parse_args(argv)
    if a.sha:
        print(f'{sha16()}  {os.path.abspath(__file__)}')
        return 0
    if a.check:
        if not all(os.path.isfile(p) for p in a.check):
            print('no such log')
            return 2
        keys = (('1055', 237, 1), ('1239', sh.BUSY, sh.BUSY_US), ('2113', sh.HOLD, sh.HOLD_US))
        rows = [(ok, f'{n}: {t}') for (n, s, on), p in zip(keys, a.check) for ok, t in check(p, s, on)]
        st = 'PASS' if all(ok for ok, _ in rows) else 'FAIL'
        lines = [f'{"ok  " if ok else "FAIL"} {t}' for ok, t in rows]
        os.makedirs(os.path.join(HERE, ITEM), exist_ok=True)
        out = os.path.join(HERE, ITEM, f'check-{sha16()}.json')
        with open(out, 'w', encoding='utf-8') as fh:
            json.dump(dict(item=ITEM, verdict=st, reader_sha16=sha16(), checks=lines), fh, indent=1)
        print('\n'.join(lines))
        print(f'CHECK BEFORE THE FLIGHT {ITEM}: {st} -> {out}')
        return 0 if st == 'PASS' else 1
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --check <log> <log> <log> is needed')
        return 2
    import readout_block1 as rb
    import readout_verify2933 as v33
    verdicts, js, md = {}, {}, []
    for s in SCENES:
        arms = sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{s}_*')))
        logs = sh.logs_of(arms[-1]) if arms else []
        md += [f'## {s}', '']
        if not logs:
            md += ['not flown' if not arms else f'no OFXR flight log in {arms[-1]}', '']
            continue
        stopped = sh.stop_of(rb.run_json(arms[-1]), rb.WATCHDOG_TAG)
        ex, notes = v33.exit_row(arms[-1], a.run, a.dcs_logs or None)
        odd = v33.unproven(arms[-1], a.run, a.dcs_logs or None, MISSIONS[s])
        if odd and ex[0] == 'PASS':
            ex = ('FAIL', odd)
        v, why, tab, d, way = scene(sh.read_events(logs[-1]), s, ex, stopped)
        verdicts[s] = v
        js[s] = dict(verdict=v, reasons=why, way=way, blocks=tab, differences=d, log=logs[-1], exit=ex, stopped=stopped)
        md += [f'{v}' + (f': {"; ".join(why)}' if why else '') + f' (pose: {way})', '', logs[-1], ''] + (show(tab, d) if tab else ['no blocks'])
        md += ['', f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes] + ['']
    v = together(verdicts) if verdicts else 'NO DATA'
    md = [f'# readout {ITEM}: {v}', '', f'reader sha16 {sha16()}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, reader_sha16=sha16(), scenes=js), fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
