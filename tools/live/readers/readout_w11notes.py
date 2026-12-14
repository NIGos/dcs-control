"""readout_w11notes.py: W-11 "Prefilter from notes, one-way (N1)", [D3D] BillboardPrefilterNotes (branch
perf/w11-prefilter-notes, NEXT release; vb_spread.h W-11 block). Two arms on the same build: a verify start (key 2) and
a live ABBA start (key 0 / 1). Read only; standard library + readout_block1 / readout_block2 / readout_refly /
readout_verify2933 (exit row) / early.

  py -3 -I readout_w11notes.py --run <round> [--dcs-logs <dir>]
  py -3 -I readout_w11notes.py --early --arm <run>\\early --item w11notes --arm-name w11v|w11ab      (the rig's watchdog)

Writes <round>\\readout-w11notes.md / .json.

WHY THIS DESIGN. W-11 only adds refusals to the billboard spread's IA prefilter (a learned note, or the memory of the
last read refusal until DCS's next hooked IA set). A wrong refusal leaves a billboard on DCS's own binding (stock): the
image cannot change, only the gain can be lost. So the verify start measures exactly that loss (key 2: every refusal is
read through the stock path and decided by it; a refusal of a draw Identify accepts is a mismatch), and the ABBA start
measures the render-thread gain. The key is live (worker tick, latched per pass): ABBA inside one start, like the
prefilter size cache's refly (readout_refly.py item prefilter).

PRE-REGISTERED (2026-12-11, before any build or flight of this lever; not to be changed after a flight):
  regime     heavy_germany_f4.miz (the prefilter / vbpin heavy scene), F-4E ramp then F1 cockpit, FG OFF, frame rate
             UNCAPPED, DLSS 5 off, HoldPose; the app's shipped trees (BillboardVbSpread 256, BillboardPack 272,
             BillboardPrefilterCache 1); dev ini adds [D3D] BillboardVbSpreadLogSec=15 (one prefilter line per 15 s);
             test flights without Free VRAM.
  arm w11v   (verify) BillboardPrefilterNotes=2 from the start; marks "win k verify" (k = 1..4, 90 s each, SETTLE_S
             dropped). Read: every "vb spread prefilter notes: block=.. mode 2 | ..." line inside clean windows.
               NO DATA   no mode-2 line, or verified frames < VERIFY_MIN_FRAMES (3000), or memory refusals < 1.0/f
                         (the lever not engaged: verify would prove nothing about it).
               FAIL      mismatches > 0 (any cause: note, size cache, memory). The lever stays off; the mismatch notes
                         ("verify MISMATCH #n") are the evidence to read. Topology moved is REPORT only (by design it
                         cannot cause a mismatch: topology refusals are never remembered).
               PASS      mismatches == 0.
  arm w11ab  (ABBA) marks "aa 1" / "aa 2" (key 0 both) then "block k on|off", k = 1..24 in ABBA order (on off off on
             ...), 60 s each, SETTLE_S dropped; key BillboardPrefilterNotes 1 (on) / 0 (off) written live before each
             switch. Pairs (1,2) (3,4) ... = 12 pairs. Endpoint d = frame interval ON - OFF per pair (perf ft mean,
             readout_refly.ft_of), one-sided 95 % t.
               INVALID   A/A unusable or |aa2 - aa1| > AA_LIMIT_FT_MS (0.50); not CPU-bound (CPU share of the perf
                         verdict seconds over the OFF blocks < CPU_SHARE_MIN 0.60); a switch not confirmed (engine "ini
                         reloaded ... D3D.BillboardPrefilterNotes a->b" within readout_factorial.CONFIRM_AFTER_S of the
                         block mark): that block's pair is not clean; engagement: an ON block without a mode-1 notes line
                         showing learned > 0 or memory refusals > 0, or an OFF block with a mode-1 line (lines in the
                         first LOGSEC_S of a block straddle the switch and are not read): pair not clean;
                         fewer than MIN_PAIRS (10) clean pairs -> INVALID (instrument / design failure, never NO-GO).
               KILL      lower bound > 0 (slower), or the exit rule (readout_verify2933.exit_row) fails.
               GO        upper bound < 0.
               PASS      upper bound < +NI_MARGIN_MS (0.15): non-inferior (an exact lever ships; small exact fixes add up).
               else      NOT RESOLVED.
  overall    the lever's verdict is the ABBA verdict only when w11v is PASS; w11v FAIL -> FAIL whatever the ABBA says;
             w11v NO DATA -> "NOT RESOLVED (verify NO DATA)" unless the ABBA is KILL / INVALID.
  REPORT     render-thread ms per frame (ON - OFF), DCS GPU use %, prefiltered/f and "passed on" reasons per block
             (the I_LEVERS N1 expectation: prefiltered/f up toward ~3,800, draws seen unchanged ~68/f), topology moved,
             stale notes.
--early ABORT: early.common; w11v: the first mode-2 line after FLY + 120 s missing; w11ab: A/A capped or not CPU-bound.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): both arms also need the shared start proof
(readout_verify2933.unproven). The verify arm's exit was printed and not judged.
"""
import argparse
import datetime as dt
import json
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_block2 as rb2      # noqa: E402
import readout_refly as rf        # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'w11notes'
SETTLE_S = 8.0
VERIFY_MIN_FRAMES = 3000
MEMO_MIN_PER_FRAME = 1.0
MIN_PAIRS = 10
AA_LIMIT_FT_MS = 0.50
NI_MARGIN_MS = 0.15
CPU_SHARE_MIN = 0.60
LOGSEC_S = 15.0
LEVER = dict(section='D3D', key='BillboardPrefilterNotes', on='1', off='0', ini='engine', default='0')
NOTES_RX = re.compile(r'vb spread prefilter notes: block=\d+ mode (\d) \| learned ([\d.]+)/f, memory refusals ([\d.]+)/f \| '
                      r'verify: frames (\d+) checked (\d+) mismatches (\d+) \(note (\d+), size (\d+), memory (\d+)\) '
                      r'topology moved (\d+) stale notes (\d+)')
PF_RX = re.compile(r'vb spread prefilter: block=\d+ .*? \| prefiltered=\d+ \(([\d.]+)/f\)')
WIN_RX = r'^win (?P<w>\d+) verify$'


def notes_in(tl, s, e):
    out = []
    for t, l in tl:
        if s <= t <= e:
            m = NOTES_RX.search(l)
            if m:
                g = m.groups()
                out.append(dict(t=t, mode=int(g[0]), learned=float(g[1]), memo=float(g[2]), frames=int(g[3]), checked=int(g[4]),
                                miss=int(g[5]), note=int(g[6]), size=int(g[7]), memory=int(g[8]), topo=int(g[9]), stale=int(g[10])))
    return out


def prefiltered_in(tl, s, e):
    v = [float(m.group(1)) for t, l in tl if s <= t <= e for m in [PF_RX.search(l)] if m]
    return statistics.fmean(v) if v else None


def read_verify(run, notes):
    arm, _ = v33.find_arm(run, ITEM, 'w11v')
    if not arm:
        return 'NO DATA (no w11v arm folder)', []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    wins = [(x[2], x[3], x[4]) for x in rb.block_windows(rb.marks(arm), WIN_RX, SETTLE_S)]
    clean = [(s, e) for s, e, m in wins if not rb2.dirty(tl, s, e, arm, m)]
    ls = [x for s, e in clean for x in notes_in(tl, s, e) if x['mode'] == 2]
    frames = sum(x['frames'] for x in ls)
    miss = sum(x['miss'] for x in ls)
    memo = statistics.fmean(x['memo'] for x in ls) if ls else 0.0
    lines = [f'verify windows {len(wins)}, clean {len(clean)}; mode-2 lines {len(ls)}, frames {frames}, refusals checked '
             f'{sum(x["checked"] for x in ls)}, memory refusals {memo:.1f}/f, learned '
             f'{(statistics.fmean(x["learned"] for x in ls) if ls else 0.0):.1f}/f',
             f'mismatches {miss} (note {sum(x["note"] for x in ls)}, size {sum(x["size"] for x in ls)}, memory '
             f'{sum(x["memory"] for x in ls)}); REPORT topology moved {sum(x["topo"] for x in ls)}, stale notes {sum(x["stale"] for x in ls)}']
    mm = [l.strip()[:200] for t, l in tl if 'verify MISMATCH #' in l][:4]
    lines += [f'mismatch note: {x}' for x in mm]
    st, d = v33.exit_row(arm, run, notes['dcs_logs'])[0]
    lines.append(f'exit: {st} {d}')
    if miss > 0:
        return 'FAIL', lines
    why = v33.unproven(arm, run, notes['dcs_logs'])
    if why:
        return f'NO DATA (start not proven: {why[:120]})', lines
    if not ls or frames < VERIFY_MIN_FRAMES or memo < MEMO_MIN_PER_FRAME:
        return 'NO DATA', lines
    return 'PASS', lines


def engaged(tl, w, s, e):
    ls = notes_in(tl, s + dt.timedelta(seconds=LOGSEC_S), e)
    on = [x for x in ls if x['mode'] == 1]
    if w == 'on':
        if any(x['learned'] > 0 or x['memo'] > 0 for x in on):
            return None, f'{len(on)} mode-1 line(s), memory refusals {statistics.fmean(x["memo"] for x in on):.1f}/f'
        return 'ON block not engaged (' + (f'{len(on)} mode-1 line(s), nothing learned or refused' if on else 'no mode-1 line') + ')', ''
    if on:
        return f'OFF block has {len(on)} mode-1 line(s)', ''
    return None, ''


def read_abba(run, notes):
    arm, _ = v33.find_arm(run, ITEM, 'w11ab')
    if not arm:
        return 'NO DATA (no w11ab arm folder)', [], None
    import readout_factorial as fac
    r = rf.read_arm(arm, 'w11ab')
    tl = r['tl']
    lines = []
    prob, info, _ = rf.aa_check(arm, tl)
    lines.append(info or (prob or 'A/A n/a'))
    prev = 'off'
    for k in sorted(r['rows']):
        x = r['rows'][k]
        if x['w'] != prev and not fac.confirmed(LEVER, LEVER['on'] if x['w'] == 'on' else LEVER['off'], x['m'], tl, []):
            x['why'].append(f'switch to {x["w"]} not confirmed')
        prev = x['w']
        why, ev = engaged(tl, x['w'], x['s'], rb.state_end(x['s'], x['e'], rb.live_writes(arm)))
        if why:
            x['why'].append(why)
        pf = prefiltered_in(tl, x['s'], x['e'])
        lines.append(f'block {k} {x["w"]}: ft {rf.f3(x["ft"], 2, False)} ms, rt {x["rt"]}, prefiltered/f {rf.f3(pf, 0, False)}'
                     + (f', {ev}' if ev else '') + (f'; NOT CLEAN: {"; ".join(x["why"])}' if x['why'] else ''))
    for p in r['pairs']:
        p['clean'] = not p['on']['why'] and not p['off']['why']
    offs = [(x['s'], x['e']) for x in r['rows'].values() if x['w'] == 'off']
    cpu, n = rf.cpu_share(tl, offs)
    d = rf.diffs(r, 'ft')
    s = rf.stats(d)
    lines.append(f'CPU share {rf.f3(cpu, 2, False)} over {n} OFF verdict seconds (need >= {CPU_SHARE_MIN})')
    lines.append(f'pairs clean {s["n"]} of {len(r["pairs"])}; frame interval ON - OFF mean {rf.f3(s["mean"])} ms, one-sided 95 % '
                 f'[{rf.f3(s["dn"])}, {rf.f3(s["up"])}] (GO upper < 0, PASS upper < +{NI_MARGIN_MS}, KILL lower > 0)')
    for lab, key in (('render thread ms/frame', 'rt'), ('DCS GPU use %', 'dcs')):
        ss = rf.stats(rf.diffs(r, key))
        lines.append(f'REPORT {lab} ON - OFF: mean {rf.f3(ss["mean"])}, [{rf.f3(ss["dn"])}, {rf.f3(ss["up"])}] ({ss["n"]} pairs)')
    st, ex = v33.exit_row(arm, run, notes['dcs_logs'])[0]
    lines.append(f'exit: {st} {ex}')
    if prob:
        v = f'INVALID ({prob})'
    elif cpu is None or cpu < CPU_SHARE_MIN:
        v = 'INVALID (not CPU-bound)'
    elif st == 'PASS' and v33.unproven(arm, run, notes['dcs_logs']):
        v = 'INVALID (' + v33.unproven(arm, run, notes['dcs_logs'])[:120] + ')'
    elif s['n'] < MIN_PAIRS:
        v = f'INVALID ({s["n"]} clean pairs < {MIN_PAIRS})'
    elif s['dn'] is not None and s['dn'] > 0 or st != 'PASS':
        v = 'KILL'
    elif s['up'] is not None and s['up'] < 0:
        v = 'GO'
    elif s['up'] is not None and s['up'] < NI_MARGIN_MS:
        v = 'PASS (non-inferior)'
    else:
        v = 'NOT RESOLVED'
    return v, lines, s


def overall(vv, va):
    if vv == 'FAIL':
        return 'FAIL (verify mismatches)'
    if vv.startswith('NO DATA') and not (va.startswith('KILL') or va.startswith('INVALID')):
        return 'NOT RESOLVED (verify NO DATA)'
    return va


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    ctx = dict(dcs_logs=a.dcs_logs)
    vv, lv = read_verify(a.run, ctx)
    va, la, s = read_abba(a.run, ctx)
    verdict = overall(vv, va)
    md = [f'# Read-out w11notes (prefilter from notes, W-11): {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_w11notes.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {verdict}**', '', f'## Verify (w11v): {vv}', ''] + [f'- {x}' for x in lv] + \
         ['', f'## ABBA (w11ab): {va}', ''] + [f'- {x}' for x in la] + ['']
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'verify': vv, 'abba': va, 'stats': s,
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1, default=str)
    print(f'VERDICT {ITEM}: {verdict}')
    return 0


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    mk = rb.marks(a.arm)
    if a.arm_name == 'w11v' and mk:
        t0 = mk[0][0] + dt.timedelta(seconds=120)
        if tl and tl[-1][0] > t0 and not any(x['mode'] == 2 for x in notes_in(tl, mk[0][0], tl[-1][0])):
            probs.append('no "vb spread prefilter notes ... mode 2" line 120 s after FLY (the key or the build is missing)')
    if a.arm_name == 'w11ab':
        prob, _, _ = rf.aa_check(a.arm, tl, closed_only=True)
        if prob:
            probs.append(prob)
        aa = rf.aa_spans(a.arm)
        if aa:
            cpu, n = rf.cpu_share(tl, aa)
            if cpu is not None and n >= 20 and cpu < CPU_SHARE_MIN:
                probs.append(f'A/A not CPU-bound (CPU share {cpu:.2f})')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(main())
