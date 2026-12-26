"""readout_reopen.py: read-out of the reopened weak closures (audit-2026-12-10\\reopen\\PLAN.md), flown by fly-r10-reopen.ps1.

  py -3 -I readout_reopen.py --run <round> --item sfilt [--heavy-mission <name>]
  py -3 -I readout_reopen.py --early --arm <run>\\early --item sfilt --arm-name <arm>      (the rig's watchdog step)

Writes <round>\\readout-reopen-<item>.md and <round>\\readout-reopen-<item>.json ({"item", "verdict", "tails"}). Exit 0 with any
verdict, 2 on bad arguments.

CHANGED 2026-12-25: the item mtlock and the join tail (R15 F3) are gone with their levers. The reader that reads their rounds is in the tag
archive/2026-12-25/live-closed.

PRE-REGISTERED (written 2026-12-10 before any of these starts flew; not to be changed after a flight):

sfilt (W3, "the split filter's net saving was never measured"; it costs 0.33 ms of RT itself [M], shipped ON since R49):
  Verdict arm sfv: heavy_germany_f4 (the regime that read CPU share 0.96 in refly vbpin / prefilter), FG off, DLSS 5 off.
  Lever [D3D] SplitFilter, live (config_load.inc ApplySplitFilter on every reload): on = 1 (shipped), off = 0 (stock).
  A/A 2 x 45 s with the key at 1 (AMENDMENT A1, 2026-12-10, after the INVALID round 20261210-1319 and before any re-flight:
  the key at 0 itself makes the heavy scene GPU / mixed, see the comment at AA_ON_ARMS; the gate rule is unchanged; it was
  "the key at 0"), then 24 x 40 s ABBA = 12 pairs, endpoint the frame interval.
  AMENDMENT A2 (2026-12-10, after the INVALID re-fly 20261210-1502, CPU share 0.47 with the A/A at 1; before any further
  flight): the sfilt starts fly block5\\cum_heavy.json's start keys (CPU share 1.00 of 78 s in 20261210-1426 on the same
  mission, camera and profile): [D3D] BillboardPack 272, BillboardPinAtCreation 1, BillboardPrefilterCache 1,
  BillboardVbSpread 256, SubmitThread 0, TreesByLimit 0 (+ its parameters), [RtMeasure] EmptySkip2 0. The gate rule is
  unchanged. START_KEYS of sfv / sffg = readout_refly's _PIN_SPREAD (rev9). Everything as readout_refly.py
  (the ABBA engine is imported unchanged: SETTLE_S, MIN_PAIRS 8, AA_LIMIT 0.50 ms, capcheck, CPU share >= 0.60, the switch
  confirmation "ini reloaded ... D3D.SplitFilter a->b", the exit rule, rig errors). The verdict words keep their meaning for the
  LEVER (ON = filter):
    GO / PASS   the filter saves time / is not slower: the shipped default stands, W3 closed with evidence.
    KILL        lower bound of ON - OFF > 0: the filter makes DCS slower in a CPU-bound scene. Action: the default becomes a
                candidate for 0; one confirmation in the pilot FG regime (sffg's sign must agree) before any default change.
    INVALID / NOT RESOLVED   as refly; never a closure.
  Engagement (per block, the reader's own, pre-registered): the state of the filter is followed through the log from the
  start: "split filter: DCS context ... hooked" = on (only after a switch to 1, or at the start); "ini reloaded ...
  D3D.SplitFilter x->0" = off (Detach is silent; a failed restore logs "could not restore", read as failed); "split filter:
  off for this session" / "could not patch" / "could not hook" = failed. ON block engaged = state on at the window start and
  through its end; OFF block engaged (a fault) = state on at any point inside the window.
  A "split filter: off for this session (verify mismatch or fault)" line anywhere in sfv's blocks -> KILL (exactness).
  Report arm sffg: the pilot FG regime (Nvidia auto factor, adaptive cadence, DLSS 5) on the F-4E ramp in F1, 8 x 40 s:
  headroom per pair as refly a1fg (render-thread ms, busy %, DCS GPU busy ms, ft p95, cadence). REPORT only; it confirms or
  not the sign of sfv (cpu.md a.1: a dropped call is worth ~3x more under FG).
  Tails of sfv (REPORT, after the blocks, key back to 1 = the pilot's state), one suite run with [Suite] SrvSpanCount=1,
  BenchEngine=0, GpuPassTiming=0, FrameStartGap=0:
    R3 / N5 SRV span: share = identical tail / slots bound (the "srv span: slots bound" line).
      share >= 0.30 -> "R3 OPEN: build the SrvTailTrim research payload (DCSQV_DEV_SRVTRIM=1) and fly its verify + ABBA";
      share <  0.10 -> "R3 CLOSED with evidence"; between -> "R3 SMALL (report the per-frame tail; rank against the rest)";
      no line, or a "srv span counter:" refusal -> "R3 NOT RESOLVED (instrument)".

--early ABORTs (exit 3): sfilt arms: readout_refly's early check with the levers above (FLY, fps, capped / disagreeing /
not CPU-bound A/A for sfv, switch confirmations, engagement of the closed blocks), plus no "split filter: ... checked" line
(the filter refused on this DCS build: nothing to measure).
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402
import readout_refly as rr      # noqa: E402

SRV_OPEN, SRV_CLOSED = 0.30, 0.10
ITEMS = ('sfilt',)

# ---- the sfilt lever in readout_refly's tables (the ABBA engine is reused unchanged) ------------------------------------
rr.LEVERS['sfv'] = dict(item='sfilt', section='D3D', key='SplitFilter', on='1', off='0', ini='engine', default='1', verdict=True, cpu=True)
rr.LEVERS['sffg'] = dict(item='sfilt', section='D3D', key='SplitFilter', on='1', off='0', ini='engine', default='1', verdict=False, cpu=False)
rr.ARMS_OF['sfilt'] = ('sfv', 'sffg')
# Amendment A2: the sfilt starts carry cum_heavy's start keys (BillboardPinAtCreation=1, BillboardVbSpread=256, act during the
# mission load), so the before-lever check counts them as refly does for vbpin / prefilter (rev9).
rr.START_KEYS['sfv'] = dict(rr._PIN_SPREAD)
rr.START_KEYS['sffg'] = dict(rr._PIN_SPREAD)
rr.HEAVY_ARMS = tuple(rr.HEAVY_ARMS) + ('sfv',)
rr.ITEMS = tuple(rr.ITEMS) + ('sfilt',)

RELOAD_RX = re.compile(r'ini reloaded.*\bD3D\.SplitFilter \S+->(\d)(?=,| \(|$)')
HOOK_RX = re.compile(r'split filter: DCS context \S+, table \S+ hooked')
FAIL_RX = re.compile(r'split filter: (off for this session|could not patch|could not hook|WARNING could not restore)')
LATCH_RX = re.compile(r'split filter: off for this session')
CHECKED_RX = re.compile(r'split filter: \d+ call sites and \d+ FX call-table entries checked')
SRV_RX = re.compile(r'srv span: slots bound ([\d.]+)/frame .*?identical tail ([\d.]+)/frame')
SRV_REFUSE_RX = re.compile(r'srv span counter: (.*)$')


# ---------------------------------------------------------------------------------------------------- sfilt engagement
def sfilt_states(tl, until=None):
    """[(t, state)] of the split filter through the log: 'on', 'off', 'pending' (switched to 1, not hooked yet), 'failed'."""
    out, want = [], None
    for t, l in tl:
        if until is not None and t > until:
            break
        m = RELOAD_RX.search(l)
        if m:
            want = m.group(1)
            out.append((t, 'off' if want == '0' else 'pending'))
            continue
        if FAIL_RX.search(l):
            out.append((t, 'failed'))
            continue
        if HOOK_RX.search(l) and want in (None, '1'):
            out.append((t, 'on'))
    return out


def eng_sfilt(tl, s, e):
    """(engaged, evidence) for a window [s, e]: on at s and through e -> True; on anywhere inside -> True (an OFF fault)."""
    st = sfilt_states(tl, e)
    at_s = next((x for t, x in reversed(st) if t <= s), None)
    inside = [x for t, x in st if s < t <= e]
    if at_s == 'on' and not inside:
        return True, 'split filter hooked (state on through the window)'
    if 'on' in inside or at_s == 'on':
        return True, f'split filter on for part of the window (at start {at_s}, changes {inside})'
    return False, f'split filter state at start {at_s or "unknown"}, changes {inside or "none"}'


_engaged = rr.engaged


def engaged(arm_name, tl, ck, s, e):
    if arm_name in ('sfv', 'sffg'):
        return eng_sfilt(tl, s, e)
    return _engaged(arm_name, tl, ck, s, e)


rr.engaged = engaged

# Amendment A1 (2026-12-10, after round 20261210-1319 came back INVALID "not CPU-bound: CPU share 0.05"; written before any
# re-flight): in that start SplitFilter=0 itself moved heavy_germany_f4 from CPU-bound (GPU util ~87 %, verdict CPU, key 1)
# to GPU / mixed at the same fps (GPU util ~97 %, key 0), so the A/A at 0 measured the lever, not the scene. The sfilt arms
# now fly the A/A with the key ON (the shipped state, as vbgate vg_cpu's CPU share 1.00 had it). The CPU-bound gate rule is
# unchanged (CPU share >= 0.60 of the A/A perf verdict seconds). Since the A/A is ON, the switch before block 1 (1 -> 0) is
# confirmed like every other switch. The DCS GPU use ON - OFF per pair is reported as before (readout_refly notes).
_check_blocks = rr.check_blocks
AA_ON_ARMS = ('sfv', 'sffg')


def check_blocks(arm, name, tl, ck, blocks):
    if name not in AA_ON_ARMS or not blocks:
        return _check_blocks(arm, name, tl, ck, blocks)
    probs, notes = _check_blocks(arm, name, tl, ck, blocks)
    k, w, s, e, m = sorted(blocks)[0]
    if w == 'off':
        lv = rr.LEVERS[name]
        rf = rr._rf()
        if not rf.confirmed(lv, lv['off'], m, tl, ck):
            probs.append(f'block {k}: switch {lv["key"]} -> {lv["off"]} not confirmed (no "ini reloaded" line within '
                         f'{rf.CONFIRM_AFTER_S:.0f} s of {m:%H:%M:%S})')
    return probs, notes


rr.check_blocks = check_blocks


# ---------------------------------------------------------------------------------------------------- tails
def after_mark(arm, label):
    """(start, end) from the mark `label` to the next mark (end None = to the end of the log)."""
    mk = rb.marks(arm)
    for i, (t, lab) in enumerate(mk):
        if lab == label:
            return t, (mk[i + 1][0] if i + 1 < len(mk) else None)
    return None, None


def in_win(tl, s, e):
    return [(t, l) for t, l in tl if (s is None or t >= s) and (e is None or t <= e)]


def srv_rule(ls):
    """-> (status, detail) of R3 from the lines of the suite window."""
    v = [(float(m.group(1)), float(m.group(2))) for l in ls for m in [SRV_RX.search(l)] if m]
    if not v:
        ref = next((m.group(1).strip() for l in ls for m in [SRV_REFUSE_RX.search(l)] if m), None)
        return 'R3 NOT RESOLVED (instrument)', (f'srv span counter: {ref}' if ref else 'no "srv span: slots bound" line in the suite window')
    bound, tail = v[-1]
    share = tail / bound if bound > 0 else 0.0
    d = f'slots bound {bound:.0f}/frame, identical tail {tail:.0f}/frame, share {share:.3f} (open >= {SRV_OPEN}, closed < {SRV_CLOSED})'
    if share >= SRV_OPEN:
        return 'R3 OPEN: build the SrvTailTrim research payload (DCSQV_DEV_SRVTRIM=1), then its verify + ABBA', d
    if share < SRV_CLOSED:
        return 'R3 CLOSED with evidence', d
    return 'R3 SMALL (rank by the per-frame tail)', d


def sfilt_tails(arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    s, e = after_mark(arm, 'tail suite')
    if s is None:
        return dict(srv=('R3 NOT RESOLVED (instrument)', 'no "tail suite" mark: the suite did not run')), tl
    ls = [l for _, l in in_win(tl, s, e)]
    return dict(srv=srv_rule(ls)), tl


def latch_in_blocks(arm, tl):
    bl = rr.blocks_of(arm)
    if not bl:
        return None
    s0, e0 = bl[0][4], max(b[3] for b in bl)
    return next(((t, l.strip()) for t, l in tl if s0 <= t <= e0 and LATCH_RX.search(l)), None)


# ---------------------------------------------------------------------------------------------------- main
def arm_dir(run, item, name):
    rig = os.path.join(run, 'rig')
    rx = re.compile(rf'^{re.escape(item)}_{re.escape(name)}_\d{{4}}-\d{{4}}_(on|off)$')
    found = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return found[0] if found else None


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--item', required=True, choices=ITEMS)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a, _ = ap.parse_known_args(argv)
    out = os.path.join(a.run, f'readout-reopen-{a.item}.md')
    tails = {}
    base = os.path.join(a.run, 'readout-reopen-sfilt.base.md')
    rr.main(['--run', a.run, '--item', 'sfilt', '--repo', a.repo, '--dcs-logs', a.dcs_logs, '--out', base]
            + (['--heavy-mission', a.heavy_mission] if a.heavy_mission else []))
    with open(os.path.join(a.run, 'readout-refly-sfilt.json'), encoding='utf-8') as fh:
        st = json.load(fh)['verdict']
    with open(base, encoding='utf-8') as fh:
        md = fh.read().replace('# Read-out refly sfilt', '# Read-out reopen sfilt (W3, ABBA engine of readout_refly.py)').split('\n')
    extra = []
    v = arm_dir(a.run, 'sfilt', 'sfv')
    if v:
        t, tl = sfilt_tails(v)
        tails = {k: dict(status=x[0], detail=x[1]) for k, x in t.items()}
        lt = latch_in_blocks(v, tl)
        if lt and not st.startswith('KILL'):
            extra.append(f'KILL: the split filter latched off inside the blocks ({lt[0]:%H:%M:%S} {lt[1][:160]}); the ABBA alone said {st}')
            st = 'KILL'
        if not any(CHECKED_RX.search(l) for _, l in tl):
            extra.append('note: no "split filter: ... checked" line in sfv: the filter may have refused on this build')
        extra += ['', '## Tails of sfv (REPORT)', f'- {t["srv"][0]}: {t["srv"][1]}']
    fgarm = arm_dir(a.run, 'sfilt', 'sffg')
    if fgarm:
        notes = []
        try:
            rr.report_headroom(fgarm, 'sffg', notes)
        except Exception as x:
            notes.append(f'{type(x).__name__}: {x}')
        extra += ['', '## sffg (REPORT, pilot FG regime on the ramp: headroom only)'] + [f'- {n}' for n in notes if n]
    md = [(f'**Verdict: {st}**' if l.startswith('**Verdict:') else l) for l in md] + extra
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-reopen-{a.item}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': a.item, 'verdict': st, 'tails': tails, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {a.item}: {st}')
    print('wrote', out)
    return 0


def early_check(argv):
    import early
    a = early.args(argv)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    if not any(CHECKED_RX.search(l) for _, l in tl):
        return early.finish(['no "split filter: ... checked" line: the filter refused on this DCS build (nothing to measure)'], [])
    return rr.early_check(list(argv))


if __name__ == '__main__':
    sys.exit(main())
