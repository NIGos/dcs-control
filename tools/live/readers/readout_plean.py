"""readout_plean.py: queue Q63 (docs/MEASUREMENTS.md), the small payload savings as one set ([D3D] PayloadLean 0 / 1), FG off and
uncapped, on the CPU-bound heavy start.

  py -3 -I readout_plean.py --run <round> [--engine-dir <live folder>] [--repo <checkout>] [--heavy-mission <name>]
                            [--dcs-logs <folder>]
  py -3 -I readout_plean.py --early --arm <run>\\early --item plean --arm-name pl [--engine-dir <live folder>]

readout_pboost.py with another key, imported (the ABBA engine is readout_refly.py, unchanged). Writes <round>\\readout-plean.md / .json.
Exit 0 with any verdict.

PRE-REGISTERED. The rule is Q63's row of 2026-12-14: a paired flight, key 0 / 1, frame generation off; GO as a set if the one-sided
95 % bound is below 0 with 0 exactness differences. Written out here on 2026-12-15, before any flight of this item:
The start (fly-r12-fiq.ps1 -Item plean, arm folder rig\\plean_pl_<MMdd-HHmm>_<on|off>): smallex's start and schedule (heavy,
FG off, DLSS 5 off, HoldPose, A/A 2 x 45 s at 0, 48 x 40 s blocks off on on off on off off on). smallex's start reached a half
width of 0.11-0.13 ms by design; the expected gain is 0.2-0.4 ms (bench prices times captured call counts, not measured).
After "end", so that no block is touched, two suite runs in the same view: "verify lean" with the key at 1, "verify stock" with the key
at 0. Each compares the G-buffer and the shadow recorder with stock in the same frame ([Suite] GBufferRecVerify, ShadowRecVerify).
Rules:
  Frame interval ON - OFF: the engine's (A/A <= 0.50 ms, >= 8 clean pairs, CPU-bound, switch confirmed, exit rule). Upper < 0: GO.
  The engine's PASS (upper < +0.15 ms) is no GO by the row: it reads "NOT RESOLVED (no loss above 0.15 ms)", the key stays 0.
  KILL (lower > 0): the key stays 0.
  Engaged: the last "payload lean: PayloadLean=<n>" line before an ON window says 1; none, or 0, before an OFF window.
  Exact (X1): over the verify lines between "verify lean" and "verify stock": both recorders compared (> 0 each), 0 compares differ, the state
  after Execute never differs, neither recorder latched off. A difference: NO-GO (not exact) whatever the frame interval. No
  compare: a GO reads INVALID (exactness not read). Q14's finding (5 texels of 612 M, F2, its own control differed too) is no excuse
  for one here: these runs are in F1, where that flight had none.
  The same lines of "verify stock" are reported beside it and change nothing.
"""
import datetime as dt
import json
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_pboost as rp  # noqa: E402

ITEM, ARM = 'plean', 'pl'
STATE_RX = re.compile(r'payload lean: PayloadLean=(\d)')
GB_RX = re.compile(r'gbuffer recorder .+? verify: stock vs stock \d+ \(\d+ differ\), stock vs recorded (\d+) \((\d+) differ\).*?state after '
                   r'Execute differs (\d+) of')
SH_RX = re.compile(r'shadow recorder verify cascade \d+ verify: (\d+) passes compared \(.*?\), (\d+) with differences')
LATCH_RX = re.compile(r'(?:gbuffer|shadow) recorder: disabled for this session|recorder NOT SAFE')


def eng(tl, s, _e):
    """(engaged, evidence) of one window."""
    now = '0'
    for t, l in tl:
        if t > s:
            break
        m = STATE_RX.search(l)
        if m:
            now = m.group(1)
    return now == '1', f'payload lean at the window start: {now}'


def bind(rr):
    rr.LEVERS[ARM] = dict(item=ITEM, section='D3D', key='PayloadLean', on='1', off='0', ini='engine', default='0', verdict=True, cpu=True)
    rr.ARMS_OF[ITEM] = (ARM,)
    rr.START_KEYS[ARM] = dict(rr._PIN_SPREAD)
    if ARM not in rr.HEAVY_ARMS:
        rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + (ARM,)
    if ITEM not in rr.ITEMS:
        rr.ITEMS = tuple(rr.ITEMS) + (ITEM,)
    prev = rr.engaged
    rr.engaged = lambda arm, tl, ck, s, e: eng(tl, s, e) if arm == ARM else prev(arm, tl, ck, s, e)


def exactness(lines):
    """(True / False / None, text) from the lines of one verify phase."""
    gb = [tuple(int(x) for x in m.groups()) for l in lines for m in [GB_RX.search(l)] if m]
    sh = [tuple(int(x) for x in m.groups()) for l in lines for m in [SH_RX.search(l)] if m]
    latch = sum(bool(LATCH_RX.search(l)) for l in lines)
    n, d, st = sum(x[0] for x in gb), sum(x[1] for x in gb), sum(x[2] for x in gb)
    sn, sd = sum(x[0] for x in sh), sum(x[1] for x in sh)
    txt = f'G-buffer {n} compares, {d} differ, state after Execute {st} differ; shadows {sn} passes, {sd} differ; latched off {latch}'
    return (False if d or st or sd or latch else (True if n and sn else None)), txt


def final(engine_verdict, exact):
    a = engine_verdict or 'NO DATA'
    if a.startswith(('INVALID', 'NO DATA')):
        return a
    if exact is False:
        return f'NO-GO (not exact; frame interval {a})'
    if a.startswith('PASS'):
        return 'NOT RESOLVED (no loss above 0.15 ms, no gain shown; the key stays 0)'
    if a.startswith('GO') and exact is None:
        return f'INVALID (exactness not read; frame interval {a})'
    return a


def between(tl, marks, a, b):
    s, e = marks.get(a), marks.get(b)
    return [l for t, l in tl if s <= t <= e] if s and e else []


def marks_of(arm):
    out = {}
    with open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig') as fh:
        for l in fh.read().splitlines()[1:]:
            c = l.split('\t')
            if len(c) >= 3:
                out[c[2]] = dt.datetime.fromisoformat(c[0]).replace(tzinfo=None)
    return out


def rename():
    """readout_pboost's module under this item's name and key (its main, arm_dir and load_engine read these globals)."""
    rp.ITEM, rp.ARM, rp.bind, rp.eng = ITEM, ARM, bind, eng
    rp.verdict_of = lambda v, _n, _min: v or 'NO DATA'
    rp.LAYOUT_RX = re.compile(r'(?!)')


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    rename()
    rc = rp.main(argv)
    if '--early' in argv or rc:
        return rc
    run = argv[argv.index('--run') + 1]
    arm = rp.arm_dir(run)
    jp, mp = os.path.join(run, f'readout-{ITEM}.json'), os.path.join(run, f'readout-{ITEM}.md')
    with open(jp, encoding='utf-8') as fh:
        j = json.load(fh)
    exact, notes = None, ['exactness: no arm folder']
    if arm:
        rb, _rr = rp.load_engine(argv[argv.index('--engine-dir') + 1] if '--engine-dir' in argv else '')
        tl = [(t.replace(tzinfo=None), l) for t, l in rb.timed(arm, rb.lines(rb.qvlog(arm)))]
        mk = marks_of(arm)
        exact, txt = exactness(between(tl, mk, 'verify lean', 'verify stock'))
        notes = [f'X1 exact with the key at 1: {exact}: {txt}', f'REPORT, the same with the key at 0: {exactness(between(tl, mk, "verify stock", "verify end"))[1]}']
    st = final(j['verdict'], exact)
    j.update(verdict=st, frame_interval=j['verdict'], exact=exact)
    with open(jp, 'w', encoding='utf-8') as fh:
        json.dump(j, fh)
    with open(mp, encoding='utf-8') as fh:
        md = fh.read()
    md = md.replace('# Read-out Q12 partition boost', '# Read-out Q63 payload lean', 1).replace('readout_pboost.py', 'readout_plean.py', 1)
    md = re.sub(r'\*\*Verdict: .*?\*\*', lambda _m: f'**Verdict: {st}**\n\n' + '\n'.join('- ' + n for n in notes), md, count=1)
    with open(mp, 'w', encoding='utf-8') as fh:
        fh.write(md)
    print(f'VERDICT {ITEM}: {st}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
