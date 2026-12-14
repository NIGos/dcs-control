"""readout_vbpinpack.py: VB pin at creation WITH packed distant trees (the shipped BillboardPack) vs pin off, FG off, heavy,
CPU-bound (fly-r12-vbpin.ps1, 2026-12-11). Read only; standard library + readout_block1 / readout_block2 / readout_refly /
capcheck / readout_verify2933 (exit row) / early.

  py -3 -I readout_vbpinpack.py --run <round> [--dcs-logs <dir>]
  py -3 -I readout_vbpinpack.py --early --arm <run>\\early --item vbpinpack --arm-name vpN      (the rig's watchdog)

Writes <round>\\readout-vbpinpack.md / .json.

WHY THIS DESIGN. [D3D] BillboardPinAtCreation acts in CreateBuffer, i.e. when DCS creates the billboard VBs at a mission load
(vb_pin.h): it cannot be switched inside a loaded mission. So each block is a mission LEG: the key is written, the mission is
restarted (rig 'restart' step, at most 3 per DCS start), and the block is read after the new FLY. Per DCS start (arm vp1..vp6)
4 legs = 4 blocks in ABBA order (odd starts off on on off, even starts on off off on), pairs (block 1, block 2) and (block 3,
block 4) -> 2 pairs per start, 12 pairs over 6 starts. Packed distant trees stay as the app writes them (shipped: BillboardPack
and BillboardVbSpread from the profile, BillboardPrefilterCache=1): with packing configured the spread's per-draw hook stays
in (SpreadBypass), so this measures the pin's own GPU-address effect under the shipped trees, not the hook removal that the
12-09 vbpin GO (pin + pack OFF) measured.

PRE-REGISTERED (2026-12-11 01:45, before any flight of this item; the vbpin criterion of readout_refly.py reused):
  regime        heavy_germany_f4.miz, FG OFF, DLSS 5 OFF, HoldPose, the F2 15 s / F1 10 s lead in leg 1, cockpit view after
                every restart; settle 20 s after the leg's view, block 60 s (marks "block k on|off", SETTLE_S 8 s of
                readout_refly dropped at the block start), mark "load k" ends the block before the key write + restart.
  endpoint      frame interval ON - OFF per pair (perf ft mean of the block window, readout_refly.ft_of), one-sided 95 % t:
                GO upper < 0; PASS (non-inferior) upper < +0.15 ms; KILL lower > 0; else NOT RESOLVED. MIN_PAIRS 8 clean.
  INVALID       (a) the A/A: mean over starts of |block of leg 1 - block of leg 4| (the same state, 3 loads apart) > 0.50 ms;
                (b) not CPU-bound: CPU share of the perf verdict seconds over all OFF blocks < 0.60;
                (c) engagement: an ON block whose leg has no "vb pin: load total: N billboard-size VBs ..., P pinned" line with
                P > 0 between the leg's start (start / "leg k FLY") and the block's end, or an OFF block whose leg has such a
                line with P > 0 (the restart did not re-create the VBs, or the key did not switch). A block failing (c) makes
                its pair not clean; fewer than MIN_PAIRS clean pairs = INVALID (an instrument / design failure, never NO-GO).
                (d) a dirty block (readout_block2.dirty: user active, other processes, governor, DCS not in front) is not
                clean.
  exit          every arm: exitrule clean / report; a KILL with the pin engaged at exit = KILL of the lever; other = REPORT.
  REPORT        render-thread ms per frame, DCS GPU use %, GPU busy ms per frame (ON - OFF), fallbacks / parked per ON leg.
--early ABORT: early.common + the first leg's engagement once its block mark exists.

AMENDMENT 2026-12-14 (test audit Codex A7; labelled). The exit rule above was printed but never applied. Now: a crash / kill exit
with the pin engaged at exit (the last load-total line of the arm has P > 0) = KILL; with the pin off, or not knowable, the
item cannot read better than NOT RESOLVED unless the arm's exit is clean / report; a rig error counts the same way. The 60 s
blocks and limits are unchanged.
"""
import argparse
import datetime as dt
import json
import math
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_block2 as rb2      # noqa: E402
import readout_refly as rf        # noqa: E402
import capcheck as cc             # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'vbpinpack'
ARMS = [f'vp{i}' for i in range(1, 7)]
MIN_PAIRS = 8
AA_LIMIT = 0.50
NI = 0.15
CPU_MIN = 0.60
PIN_RX = re.compile(r'vb pin: load total: (\d+) billboard-size VBs.*?, (\d+) pinned to a fast address, (\d+) fallback')


def t95(n):
    return rf.t95(n)


def leg_starts(arm):
    mk = rb.marks(arm)
    if not mk:
        return []
    return [mk[0][0]] + [t for t, l in mk if re.match(r'leg \d+ FLY', l)]


def pins_in(tl, s, e):
    return [(int(m.group(1)), int(m.group(2)), int(m.group(3))) for t, l in tl if s <= t <= e for m in [PIN_RX.search(l)] if m]


def exit_class(arm, st, d, tl):
    """'' clean, 'kill' (crash or kill with the pin engaged at exit), 'cap' (any other exit that is not clean)."""
    if st == 'PASS':
        return ''
    p = pins_in(tl, dt.datetime.min, dt.datetime.max)
    crash = 'exitrule kill' in d or re.search(r'crash|frozen|exited|died', d, re.I)
    return 'kill' if crash and p and p[-1][1] > 0 else 'cap'


def read_arm(arm):
    r = rf.read_arm(arm, 'vbpin_p')     # blocks, rows (ft, rt, dcs, gbusy), pairs by (2p-1, 2p)
    tl = r['tl']
    ls = leg_starts(arm)
    for k, row in r['rows'].items():
        leg0 = max([t for t in ls if t <= row['m']], default=None)
        p = pins_in(tl, leg0, row['e']) if leg0 else []
        pinned = sum(x[1] for x in p)
        row['pins'] = p
        if row['w'] == 'on' and not pinned:
            row['why'].append(f'ON leg without pinned VBs ({len(p)} load-total line(s))')
        if row['w'] == 'off' and pinned:
            row['why'].append(f'OFF leg with {pinned} pinned VBs')
    for pr in r['pairs']:
        pr['clean'] = not pr['on']['why'] and not pr['off']['why']
    return r


def stats(d):
    n = len(d)
    if n < 2:
        return None
    m = statistics.fmean(d)
    sd = statistics.stdev(d)
    h = t95(n - 1) * sd / math.sqrt(n)
    return m, sd, m - h, m + h, n


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    notes, pairs, aa, cpu_n, cpu_c, kills, caps = [], [], [], 0, 0.0, [], []
    found = 0
    for name in ARMS:
        arm, _ = v33.find_arm(a.run, ITEM, name)
        if not arm:
            notes.append(f'{name}: no arm folder')
            continue
        found += 1
        r = read_arm(arm)
        rows = r['rows']
        for k in sorted(rows):
            x = rows[k]
            pin = '; '.join(f'{p[1]}/{p[0]} pinned, {p[2]} fallback' for p in x['pins']) or 'no load-total line'
            notes.append(f'{name} block {k} {x["w"]}: ft {rf.f3(x["ft"], 2, False) if x["ft"] else "n/a"} ms, rt {x["rt"]}, pins: {pin}'
                         + (f'; NOT CLEAN: {"; ".join(x["why"])}' if x['why'] else ''))
        if 1 in rows and 4 in rows and rows[1]['ft'] and rows[4]['ft']:
            aa.append(abs(rows[4]['ft'] - rows[1]['ft']))
        offs = [(x['s'], x['e']) for x in rows.values() if x['w'] == 'off']
        sh, n = rf.cpu_share(r['tl'], offs)
        if sh is not None:
            cpu_c += sh * n; cpu_n += n
        pairs += [dict(pr, arm=name) for pr in r['pairs']]
        st, d = v33.exit_row(arm, a.run, a.dcs_logs)[0]
        notes.append(f'{name} exit: {st} {d}')
        cl = exit_class(arm, st, d, r['tl'])
        if cl:
            (kills if cl == 'kill' else caps).append(f'{name}: {d}')
    clean = [p for p in pairs if p['clean'] and p['on']['ft'] and p['off']['ft']]
    d = [p['on']['ft'] - p['off']['ft'] for p in clean]
    s = stats(d)
    cpu = cpu_c / cpu_n if cpu_n else None
    aa_m = statistics.fmean(aa) if aa else None
    lines = [f'A/A (leg 1 vs leg 4, same state): mean |diff| {aa_m:.3f} ms over {len(aa)} start(s) (limit {AA_LIMIT})' if aa_m is not None else 'A/A: no start with legs 1 and 4',
             f'CPU-bound gate: CPU share {cpu:.2f} of {cpu_n} OFF-block perf verdict seconds (need >= {CPU_MIN})' if cpu is not None else 'CPU-bound gate: no verdict seconds',
             f'pairs: {len(clean)} clean of {len(pairs)}']
    if s:
        lines.append(f'frame interval ON - OFF: mean {s[0]:+.3f} ms, sd {s[1]:.3f}, one-sided 95 % [{s[2]:+.3f}, {s[3]:+.3f}], n {s[4]} (GO upper < 0, PASS upper < +{NI}, KILL lower > 0)')
    for lab, key in (('render thread ms/frame', 'rt'), ('DCS GPU use %', 'dcs'), ('DCS GPU busy ms/frame', 'gbusy')):
        dd = [p['on'][key] - p['off'][key] for p in clean if p['on'].get(key) is not None and p['off'].get(key) is not None]
        ss = stats(dd)
        if ss:
            lines.append(f'REPORT {lab} ON - OFF: mean {ss[0]:+.3f}, one-sided 95 % [{ss[2]:+.3f}, {ss[3]:+.3f}] ({ss[4]} pairs)')
    if not found:
        verdict = 'NO DATA'
    elif kills:
        verdict = 'KILL (exit with the pin engaged)'
    elif aa_m is None or aa_m > AA_LIMIT:
        verdict = 'INVALID (A/A)'
    elif cpu is None or cpu < CPU_MIN:
        verdict = 'INVALID (not CPU-bound)'
    elif len(clean) < MIN_PAIRS or not s:
        verdict = f'INVALID ({len(clean)} clean pairs < {MIN_PAIRS})'
    elif s[2] > 0:
        verdict = 'KILL'
    elif s[3] < 0:
        verdict = 'GO'
    elif s[3] < NI:
        verdict = 'PASS (non-inferior)'
    else:
        verdict = 'NOT RESOLVED'
    if caps and verdict in ('GO', 'PASS (non-inferior)'):
        verdict = 'NOT RESOLVED (exit not proven clean)'
    if kills or caps:
        lines.append('exit not clean: ' + ' | '.join(kills + caps))
    md = [f'# Read-out vbpinpack (pin with packed trees): {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_vbpinpack.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {verdict}**', ''] + [f'- {x}' for x in lines] + ['', '## Blocks', ''] + [f'- {n}' for n in notes] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'stats': s, 'aa': aa_m, 'cpu': cpu, 'pairs': len(clean),
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict}')
    return 0


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    mk = rb.marks(a.arm)
    b1 = next(((t, l) for t, l in mk if re.match(r'^block 1 (on|off)$', l)), None)
    if b1:
        p = pins_in(tl, mk[0][0], b1[0] + dt.timedelta(seconds=30))
        pinned = sum(x[1] for x in p)
        on = b1[1].endswith('on')
        if on and not pinned:
            probs.append('block 1 ON: no pinned billboard VBs at the load')
        if not on and pinned:
            probs.append(f'block 1 OFF: {pinned} pinned VBs')
        info.append(f'block 1 {b1[1]}: {pinned} pinned')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(main())
