"""readout_pinblock.py: read-out of the pin block of cand-r12l (fly-r12-pinblock.ps1), one start.

  py -3 -I readout_pinblock.py --run <round> [--dcs-logs <dir>]
  py -3 -I readout_pinblock.py --early --arm <run>\\early --item pinblock --arm-name pb   (the rig's watchdog)

Writes <round>\\readout-pinblock.md / .json ({"item", "verdict", "pin"}). Exit 0 (any verdict), 2 on bad arguments.
The windows, the clean rule, the pairs, the statistics and the exit rule are readout_vbgate.py's vg_cpu (imported, not changed).

PRE-REGISTERED 2026-12-16, before any start of cand-r12l. It takes the place of separate load tests of the new pin, of stockall's own
blocks and of defprofile in the short release round (the pilot's order for a quick round, through the coordinator).
  Flight: heavy_germany_f4, frame generation off, DLSS 5 off, foveated DLSS off; A/A 2 x 55 s at TreesByLimit=0, then 12 blocks of 60 s
  (6 pairs), TreesByLimit 3 (on) / 0 (off), switched live; the first 25 s of every window are dropped. The start runs the shipped 3,
  the block ends at 3.
  A. THE PIN, from the module's log of the whole start. Each must hold, else the verdict is FAIL (pin: ...), also when the timing is INVALID:
     hook     "vb pin: CreateBuffer hook in" with mode 1, without "the spread keeps its hook this session"; no "OFF for this session",
              no "CreateBuffer hook out", no "refused" line of the pin;
     places   a "places prepared" line, none of them with "stopped early", the first with 8192 fast places or more (512 until the amendment);
     buffers  at least one billboard buffer, 0 fallback, summed over every "load total" line (they are per window; the numbers add up);
              at most as many without a check at the end as the last line says.
     Reported beside it: places prepared before the load yes / no (the line against dcs.log's loadMission; the rig starts DCS with
     --mission, so the load begins before the module does and "no" is expected there: not a failure), other buffers of 513-768 B (an
     upper limit for the places lost to them; the module cannot count those), and in how many ON blocks the spread hook was out
     (rule at "distant trees stock" with the pinned cost set, for the whole measured window). The ending of a load line about the
     spread hook is not used (the line at DCS's close always says it is in).
     thread   the line "threads: places prepared on A, addresses last checked on B, DCS's render passes on C: ..." (added by the pin's last commit):
              "same thread NO", a change of thread, or no such line at all is LOOK: it is added to the verdict, and the pin needs a closer look before the
              release. It is no FAIL and stops no flight.
  B. THE GAIN, frame interval ON - OFF (ms), one-sided 95 % t interval over the clean pairs, at least 5 of the 6.
     INVALID as vg_cpu, but for the CPU share (amendment 3): A/A missing, unclean, or apart by more than 0.50 ms; capped; a switch not
     confirmed; a clean ON block without the pinned cost set; an OFF block where the rule switched.
     KILL     lower bound > 0, or the exit rule says so.
     GO       upper bound < 0.    PASS (non-inferior) upper < +0.15 ms, and the gain was readable (amendment 3).    else NOT RESOLVED.
     GO / PASS need the start proof (flying, the mission, a clean exit), else NOT RESOLVED.
     Reported: render thread ms per frame ON - OFF. The old pin in the same test (20261214-1434, 10 pairs): frame interval -0.900 ms
     [-1.102, -0.698], render thread -0.89 ms: another PC state (amendment 3), the sizes are not compared.
  AMENDMENT 2026-12-16, after the smoke of cand-r12l (round 20261216-0947: 100 of 247 tree buffers slow, the 512 places used up by
  3302 other buffers) and before any start of cand-r12n, whose pin prepares 8192 places: the first preparation must have 8192 fast places
  (was 512), and "at most N of 8192 prepared places used" is reported. Nothing else changed; no limit was loosened.
  AMENDMENT 2026-12-16 (2), before any start of cand-r12n: a "places prepared" line between mission start and mission stop is a FAIL of
  the pin (its 60 to 90 ms would be a hitch in flight or on the F10 map). Start = dcs.log's "loadMission Done", stop = its "Dispatcher: Stop"
  (none: the end of the log). The line can come 1 s after the work, so the first 2 s after the start do not count.
  AMENDMENT 2026-12-16 (3), before any start of this part (no round has a pinblock arm; of cand-r12n only the smoke 20261216-1031 has flown):
    CPU share  under 0.60 it no longer voids the start, nor stops it early. A GPU limit can hide a shorter render thread, it does not
               make one up: GO and KILL stand at any share. A PASS says "no gain", so it needs a share of 0.60 or more and the rule
               engaged (spread hook out) in at least 5 clean ON blocks, else NOT RESOLVED (gain not readable). Reason: the heavy
               mission read a share of 0.38 today at 10:46, with the rule on.
    reference  the old pin's -0.900 ms was measured while Tobii GameHub took a core or more and lengthened the frames: it is
               printed as another PC state, the overlap is no longer said.
    places     a start from the menu prepares the places before the load: "yes" is expected there, "no" only with --mission.
    Unchanged: GO upper < 0, KILL lower > 0, PASS upper < +0.15 ms, 5 pairs, A/A 0.50 ms, the cap.
  --early stops the start (INVALID class only) as vg_cpu does, at the third block; a billboard buffer on a slow address is a result, no stop.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_vbgate as vg     # noqa: E402
import readout_refly as rr      # noqa: E402
import readout_block1 as rb     # noqa: E402
import readout_block2 as rb2    # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM, ARM = 'pinblock', 'pb'
MIN_PAIRS, PLACES = 5, 8192
REF = (-1.102, -0.698)
HOOK_RX = re.compile(r'vb pin: CreateBuffer hook in\b.*\bmode 1\b')
BAD_RX = re.compile(r'vb pin: (OFF for this session.*|CreateBuffer hook out.*|.*\brefused\b.*|.*the spread keeps its hook this session.*|the chain the CreateBuffer.*|.*held by another hook.*)')
PREP_RX = re.compile(r'vb pin: places prepared (INSIDE|outside) a mission load: (\d+) fast ones free for DCS, (\d+) slow ones parked \((\d+) made, ([\d.]+) ms')
LOAD_RX = re.compile(r'vb pin: load total: (\d+) billboard-size VBs \(720 B IMMUTABLE\), (\d+) pinned to a fast address, (\d+) fallback .*?; (\d+) not checked yet')
FLOWN_RX = re.compile(r'^(\S+ \S+) INFO\s+Dispatcher \(Main\): (loadMission Done|Stop\b)')
START_S = 2.0
USED_RX = re.compile(r'at most (\d+) of (\d+) prepared places used')
THREAD_RX = re.compile(r"vb pin: threads: places prepared on \d+, addresses last checked on \d+, DCS's render passes on \d+: same thread (\w+); (\d+) change")
OTHER_RX = re.compile(r'(\d+) other buffers of 513-768 B')
MISSION_RX = re.compile(r'^(\S+ \S+) INFO .*loadMission (?!Done)\S')


def use_lever():
    """vg_cpu of readout_vbgate with this flight's key values (in memory, this process only)."""
    rr.LEVERS['vg_cpu'] = dict(item=ITEM, section='D3D', key='TreesByLimit', on='3', off='0', ini='engine', default='3', verdict=True, cpu=False)     # the CPU share: amendment (3)
    vg.ON_RX = re.compile(r'trees by limit: on \(\[D3D\] TreesByLimit=3\)')


def load_begin(arm):
    """Local time of the first mission load in dcs.log (its stamps are UTC), or None."""
    for l in rb.lines(os.path.join(arm, 'dcs.log')):
        m = MISSION_RX.match(l)
        if m:
            return rb.naive(m.group(1).replace(' ', 'T') + '+00:00')
    return None


def missions(arm):
    """[(start, stop or None)] of the missions flown, local time, from dcs.log (UTC)."""
    out = []
    for l in rb.lines(os.path.join(arm, 'dcs.log')):
        m = FLOWN_RX.match(l)
        if not m:
            continue
        t = rb.naive(m.group(1).replace(' ', 'T') + '+00:00')
        if m.group(2) == 'Stop':
            if out and out[-1][1] is None:
                out[-1] = (out[-1][0], t)
        else:
            out.append((t, None))
    return out


def pin_rows(tl, load, flown=()):
    """-> (problems, notes, facts)."""
    bad, notes, f = [], [], {}
    if not any(HOOK_RX.search(l) for _, l in tl):
        bad.append('no "CreateBuffer hook in ... mode 1" line')
    b = [(t, l) for t, l in tl if BAD_RX.search(l)]
    if b:
        bad.append(f'{b[0][0]:%H:%M:%S} {b[0][1][b[0][1].find("vb pin:"):][:200]}')
    prep = [(t, PREP_RX.search(l), l) for t, l in tl if 'vb pin: places prepared' in l]
    prep = [x for x in prep if x[1]]
    f['placesBeforeLoad'] = None
    if not prep:
        bad.append('no "places prepared" line')
    else:
        t, m, _ = prep[0]
        f['places'] = int(m.group(2))
        if int(m.group(2)) < PLACES:
            bad.append(f'{m.group(2)} fast places prepared, {PLACES} wanted')
        st = [l for _, _, l in prep if 'stopped early' in l]
        if st:
            bad.append('places prepared: stopped early')
        s = (t - load).total_seconds() if load else None
        yes = m.group(1) == 'outside' and s is not None and s < 0
        f['placesBeforeLoad'] = None if s is None else yes
        first = next((x for x, l in tl if 'trees by limit: cost set ' in l), None)
        notes.append(f'places prepared before the load: {"yes" if yes else "not known (no loadMission in dcs.log)" if s is None else "no"}'
                     + (f' (line {abs(s):.1f} s {"before" if s < 0 else "after"} the load began; it can be up to 1 s late)' if s is not None else '')
                     + (f', {(first - t).total_seconds():.0f} s before the rule first saw a billboard buffer' if first and first > t else '')
                     + f'; the log line itself says {m.group(1)}, which is no proof; {m.group(2)} fast, {m.group(3)} slow, {m.group(5)} ms on the render thread; {len(prep)} preparation(s)')
    mid = [t for t, l in tl if 'vb pin: places prepared' in l and any(s + dt.timedelta(seconds=START_S) < t and (e is None or t < e) for s, e in flown)]
    f['preparedInMission'] = len(mid)
    if mid:
        bad.append(f'places prepared during a mission, {len(mid)} time(s), first at {mid[0]:%H:%M:%S}')
    notes.append(f'places prepared between mission start and stop: {len(mid) if flown else "not known (no mission start in dcs.log)"}')
    tot = [LOAD_RX.search(l) for _, l in tl if 'vb pin: load total:' in l]
    oth = [OTHER_RX.search(l) for _, l in tl if 'vb pin: load total:' in l]
    if not tot or not all(tot):
        bad.append(f'{len(tot)} load total line(s), {sum(1 for x in tot if x)} of them in the new form')
    tot = [x for x in tot if x]
    seen, fast, fall = (sum(int(x.group(k)) for x in tot) for k in (1, 2, 3))
    f.update(seen=seen, fast=fast, fallback=fall, others=sum(int(x.group(1)) for x in oth if x))
    left = seen - fast - fall
    last = int(tot[-1].group(4)) if tot else 0
    notes.append(f'billboard buffers on fast addresses: {fast} of {seen}, fallback {fall}, not checked at the end {max(left, 0)} ({len(tot)} load lines)')
    notes.append(f'places eaten by other buffers: at most {f["others"]} (other buffers of 513-768 B created; the module cannot count the places they took)')
    th = [(THREAD_RX.search(l), l) for _, l in tl if 'vb pin: threads:' in l]
    odd = [l for m, l in th if not m or m.group(1) != 'yes' or m.group(2) != '0']
    f['look'] = (odd[0][odd[0].find('vb pin:'):][:200] if odd else '' if th else 'no line on the thread of the address checks')
    notes.append('address checks on DCS\'s render thread: ' + (f'LOOK BEFORE THE RELEASE: {f["look"]}' if f['look'] else f'yes, in {len(th)} line(s), no change of thread'))
    used = [(int(m.group(1)), m.group(2)) for _, l in tl if 'vb pin: load total:' in l for m in [USED_RX.search(l)] if m]
    f['placesUsed'] = max(used)[0] if used else None
    notes.append(f'prepared places used: at most {max(used)[0]} of {max(used)[1]}' if used else 'prepared places used: not in the log')
    short = [(t, l) for t, l in tl if 'vb pin: this load starts short of places' in l]     # a warning, no failure: the load lines decide
    f['shortLoads'] = len(short)
    if short:
        notes.append(f'{len(short)} load(s) started short of places, first {short[0][0]:%H:%M:%S}: {short[0][1][short[0][1].find("this load"):][:160]}')
    if tot and not seen:
        bad.append('no billboard buffer was created')
    if fall:
        bad.append(f'{fall} billboard buffer(s) on a slow or unknown address')
    if left > last:
        bad.append(f'{left} billboard buffer(s) never checked (the last line says {last})')
    return bad, notes, f


def gain(st):
    if st['n'] < MIN_PAIRS:
        return 'NOT RESOLVED (too few pairs)'
    if st['dn'] is not None and st['dn'] > 0:
        return 'KILL'
    if st['up'] is not None and st['up'] < 0:
        return 'GO'
    return 'PASS (non-inferior)' if st['up'] is not None and st['up'] < vg.NI_MARGIN_MS else 'NOT RESOLVED'


def early_check(argv):
    import early
    a = early.args(argv)
    if a.item != ITEM or a.arm_name != ARM:
        return early.finish([f'arm {a.item}/{a.arm_name} is not {ITEM}/{ARM}'], [])
    use_lever()
    return vg.early_check(['--early', '--arm', a.arm, '--item', vg.ITEM, '--arm-name', 'vg_cpu'] + (['--min-fps', str(a.min_fps)] if a.min_fps else []))


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--heavy-mission', default='heavy_germany_f4.miz')
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--judder', default='')
    ap.add_argument('--substitute', default='')
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    a = ap.parse_args(argv)
    a.out = os.path.join(a.run, f'readout-{ITEM}.md')
    use_lever()
    c = rb2.Ctx2(a)
    notes, facts, st, arm, look = [], {}, None, None, ''
    try:
        arm = (c.newest(ITEM, ARM) or [None])[0]
        if not arm:
            st = f'NO DATA ({ARM} not flown)'
        else:
            tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
            bad, pn, facts = pin_rows(tl, load_begin(arm), missions(arm))
            notes += ['PIN: ' + x for x in pn]
            errs = rb.arm_errors([arm])
            s0, s, r, inval, ne, no = vg.judge_arm(c, arm, 'vg_cpu', notes)
            facts.update(hookOut=ne, onBlocks=no)
            notes.insert(len(pn), f'PIN: spread hook out for the whole measured window in {ne} of {no} clean ON blocks')
            notes += [f'INVALID: {x}' for x in inval]
            kx, kn, ke, ku = rr.exit_kill(c, arm, 'vg_cpu')
            notes += [f'exit: {x}' for x in kn]
            sh, sn = rr.cpu_share(tl, rr.aa_spans(arm))
            facts['cpuShare'] = sh
            notes.append(f'CPU share of the A/A {rr.f3(sh, 2, False)} of {sn} s (under {rr.CPU_SHARE_MIN:.2f} a missing gain is no answer)')
            st = s0 or gain(s)
            if not s0 and st.startswith('PASS') and (sh is None or sh < rr.CPU_SHARE_MIN or ne < MIN_PAIRS):
                st = f'NOT RESOLVED (gain not readable: CPU share {rr.f3(sh, 2, False)}, rule engaged in {ne} of {no} ON blocks)'
            facts['gain'] = st
            notes.append(f'the old pin, another PC state: -0.900 ms [{REF[0]}, {REF[1]}] on 2026-12-14 with Tobii GameHub running; the sizes are not compared')
            if facts.get('look') and not bad:
                look = f' (LOOK: {facts["look"]})'
            if bad:
                st = 'FAIL (pin: ' + '; '.join(bad) + ')'
            if kx:
                st = 'KILL'
                notes.append(f'KILL: {kx}')
            elif st.startswith(('GO', 'PASS')):
                why = (f'exit rule failed ({ke[:80]})' if ke else '; '.join(ku) if ku else '') or v33.unproven(arm, a.run, a.dcs_logs, a.heavy_mission)
                if why:
                    notes.append(f'start or exit not proven ({why}): the statistics alone said {st}')
                    st = 'NOT RESOLVED (start or exit not proven)'
            if errs and not bad:
                st = rb.aborted_status(st, errs, notes)
            st += look
    except Exception as e:      # odd data must still give a file
        st = 'ERROR'
        notes.append(f'{type(e).__name__}: {e}')
    if arm:
        notes.append(rb.arm_info(arm) + ' (whole arm)')
    md = [f'# Read-out {ITEM}: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_pinblock.py (criteria pre-registered in its docstring).', '',
          f'**Verdict: {st}**', '', f'Arm folder: {os.path.basename(arm) if arm else "none"}', ''] + [f'- {n}' for n in notes if n] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': st, 'pin': facts, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh)
    for n in notes:
        if n.startswith(('PIN', 'frame interval', 'render thread', 'CPU share', 'the old pin')):
            print('REPORT ' + n)
    print(f'VERDICT {ITEM}: {st}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
