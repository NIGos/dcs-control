"""readout_fastrej.py: [D3D] BillboardFastReject (MEASUREMENTS.md anchor q-new-dev-rt-savings; audit 2026-12-14 O2), the
frame-interval read, FG off and uncapped, on the CPU-bound heavy start.

  py -3 -I readout_fastrej.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
                              [--dcs-logs <folder>]
  py -3 -I readout_fastrej.py --early --arm <run>\\early --item fastrej --arm-name fr [--engine-dir <live folder>]

The ABBA is read by readout_refly.py's engine, imported unchanged (as readout_pboost.py does). Writes
<round>\\readout-fastrej.md / .json and the engine's read-out <round>\\readout-fastrej.abba.md. Exit 0 with any verdict.

PRE-REGISTERED (written 2026-12-14, before any flight of this item; amendments only as dated paragraphs written before the
flight they apply to).

The lever: on = a draw the spread's prefilter rejects goes to d3d11 without our draw hook (the slot holds d3d11's own entry
between DCS's IA setters and its draw). Live: "ini reloaded ... D3D.BillboardFastReject a->b".
The start (fly-r12-fiq.ps1 -Item fastrej, arm folder rig\\fastrej_fr_<MMdd-HHmm>_<on|off>): readout_pboost.py's start and
schedule (heavy_germany_f4.miz, FG off, uncapped, HoldPose, start keys of block5\\cum_heavy.json, settle 20 s, A/A 2 x 45 s
at 0, 24 x 40 s ABBA = 12 pairs) with [D3D] BillboardFastReject 0 / 1; [Log] MaskReplayCensus 1 and [DLSS] Instrument 1 for
the whole start, the same in both arms (REPORT: the O1 census lines, no verdict).
Rules (readout_refly.py's engine, unchanged: A/A <= 0.50 ms, CPU share >= 0.60, >= 8 clean pairs, exit rule). d = frame
interval ON - OFF (ms), one-sided 95 % t:
  GO            upper bound < 0.
  PASS          upper bound < +0.15 ms (non-inferior).
  NOT RESOLVED  neither, with >= 8 clean pairs.
  KILL          lower bound > 0, or the exit rule's kill.
  NO-GO (not exact)  the exactness check below fails: whatever the frame interval says.
  INVALID / NO DATA  no verdict; re-fly.
Engagement (windows of [D3D] BillboardVbSpreadLogSec = 5 s; lines in the first 3 s of a block belong to the window of the
previous state and are not read): ON = at least one "vb spread fast reject:" window line, every one with the key 1 and
"entry parked" > 0/f. OFF engaged (a fault) = a window line with the key 1 or with "entry parked" > 0/f.
Exactness: over the "vb spread: <n> s" window lines of the ON blocks against those of the OFF blocks (same 3 s rule),
spread and packed per frame each within 2 % (or 0.2 per frame, the larger).
--early ABORTs (exit 3): readout_refly's early check for the arm.

AMENDMENT 2026-12-14 evening (test audit Claude A12; labelled; tolerance unchanged): a 2 % tolerance on counts shows no visible
loss, not an exact image; the row and the NO-GO are named so. Both arms must have spread > 0 and packed > 0, else not read
(0 against 0 agreed and passed).
"""
import argparse
import contextlib
import datetime as dt
import io
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
ITEM, ARM = 'fastrej', 'fr'
ENGINE_REL = os.path.join('artifacts', 'fable-audit-2026-12-07', 'live')

LINE_RX = re.compile(r'vb spread fast reject: block=\d+ \[D3D\] BillboardFastReject=(\d) \|.*?entry parked ([\d.]+)/f')
SUM_RX = re.compile(r'vb spread: [\d.]+ s .*?\| frames=(\d+) \|.*?\bspread=(\d+) .*?\bpack K=\d+ packed=(\d+)')
CENSUS_RX = re.compile(r"dlss masks: replay census|dlss repair cost by replay class")
HEAD_S = 3.0      # a switch closes the previous state's window: its line lands just after the mark
TOL, TOL_ABS = 0.02, 0.2


def inside(tl, s, e):
    s = s + dt.timedelta(seconds=HEAD_S) if isinstance(s, dt.datetime) else s + HEAD_S
    return [l for t, l in tl if s <= t <= e]


def eng(tl, s, e):
    """(engaged, evidence) of one window; which state was planned is the caller's (a fault in OFF reads engaged)."""
    xs = [(m.group(1), float(m.group(2))) for l in inside(tl, s, e) for m in [LINE_RX.search(l)] if m]
    on = [k == '1' and p > 0 for k, p in xs]
    ev = f'fast reject lines {len(xs)}, entry parked/f {"/".join(f"{p:.0f}" for _, p in xs) or "none"}'
    if xs and all(on):
        return True, ev
    return (None if any(on) else False), ev


def exactness(tl, blocks):
    """(ok or None, text): spread and packed per frame of the ON blocks against the OFF blocks."""
    tot = {'on': [0, 0, 0], 'off': [0, 0, 0]}
    for _k, w, s, e, _m in blocks:
        for l in inside(tl, s, e):
            m = SUM_RX.search(l)
            if m:
                for i in range(3):
                    tot[w][i] += int(m.group(i + 1))
    if not all(tot['on'] + tot['off']):
        return None, f'no "vb spread: <n> s" window lines with spread and packed draws in both arms (frames, spread, packed: {tot})'
    ok, txt = True, []
    for i, n in ((1, 'spread'), (2, 'packed')):
        a, b = tot['on'][i] / tot['on'][0], tot['off'][i] / tot['off'][0]
        good = abs(a - b) <= max(TOL * max(a, b), TOL_ABS)
        ok = ok and good
        txt.append(f'{n} per frame ON {a:.2f} / OFF {b:.2f}{"" if good else " DIFFERENT"}')
    return ok, '; '.join(txt)


def engine_dir(given=''):
    cands = [given, os.environ.get('DCSC_LIVE_ENGINE', ''), HERE]
    d = HERE
    for _ in range(8):
        d = os.path.dirname(d)
        cands.append(os.path.join(d, ENGINE_REL))
    for c in cands:
        if c and os.path.isfile(os.path.join(c, 'readout_refly.py')):
            return c
    return None


def bind(rr):
    """Registers the fastrej arm in readout_refly's tables (the ABBA engine is reused unchanged)."""
    rr.LEVERS[ARM] = dict(item=ITEM, section='D3D', key='BillboardFastReject', on='1', off='0', ini='engine', default='0',
                          verdict=True, cpu=True)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ARM not in rr.HEAVY_ARMS:
        rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + (ARM,)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    prev = rr.engaged

    def engaged(arm_name, tl, ck, s, e):
        if arm_name == ARM:
            return eng(tl, s, e)
        return prev(arm_name, tl, ck, s, e)

    rr.engaged = engaged


def load_engine(given=''):
    d = engine_dir(given)
    if not d:
        raise SystemExit('readout_refly.py not found: pass --engine-dir <the round\'s live folder>')
    if d not in sys.path:
        sys.path.insert(0, d)
    import readout_block1 as rb   # noqa: E402
    import readout_refly as rr    # noqa: E402
    bind(rr)
    return rb, rr


def verdict_of(engine_verdict, exact):
    a = engine_verdict or 'NO DATA'
    if exact is False and not a.startswith(('INVALID', 'NO DATA')):
        return 'NO-GO (visible loss: the packed / spread draws differ between the arms)'
    if exact is None and a.startswith(('GO', 'PASS')):
        return f'INVALID (no-visible-loss check not read; engine {a})'
    return a


def arm_dir(run):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{ITEM}_{ARM}_\d{{4}}-\d{{4}}_(on|off)$')
    f = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return f[0] if f else None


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
    ap.add_argument('--repo', default=os.path.dirname(os.path.dirname(os.path.dirname(HERE))))
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(rest)
    rb, rr = load_engine(p0.engine_dir)
    arm = arm_dir(a.run)
    notes, exact = [], None
    if arm:
        tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
        exact, txt = exactness(tl, rr.blocks_of(arm))
        notes.append(f'no visible loss (counts within 2 %): {"OK" if exact else "NOT READ" if exact is None else "FAIL"}: {txt}')
        cen = [l.strip() for _t, l in tl if CENSUS_RX.search(l)]
        notes.append(f'REPORT, mask replay census / cost lines: {len(cen)}; the last:')
        notes += [x[:600] for x in cen[-4:]]
    base = os.path.join(a.run, f'readout-{ITEM}.abba.md')
    args = ['--run', a.run, '--item', ITEM, '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
    if a.heavy_mission:
        args += ['--heavy-mission', a.heavy_mission]
    with contextlib.redirect_stdout(io.StringIO()):
        rr.main(args)
    with open(os.path.join(a.run, f'readout-refly-{ITEM}.json'), encoding='utf-8') as fh:
        engv = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        abba_md = fh.read()
    m = re.search(r'frame interval ON - OFF: (\d+) clean pairs', abba_md)
    n = int(m.group(1)) if m else None
    st = verdict_of(engv, exact) if arm else 'NO DATA'
    md = [f'# Read-out BillboardFastReject: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_fastrej.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '', f'- engine verdict: {engv}; clean pairs: {n if n is not None else "n/a"} (minimum {rr.MIN_PAIRS})'] + \
         [f'- {x}' for x in notes] + ['', abba_md.replace(f'# Read-out refly {ITEM}', '### Engine read-out')]
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'engine': engv, 'pairs': n, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    print('wrote', out)
    return 0


def early_check(rb, rr, argv):
    return rr.early_check(argv)


if __name__ == '__main__':
    sys.exit(main())
