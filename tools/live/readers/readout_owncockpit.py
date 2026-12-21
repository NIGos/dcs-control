"""readout_owncockpit.py: queue Q64, the price of the own terrain renderer in the cockpit. One short start with the census of
readout_towncensus.py ([OwnCensus], measure only), the bench right before and right after it. It replaces block 2 of round 20261216-0220,
which flew the outside view, and takes both blocks again: nothing of that round's price is pooled with this one.

  py -3 -I readout_owncockpit.py --run <round> [--before <bench.txt>] [--after <bench.txt>]
       without them: <round>\\own-bench-before.txt and <round>\\own-bench-after.txt
  py -3 -I readout_owncockpit.py --early --arm <run>\\early --item owncockpit --arm-name cock

Writes <round>\\readout-owncockpit.md and .json. Exit 0 with any verdict, 2 on bad arguments.

PRE-REGISTERED 2026-12-16, before the flight; amendments only as dated paragraphs before the flight they apply to.

Flight      item owncockpit, arm cock: heavy_germany_f4.miz, frame generation, DLSS 5 and foveated DLSS off, uncapped, levers as shipped. F1 asked for
            at 20 s of mission time (the mission presses F2 at 15 s), settle 20 s, then Block 1 and Block 2, 150 s each, one after the other. No
            restart, no F11, no stack capture. Marks "block 1" and "block 2", and one mark of any name where block 2 ends.
Bench       run_proto.ps1 over the four scenes, once within 60 minutes before block 1 and once within 60 minutes after block 2 ends.

            Amended 2026-12-16, before the flight it applies to: each session starts with one run of s5c_cockpit_ramp that is thrown away (the
            same scene once gave 439 and 373 ns). No rule and no limit moves.

What round 20261216-0220 settled stays settled and is not asked again: the events (4.2 million looks, none without an event) and the buffers
(COPIES). What this flight sees can only take that back.

Own price   This day's bench, not the old mean: the mean of before and after, "copied", 5 % left to DCS, of the dearest scene. The bench counts when both sessions
            ran through (four scenes, each arm twice, exit 0), their two equal arms are within 30 ns in every scene, and before and after are
            within 50 ns. Otherwise: 0.546 us, and a verdict that 0.05 us up or down would change is OPEN.
            New, and against us: 0.025 us an item (swap test 20 ns, walking the list 5 ns) and 0.03 ms a frame (guard) are added. They are
            estimates, the bench does not hold them.
Net         as in readout_towncensus.py, with that price; the lower of the two blocks counts. The limits have not moved:
  CLOSED      net(3.5 %) < 1.0 ms
  PROTOTYPE   net(3.5 %) >= 1.5 and net(10 %) >= 1.0
  PARKED      otherwise
Cascades    as there, as an addition only.
KILL        one copied part of an item changed with no event, in any window.

INVALID     - anything readout_towncensus.py calls invalid in a window, or a block under 80 % of its 150 s
            - no camera log, or one that does not cover the blocks; the camera more than 10 m from the aircraft's own point at any time from the
              start of block 1 to the end of block 2; a mission restart between the two
            - another scene: a block's G-buffer items more than 5 % away from the 5,917 of round 20261216-0220, block 1
            - the two blocks' stock prices more than 0.05 us apart
NO VERDICT  - a value changed next to a shader reload that does not explain it, or an item that was ours is refused now
            - a busy PC: a program that is neither DCS, the headset's, the rig's nor Windows' own desktop took 0.3 cores or more on average over
              the blocks, or there is no load log. Such a load makes DCS's items dearer (about 1.07 us against 0.88 on 2026-12-14), so it
              flatters us: CLOSED stands all the same, PARKED and PROTOTYPE do not.
A buffer that changed with nothing telling of it: the price of the live read is taken instead ("live", or 0.591 us).
A shader reload in use has not been seen yet. The verdict says so until it has; it is asked for before the first draw, not before this verdict.
REPORT only: stock price per kind, the set of three, the tree packing, the clock speed (cpuperf.tsv), the programs and their cores.
--early ABORTs (exit 3) as in readout_towncensus.py, and when the camera is not in the cockpit.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_towncensus as rt     # noqa: E402

ITEM, ARM, PLAN = 'owncockpit', 'cock', {1: 150, 2: 150}
SCENES = ('s5c_cockpit_ramp', 's3a_f2_ramp', 's2b_low_f2', 's2c_low_f1')
OWN_US = {'copied': 0.546, 'live': 0.591}
EXTRA_US, GUARD_MS, ERR_US = 0.025, 0.03, 0.05
AA_NS, MOVED_NS, BENCH_MIN = 30, 50, 60
ITEMS, ITEMS_OFF, STOCK_OFF, FAR_M, CORES = 5917, 0.05, 0.05, 10, 0.3
OWN_PROGRAMS = re.compile(r'^(dcs|dcsvr.*|dcscontrol.*|pi_.*|piplay.*|piservice.*|pimax.*|platform_runtime.*|pwsh|dwm|csrss|system|idle|audiodg)$', re.I)
HEAD = re.compile(r'^== (?:\d+ )?(\w+?)(?:\.own)? (copied|live|again|plain|warm|gpu) exit (-?\d+) ==$')
FIVE = re.compile(r'^\s*left to DCS\s+5 %:\s+([\d.]+) \+-')


def when(s):
    return dt.datetime.fromisoformat(re.sub(r'(\.\d{6})\d+', r'\1', s.strip())).replace(tzinfo=None)


def text(p):
    if not p or not os.path.isfile(p):
        return []
    with open(p, encoding='utf-8-sig', errors='replace') as fh:
        return fh.read().splitlines()


def tsv(p):
    ls = [l.split('\t') for l in text(p)]
    return [dict(zip(ls[0], r)) for r in ls[1:] if len(r) == len(ls[0])] if ls else []


def bench(path):
    """(time, {arm: {scene: mean ns}}, what is wrong) of one session."""
    at, got, key, bad = None, {}, None, []
    for l in text(path):
        m = re.match(r'^session (?:of |\d+ )(\d{4}-\d\d-\d\d \d\d:\d\d)', l)
        at = dt.datetime.strptime(m[1], '%Y-%m-%d %H:%M') if m else at
        m = HEAD.match(l)
        if m:
            key = (m[2], m[1])
            if m[3] != '0':
                bad.append(f'{m[1]} {m[2]} ended with {m[3]}')
        m = FIVE.match(l)
        if m and key:
            got.setdefault(key, []).append(float(m[1]))
            key = None
    if at is None:
        return None, {}, ['no session']
    for a in ('copied', 'live', 'again'):
        bad += [f'{s} {a}: {len(got.get((a, s), []))} of 2 runs' for s in SCENES if len(got.get((a, s), [])) != 2]
    if bad:
        return at, {}, bad
    mean = {a: {s: sum(got[(a, s)]) / 2 for s in SCENES} for a in ('copied', 'live', 'again')}
    return at, mean, [f'{s}: two equal arms {abs(mean["live"][s] - mean["again"][s]):.0f} ns apart' for s in SCENES if abs(mean['live'][s] - mean['again'][s]) > AA_NS]


def own_price(before, after, arm, t1, t2):
    """(us an item without the extras, whether this day's bench counts, line)."""
    (a, x, bad1), (b, y, bad2) = bench(before), bench(after)
    bad = ['before: ' + s for s in bad1] + ['after: ' + s for s in bad2]
    if a and t1 and not dt.timedelta(minutes=-1) <= t1 - a <= dt.timedelta(minutes=BENCH_MIN):
        bad.append('the first is not within 60 minutes before block 1')
    if b and t2 and not dt.timedelta(minutes=-1) <= b - t2 <= dt.timedelta(minutes=BENCH_MIN):
        bad.append('the second is not within 60 minutes after block 2')
    if not bad:
        both = {s: (x[arm][s] + y[arm][s]) / 2 for s in SCENES}
        s = max(both, key=both.get)
        if max(abs(x[arm][q] - y[arm][q]) for q in SCENES) <= MOVED_NS:
            return both[s] / 1000, True, f'own price {both[s] / 1000:.3f} us ({arm}, {s}: before {x[arm][s]:.0f}, after {y[arm][s]:.0f} ns)'
        bad.append('a scene moved more than 50 ns between before and after')
    return OWN_US[arm], False, f'own price {OWN_US[arm]} us, the old mean: this day\'s bench does not count (' + '; '.join(bad[:4]) + ')'


def span(d):
    """Start of block 1 and end of block 2 by the marks."""
    ms = []
    for r in tsv(os.path.join(d, 'marks.tsv')):
        try:
            ms.append((when(r['time']), r['label'].strip()))
        except (KeyError, ValueError):
            pass
    one = [t for t, l in ms if l == 'block 1']
    two = [t for t, l in ms if l == 'block 2']
    if len(one) != 1 or len(two) != 1 or two[0] <= one[0]:
        return None, None
    later = [t for t, _ in ms if t > two[0]]
    return one[0], later[0] if later else two[0] + dt.timedelta(seconds=PLAN[2])


def camera(d, t1, t2):
    """What is wrong with the view. Without times (the early check): everything after 45 s of mission time."""
    pts, seen = [], {}
    for r in tsv(os.path.join(d, 'orbit.tsv')):
        try:
            p = float(r['real']), float(r['model']), float(r['camDist']), r['leg']
        except (KeyError, ValueError):
            continue
        pts.append(p)
        seen.setdefault(r['seq'], p[0])
    if not pts:
        return ['no camera log']
    if t1:
        # the log counts its own seconds; the rig's marks "orbit seq N" tell when its row N began (six marks of 20261216-0220 agree within 0.1 s)
        zero = []
        for r in tsv(os.path.join(d, 'marks.tsv')):
            m = re.match(r'orbit seq (\d+)', r.get('label', ''))
            if m and m[1] in seen:
                zero.append(when(r['time']) - dt.timedelta(seconds=seen[m[1]]))
        if not zero or max(zero) - min(zero) > dt.timedelta(seconds=2):
            return ['the camera log cannot be placed in time (no "orbit seq" mark that fits)']
        lo, hi = (t1 - min(zero)).total_seconds(), (t2 - min(zero)).total_seconds()
        mine = [p for p in pts if lo <= p[0] <= hi]
        if not mine or mine[0][0] > lo + 5 or mine[-1][0] < hi - 5 or any(b[0] - a[0] > 5 for a, b in zip(mine, mine[1:])):
            return ['the camera log does not cover the blocks']
    else:
        mine = [p for p in pts if p[1] >= 45]
        if not mine:
            return []
    out = []
    if len({p[3] for p in mine}) > 1 or any(b[1] < a[1] - 1 for a, b in zip(mine, mine[1:])):
        out.append('the mission was restarted inside the blocks')
    far = sum(p[2] > FAR_M for p in mine)
    if far:
        out.append(f'the camera was outside the cockpit in {100 * far / len(mine):.0f} % of the blocks')
    return out


def load(d, t1, t2):
    """({process: mean cores} of others' programs over the blocks, line); None when nothing was logged."""
    use, looks = {}, set()
    for r in tsv(os.path.join(d, 'load.tsv')):
        try:
            t = when(r['time'])
            if t1 <= t <= t2:
                looks.add(t)
                use[r['process']] = use.get(r['process'], 0.0) + float(r['cores'])
        except (KeyError, ValueError):
            pass
    if len(looks) < 0.7 * (t2 - t1).total_seconds() / 10 or not any(p.lower() == 'dcs' for p in use):
        return None, 'programs: no load log over the blocks'
    use = {p: v / len(looks) for p, v in use.items()}
    other = {p: v for p, v in use.items() if not OWN_PROGRAMS.match(re.sub(r'\.exe$', '', p, flags=re.I))}
    top = sorted(use.items(), key=lambda x: -x[1])[:8]
    return {p: v for p, v in other.items() if v >= CORES}, 'programs, cores on average: ' + ', '.join(f'{p} {v:.2f}' for p, v in top)


def clock(d, t1, t2):
    top = []
    for r in tsv(os.path.join(d, 'cpuperf.tsv')):
        try:
            if t1 <= when(r['time']) <= t2:
                top.append(max(float(v) for k, v in r.items() if k != 'time'))
        except (KeyError, ValueError):
            pass
    return f'clock: the fastest CPU at {sum(top) / len(top):.0f} % of its nominal speed on average ({min(top):.0f}-{max(top):.0f})' if top else 'clock: not logged'


def blocks(wins, group, own=None, extra=True):
    ps = [rt.price([w for w in wins if w['block'] == b and not w['last']], group, own) for b in PLAN]
    if group == 'gbuffer' and extra:
        ps = [p and dict(p, net=p['net'] - GUARD_MS, net10=p['net10'] - GUARD_MS) for p in ps]
    return ps


def decide(run, before, after):
    """(verdict, cascades, lines)"""
    rt.ITEM, rt.ARMS = ITEM, {ARM: PLAN}
    wins, faults = rt.read_arm(run, ARM)
    none = [sum(w['looks']['none'][i] for w in wins) for i in range(6)]
    if sum(none):
        return 'KILL (' + ', '.join(f'{p} {n} changed with no event' for p, n in zip(rt.PARTS, none) if n) + ')', 'KILL', [n for w in wins for n in w['notes']][:24]
    d = rt.arm_dir(run, ARM)
    t1, t2 = span(d) if d else (None, None)
    if d:
        faults += camera(d, t1, t2) + ([] if t1 else ['the marks "block 1" and "block 2" are not there once each'])
    if faults:
        return 'INVALID', 'INVALID', faults
    arm = 'live' if sum(w['looks']['bufs'][1] for w in wins) else 'copied'
    us, sure, said = own_price(before, after, arm, t1, t2)
    ps = blocks(wins, 'gbuffer', us + EXTRA_US)
    v, lines = rt.word(ps, 'gbuffer')
    c, cl = rt.word(blocks(wins, 'cascades'), 'cascades')
    busy, prog = load(d, t1, t2)
    lines += cl + [said + f', plus {EXTRA_US} us an item and {GUARD_MS} ms a frame', prog, clock(d, t1, t2)]
    if v == 'INVALID':
        return v, c, lines
    lines += rt.set_of_three(wins, us + EXTRA_US)
    items = [p['covered'] + p['left'] for p in ps]
    if any(abs(n - ITEMS) > ITEMS_OFF * ITEMS for n in items):
        return 'INVALID', 'INVALID', [f'another scene: {items[0]:.0f} and {items[1]:.0f} items a frame, {ITEMS} expected'] + lines
    if abs(ps[0]['our_us'] - ps[1]['our_us']) > STOCK_OFF:
        return 'INVALID', 'INVALID', ['the stock price moved by more than 0.05 us between the blocks'] + lines
    if not sure:
        ends = [rt.word(blocks(wins, 'gbuffer', us + EXTRA_US + e), 'gbuffer')[0] for e in (-ERR_US, ERR_US)]
        if ends != [v, v]:
            lines.append(f'{v} at {us} us, {ends[0]} at {ERR_US} less and {ends[1]} at as much more')
            v = 'OPEN'
    if v == 'CLOSED':
        return v, c, lines                                    # what follows can only make it worse
    beside = [sum(w['looks']['beside'][i] for w in wins) for i in range(6)]
    turned = sum(w['looks']['turned'][i] for w in wins for i, r in enumerate(rt.LEFT) if r in rt.TURNED)
    if sum(beside) or turned:
        return f'NO VERDICT ({sum(beside)} values changed next to a shader reload that does not explain it, {turned} items were ours and are refused now)', c, lines
    if busy is None or busy:
        return 'NO VERDICT (' + ('the load of other programs is not known' if busy is None else 'a busy PC: ' + ', '.join(f'{p} {n:.1f} cores' for p, n in busy.items())) + f'; it would be {v})', c, lines
    return v + ('' if sum(w['events']['shaders_seen'] for w in wins) else ' (shader reload not seen)'), c, lines


def early_check(argv):
    import early
    a = early.args(argv)
    view = [x for x in camera(a.arm, None, None) if 'cockpit' in x]
    return early.finish(view, []) if view else rt.early_check(argv)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--before', default='')
    ap.add_argument('--after', default='')
    a = ap.parse_args(argv)
    before, after = a.before or os.path.join(a.run, 'own-bench-before.txt'), a.after or os.path.join(a.run, 'own-bench-after.txt')
    v, c, lines = decide(a.run, before, after)
    d = rt.arm_dir(a.run, ARM)
    ws, _ = rt.tree_states(text(os.path.join(d, 'DcsQvCull.log'))) if d else ([], '')
    for b in PLAN:
        st = [s for x, last, s in ws if x == b and not last]
        lines.append(f'tree packing, block {b}: ' + (', '.join(f'{s} in {st.count(s)} windows' for s in dict.fromkeys(st)) or 'cannot be told'))
    md = [f'# Read-out Q64 own terrain renderer, cockpit price: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_owncockpit.py (rule in its docstring, 2026-12-16, before the flight).', '',
          f'**Verdict: {v}**', '', f'Cascades alone: {c}', ''] + [f'- {l}' for l in lines]
    if not v.startswith(('INVALID', 'KILL')):
        md += ['', 'The tables below take the old prices and leave out the two extras; the lines above are the verdict\'s.', ''] + rt.report([{ARM: rt.read_arm(a.run, ARM)}])
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': v, 'cascades': c, 'lines': lines, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {v} (cascades {c})')
    for l in lines:
        print('  ' + l)
    return 0


if __name__ == '__main__':
    sys.exit(main())
