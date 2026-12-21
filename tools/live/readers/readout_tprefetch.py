"""readout_tprefetch.py: queue Q61 (docs/MEASUREMENTS.md), the terrain item list read ahead ([D3D] TerrainPrefetch), flown by
fly-r12-tprefetch.ps1 on the CPU-bound heavy start, frame generation off.

  py -3 -I readout_tprefetch.py --run <round> [--first <earlier round>] [--engine-dir <live folder>] [--repo <checkout>]
                                [--heavy-mission <name>] [--dcs-logs <folder>]
  py -3 -I readout_tprefetch.py --early --arm <run>\\early --item tprefetch --arm-name tp [--engine-dir <live folder>]

Writes <round>\\readout-tprefetch.md and .json ({"item", "verdict", ...}). Exit 0 with any verdict, 2 on bad arguments. The
pairs, the A/A, the switch confirmations, the clean windows and the exit rule are readout_refly.py's engine, unchanged, as in
readout_pboost.py.

PRE-REGISTERED (written 2026-12-15, before any flight; amendments only as dated paragraphs before the flight they apply to).

Exactness: by construction. The lever only issues prefetch instructions and reads what DCS's own call reads later in the same
call on the same thread; a failed read turns it off and is a KILL here.

The start: heavy_germany_f4.miz, FG off, DLSS 5 off, foveated DLSS off, uncapped, HoldPose, F2 15 s / F1 10 s lead, the start
keys of block5\\cum_heavy.json, [D3D] TerrainPrefetchAhead 16 and TerrainPrefetchSpanSec 5 for the whole start; settle 20 s; A/A
2 x 45 s at 0; 32 x 40 s (off on on off on off off on, x4) with [D3D] TerrainPrefetch 0 / 1 written live: 16 pairs; ~28 min.

What is measured, per pair of clean blocks (8 s settle), ON - OFF:
  span   the item loops of TerrainRenderable::render on the render thread, ms per frame: the module's "terrain span:" lines that
         lie in the block and cover only it, weighted by their frames. The hook and the clock are in on both sides; the
         read-ahead itself is inside the ON span.
  FI     the frame interval (the engine's).
The hook's own cost, the same on both sides, would be paid by a shipped lever: hook_ns (measured at install) x items per frame
is added to both differences. net span = span + hook, net FI = FI + hook; the gain is minus the net span. Every bound is a
one-sided 97.5 % t bound on the pairs.

Validity (else INVALID): the engine's rules (A/A within 0.50 ms, not capped, CPU-bound, every switch confirmed); every clean ON
block has lines with on=1, steps at least 99 % of the items and something asked for, and none with on=0; OFF the reverse, with
0 steps; no observer on the hook. A block with fewer than 3 span lines drops its pair. Only an INVALID start is flown again in
its own place.
Verdict (amended 2026-12-15, before any flight: the first rule let two endpoints and two looks give GO, up to 20 % false GO):
  KILL      fault=1 in any line; the exit rule's kill. At any number of pairs.
  MORE PAIRS  fewer than 12 pairs clean in both.
  KILL      the guard: the lower bound of net FI is above 0 (slower: a bound, never a mean). The frame interval never gives GO.
  GO        the lower bound of the gain is above 0.05 ms (an exit not proven clean: NOT RESOLVED).
  KILL      the upper bound of the gain is under 0.05 ms.
  MORE PAIRS  otherwise: the same start once more, read with --first <this round>; the pairs of both are pooled. Still neither:
            CLOSED (not shown). No third start.
False GO: one endpoint, two looks at 2.5 % each, so at most 2.5 + 2.5 = 5 % at a true gain of 0.05 ms (union bound, with no use of
the overlap of the two looks; t bounds assume near-normal pairs), and less at 0.
Simulated with the pair residuals of eight heavy starts (12-11 to 12-14, frame-interval sd 0.21-0.80 ms; span noise = 0.62 of it, the
slope in the terrain census of 12-08, plus 0.035 ms), 40,000 draws, 16 pairs / 16 + 16 pairs, percent:
  true gain 0     GO 0.4 / 0.5    KILL 21 / 38        true gain 0.1   GO 19 / 33    KILL 0.7 / 0.8
  true gain 0.05  GO 2.8 / 4.3    KILL 4.5 / 6.7      true gain 0.2   GO 73 / 91    true gain 0.3  GO 92 / 99    KILL 0.0
On the noisiest, skewed start alone (12-14 13:15): GO 4.2 at 0, 10 at 0.05, 48 at 0.2 after both looks.
REPORT only: the A/A of the span, items per frame by side, ns per item, the engine's other columns.
--early ABORTs (exit 3): the engine's early check, a fault line, no "terrain span:" line at all.
"""
import argparse
import contextlib
import datetime as dt
import io
import json
import os
import re
import statistics
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)  # python -I leaves the script's own folder out
import readout_pboost as rp  # noqa: E402

ITEM, ARM = 'tprefetch', 'tp'
MIN_GAIN_MS, MIN_PAIRS, MIN_LINES, STEP_SHARE = 0.05, 12, 3, 0.99
NUM = r'(-?[\d.]+)'
SPAN_RX = re.compile(r'terrain span: on=(\d) ahead=(\d+) sec=' + NUM + r' frames=(\d+) calls=' + NUM + ' items=' + NUM + ' span_ms=' + NUM +
                     ' steps=' + NUM + ' asked=' + NUM + r' lost=(\d+) hook_ns=' + NUM + r' observer=(.+?) fault=(\d)')


def spans(tl, s, e):
    """The lines whose whole period lies in [s, e] (s is 8 s after the switch, a line covers the seconds before it)."""
    out = []
    for t, l in tl:
        m = SPAN_RX.search(l) if s <= t <= e else None
        if not m:
            continue
        g = m.groups()
        if t - dt.timedelta(seconds=float(g[2]) + 1) < s - dt.timedelta(seconds=7):
            continue
        out.append(dict(on=g[0] == '1', frames=int(g[3]), items=float(g[5]), ms=float(g[6]), steps=float(g[7]), asked=float(g[8]),
                        lost=int(g[9]), hook=float(g[10]), obs=g[11], fault=g[12] == '1'))
    return out


def mean(xs, f):
    n = sum(x['frames'] for x in xs)
    return sum(x[f] * x['frames'] for x in xs) / n if n else None


def engaged(tl, s, e):
    """(the lever is on in the window, evidence): what the engine compares with the plan. Mixed lines read as the fault."""
    xs = spans(tl, s, e)
    on = [x for x in xs if x['on'] and x['frames'] > 1]
    off = [x for x in xs if not x['on'] and x['frames'] > 1]
    ok = bool(on) and all(x['steps'] >= STEP_SHARE * x['items'] and x['asked'] > 0 for x in on)
    ev = (f'{len(on)} span lines on, {len(off)} off' +
          (f'; steps {mean(on, "steps"):.0f} of {mean(on, "items"):.0f} items, asked {mean(on, "asked"):.0f}, lost {sum(x["lost"] for x in on)}' if on else ''))
    want = '0'
    for t, l in tl:
        if t > s:
            break
        m = re.search(r'ini reloaded.*\bD3D\.TerrainPrefetch \S+->(\d)(?=,| \(|$)', l)
        want = m.group(1) if m else want
    return (ok and not off) if want == '1' else bool(on), ev


def bind(rr):
    rr.LEVERS[ARM] = dict(item=ITEM, section='D3D', key='TerrainPrefetch', on='1', off='0', ini='engine', default='0', verdict=True, cpu=True)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ARM not in rr.HEAVY_ARMS:
        rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + (ARM,)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
        prev = rr.engaged
        rr.engaged = lambda a, tl, ck, s, e: engaged(tl, s, e) if a == ARM else prev(a, tl, ck, s, e)


def load_engine(given=''):
    rb, rr = rp.load_engine(given)
    bind(rr)
    return rb, rr


def arm_dir(run):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


def read_round(rr, run, a):
    """One round: the engine's verdict and text, the net differences of its pairs, the reader's own faults."""
    base = os.path.join(run, f'readout-{ITEM}.abba.md')
    args = ['--run', run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
    if a.heavy_mission:
        args += ['--heavy-mission', a.heavy_mission]
    with contextlib.redirect_stdout(io.StringIO()):
        rr.main(args)
    with open(os.path.join(run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        x = dict(run=run, engine=json.load(fh)['verdict'], span=[], fi=[], notes=[], invalid=[], kill=[], exit='')
    with open(base, encoding='utf-8') as fh:
        x['md'] = fh.read()
    arm = arm_dir(run)
    if not arm:
        x['engine'] = 'NO DATA'
        return x
    kx, _, err, unres = rr.exit_kill(types.SimpleNamespace(a=types.SimpleNamespace(dcs_logs=a.dcs_logs, run=run), exit_before=None), arm, ARM)
    if kx:
        x['kill'].append(kx)
    x['exit'] = err or '; '.join(unres)
    r = rr.read_arm(arm, ARM)
    if any(m.group(13) == '1' for t, l in r['tl'] for m in [SPAN_RX.search(l)] if m):
        x['kill'].append('a read of the read-ahead failed (fault=1)')
    sides = {True: [], False: []}
    for k, b in r['rows'].items():
        b['sp'] = [s for s in spans(r['tl'], b['s'], b['e']) if s['frames'] > 1]
        if b['why']:
            continue
        if any(s['obs'] != '-' for s in b['sp']):
            x['invalid'].append(f'block {k}: the observer "{b["sp"][0]["obs"]}" was on the hook')
        sides[b['w'] == 'on'] += b['sp']
    for p in r['pairs']:
        on, off = p['on'], p['off']
        if not p['clean'] or on['ft'] is None or off['ft'] is None or len(on['sp']) < MIN_LINES or len(off['sp']) < MIN_LINES:
            continue
        hook = mean(off['sp'], 'hook') * mean(off['sp'], 'items') / 1e6
        x['span'].append(mean(on['sp'], 'ms') - mean(off['sp'], 'ms') + hook)
        x['fi'].append(on['ft'] - off['ft'] + hook)
        x['hook'] = hook
    for w, lab in ((True, 'ON'), (False, 'OFF')):
        if sides[w]:
            ms, it = mean(sides[w], 'ms'), mean(sides[w], 'items')
            x['notes'].append(f'{lab}: span {ms:.3f} ms/frame, {it:.0f} items/frame, {ms * 1e6 / max(it, 1):.0f} ns an item')
    aa = [mean(s, 'ms') for lab, w, s0, e0, m in rr.rb.block_windows(rr.rb.marks(arm), rr.AA_RX, rr.SETTLE_S) for s in [spans(r['tl'], s0, e0)] if s]
    if len(aa) == 2:
        x['notes'].append(f'A/A of the span: {aa[0]:.3f} / {aa[1]:.3f} ms (diff {aa[1] - aa[0]:+.3f}, REPORT)')
    return x


def t975(v):
    """One-sided 97.5 % t quantile (Cornish-Fisher; right to 0.001 from 11 degrees of freedom on, the least a verdict uses)."""
    z = 1.959964
    return (z + (z**3 + z) / (4 * v) + (5 * z**5 + 16 * z**3 + 3 * z) / (96 * v**2) + (3 * z**7 + 19 * z**5 + 17 * z**3 - 15 * z) / (384 * v**3))


def bounds(d):
    """(pairs, mean, lower, upper) of the differences, one-sided 97.5 % each."""
    n = len(d)
    if n < 2:
        return n, (d[0] if d else None), None, None
    m, h = statistics.fmean(d), t975(n - 1) * statistics.stdev(d) / n ** 0.5
    return n, m, m - h, m + h


def decide(rounds, rr):
    """(verdict, lines) from one round, or two pooled."""
    last = len(rounds) > 1
    lines = []
    for x in rounds:
        tag = os.path.basename(os.path.normpath(x['run']))
        if x['kill']:
            return 'KILL (' + '; '.join(x['kill']) + ')', [tag]
        if x['invalid']:
            return 'INVALID', [f'{tag}: {i}' for i in x['invalid']]
        # the engine's GO / PASS / KILL / NOT RESOLVED are statistics on the raw frame interval of one round: decided again below
        # (an exit kill was taken above). Its other words are faults.
        if not (x['engine'] in ('GO', 'KILL', 'NOT RESOLVED') or x['engine'].startswith('PASS') or 'too few pairs' in x['engine']):
            return x['engine'], [f'{tag}: the engine\'s verdict stands']
    n, m, lo, up = bounds([-d for x in rounds for d in x['span']])
    _, fm, flo, fup = bounds([d for x in rounds for d in x['fi']])
    more = 'CLOSED (not shown after the second start)' if last else 'MORE PAIRS (the same start once more, read with --first)'
    lines += [f'net span gain: {n} pairs, mean {rr.f3(m)} ms, one-sided 97.5 % bounds [{rr.f3(lo)}, {rr.f3(up)}] (GO: lower > {MIN_GAIN_MS}; KILL: upper < {MIN_GAIN_MS})',
              f'net frame interval ON - OFF, guard only: mean {rr.f3(fm)} ms, one-sided 97.5 % bounds [{rr.f3(flo)}, {rr.f3(fup)}] (KILL: lower > 0)',
              'hook charged: ' + ', '.join(f'{x["hook"]:.3f} ms' for x in rounds if 'hook' in x)]
    if n < MIN_PAIRS:
        return more, lines + [f'fewer than {MIN_PAIRS} clean pairs']
    if flo > 0:
        return 'KILL (the frame is slower)', lines
    if lo > MIN_GAIN_MS:
        ex = [x['exit'] for x in rounds if x['exit']]
        return ('NOT RESOLVED (exit not proven clean)' if ex else 'GO'), lines + ex
    if up < MIN_GAIN_MS:
        return f'KILL (the gain is under {MIN_GAIN_MS} ms: at most {up:.3f})', lines
    return more, lines


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    pre = argparse.ArgumentParser(add_help=False)
    pre.add_argument('--engine-dir', default='')
    p0, rest = pre.parse_known_args(argv)
    if '--early' in rest:
        rb, rr = load_engine(p0.engine_dir)
        import early
        return early.guarded(lambda x: early_check(rb, rr, x), rest)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--first', default='')
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    if a.first and os.path.abspath(a.first) == os.path.abspath(a.run):
        ap.error('--first is the round itself')
    rb, rr = load_engine(p0.engine_dir)
    rounds = [read_round(rr, r, a) for r in ([a.first] if a.first else []) + [a.run]]
    st, lines = decide(rounds, rr)
    md = [f'# Read-out Q61 terrain item prefetch: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_tprefetch.py (criteria pre-registered in its docstring).', '', f'**Verdict: {st}**', '']
    md += [f'- {l}' for l in lines]
    for x in rounds:
        md += ['', f'## {os.path.basename(os.path.normpath(x["run"]))}', '', f'- engine (raw frame interval): {x["engine"]}'] + [f'- {n}' for n in x['notes']]
        md += ['', x['md'].replace(f'# Read-out refly {ITEM}', '### Engine read-out')]
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'lines': lines, 'engine': [x['engine'] for x in rounds], 'pairs': sum(len(x['span']) for x in rounds),
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    for l in lines:
        print('  ' + l)
    print('wrote', out)
    return 0


def early_check(rb, rr, argv):
    import early
    a = early.args(argv)
    xs = [m for l in rb.lines(rb.qvlog(a.arm)) for m in [SPAN_RX.search(l)] if m]
    if any(m.group(13) == '1' for m in xs):
        return early.finish(['a read of the read-ahead failed (fault=1)'], [])
    if not xs:
        return early.finish(['no "terrain span:" line: the hook is not in (see "terrain prefetch: not installed" in the log)'], [])
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
