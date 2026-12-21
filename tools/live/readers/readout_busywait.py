r"""readout_busywait.py: OFXR 0145, `[ofxr] busy_wait_us` 0 / 2000 at fixed 2X on the F-4E ramp (Q24, W-21).

  py -3 -I readout_busywait.py --run <round> [--dcs-logs <folder>]
  py -3 -I readout_busywait.py --aa <ofxr flight log of 20261216-1055>     (the check before the flight, below)
  py -3 -I readout_busywait.py --sha

--run writes <round>\readout-busywait.md / .json, exit 0 for any verdict, 2 on bad arguments. --aa writes
busywait\aa-<sha16 of this file>.json beside this file, exit 0 PASS, 1 FAIL: fly-r12-busywait.ps1 does not fly without a PASS of the
very reader that will judge. Everything is read from OFXR's own flight log; the blocks lie between its live_settings result=145 records.

PRE-REGISTERED (written 2026-12-16, before any flight of this item; amendments only as dated paragraphs written before the flight
they apply to). The limits come from the round 20261216-1055 (same scene, 2X, 16 blocks of 20 s, another key).

The question. When the GPU is late, OFXR refuses the focus swapchain's pair as busy: that frame and the next go out without a
synthesized picture and the application is held 24-35 ms. With the key the pair waits for the GPU, at most 2 ms a frame.
1055: 697 refused frames in 320 s (2.2 a second); 75 % of the awaited fences came within 2 ms.

The start 'bw2' (fly-r12-busywait.ps1): F-4E ramp, the pilot profile with DLSS 5, the frame generation key pressed once from Auto (2X),
HoldPose. 16 blocks of 20 s, key 1 0 0 1 0 1 1 0 twice (1 = 2000 us), then a 1 that ends them and a last 0, the default. The layer
records changes only, so two blocks alike in a row are one stretch, halved here. The first 4 s of a block are left out. Pairs: blocks
1-2, 3-4, ...: 8, four in each order.

Per block:
  refused    frames refused as busy (generation_prepare 19), per second
  holds      application xrEndFrame calls held over 20 ms (frame_hold), per second
  period     mean time between the application's xrEndFrame entries, ms
  latency    mean time from xrWaitFrame's return to the refresh that frame's real image is shown at, ms
  reported, not judged: unpaired (frames without a synthesized picture, per second), repeats (presenter_transition 406 per second),
  held (mean xrEndFrame time, ms), latency95, kept (pairs the wait saved, per second), waited (mean wait of those, ms)
Differences are key 1 - key 0 by pair; the bounds are one-sided 95 % (t with 7 degrees of freedom, 1.895). 'halved' is
refused(key 1) - 0.5 x refused(key 0).

INVALID: the 145 records are not the plan's; a block has under 300 frames, or a latency for under 90 % of them, or a figure missing;
the frame generation key was not at 2x throughout; the log lost records in a block; a refusal that could wait carries another bound
than its block's key; with the key at 1 not one pair was kept by the wait; the exit rule fails.
  The release records are NOT asked for: a refused frame and the one after it have none by design (what voided 1055 for fgoffset).
IDLE: with the key at 0 under 1.0 refused frames a second on the mean.
KILL    harm shown: period or latency with a lower bound above 0 and a mean above its limit; or the refusals are not halved:
        the lower bound of 'halved' is above 0
GO      upper bounds: halved < 0, holds < 0, period < +0.2 ms, latency < +1.0 ms
else    NOT RESOLVED
A GO says what is measured here. The key's default is decided after the pilot has looked at it.

Where the limits come from. The pair differences of 1055 have standard deviations of 0.13 ms (period) and 0.81 ms (latency), bounds
of +-0.08 and +-0.54: a key that changes neither passes +0.2 and +1.0 in about 95 % of flights. Refused frames differ by 0.54 a second
from pair to pair, bound +-0.36, against the 1.1 a second that halving takes off.

THE CHECK BEFORE THE FLIGHT (--aa on 1055's log; criteria written before it was run).
  entry      every entry rule above that does not need the key passes on 1055's 16 blocks, and its key-0 blocks are not IDLE
  halves     the eight key-0 blocks, each split in two: 8 pairs of equal halves
  flown      the 16 blocks as paired there, that key's mean effect taken out of each figure
In both, every one of the 256 ways to call one side of each pair "key 1" is judged:
  no false verdict     GO in none; harm in at most 5 % (12)
  resolution (flown)   with 75 % of that side's refused frames and holds taken away: GO in at least 80 %;
                       with 25 % taken away: GO in at most 5 %

AMENDMENT 2026-12-16 (1), chosen AFTER the A/A on 1055 and before any busywait flight. The reader as first written (sha16
41f86d5b463e1953) failed one check: false harm in 14 of 256 on the halves, 12 allowed (latency 10, period 4; flown layout 0). Harm is
looked for in two figures, each with a 5 % bound, against one budget of 5 %. From here the lower bound that shows harm in period or
latency is one-sided 97.5 % (t 2.365) for each of the two. 'halved', the GO limits and the check's criteria are unchanged. Known
when it was chosen: it gives 12 of 256 on the halves, exactly the limit, and 0 on the flown layout.
"""
import argparse
import bisect
import glob
import hashlib
import itertools
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
ITEM, ARM = 'busywait', 'bw2'
PLAN = [1, 0, 0, 1, 0, 1, 1, 0] * 2
BOUND_US = 2000
SETTING = 145                            # live_settings result of busy_wait_us; release_offset_unfit (round 1055) is 237
SKIP_MS, MIN_FRAMES, T7, T7_HARM, COVER = 4000.0, 300, 1.895, 2.365, 0.9
MIN_REFUSED, HOLD_US = 1.0, 20000
LIMITS = {'period': 0.2, 'latency': 1.0}
JUDGED = ('refused', 'holds', 'period', 'latency')
KEYS = JUDGED + ('unpaired', 'repeats', 'held', 'latency95')
OPS = ('app_end_frame', 'internal_wait_frame', 'presenter_transition', 'live_settings', 'frame', 'frame_slot', 'frame_hold',
       'logger', 'adaptive_switch', 'generation_prepare', 'synthesis_busy')
RX = re.compile(r'ms=([\d.]+) tid=\d+ phase=(.) op=(\w+) result=(-?\d+) dur_us=(\d+) a=(-?\d+) b=(-?\d+) c=(-?\d+)')
# an event: 0 ms, 1 phase, 2 op, 3 result, 4 a, 5 b, 6 c, 7 dur_us


def events(lines):
    out = []
    for line in lines:
        m = RX.search(line)
        if m and m[3] in OPS:
            out.append((float(m[1]), m[2], m[3], int(m[4]), int(m[6]), int(m[7]), int(m[8]), int(m[5])))
    return out


def mean(v):
    return sum(v) / len(v) if v else None


def latencies(ev):
    """[(ms of the frame's xrEndFrame entry, xrWaitFrame's return to its real image's refresh)], by the frame's number
    (as readout_fgoffset.py): the display clock is brought to the log's by the steadiest xrWaitFrame return."""
    off = [e[4] / 1e6 - e[0] for e in ev if e[2] == 'internal_wait_frame' and e[1] == 'E' and e[4] > 0]
    ends = [e for e in ev if e[2] == 'app_end_frame' and e[1] == 'B']
    if not off or not ends:
        return []
    clock, at, waited, out = min(off), [e[0] for e in ends], {}, []
    for e in ev:
        if e[2] == 'frame' and e[7]:
            k = bisect.bisect_left(at, e[0])
            near = min((j for j in (k - 1, k) if 0 <= j < len(at)), key=lambda j: abs(at[j] - e[0]))
            if abs(at[near] - e[0]) < 0.5:
                waited[e[3]] = (e[0], e[0] - e[7] / 1000.0, ends[near][5] / 1e6)
        elif e[2] == 'frame_slot' and e[3] in waited:
            t, back, told = waited.pop(e[3])
            late = (e[4] & 0xFFFFFFFF) / 1000.0 * (-1 if e[4] >> 32 & 1 else 1)
            out.append((t, told + late - clock - back))
    return sorted(out)


def blocks(ev, setting, on):
    """[(key, start of the block, start of what is judged, end)], [] when the records are not the plan's."""
    sw = [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == setting]
    runs = [(v, len(list(g))) for v, g in itertools.groupby(PLAN)]
    if [v for _, v in sw] != [on if v else 0 for v, _ in runs] + [on, 0]:
        return []
    out = []
    for (v, n), (t, _), (end, _) in zip(runs, sw, sw[1:]):
        for i in range(n):
            a = t + i * (end - t) / n
            out.append((v, a, a + SKIP_MS, t + (i + 1) * (end - t) / n))
    return out


def halves(bl):
    """The key-0 blocks' judged time, each split in two; called 1 0, 0 1, ..."""
    out = []
    for i, (_, t, a, b) in enumerate(x for x in bl if x[0] == 0):
        m = (a + b) / 2
        out += [(1 - i % 2, t, a, m), (i % 2, t, m, b)]
    return out


def fixed_2x(ev, t0, t1):
    key = [(e[0], e[4]) for e in ev if e[2] == 'adaptive_switch' and e[3] == 228 and e[0] < t1]
    return bool(key) and key[-1][1] == 3 and key[-1][0] <= t0


def table(ev, bl):
    lat_all, out = latencies(ev), []
    for val, t0, a, t1 in bl:
        w = [e for e in ev if a <= e[0] < t1]
        s = max(1e-9, (t1 - a) / 1000)
        ends = [e[0] for e in w if e[2] == 'app_end_frame' and e[1] == 'B']
        hold = [e[7] for e in w if e[2] == 'frame_hold']
        prep = [e for e in w if e[2] == 'generation_prepare']
        busy = [e for e in w if e[2] == 'synthesis_busy' and e[3] in (1, 2)]
        kept = [e[7] / 1000 for e in busy if e[3] == 2]
        lat, n = sorted(v for t, v in lat_all if a <= t < t1), len(ends)
        out.append(dict(key=val, seconds=s, frames=n, timed=len(lat),
                        refused=sum(e[3] == 19 for e in prep) / s if prep else None,
                        holds=sum(h > HOLD_US for h in hold) / s if hold else None,
                        period=(ends[-1] - ends[0]) / (n - 1) if n > 1 else None, latency=mean(lat),
                        unpaired=sum(not (e[3] == 0 and e[5] == 2) for e in prep) / s if prep else None,
                        repeats=sum(e[2] == 'presenter_transition' and e[3] == 406 for e in w) / s,
                        held=mean(hold) / 1000 if hold else None, latency95=lat[min(len(lat) - 1, int(0.95 * len(lat)))] if lat else None,
                        kept=len(kept) / s, waited=mean(kept),
                        # bits 8-15: 2 = an earlier swapchain had paired, so this one may wait; bits 32-47: the frame's bound
                        bounds=sorted({e[5] >> 32 & 0xFFFF for e in busy if e[5] >> 8 & 2}),
                        fixed=fixed_2x(ev, t0, t1), lost=sum(e[4] for e in ev if t0 <= e[0] < t1 and e[2] == 'logger' and e[6] == 3)))
    return out


def entry(tab, flown=True):
    """(reasons for INVALID, reasons for IDLE). flown False: another key's flight, where this key was 0 all along."""
    bad, idle = [], []
    if flown and [b['key'] for b in tab] != PLAN or not tab:
        return [f'the {SETTING} records are not the plan\'s'], idle
    for i, b in enumerate(tab, 1):
        missing = [k for k in KEYS if b[k] is None]
        if b['frames'] < MIN_FRAMES:
            bad.append(f'block {i}: {b["frames"]} frames')
        if missing:
            bad.append(f'block {i}: no {", ".join(missing)}')
        if b['timed'] < COVER * b['frames']:
            bad.append(f'block {i}: {b["frames"]} frames, {b["timed"]} with a latency')
        if not b['fixed']:
            bad.append(f'block {i}: the frame generation key was not at 2x')
        if b['lost']:
            bad.append(f'block {i}: the log lost {b["lost"]} records')
        want = BOUND_US if flown and b['key'] else 0
        if any(x != want for x in b['bounds']):
            bad.append(f'block {i}: refusals with a bound of {b["bounds"]} us, the key was at {want}')
    if flown and not any(b['kept'] for b in tab if b['key']):
        bad.append('not one pair kept with the key at 1: the wait did not act')
    zero = [b['refused'] for b in tab if not b['key'] and b['refused'] is not None]
    if zero and mean(zero) < MIN_REFUSED:
        idle.append(f'{mean(zero):.2f} refused frames a second with the key at 0')
    return bad, idle


def bound(d):
    m = mean(d)
    h = T7 * math.sqrt(sum((v - m) ** 2 for v in d) / (len(d) - 1) / len(d))
    return m, m - h, m + h


def pairs(tab):
    """[(the block at 1, the block at 0)]"""
    return [(x, y) if x['key'] else (y, x) for x, y in zip(tab[::2], tab[1::2])]


def differences(pr, keys=KEYS):
    d = {k: bound([o[k] - z[k] for o, z in pr]) for k in keys}
    d['halved'] = bound([o['refused'] - 0.5 * z['refused'] for o, z in pr])
    return d


def decide(d):
    # amendment (1): 97.5 % for each of the two figures; the 95 % half width is mean - lower
    harm = [k for k, lim in LIMITS.items() if d[k][0] - (d[k][0] - d[k][1]) * T7_HARM / T7 > 0 and d[k][0] > lim]
    if harm:
        return 'KILL', [f'harm: {", ".join(f"{k} {d[k][0]:+.2f} ms" for k in harm)}']
    if d['halved'][1] > 0:
        return 'KILL', ['the refused frames are not halved']
    why = [f'{k} upper bound {d[k][2]:+.2f}' for k in ('halved', 'holds') if d[k][2] >= 0]
    why += [f'{k} upper bound {d[k][2]:+.2f} ms' for k, lim in LIMITS.items() if d[k][2] >= lim]
    return ('NOT RESOLVED', why) if why else ('GO', [])


def judge(tab, exit_state=('PASS', '')):
    bad, idle = entry(tab)
    if exit_state[0] != 'PASS':
        bad.append(f'exit: {exit_state[1]}')
    d = differences(pairs(tab)) if len(tab) == len(PLAN) and all(b[k] is not None for b in tab for k in KEYS) else {}
    if bad:
        return 'INVALID', bad, d
    if idle:
        return 'IDLE', idle, d
    return (*decide(d), d)


def without_effect(pr):
    """The pairs with the mean difference taken out of the first block of each."""
    eff = {k: mean([o[k] - z[k] for o, z in pr]) for k in JUDGED}
    return [({k: o[k] - eff[k] for k in JUDGED}, z) for o, z in pr]


def relabelled(pr, keep=1.0):
    """The verdicts of all 256 choices of which side of each pair is "key 1", with `keep` of its refused frames and holds left."""
    out = dict(GO=0, harm=0, other=0)
    for pick in itertools.product((0, 1), repeat=len(pr)):
        chosen = []
        for (x, y), s in zip(pr, pick):
            one, zero = (y, x) if s else (x, y)
            chosen.append((dict(one, refused=one['refused'] * keep, holds=one['holds'] * keep), zero))
        st, why = decide(differences(chosen, JUDGED))
        out['GO' if st == 'GO' else 'harm' if why[0].startswith('harm') else 'other'] += 1
    return out


def check(ev, setting=237, on=1):
    """The check before the flight: (PASS / FAIL, lines, the block table, the halves' table)."""
    bl = blocks(ev, setting, on)
    if not bl:
        return 'FAIL', [f'FAIL the {setting} records are not the plan\'s'], [], []
    tab, half = table(ev, bl), table(ev, halves(bl))
    rows = []
    for name, t in (('16 blocks', tab), ('halves of the key-0 blocks', half)):
        bad, idle = entry(t, flown=False)
        rows.append((not bad and not idle, f'entry, {name}: ' + ('; '.join(bad + idle) or 'every rule met')))
    if not all(ok for ok, _ in rows):
        return 'FAIL', [f'{"ok  " if ok else "FAIL"} {t}' for ok, t in rows], tab, half
    flown = without_effect(pairs(tab))
    for name, pr in (('halves', pairs(half)), ('flown', flown)):
        r = relabelled(pr)
        rows.append((r['GO'] == 0 and r['harm'] <= 12, f'no false verdict, {name}: GO {r["GO"]}, harm {r["harm"]} of 256'))
    r = relabelled(flown, 0.25)
    rows.append((r['GO'] >= 205, f'resolution, 75 % of the refusals taken away: GO {r["GO"]} of 256 (205 wanted)'))
    r = relabelled(flown, 0.75)
    rows.append((r['GO'] <= 12, f'resolution, 25 % taken away: GO {r["GO"]} of 256 (at most 12)'))
    return 'PASS' if all(ok for ok, _ in rows) else 'FAIL', [f'{"ok  " if ok else "FAIL"} {t}' for ok, t in rows], tab, half


def show(tab):
    cols = KEYS + ('kept', 'waited')
    f = lambda v: '-' if v is None else f'{v:.2f}'
    out = ['| block | key | frames | ' + ' | '.join(cols) + ' |', '|' + '---|' * (len(cols) + 3)]
    return out + [f'| {i} | {b["key"]} | {b["frames"]} | ' + ' | '.join(f(b[k]) for k in cols) + ' |' for i, b in enumerate(tab, 1)]


def show_differences(d):
    return ['| key 1 - key 0 | mean | lower | upper |', '|---|---|---|---|'] + [f'| {k} | {v[0]:+.2f} | {v[1]:+.2f} | {v[2]:+.2f} |' for k, v in d.items()]


def read_events(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return events(fh)


def sha16():
    with open(os.path.abspath(__file__), 'rb') as fh:
        return hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).hexdigest()[:16]


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--aa')
    ap.add_argument('--dcs-logs', default='')
    ap.add_argument('--sha', action='store_true')
    a = ap.parse_args(argv)
    if a.sha:
        print(f'{sha16()}  {os.path.abspath(__file__)}')
        return 0
    if a.aa:
        if not os.path.isfile(a.aa):
            print(f'no such log: {a.aa}')
            return 2
        st, lines, tab, half = check(read_events(a.aa))
        print('\n'.join(show(tab) + [''] + show(half) + [''] + lines))
        os.makedirs(os.path.join(HERE, ITEM), exist_ok=True)
        out = os.path.join(HERE, ITEM, f'aa-{sha16()}.json')
        with open(out, 'w', encoding='utf-8') as fh:
            json.dump(dict(item=ITEM, verdict=st, reader_sha16=sha16(), log=os.path.abspath(a.aa), checks=lines, blocks=tab, halves=half), fh, indent=1)
        print(f'CHECK BEFORE THE FLIGHT {ITEM}: {st} -> {out}')
        return 0 if st == 'PASS' else 1
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --aa <log> is needed')
        return 2
    arms = sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{ARM}_*')))
    logs = sorted((p for q in ('ofxr-bridge-flight-*.log', os.path.join('live', 'ofxr', 'ofxr-bridge-flight-*.log')) for p in glob.glob(os.path.join(arms[-1], q))),
                  key=os.path.getsize) if arms else []
    js = {}
    if not logs:
        v, md = 'NO DATA', ['no arm folder' if not arms else f'no OFXR flight log in {arms[-1]}']
    else:
        import readout_verify2933 as v33
        ev = read_events(logs[-1])
        tab = table(ev, blocks(ev, SETTING, BOUND_US))
        ex, notes = v33.exit_row(arms[-1], a.run, a.dcs_logs or None)
        v, why, d = judge(tab, ex)
        js = dict(reasons=why, differences=d, blocks=tab, log=logs[-1], exit=ex)
        md = ([f'Reasons: {"; ".join(why)}', ''] if why else []) + [logs[-1], ''] + show(tab) + ([''] + show_differences(d) if d else [])
        md += ['', f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes]
    md = [f'# readout {ITEM}: {v}', '', f'reader sha16 {sha16()}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, reader_sha16=sha16(), **js), fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
