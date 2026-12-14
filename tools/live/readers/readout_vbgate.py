"""readout_vbgate.py: read-out of the vbgate flight (gen-vbgate.ps1): the bottleneck-gated vb pin switch (r10).

  py -3 -I readout_vbgate.py --run <round> [--heavy-mission <name>] [--dcs-logs <dir>]
  py -3 -I readout_vbgate.py --early --arm <run>\\early --item vbgate --arm-name vg_cpu|vg_dlss|vg_fg   (the rig's watchdog)

Writes <round>\\readout-vbgate.md and <round>\\readout-vbgate.json ({"item", "verdict", "parts"}). Exit 0 (any verdict), 2 on
bad arguments. Reuses readout_refly.py (A/A, capcheck, CPU share, pairs, statistics, exit rule) with the arms registered in
memory; readout_refly.py itself is not changed.

Product under test: N4 ([D3D] TreesByLimit) with the pinned cost set (patch r10-vbpin-gate: trees_by_limit.h PinnedCosts,
perf_mon.h TreesByLimitTick, worker.inc g_treesPinned). Log lines it reads (written by that patch and by trees_by_limit.h):
  "trees by limit: cost set pinned (...)"                          the pin covers every billboard VB: pinned costs in use
  "trees by limit: cost set unpinned (...)"                        it does not
  "trees by limit: render thread X ms, GPU Y ms ... -> distant trees stock (...)"     the gate switches the hook out
  "trees by limit: render thread X ms, GPU Y ms ... -> distant trees back on (...)"   the gate puts it back
  "trees by limit: distant trees back on (...)"                    forced back on (mission event, kill switch, coverage lost)
  "trees by limit: off ([D3D] TreesByLimit=0)" / "trees by limit: on ([D3D] TreesByLimit=1)"
  "config: ini reloaded (...): D3D.TreesByLimit a->b"               the switch confirmation (readout_factorial.confirmed)

PRE-REGISTERED (written 2026-12-09 before any vbgate start flew, from the logs of 20261209-1605 vbpin_p, 20261209-0958 factorial
and 20261209-1038 k2trees only; not to be changed after a vbgate flight):
  Windows: marks "aa 1" / "aa 2" (55 s, TreesByLimit 0) and "block k off|on" (60 s); SETTLE_S = 25 s dropped at the head of
  every window (the rule needs 10 judged seconds after a switch to 1; vbpin_p replayed: 10-20 s). A window is clean as in
  readout_refly (rb2.dirty: user, other processes, governor, DCS not in front; >= MIN_PERF perf lines). Pairs (1,2) (3,4) ...
  d = frame interval ON - OFF (ms), one-sided 95 % t interval.
  Engagement of a block (its window [mark + SETTLE_S, state end]); the gate's state replayed from its lines ("-> distant
  trees stock" = stock; a back-on line or a mode line "trees by limit: on / off" = on: every mode change resets the rule):
    ON  pinned   the last "cost set pinned / unpinned" line by the window start is "pinned" (logged at each change of the set
                 and again after each mode change)
    ON  engaged  the state at the window start is stock and no back-on / mode line follows inside the window (the hook out
                 for the whole measured window)
    OFF leak     any "-> distant trees stock" line in [mark, state end] (TreesByLimit 0 never switches: a product fault)
  vg_cpu (VERDICT a, heavy, FG off, DLSS 5 off):
    INVALID   A/A missing / unclean / |aa2 - aa1| > 0.50 ms; A/A capped (capcheck); CPU share of the A/A perf verdict seconds
              < 0.60; a switch not confirmed; a clean ON block without the "cost set pinned" line (the pin did not cover: the
              test is not of the gated pin); an OFF block with a stock line.
    Pairs judged (rev14, 2026-12-10, before any vbgate start flew; adversarial review: judging only the engaged pairs
    selects on the outcome): EVERY clean pair, as vg_dlss (the gate engaging or not is the product under test). n < MIN_PAIRS
    (6): NOT RESOLVED (too few pairs). KILL lower bound > 0; GO upper bound < 0; PASS (non-inferior) upper < +0.15 ms; else
    NOT RESOLVED. (Was: only the pairs whose ON block was engaged, and NOT RESOLVED (gate engaged in k of n) under ENGAGE_MIN.)
    SECONDARY REPORT (no verdict): the gate-engaged-only subset (clean pairs whose ON block was engaged for the whole measured
    window): its count of the clean ON blocks (ENGAGE_MIN 6 = "enough to read", said only) and its frame interval ON - OFF with
    the one-sided 95 % bounds.
    REPORT: render thread, DCS GPU use and GPU busy ms per frame ON - OFF; the mean against vbpin_p's -0.498 ms (12 pairs,
    20261209-1605): the gated switch keeps the pin's gain when its upper bound is below -0.20 ms (REPORT, not a verdict).
  vg_dlss (VERDICT b, heavy, FG off, DLSS 5 on):
    INVALID   A/A as vg_cpu; capped; a switch not confirmed; a clean ON block without "cost set pinned"; an OFF stock line.
    Pairs judged: every clean pair (the gate engaging or not is the product behaviour under test).
    n < 6: NOT RESOLVED (too few pairs). KILL lower > 0; GO upper < 0; PASS upper < +0.15 ms; else NOT RESOLVED.
    REPORT: in how many clean ON blocks the gate was stock at any time (expected 0: replay of the factorial: 0 switches).
  vg_fg (GATE CHECK b', ramp, pilot FG + DLSS 5, TreesByLimit 1 fixed): windows "gate k" [mark + 0, next mark]:
    STAYS OFF  a "cost set pinned" line after the "settle" mark, and no "-> distant trees stock" line from "settle" to "end".
    SWITCHED   one or more stock lines: the count and times reported.
    NO PROOF   no "cost set pinned" line (the pin did not cover) or no "gate" marks.
  The item verdict (checked in this order):
    1. a verdict arm the rig aborted -> rb.aborted_status (NO DATA / INVALID (watchdog ...)); vg_fg aborted -> part "not read".
    2. KILL when vg_cpu or vg_dlss reads KILL, or the exit rule (readout_refly.exit_kill: exitrule.judge with the lever
       TreesByLimit and the start keys BillboardPinAtCreation / BillboardVbSpread) says kill for either.
    3. INVALID when either verdict arm reads INVALID.
    4. GO (gate as default) when vg_cpu reads GO, vg_dlss GO or PASS, and vg_fg STAYS OFF; an exit the rule reads unresolved
       caps it at NOT RESOLVED (exit not proven clean), as readout_refly rev2.
    5. GO FG-OFF ONLY when vg_cpu GO and vg_dlss GO / PASS but vg_fg SWITCHED or NO PROOF / not read.
    6. otherwise NOT RESOLVED (parts listed).
  --early ABORTs (exit 3; INVALID-class only): early.common (FLY, marks, fresh perf, fps floor); vg_cpu / vg_dlss: A/A capped,
  |aa2 - aa1| > 0.50 ms, vg_cpu not CPU-bound (as readout_refly), a closed block's switch not confirmed, a closed ON block
  without "cost set pinned", a closed OFF block with a stock line; vg_fg: no "trees by limit: on" line or no "cost set pinned"
  line by the snapshot. Engagement itself is a result, never an abort.

Added 2026-12-10 after the 20261210-0900 flight (REPORT and labels only; no criterion, verdict or status changes): a line
"REPORT block k ON: gate input ..." per ON block (vg_cpu, vg_dlss) with the gate's own input over its window [mark + settle,
state end]: the adapter G p50 / p10 (render thread ms - the adapter's GPU ms per frame, as perf_mon.h feeds the rule) and the
other processes' GPU share p50 (gpu util - dcs, pp); and "<arm>: idle gate (A/A)" after a PASS (non-inferior) whose clean ON
blocks never engaged (the pairs then compare one state: an A/A, not a test of the switch). Backup: readout_vbgate.py.bak-gate.

Runner (2026-12-10): run-vbgate.ps1, a copy of run-refly.ps1 for planVBGATE.json / vbgate\\vbgate.json that flies the
trial's own payload (trial-r10 has the pinned cost set; files\\components\\dcsqvcull\\DcsQvCullPayload.dll, copied to
live\\engine-vbgate\\payload\\) and reads out with readout_vbgate.py --run <round> --repo <r10-integ> --heavy-mission <leaf>.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed):
  vg_fg STAYS OFF also needs the "end" mark, the cost set still pinned at "settle" (the last pinned / unpinned line by then, or
    a pinned line after it, and no unpinned line before "end"), perf lines over the whole window (no hole over 60 s), OFXR cadence
    seconds in it (frame generation ran) and the shared start proof (readout_verify2933.unproven); else NO PROOF. A log that
    stopped after "settle" read STAYS OFF before.
  vg_cpu / vg_dlss: the start proof too (flying, the planned mission, exit): without it a GO / PASS part reads NOT RESOLVED.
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
import readout_refly as rr      # noqa: E402
import readout_block1 as rb     # noqa: E402
import readout_block2 as rb2    # noqa: E402
import capcheck as cc           # noqa: E402
import readout_verify2933 as v33  # noqa: E402
import readout_rcsmoke as rc       # noqa: E402

ITEM = 'vbgate'
SETTLE_S = 25.0
MIN_PAIRS = 6
ENGAGE_MIN = 6
NI_MARGIN_MS = 0.15
AA_LIMIT_FT_MS = 0.50
REF_MEAN_MS = -0.498            # vbpin_p 20261209-1605, 12 pairs (REPORT reference)
KEEP_UP_MS = -0.20              # REPORT: "keeps the pin's gain" when the upper bound is below this
PRE_S = 5.0
VERDICT_ARMS = ('vg_cpu', 'vg_dlss')
FG_ARM = 'vg_fg'
ARMS = VERDICT_ARMS + (FG_ARM,)

PINNED_RX = re.compile(r'trees by limit: cost set pinned')
UNPINNED_RX = re.compile(r'trees by limit: cost set unpinned')
OFF_RX = re.compile(r'trees by limit: off \(\[D3D\] TreesByLimit=0\)')
STOCK_RX = re.compile(r'trees by limit(?: \(observe only[^)]*\))?: render thread [\d.]+ ms, GPU [\d.]+ ms .*-> distant trees stock')
BACK_RX = re.compile(r'trees by limit(?: \(observe only[^)]*\))?: (?:render thread [\d.]+ ms, GPU [\d.]+ ms .*-> distant trees back on'
                     r'|distant trees back on \()')
ON_RX = re.compile(r'trees by limit: on \(\[D3D\] TreesByLimit=1\)')

# the arms, registered in readout_refly's tables (in memory only): lever, exit lever, start keys
_LV = dict(item=ITEM, section='D3D', key='TreesByLimit', on='1', off='0', ini='engine', default='0')
rr.LEVERS['vg_cpu'] = dict(_LV, verdict=True, cpu=True)
rr.LEVERS['vg_dlss'] = dict(_LV, verdict=True, cpu=False)
rr.START_KEYS['vg_cpu'] = rr._PIN_SPREAD
rr.START_KEYS['vg_dlss'] = rr._PIN_SPREAD
rr.SETTLE_S = SETTLE_S           # blocks_of / aa_check read it: the 25 s settle of this flight


def gate_events(tl):
    """[(t, kind)] kind in 'stock', 'back', 'pinned', 'unpinned', 'on', 'off' from the module lines."""
    out = []
    for t, l in tl:
        if 'trees by limit' not in l:
            continue
        if STOCK_RX.search(l):
            out.append((t, 'stock'))
        elif BACK_RX.search(l):
            out.append((t, 'back'))
        elif PINNED_RX.search(l):
            out.append((t, 'pinned'))
        elif UNPINNED_RX.search(l):
            out.append((t, 'unpinned'))
        elif ON_RX.search(l):
            out.append((t, 'on'))
        elif OFF_RX.search(l):
            out.append((t, 'off'))
    return out


def block_gate(ev, w, mark, s, e):
    """(pinned, engaged, leak, stock_any) of one block; s = mark + settle, e = its state end. The gate's state is replayed from
    the lines: "-> distant trees stock" = stock; a back-on line, a mode line ("on" / "off": the rule's state is reset at
    every mode change, perf_mon.h) = on. The cost set is the last "cost set pinned / unpinned" line by the window start (logged
    on each change and after each mode change, so a second ON block in a row keeps the first one's line)."""
    cs = [k for t, k in ev if t <= s and k in ('pinned', 'unpinned')]
    pinned = bool(cs) and cs[-1] == 'pinned'
    sw = [k for t, k in ev if t <= s and k in ('stock', 'back', 'on', 'off')]
    inside_back = any(s < t <= e and k in ('back', 'on', 'off') for t, k in ev)
    engaged = bool(sw) and sw[-1] == 'stock' and not inside_back
    stock_any = engaged or any(mark <= t <= e and k == 'stock' for t, k in ev)
    leak = w == 'off' and any(mark <= t <= e and k == 'stock' for t, k in ev)
    return pinned, engaged, leak, stock_any


def gate_input(tl, s, e):
    """REPORT (2026-12-10, no verdict): the gate's own input over a window, from its perf lines: G = render thread ms - the
    adapter's GPU ms per frame (all processes, as perf_mon.h feeds trees_by_limit.h) and the other processes' share of the
    adapter (gpu util - dcs, percentage points). -> (n lines, G p50 ms, G p10 ms, other share p50 pp) or Nones."""
    g, oth = [], []
    for x in cc.perf_lines(tl, s, e):
        if not x['fps'] or x['fps'] < 10 or x['busy'] is None:
            continue
        gpu = x['gpu'] if x['gpu'] is not None else x['dcs']
        if gpu is None:
            continue
        g.append((x['busy'] - gpu) / 100.0 * 1000.0 / x['fps'])
        if x['gpu'] is not None and x['dcs'] is not None:
            oth.append(x['gpu'] - x['dcs'])
    if not g:
        return 0, None, None, None
    g.sort()
    p10 = g[int(0.1 * (len(g) - 1))]
    return len(g), statistics.median(g), p10, (statistics.median(oth) if oth else None)


def f3(x, n=3):
    return rr.f3(x, n)


def judge_arm(c, arm, name, notes):
    """-> (status or None, stats, read, invalid reasons, engaged count, ON count). status None = judge by the statistics."""
    lv = rr.LEVERS[name]
    r = rr.read_arm(arm, name)
    tl = r['tl']
    ev = gate_events(tl)
    invalid = []
    p, info, _ = rr.aa_check(arm, tl)
    notes.append(info or (p or ''))
    if p:
        invalid.append(p)
    cp, ci = cc.cap_check(arm, tl)
    notes.append(ci)
    if cp:
        invalid.append(cp)
    if lv['cpu']:
        sh, n = rr.cpu_share(tl, rr.aa_spans(arm))
        notes.append(f'CPU-bound gate: CPU share {rr.f3(sh, 2, False)} of {n} A/A perf verdict seconds (need >= {rr.CPU_SHARE_MIN:.2f})')
        if sh is None or sh < rr.CPU_SHARE_MIN:
            invalid.append(f'not CPU-bound (CPU share {rr.f3(sh, 2, False)} of {n} s)')
    writes = rb.live_writes(arm)
    rf = rr._rf()
    prev = 'off'
    eng = {}
    gate_notes = []
    n_on = n_eng = n_stock = 0
    for k, w, s, e, m in r['blocks']:
        if w != prev and not rf.confirmed(lv, lv['on'] if w == 'on' else lv['off'], m, tl, []):
            invalid.append(f'block {k}: switch TreesByLimit -> {lv["on"] if w == "on" else lv["off"]} not confirmed (no "ini reloaded" line '
                           f'within {rf.CONFIRM_AFTER_S:.0f} s of {m:%H:%M:%S})')
        prev = w
        clean = not r['rows'][k]['why']
        se_ = rb.state_end(s, e, writes)
        pinned, engaged, leak, stock_any = block_gate(ev, w, m, s, se_)
        eng[k] = engaged
        if w == 'on':
            gn, gp50, gp10, oth = gate_input(tl, s, se_)
            gate_notes.append(f'REPORT block {k} ON{"" if clean else " (dropped)"}: gate input {gn} perf lines, adapter G p50 '
                              f'{rr.f3(gp50, 2, False)} ms (p10 {rr.f3(gp10, 2, False)}), other-process GPU share p50 '
                              f'{rr.f3(oth, 0, False)} pp; {"engaged" if engaged else "stock at some time" if stock_any else "not engaged"}')
        if leak:
            invalid.append(f'block {k} OFF: the gate switched to stock with TreesByLimit=0')
        if w == 'on' and clean:
            n_on += 1
            n_eng += engaged
            n_stock += stock_any
            if not pinned:
                invalid.append(f'block {k} ON: no "trees by limit: cost set pinned" line (the pin does not cover every billboard VB)')
    pairs = [x for x in r['pairs'] if x['clean']]     # rev14: every clean pair is judged (vg_cpu too)
    if name == 'vg_cpu':
        notes.append(f'gate engaged (hook out for the whole measured window) in {n_eng} of {n_on} clean ON blocks')
    else:
        notes.append(f'gate stock at any time in {n_stock} of {n_on} clean ON blocks (expected 0 in this regime)')
    notes.extend(gate_notes)
    d =[x['on']['ft'] - x['off']['ft'] for x in pairs if x['on']['ft'] is not None and x['off']['ft'] is not None]
    st = rr.stats(d)
    notes.append(f'frame interval ON - OFF: {st["n"]} judged pairs of {len(r["pairs"])}, mean {f3(st["mean"])} ms, sd {rr.f3(st["sd"], 3, False)}, '
                 f'one-sided 95 % [{f3(st["dn"])}, {f3(st["up"])}] (GO upper < 0, PASS upper < +{NI_MARGIN_MS}, KILL lower > 0)')
    if name == 'vg_cpu':     # rev14: the engaged-only subset is a secondary REPORT
        de = [x['on']['ft'] - x['off']['ft'] for x in pairs if eng.get(x['on']['k']) and x['on']['ft'] is not None and x['off']['ft'] is not None]
        se = rr.stats(de)
        notes.append(f'SECONDARY REPORT (no verdict): gate-engaged-only subset, {se["n"]} clean pairs whose ON block was engaged '
                     f'({n_eng} of {n_on} clean ON blocks engaged; {"enough to read" if n_eng >= ENGAGE_MIN else f"under {ENGAGE_MIN}: thin"}): '
                     f'frame interval ON - OFF mean {f3(se["mean"])} ms, one-sided 95 % [{f3(se["dn"])}, {f3(se["up"])}]')
    for f, lab in (('rt', 'render thread ms/frame'), ('dcs', 'DCS GPU use %'), ('gbusy', 'DCS GPU busy ms per frame')):
        s2 = rr.stats([x['on'][f] - x['off'][f] for x in pairs if x['on'][f] is not None and x['off'][f] is not None])
        notes.append(f'{lab} ON - OFF: mean {rr.f3(s2["mean"], 2)}, 95 % one-sided [{rr.f3(s2["dn"], 2)}, {rr.f3(s2["up"], 2)}] ({s2["n"]} pairs)')
    if name == 'vg_cpu' and st['mean'] is not None:
        keeps = st['up'] is not None and st['up'] < KEEP_UP_MS
        notes.append(f'REPORT: mean {st["mean"]:+.3f} ms against vbpin_p {REF_MEAN_MS:+.3f} ms (hook out all the time): '
                     + ('keeps the pin\'s gain (upper < %.2f ms)' % KEEP_UP_MS if keeps else f'does not show the full gain (upper {f3(st["up"])} >= {KEEP_UP_MS:.2f} ms)'))
    dropped = [f'block {k}: {"; ".join(x["why"])}' for k, x in sorted(r['rows'].items()) if x['why']]
    if dropped:
        notes.append(f'{len(dropped)} window(s) dropped: ' + ' | '.join(dropped[:6]) + (' ...' if len(dropped) > 6 else ''))
    if invalid:
        return 'INVALID', st, r, invalid, n_eng, n_on
    return None, st, r, [], n_eng, n_on


def verdict_of(st):
    if st['n'] < MIN_PAIRS:
        return 'NOT RESOLVED (too few pairs)'
    if st['dn'] is not None and st['dn'] > 0:
        return 'KILL'
    if st['up'] is not None and st['up'] < 0:
        return 'GO'
    if st['up'] is not None and st['up'] < NI_MARGIN_MS:
        return 'PASS (non-inferior)'
    return 'NOT RESOLVED'


def fg_check(arm, notes, run=None, dcs_logs=None):
    """-> 'STAYS OFF' | 'SWITCHED (n)' | 'NO PROOF (...)'."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    mk = rb.marks(arm)
    st = next((t for t, lab in mk if lab == 'settle'), None)
    en = next((t for t, lab in mk if lab == 'end'), None)
    gates = [lab for _, lab in mk if lab.startswith('gate ')]
    if st is None or en is None or not gates:
        return 'NO PROOF (no "settle" / "gate k" / "end" marks)'
    ev = gate_events(tl)
    cs = [(t, k) for t, k in ev if k in ('pinned', 'unpinned') and t <= en]
    cs = [x for i, x in enumerate(cs) if x[0] > st or i + 1 == len(cs) or cs[i + 1][0] > st]     # the state at "settle" and every later change
    if not cs or any(k == 'unpinned' for _, k in cs):
        return 'NO PROOF (no "trees by limit: cost set pinned" line: the pin does not cover)'
    sw = [t for t, k in ev if k == 'stock' and st <= t <= en]
    perf = cc.perf_lines(tl, st, en)
    capped = sum(1 for x in perf if x.get('capped'))
    notes.append(f'vg_fg: {len(gates)} gate windows, {len(perf)} perf lines from "settle" to "end"' + (f', {capped} capped' if capped else ''))
    if sw:
        notes.append('vg_fg: the gate switched to stock at ' + ', '.join(f'{t:%H:%M:%S}' for t in sw[:8]))
        return f'SWITCHED ({len(sw)})'
    why = rc.hole([t for t, l in tl if 'perf: fps=' in l], st, en) or \
        ('' if any(st <= x[0] <= en for x in rb.cadence_seconds(arm)) else 'no OFXR cadence second: frame generation not shown') or \
        v33.unproven(arm, run or os.path.dirname(os.path.dirname(arm)), dcs_logs)
    if why:
        return f'NO PROOF ({why[:160]})'
    return 'STAYS OFF'


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')     # 2026-12-10: r10/integ (was r10-vbpin-gate)
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-vbgate.md')
    c = rb2.Ctx2(a)
    notes, parts, used = [], {}, []
    st = None
    try:
        arms = {n: (c.newest(ITEM, n) or [None])[0] for n in ARMS}
        used = [x for x in arms.values() if x]
        errs = rb.arm_errors([arms[n] for n in VERDICT_ARMS if arms[n]])
        missing = [n for n in VERDICT_ARMS if not arms[n]]
        res = {}
        kill, unres = [], []
        for n in VERDICT_ARMS:
            if not arms[n]:
                continue
            notes.append(f'--- {n} ---')
            s0, s, r, inval, ne, no = judge_arm(c, arms[n], n, notes)
            res[n] = s0 or verdict_of(s)
            notes += [f'INVALID: {x}' for x in inval]
            kx, kn, ke, ku = rr.exit_kill(c, arms[n], n)
            notes += [f'exit ({n}): {x}' for x in kn]
            if kx:
                kill.append(f'{n}: {kx}')
            elif ke:
                unres.append(f'{n}: exit rule failed ({ke[:80]})')
            elif ku:
                unres.append(f'{n}: ' + '; '.join(ku))
            else:
                nw = v33.unproven(arms[n], a.run, a.dcs_logs, a.heavy_mission)
                if nw:
                    unres.append(f'{n}: {nw}')
            notes.append(f'{n}: {res[n]}')
            if res[n] == 'PASS (non-inferior)' and ne == 0:   # 2026-12-10: a label, the verdict is unchanged
                notes.append(f'{n}: idle gate (A/A): PASS with 0 of {no} clean ON blocks engaged (the gate never took the hook '
                             f'out: ON and OFF ran the same state)')
        parts.update({n: (f'NOT RESOLVED (start or exit not proven; statistics {v})' if v.startswith(('GO', 'PASS')) and any(x.startswith(n + ':') for x in unres + kill) else v)
                      for n, v in res.items()})
        fg = 'not flown'
        if arms[FG_ARM]:
            fe = rb.arm_errors([arms[FG_ARM]])
            if fe:
                fg = f'not read (aborted by the rig: {fe[0][1][:120]})'
            else:
                notes.append('--- vg_fg (gate check, pilot FG regime) ---')
                fg = fg_check(arms[FG_ARM], notes, a.run, a.dcs_logs)
        parts[FG_ARM] = fg
        notes.append(f'vg_fg: {fg}')
        cpu, dls = res.get('vg_cpu', 'NO DATA'), res.get('vg_dlss', 'NO DATA')
        if missing:
            st = 'NO DATA (' + ', '.join(missing) + ' not flown)'
        elif kill or 'KILL' in (cpu, dls):
            st = 'KILL'
            notes += [f'KILL: {x}' for x in kill]
        elif 'INVALID' in (cpu, dls):
            st = 'INVALID'
        elif cpu == 'GO' and dls in ('GO', 'PASS (non-inferior)'):
            st = 'GO (gate as default: TreesByLimit=1 with BillboardPinAtCreation=1)' if fg == 'STAYS OFF' else f'GO FG-OFF ONLY (vg_fg: {fg})'
            if unres:
                notes.append('exit not proven clean (' + '; '.join(unres) + f'): the statistics alone said {st}')
                st = 'NOT RESOLVED (exit not proven clean)'
        else:
            st = f'NOT RESOLVED (vg_cpu {cpu}; vg_dlss {dls}; vg_fg {fg})'
        if errs and not st.startswith('NO DATA'):
            st = rb.aborted_status(st, errs, notes)
    except Exception as e:      # odd data must still give a file
        st = 'ERROR'
        notes.append(f'{type(e).__name__}: {e}')
    notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(used))]
    notes += list(dict.fromkeys(c.older))
    md = [f'# Read-out vbgate: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_vbgate.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '', f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(used))) or "none"}', '']
    md += [('- ' + n) if not str(n).startswith('|') else n for n in notes if n] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(os.path.dirname(a.out), 'readout-vbgate.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'parts': parts, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    print(f'VERDICT {ITEM}: {st}')
    print('wrote', a.out)
    return 0


# Amendment 2026-12-14 (Q7, run 20261214-0714; watchdog only, no criterion / verdict change): the vb pin's CreateBuffer
# hook went in after DCS's start-up mission load had begun ("...: the spread keeps its hook this session" on the hook-in
# line or, with the Q7 start hook in the module, on the "pinning from now on" line). Coverage is then lost for the whole
# session and no ON block can log "cost set pinned": INVALID at once instead of at block 2 (~8 min later). Checked at
# every watchdog call; a call before the first "block k" mark (the "settle" watchdog) checks only this and early.common.
PIN_LINE_RX = re.compile(r'vb pin: (?:CreateBuffer hook in|pinning from now on)')
PIN_GAP_RX = re.compile(r'the spread keeps its hook this session')


def pin_start_problem(tl):
    """The INVALID reason when the start's vb pin hook line says coverage is lost (None when fine or no line yet)."""
    for _, l in tl:
        if PIN_LINE_RX.search(l) and PIN_GAP_RX.search(l):
            return ('vb pin coverage lost at start (' + l.split('vb pin: ', 1)[1][:240] + '): no ON block can show '
                    '"cost set pinned" (Q7 start-up race, 2026-12-14)')
    return None


def early_check(argv):
    import early
    a = early.args(argv)
    arm, name = a.arm, a.arm_name
    probs, info = early.common(arm, a.min_fps)
    if a.item != ITEM or name not in ARMS:
        return early.finish(probs + [f'arm name {name!r} is not an arm of {ITEM}'], info)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    pp = pin_start_problem(tl)
    if pp:
        probs.append(pp)
    if not any(re.match(r'^(block \d+ |gate \d+$)', lab) for _, lab in rb.marks(arm)):
        return early.finish(probs, info + ['before the first block: start checks only (vb pin hook line, FLY, fps)'])
    ev = gate_events(tl)
    if name == FG_ARM:
        if not any(k == 'on' for _, k in ev):
            probs.append('no "trees by limit: on ([D3D] TreesByLimit=1)" line: the gate is not on')
        if not any(k == 'pinned' for _, k in ev):
            probs.append('no "trees by limit: cost set pinned" line: the pin does not cover every billboard VB')
        return early.finish(probs, info + [f'{sum(1 for _, k in ev if k == "stock")} stock switch(es) so far (a result, not an abort)'])
    lv = rr.LEVERS[name]
    cp, ci = cc.cap_check(arm, tl)
    info.append(ci)
    if cp:
        probs.append(cp)
    p, i2, _ = rr.aa_check(arm, tl, closed_only=True)
    info.append(i2)
    if p:
        probs.append(p)
    if lv['cpu']:
        sp = [(s, e) for s, e in rr.aa_spans(arm) if (e - s).total_seconds() >= 15]
        sh, n = rr.cpu_share(tl, sp)
        if sh is not None and n >= cc.MIN_LINES and sh < rr.CPU_SHARE_MIN:
            probs.append(f'not CPU-bound: the CPU share of the A/A perf verdict seconds is {sh:.2f} of {n} s (need >= {rr.CPU_SHARE_MIN:.2f})')
        else:
            info.append(f'CPU share {rr.f3(sh, 2, False)} of {n} A/A s')
    bl = [b for b in rr.blocks_of(arm) if (b[3] - b[2]).total_seconds() >= early.MIN_WIN_S]
    if not bl:
        probs.append('no closed "block k" window yet: the switches cannot be checked')
    rf = rr._rf()
    writes = rb.live_writes(arm)
    prev = 'off'
    for k, w, s, e, m in bl:
        if w != prev and not rf.confirmed(lv, lv['on'] if w == 'on' else lv['off'], m, tl, []):
            probs.append(f'block {k}: switch TreesByLimit not confirmed (no "ini reloaded" line)')
        prev = w
        pinned, engaged, leak, _ = block_gate(ev, w, m, s, rb.state_end(s, e, writes))
        if leak:
            probs.append(f'block {k} OFF: the gate switched to stock with TreesByLimit=0')
        if w == 'on' and not pinned:
            probs.append(f'block {k} ON: no "trees by limit: cost set pinned" line (the pin does not cover)')
        if w == 'on':
            info.append(f'block {k} ON: gate {"engaged" if engaged else "not engaged by the settle end (a result)"}')
    info.append(f'{len(bl)} closed block(s) checked')
    return early.finish(probs, info)


if __name__ == '__main__':
    sys.exit(main())
