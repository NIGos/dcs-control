"""readout_stockall.py: stock vs all (fly-r12-stock.ps1, 2026-12-11): the total gain of the DcsQvCull engine levers as shipped
(the app's own ini for the pilot profile with FG off / DLSS 5 off) against everything of the engine off (the engine kill switch,
[Hotkeys] Toggle = Alt+Shift+F11, "hotkey: engine optimizations OFF / ON"), one start, heavy_germany_f4, FG OFF, uncapped.
Read only; standard library + readout_block1 / readout_block2 / readout_refly / capcheck / readout_verify2933 / early.

  py -3 -I readout_stockall.py --run <round> [--dcs-logs <dir>]
  py -3 -I readout_stockall.py --early --arm <run>\\early --item stockall --arm-name sa

PRE-REGISTERED (2026-12-11 01:55, before the start flew). This item is a REPORT (the total-gain number), not a GO / NO-GO:
  regime     heavy_germany_f4.miz, FG off, DLSS 5 off, HoldPose, F2 15 s / F1 10 s lead, settle 20 s; A/A "aa 1" / "aa 2" 2 x 45 s
             with the engine ON (shipped); then 16 x 45 s blocks in ABBA order (on off off on, x4) = 8 pairs; "on" = the engine
             as shipped, "off" = the kill switch pressed (everything the kill switch gates: kGateApplied parts off, the worker
             loop's parts told). The 8 s settle of readout_refly is dropped at each block start (the switch's own spike).
  NOT in the kill switch (said in the read-out, not measured here): CPU Opt (dcs_cpu_opt.dll: terrain, routes, inflate,
             pacer), Cheeky's transport worker (DLSS 5 is off here anyway), OFXR, Quad Views' own settings.
  REPORT     ON - OFF ("all levers" minus "stock"), per pair, mean and two-sided 95 % t CI: frame interval (ms), render thread
             ms/frame, DCS GPU busy ms/frame, DCS GPU use %. Negative = the levers are faster.
  INVALID    A/A frame interval |diff| > 0.50 ms; CPU share of the A/A perf verdict seconds < 0.60 (not CPU-bound); an "on"
             block whose engine state (the last "hotkey: engine optimizations ON|OFF" line before its measured window, ON when
             none) is OFF, or an "off" block in state ON, or a state line inside a block's measured window (a missed or double
             press: that block not clean); fewer than 6 clean pairs; exit KILL (exitrule) = the read-out says so.
--early ABORT: early.common, and (once the "block 2" mark exists) no "hotkey: engine optimizations OFF" line at all (the key
press does not reach the module: the item cannot engage).

AMENDMENT 2026-12-14 (test audit; labelled; limits unchanged): "exit KILL = the read-out says so" was only a printed line. An exit
row that is not PASS (rig error, exitrule kill or unresolved) now makes the verdict INVALID.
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
import readout_refly as rf        # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM, ARM = 'stockall', 'sa'
MIN_PAIRS = 6
HK_RX = re.compile(r'hotkey: engine optimizations (ON|OFF)\b')


def t975(df):
    tab = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 11: 2.201, 12: 2.179,
           13: 2.160, 14: 2.145, 15: 2.131}
    return tab.get(df, 2.0)


def ci(d):
    if len(d) < 2:
        return None
    m, sd = statistics.fmean(d), statistics.stdev(d)
    h = t975(len(d) - 1) * sd / math.sqrt(len(d))
    return m, sd, m - h, m + h, len(d)


def states(tl):
    return [(t, m.group(1)) for t, l in tl for m in [HK_RX.search(l)] if m]


def state_at(st, t):
    prev = [s for ts, s in st if ts <= t]
    return prev[-1] if prev else 'ON'


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    arm, _ = v33.find_arm(a.run, ITEM, ARM)
    lines, notes = [], []
    if not arm:
        verdict = 'NO DATA'
    else:
        r = rf.read_arm(arm, 'vbpin_p')
        tl = r['tl']
        st = states(tl)
        for k, x in sorted(r['rows'].items()):
            s0 = state_at(st, x['s'])
            inside = [s for ts, s in st if x['s'] < ts <= x['e']]
            want = 'ON' if x['w'] == 'on' else 'OFF'
            if s0 != want:
                x['why'].append(f'engine {s0} in an "{x["w"]}" block')
            if inside:
                x['why'].append(f'state line(s) inside the window: {inside}')
            notes.append(f'block {k} {x["w"]}: engine {s0}, ft {rf.f3(x["ft"], 3, False)}, rt {rf.f3(x["rt"], 3, False)}, gbusy {rf.f3(x["gbusy"], 3, False)}' + (f'; NOT CLEAN: {"; ".join(x["why"])}' if x['why'] else ''))
        for pr in r['pairs']:
            pr['clean'] = not pr['on']['why'] and not pr['off']['why']
        prob, info, _ = rf.aa_check(arm, tl)
        sh, n = rf.cpu_share(tl, rf.aa_spans(arm))
        clean = [p for p in r['pairs'] if p['clean']]
        lines.append(info or prob or 'A/A not read')
        lines.append(f'CPU share {sh:.2f} of {n} A/A perf verdict seconds (need >= 0.60)' if sh is not None else 'CPU share: no verdict seconds')
        lines.append(f'pairs: {len(clean)} clean of {len(r["pairs"])}; engine state lines {len(st)}')
        res = {}
        for lab, key in (('frame interval ms', 'ft'), ('render thread ms/frame', 'rt'), ('DCS GPU busy ms/frame', 'gbusy'), ('DCS GPU use %', 'dcs')):
            d = [p['on'][key] - p['off'][key] for p in clean if p['on'].get(key) is not None and p['off'].get(key) is not None]
            c = ci(d)
            res[key] = c
            if c:
                lines.append(f'REPORT {lab} all levers - stock (ON - OFF): mean {c[0]:+.3f}, sd {c[1]:.3f}, 95 % CI [{c[2]:+.3f}, {c[3]:+.3f}], {c[4]} pairs')
        ex = v33.exit_row(arm, a.run, a.dcs_logs)[0]
        lines.append(f'exit: {ex[0]} {ex[1]}')
        if prob:
            verdict = f'INVALID ({prob})'
        elif sh is None or sh < 0.60:
            verdict = 'INVALID (not CPU-bound)'
        elif len(clean) < MIN_PAIRS:
            verdict = f'INVALID ({len(clean)} clean pairs < {MIN_PAIRS})'
        elif ex[0] != 'PASS':
            verdict = f'INVALID (exit: {ex[1][:160]})'
        else:
            verdict = 'REPORT'
        notes.append(rb.arm_info(arm) + ' (whole arm)')
        notes.append('not in the kill switch: CPU Opt (terrain, routes, inflate, pacer), Cheeky worker (DLSS 5 off here), OFXR, Quad Views')
    md = [f'# Read-out stock vs all: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_stockall.py (pre-registered in its docstring).', '',
          f'**Verdict: {verdict}**', ''] + [f'- {x}' for x in lines] + ['', '## Blocks', ''] + [f'- {n}' for n in notes] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'lines': lines, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict}')
    for x in lines:
        print(' ', x)
    return 0


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    mk = rb.marks(a.arm)
    if any(re.match(r'^block 2 ', l) for _, l in mk):
        st = states(rb.timed(a.arm, rb.lines(rb.qvlog(a.arm))))
        if not any(s == 'OFF' for _, s in st):
            probs.append('no "hotkey: engine optimizations OFF" line after the first off press: the key does not reach the module')
        info.append(f'engine state lines {len(st)}')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(main())
