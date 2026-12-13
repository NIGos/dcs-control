"""readout_water_heavy.py: read-out of the F9 water sample merge on DCS 2.9.33 in the CPU-bound heavy scene (fly-r11-water.ps1),
the robust/water-merge payload (Visualizer code found by content, no PE-stamp lock). Read only; standard library; readout_water.py's
engine (exactness, protection, engagement, A/A, ABBA pairs, image triple, exit rules) reused unchanged, plus cum_heavy's
CPU-bound gate and shipped-state check (readout_block5.heavy_aa_checks).

  py -3 -I readout_water_heavy.py --run <go-fgdiag runs\\<stamp> folder> [--out <file.md>] [--dcs-logs <dir>]
  py -3 -I readout_water_heavy.py --early --arm <run>\\early --item wmheavy --arm-name wmh      (the rig's watchdog step)

Writes <round>\\readout-water-heavy.md and <round>\\readout-water-heavy.json ({"item", "verdict", "exact"}). Exit 0 when written.

PRE-REGISTERED (written 2026-12-10 before any flight of this item; not to be changed after a flight):
  The start (arm folder rig\\wmheavy_wmh_<MMdd-HHmm>_<on|off>): heavy_germany_f4.miz, FG OFF, DLSS 5 OFF (neuralRendering false),
  HoldPose, the F2 15 s / F1 10 s lead, the start keys of block5\\cum_heavy.json (BillboardPack 272, BillboardPinAtCreation 1,
  BillboardPrefilterCache 1, BillboardVbSpread 256, SubmitThread 0, TreesByLimit 0 + its parameters, [RtMeasure] EmptySkip2 0
  LogSec 5): the scene that read CPU share 1.00 in 20261210-1426. Water keys for the whole start: [Water] FrustumLogEvery 90,
  MergeLogSec 2, [Log] LogicWait 1. Schedule: settle 20 s, "exact" 30 s with MergeWaterSample 3 (observe), key 0, A/A "aa 1" /
  "aa 2" 2 x 45 s in the SHIPPED state (MergeWaterSample 0 = the default; the set of cum_heavy ON), 24 x 45 s ABBA
  (off on on off on off off on, x3) with on = MergeWaterSample 1 = 12 pairs, then the image triple a1 (0) / b (1) / a2 (0) with
  the pose held, "end".
  The rules, in this order:
    1-5   readout_water.py's criterion unchanged (its docstring: EXACTNESS first, PROTECTION, ENGAGEMENT, TIMING as lrp, IMAGE;
          GO / NO-GO / KILL / NOT RESOLVED and rev2-rev5 exit rules), with MISSION = heavy_germany_f4.miz and MIN_PAIRS = 8
          (12 pairs flown). PROTECTION keeps its reviewed RVA: the only hook line names Visualizer+0xcb6e0 (2.9.33 = 2.9.32's
          code; a different RVA means another build: INVALID, re-review before reading).
    6     FOUND BY CONTENT: the hook line says "found by content" and no "resolve: water merge off" / "resolve: logic wait off" / "logic wait: not read" line
          (else INVALID: not the robust/water-merge payload or the resolution refused; never a NO-GO).
    7     CPU-BOUND GATE (cum_heavy's, readout_block5.heavy_aa_checks): CPU share of the A/A perf verdict seconds >= 0.60 over
          20 s or more, and both cum_heavy levers acting in every A/A window; plus MergeWaterSample off in the A/A (window lines'
          merged = 0). Else INVALID "not CPU-bound" / "A/A not in the shipped state". A gate failure overrides GO, NO-GO by
          timing and NOT RESOLVED; it does not override KILL (exit), NO-GO by NOT EXACT or by the image (correctness findings
          that do not depend on the regime).
  REPORT (no criterion): the CPU share of the A and B blocks, samples saved per parse, the logic wait per frame A vs B.
--early ABORTs (exit 3): readout_water.early_check's rules, plus rule 6 once a hook / refusal line is present, plus rule 7's CPU
share once both A/A windows closed (>= 15 s each; fewer than 20 counted seconds does not abort early).
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_water as rw  # noqa: E402

ITEM, ARM = 'wmheavy', 'wmh'
MISSION = 'heavy_germany_f4.miz'
MIN_PAIRS = 8
CPU_SHARE_MIN = 0.60
CPU_MIN_SECONDS = 20
CONTENT_RX = re.compile(r'water merge: hook in at Visualizer\+0x[0-9a-fA-F]+ \(.*found by content')
REFUSED_RX = re.compile(r'resolve: (water merge|logic wait) off:|logic wait: not read:')

rw.ITEM, rw.ARM, rw.MISSION, rw.MIN_PAIRS = ITEM, ARM, MISSION, MIN_PAIRS


def cpu_share(tl, spans):
    """(CPU share of the perf verdict seconds inside the spans or None, seconds counted) (readout_refly.cpu_share)."""
    cpu = n = 0
    for t, l in tl:
        if 'perf: fps=' not in l or not any(s <= t <= e for s, e in spans):
            continue
        m = rw.cc.VERDICT_RX.search(l)
        if m and m.group(9):
            cpu += int(m.group(6)); n += int(m.group(9))
    return (cpu / n if n else None), n


def content_check(tl):
    """Rule 6 -> (problems, info)."""
    hooks = [l for _, l in tl if rw.HOOK_RX.search(l)]
    ref = [l.strip()[:200] for _, l in tl if REFUSED_RX.search(l)]
    probs = [f'resolution refused: {r}' for r in ref[:2]]
    if hooks and not any(CONTENT_RX.search(l) for l in hooks):
        probs.append('the hook line does not say "found by content": not the robust/water-merge payload')
    return probs, ([f'hook found by content: {hooks[0].strip()[:160]}'] if hooks and not probs else [])


def aa_gate(arm, tl, spans):
    """Rule 7 -> (problems, info) on the A/A spans [(s, e)]."""
    import readout_block5 as rb5
    probs, info = rb5.heavy_aa_checks(tl, [(k, dict(s=s, e=e)) for k, (s, e) in enumerate(spans, 1)])
    ws = rw.window_lines(tl)
    merged = sum(rw.wsum(ws, s, e, 'merged') for s, e in spans)
    if merged:
        probs.append(f'MergeWaterSample acted in the A/A (merged {merged}): the A/A was not in the shipped state (key 0)')
    else:
        info.append('A/A: MergeWaterSample off (merged 0), as shipped')
    return probs, info


_read_item = rw.read_item
KEEP = ('KILL',)


def read_item(c):
    st, xs, notes, arms = _read_item(c)
    if not arms or st in ('NO DATA', 'ERROR'):
        return st, xs, notes, arms
    arm = arms[0]
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    p6, i6 = content_check(tl)
    notes += i6
    mk = rb.marks(arm)
    aa = [(s, e) for _, w, s, e, m in rb.block_windows(mk, rw.AA_RX, rw.SETTLE)]
    p7, i7 = aa_gate(arm, tl, aa) if len(aa) >= 2 else (['no "aa 1" / "aa 2" windows: the CPU-bound gate cannot be read'], [])
    notes += i7
    bl = [(w, s, e) for _, w, s, e, m in rb.block_windows(mk, rw.BLOCK_RX, rw.SETTLE)]
    for word in ('off', 'on'):
        sh, n = cpu_share(tl, [(s, e) for w, s, e in bl if w.endswith(word)])
        notes.append(f'REPORT CPU share of the {"A" if word == "off" else "B"} blocks: {rw.f3(sh, 2, False)} of {n} s')
    regime_free = st in KEEP or (st == 'NO-GO' and (xs == 'NOT EXACT' or any('differs from the stock one' in n for n in notes)))
    probs = p6 + p7
    if probs and not regime_free:
        notes.append(f'the read-out alone said {st}')
        return 'INVALID', xs, notes + ['; '.join(probs)], arms
    if probs:
        notes.append('gate problems (not applied: a correctness / exit verdict stands): ' + '; '.join(probs))
    return st, xs, notes, arms


rw.read_item = read_item
LAST = {}


def _capture(fn):
    def wrapped(c):
        r = fn(c)
        LAST['st'], LAST['xs'] = r[0], r[1]
        return r
    return wrapped


def early_check(argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    xp, xi = content_check(tl)
    aa = [(s, e) for w, s, e, m in early.blocks_so_far(a.arm, rw.AA_RX, rw.SETTLE, 15)]
    if len(aa) >= 2:
        sh, n = cpu_share(tl, aa)
        if sh is not None and n >= CPU_MIN_SECONDS and sh < CPU_SHARE_MIN:
            xp.append(f'not CPU-bound: CPU share {sh:.2f} of {n} A/A perf verdict seconds (need >= {CPU_SHARE_MIN:.2f})')
        else:
            xi.append(f'A/A CPU share {rw.f3(sh, 2, False)} of {n} s')
    orig = early.finish

    def fin(probs, info, out=None):
        return orig(probs + xp, info + xi, out)
    early.finish = fin
    try:
        return rw.early_check(argv)
    finally:
        early.finish = orig


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--out', default='')
    ap.add_argument('--dcs-logs', default=rw.DCS_LOGS)
    a, _ = ap.parse_known_args(argv)
    out = a.out or os.path.join(a.run, 'readout-water-heavy.md')
    rw.read_item = _capture(read_item)
    rc = rw.main(['--run', a.run, '--out', out, '--dcs-logs', a.dcs_logs, '--plan', os.path.join(HERE, 'planWATERHEAVY.json')])
    with open(out, encoding='utf-8') as fh:
        md = fh.read().replace('# Read-out water:', '# Read-out water heavy (2.9.33, CPU-bound, found by content):', 1)
        md = md.replace('by readout_water.py', 'by readout_water_heavy.py (readout_water.py engine; criteria pre-registered in both docstrings)', 1)
    st = None
    m = re.search(r'^\| water \| .*?\| \*\*(.+?)\*\* \|', md, re.M)
    if m:
        st = m.group(1)
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write(md)
    with open(os.path.join(a.run, 'readout-water-heavy.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st or LAST.get('st'), 'exact': LAST.get('xs'),
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st or LAST.get("st")}')
    return rc


if __name__ == '__main__':
    sys.exit(main())
