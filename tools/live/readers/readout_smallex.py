"""readout_smallex.py: the two small exact render-thread savings of 2026-12-14 together, all on against all off:
[D3D] BillboardFastReject (parked hook, dev/fastrej-lean; bench 0.07-0.09 ms per frame) and [DLSS] ReplayLean
(dev/mask-lean; bench 0.05 ms per frame). FG off and uncapped, on the CPU-bound heavy start.

  py -3 -I readout_smallex.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
                              [--dcs-logs <folder>]
  py -3 -I readout_smallex.py --early --arm <run>\\early --item smallex --arm-name sx [--engine-dir <live folder>]

readout_fastrej.py with another item name, imported (its engine readout_refly.py, its exactness rule, its early check), plus
the mask checks below. Writes <round>\\readout-smallex.md / .json. Exit 0 with any verdict.

PRE-REGISTERED (written 2026-12-14, before any flight of this item; amendments only as dated paragraphs written before the
flight they apply to).

Why the design differs from fastrej's (round 20261214-1315, NOT RESOLVED, 95 % half width 0.41 ms): that start ran the mask
census and DLSS Instrument throughout (pair sd 0.8 ms). The same scene without them had a pair sd of 0.33-0.38 ms (rounds
-1434, -1544). Here nothing of the kind runs during the blocks and there are 48 blocks (24 pairs): expected half width
0.11-0.13 ms against an expected gain of 0.12-0.14 ms.
The start (fly-r12-fiq.ps1 -Item smallex, arm folder rig\\smallex_sx_<MMdd-HHmm>_<on|off>): fastrej's start and schedule
with 48 x 40 s blocks, both keys written at every switch. After "end", so that no verdict block is touched: "lean verify" 90 s
(ReplayLean 1, ReplayVerify 1, MaskReplayCensus 1, Instrument 1), "lean on" 60 s (ReplayVerify 0), "lean off" 60 s
(ReplayLean 0), "lean end".
Rules:
  Frame interval ON - OFF: fastrej's (GO upper < 0; PASS upper < +0.15 ms; KILL lower > 0; >= 8 clean pairs; A/A <= 0.50 ms).
  Fast reject engaged and exact: fastrej's (parked entries in ON only; spread and packed draws per frame equal within 2 %).
  Mask replays exact (M1): over the "dlss masks: replay verify" lines between "lean verify" and "lean on", kept targets
    checked > 0 and 0 differences of any kind. Any difference: NO-GO for ReplayLean, whatever the frame interval.
  Mask replays engaged (M2): the census lines of "lean on" show targets kept >= 80 % of the emitter replays (kept + read).
  Group verdict = the frame interval's, then: a fast reject exactness failure -> NO-GO (not exact); M1 differences ->
    "NO-GO ReplayLean (not exact)", the rest of the group to be flown again without it; M1 or M2 without data -> a GO / PASS
    reads INVALID (mask checks not read).
  What a verdict means: GO or PASS = both keys may become defaults (the saving itself is the counted bench one; PASS shows it
    does no harm). NOT RESOLVED = no default from this flight. KILL = both stay 0 and are flown apart only on request.

AMENDMENT 2026-12-14 evening (test audit Claude A12; labelled; no threshold changed): M1 is read only when each of its three
counts is > 0 (blends, glass pixel shaders, kept targets); one kind never checked read exact before. fastrej's count check is
now called "no visible loss" (2 % tolerance), see its amendment of the same day.
"""
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import datetime as dt  # noqa: E402
import json  # noqa: E402

import readout_fastrej as rf  # noqa: E402

ITEM, ARM = 'smallex', 'sx'
VERIFY_RX = re.compile(r'dlss masks: replay verify \(.*?(\d+) blends checked, (\d+) differ; (\d+) glass pixel shaders checked, '
                       r'(\d+) differ; (\d+) kept targets checked, (\d+) differ; differences (\d+)')
KEPT_RX = re.compile(r'dlss masks: replay census .*?emitter: OMGetRenderTargets ([\d.]+)/f.*?targets kept ([\d.]+)/f, moved '
                     r'([\d.]+)/f, unwatched ([\d.]+)/f')
KEPT_MIN = 0.80


def between(tl, marks, a, b):
    """Log lines between two marks ({label: datetime}); [] when one is missing."""
    s, e = marks.get(a), marks.get(b)
    return [l for t, l in tl if s <= t <= e] if s and e else []


def mask_checks(ver, cen):
    """(m1, m2, notes): True / False / None (no data) from the lines of the verify phase and of the lean-on phase."""
    v = [tuple(int(x) for x in m.groups()) for l in ver for m in [VERIFY_RX.search(l)] if m]
    blends, glass, checked = (sum(x[i] for x in v) for i in (0, 2, 4))
    diff = sum(max(x[6], x[1] + x[3] + x[5]) for x in v)
    m1 = None if not v else (False if diff else (True if blends and glass and checked else None))
    k = [tuple(float(x) for x in m.groups()) for l in cen for m in [KEPT_RX.search(l)] if m and float(m[1]) + float(m[2]) > 0]
    share = sum(x[1] for x in k) / sum(x[0] + x[1] for x in k) if k else None
    m2 = None if share is None else share >= KEPT_MIN
    return m1, m2, [f'M1 mask replays exact: {m1}: {len(v)} verify lines, {blends} blends, {glass} glass shaders, {checked} kept targets checked, {diff} differences',
                    f'M2 mask replays engaged: {m2}: {len(k)} census lines, targets kept '
                    f'{"no data" if share is None else f"{100 * share:.1f} %"} of the emitter replays (need {100 * KEPT_MIN:.0f} %)']


def group_verdict(st, m1, m2):
    if st.startswith(('INVALID', 'NO DATA', 'NO-GO')):
        return st
    if m1 is False:
        return f'NO-GO ReplayLean (not exact; frame interval {st})'
    if st.startswith(('GO', 'PASS')) and not (m1 and m2):
        return f'INVALID (mask checks not read or not engaged; frame interval {st})'
    return st


def marks_of(arm):
    out = {}
    with open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig') as fh:
        for l in fh.read().splitlines()[1:]:
            c = l.split('\t')
            if len(c) >= 3:
                out[c[2]] = dt.datetime.fromisoformat(c[0]).replace(tzinfo=None)
    return out


def rename():
    """readout_fastrej's module under this item's name (its bind, arm_dir and main read these globals)."""
    rf.ITEM, rf.ARM = ITEM, ARM


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    rename()
    rc = rf.main(argv)
    if '--early' in argv or rc:
        return rc
    run = argv[argv.index('--run') + 1]
    arm = rf.arm_dir(run)
    jp, mp = os.path.join(run, f'readout-{ITEM}.json'), os.path.join(run, f'readout-{ITEM}.md')
    with open(jp, encoding='utf-8') as fh:
        j = json.load(fh)
    m1 = m2 = None
    notes = ['mask checks: no arm folder']
    if arm:
        rb, _rr = rf.load_engine(argv[argv.index('--engine-dir') + 1] if '--engine-dir' in argv else '')
        tl = [(t.replace(tzinfo=None), l) for t, l in rb.timed(arm, rb.lines(rb.qvlog(arm)))]
        mk = marks_of(arm)
        m1, m2, notes = mask_checks(between(tl, mk, 'lean verify', 'lean on'), between(tl, mk, 'lean on', 'lean off'))
        for a, b in (('lean on', 'lean off'), ('lean off', 'lean end')):
            c = [l.strip() for l in between(tl, mk, a, b) if 'cost by replay class' in l]
            notes.append(f'REPORT, {a}, cost per replay: {c[-1][:400] if c else "no line"}')
    st = group_verdict(j['verdict'], m1, m2)
    j.update(verdict=st, frame_interval=j['verdict'], m1=m1, m2=m2)
    with open(jp, 'w', encoding='utf-8') as fh:
        json.dump(j, fh)
    with open(mp, encoding='utf-8') as fh:
        md = fh.read()
    md = md.replace('# Read-out BillboardFastReject', '# Read-out small exact group (BillboardFastReject + ReplayLean)', 1)
    md = re.sub(r'\*\*Verdict: .*?\*\*', lambda _m: f'**Verdict: {st}**\n\n' + '\n'.join('- ' + n for n in notes), md, count=1)
    with open(mp, 'w', encoding='utf-8') as fh:
        fh.write(md)
    print(f'VERDICT {ITEM} (group): {st}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
