r"""What leaving out the proven empty terrain items saves, net ([RtMeasure] EmptyItemsSkip, a measurement; nothing a pilot could switch on). Rules written 2026-12-16, sharpened
2026-12-17 after a review, both before any flight of it, and the same as in native/dcsqvcull/notes/empty-items.md, "The saving, measured". One start, heavy Germany, parked, HoldPose, frame generation and DLSS 5 off.

  legs     `empties parked on|off`: 4 recordings of every culling chain, from which the rig's watchdog makes the list of proven places (EmptyItemsCount.exe --list).
           `skip on|off`: the module's check, 4 blocks without (noise), 8 x (with, without, without, with) of 4 s each, the check again. `empties after on|off`: 4 more recordings.
  value    per quad: the mean of its two blocks without, minus the mean of its two blocks with. A block without: ms a frame inside DCS's terrain render calls. With: the same clock, which then holds the
           guard, the lookup, the texture requests made by hand and the late last call, plus the time of the hooks that test camera and blocks (more than a product would need). So it is net.
  bound    one-sided 95 % from the 8 quads (t, 7 degrees of freedom).
  verdict  lower bound 0.5 ms or more: GO. Upper bound under 0.5 ms: CLOSED. Else OPEN. The line is the one of the count, not moved. One start is the answer; it is not flown again for a better one.
  KILL     one difference in a check (a command, binding, constant, pixel, depth, stencil, or the state at a call's end), a count other than 0 or another bucket read back under an item left out, a
           failed read, or one draw called empty by the list that draws in the recordings after it. Comes before everything else.
           Not so when the guard saw DCS rewrite a block or a table since the list was made: the recordings after it do not know of the rewrite, the module does, and left nothing out there unless the proof's own test covered the new content. Then a draw
           called empty is INVALID, not KILL. The same (decided 2026-12-17, before any flight) when the guard lost sight of the writes, from the list to the end of the recordings after it, also between
           the measurement and those recordings: it counts as a rewrite. What the module itself found while it measured stays KILL.
  INVALID  the control differs (each terrain call of a frame made twice as DCS does it, before the first check); a check not through in both places (4 rounds of every terrain call of a frame, half of the calls or more compared; among them in each place calls of the 4 G-buffer views, told apart by their
           depth target, and of the cascades c0 to c3), an end for a cause from outside (mission event, StreamDedupe, a target
           that cannot be compared), fewer than 36 blocks or 30 frames in one, more than 0.02 calls a frame of difference between blocks with and without in the passes that are judged (G-buffer, cascades, flat shadow; DCS's other passes come
           and go by themselves), fewer than 100 read-backs or more than 1 in 100 of them lost, DCS not in front,
           recordings after it that do not hold each of the 8 chains that draw (4 recordings each, 3 or more of them the list may be used for; 3 since 03:55 on 2026-12-17, before any flight, one until then), one that cannot be read, or one whose own proof does not call
           every place of the list empty, or that have another bucket at a place of the list; blocks with items left out in which the module saw not 9 chain starts a frame in the mean (0.02 either side): then it missed one
           and the items of a chain were judged by the one before; an end without a reason in the log. The first look asks the same of the recordings the list is made from. Also when fewer than 2,191 items a frame were left out (9 in 10 of the 2,435 that the list of 20261216-2201 holds) and it is no GO: then the lever did not act.
  added    2026-12-17, after the second review, before any flight: the control, rewrites seen by the guard, other buckets, chain starts, an end without a reason; items left out is now a mean, without the
           late last calls that are made after all.
           2026-12-17, after round 20261217-0523 (KILL: another state at the end of a call): the fault in the module is mended (the last item left out is no longer drawn behind items of classes the hook does not
           see), the items of the cascades can be left out as well, what differs at the end is named. KILL and INVALID end with exit 1. One rule added, before any further flight: INVALID when a check saw no
           item left out in one of the cascades c0 to c3 (in that round none was) or in the flat shadow, and when in a block an item of another class was drawn right behind one left out (cut=: it may have
           kept another state than in DCS; in a check that is equal it is only shown). No limit changed.
           The second look ends the start for these as well, and for fewer than 700 items left out a frame: with those the line cannot be reached.
           2026-12-17, after round 20261217-1316 (INVALID, no block measured) and before the next flight. The verdict is the measured time against the 0.5 ms above, which is not moved. Step 0's line of 2,344
           provable items was missed by that round (at best 2,341) and stays on record as missed; nothing here is judged by it. Added: INVALID when a check saw fewer than the 4 flat calls of a frame, or
           found no item to leave out in one of them or in one of the 4 G-buffer views; the module leaves nothing out in a call it has not compared. The control may take 15 s and a whole check 45 s, past that the module ends the start (INVALID). The second look ends the start for a refused
           chain only when the last two blocks with items left out both lack it: a block DCS rewrites is unknown for about a second, until the module has judged its new content.
           2026-12-21, READER FIX after round 20261221-1400 (INVALID by the watchdog at block 11 of 36; labelled, post hoc for that round): the second look no longer ends
           the start for a refused chain. That stop was a wrong guard: chains left aside leave fewer items out, which can only make the measured gain smaller. It is a
           REPORT line of the second look now. No other limit changed.
  limits   9 chains: all 80 recordings of round 20261216-2201 stand in frames of 9.
           0.02 calls: in the scope flights 20261216-1251 and -1112 (same scene, parked, 35 windows of 10 s) the judged passes had 16.00 calls a frame, 0.02 at most beside it, and the other
           passes 14.8 to 18.1; two sides of 64 s each must lie closer than two such windows. 8 chains: 0 to 3 and 5 to 8 of round 20261216-2201, chain 4 (flat shadow) draws nothing.
  shown    the frame interval with and without: reported, not judged (the scene is not limited by the render thread throughout).
  pairs    needed: the scope flight 20261216-1251 has a spread of 0.021 ms between quads of 11 s windows of the same items (readout of 2026-12-16). With that 3 quads (6 pairs) give a bound of 0.04 ms; 8 quads
           (16 pairs) hold 0.1 ms up to a spread of 0.15 ms.

  py -3 -I readout_emptyskip.py --run <round> --count <folder with the recordings> --counter <EmptyItemsCount.exe>
  py -3 -I readout_emptyskip.py --early --arm <run>\\early --item emptyskip --plan <folder with the recordings>      first look: makes the list; second: the module runs and is not ended
"""
import argparse
import json
import os
import re
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import early    # noqa: E402
import readout_block1 as rb    # noqa: E402
import readout_emptyitems as ei    # noqa: E402
import readout_scope as rs     # noqa: E402

LINE_MS, T7, QUADS, NOISE = 0.5, 1.8946, 8, 4
BLOCKS = NOISE + 4 * QUADS
FLOOR = 700  # items a frame left out: with fewer the line cannot be reached, 0.5 ms / 0.72 us, DCS's whole time for such an item in round 20261216-2201
ROUNDS, MIN_FRAMES, MIN_COPIES, MIN_ITEMS = 4, 30, 100, 2191
CALLS, VIEWS, CASCADES, FLATS = 0.02, 4, ('c0', 'c1', 'c2', 'c3'), 4
WHYS = ('ok', 'no input', 'layout', 'zoom', 'origin', 'cell', 'block', 'written', 'tables', 'producer')      # empty_item_list.h kWhyNames
STARTS = 9                                                               # culling chains a frame, the one that draws nothing included
USABLE = 3                                                               # ... recordings of each chain after it that the list may be used for
CHAINS, RECORDINGS = (0, 1, 2, 3, 5, 6, 7, 8), 4                         # the chains of a frame that draw, and what the starter asks for of each
LIST, COUNTER = 'proof.eil', 'counter.txt'                               # in the recording folder; the starter writes the second
SAY = 'empty items skip: '
OUTSIDE = ('a mission event', 'StreamDedupe is off', 'the proof does not stand', 'the check cannot judge', 'the check could not', 'the check compared nothing', 'the check took too long', 'a module is missing', 'a vtable slot')
MARK = re.compile(r'^(empties parked|skip|empties after) (on|off)$')


def with_items(i):
    return i >= NOISE and (i - NOISE) % 4 in (0, 3)


def legs(marks):
    out = {}
    for t, l in marks:
        m = MARK.match(l)
        if m:
            out.setdefault(m.group(1), {})[m.group(2)] = t
    return {k: (v['on'], v['off']) for k, v in out.items() if len(v) == 2 and v['on'] < v['off']}


def sessions(folder):
    return sorted(d for d in (os.listdir(folder) if os.path.isdir(folder) else []) if re.fullmatch(r'\d{8}_\d{6}', d))


def tool(counter, session, mode, path):
    """The counter's one line, or why there is none."""
    r = subprocess.run([counter, session, mode, path], capture_output=True, text=True, timeout=100)
    try:
        return json.loads(r.stdout.strip().splitlines()[-1])
    except (IndexError, ValueError):
        return {'why': f'the counter ended with {r.returncode}: {r.stderr.strip()[:150]}'}


def short_of(c):
    """What recordings (a line of the counter) lack to stand for the whole frame."""
    per, out = c.get('per') or {}, []
    few = [k for k in CHAINS if int(per.get(str(k), 0)) < RECORDINGS]
    if few:
        out.append(f'fewer than {RECORDINGS} recordings of chain {", ".join(map(str, few))}')
    if int(c.get('bad') or 0):
        out.append(f'{c["bad"]} recordings that cannot be read')
    return out


def parse(tl):
    """The module's lines: {on, off, checks, done, killed, blocks, end}. Only those behind the last start of it."""
    r = dict(on=None, no='', checks=[], done=[], killed='', blocks={}, end=None, guard='')
    for t, l in tl:
        m = re.search(r'empty items count: on, .* rewritten_before=(\d+)', l)
        if m:
            r['before'] = int(m.group(1))                                    # the recordings after it begin: what DCS had rewritten until then
            r.pop('tail', None)
        m = re.search(r'empty items count: off(?:, rewritten=(\d+) ended=(\d))?', l)
        if m and m.group(1) and 'before' in r:
            r['ended'] = m.group(2) != '0'                                   # the watch broke off on the way: a write may have been missed
            r['tail'] = int(m.group(1))                                      # ... and from there to their end
        if SAY not in l:
            continue
        s = l.split(SAY, 1)[1].strip()
        if s.startswith('on, measure only'):
            r = dict(on=t, no='', checks=[], done=[], killed='', blocks={}, end=None, guard='', say=s)
        elif s.startswith('not started'):
            r['no'] = s
        elif s.startswith('KILLED: '):
            r['killed'] = r['killed'] or s[8:]
        elif s.startswith('check done'):
            r['done'].append(rs.fields(s))
        elif s.startswith('control '):
            r['control'] = r.get('control', 0) + ('not made' not in s)
        elif s.startswith('check '):
            r['checks'].append(dict(rs.fields(s), made='not made' not in s))
        elif s.startswith('block '):
            f = rs.fields(s)
            r['blocks'][int(f['i'])] = f
        elif s.startswith('guard: '):
            r['guard'] = s
        elif s.startswith('end '):
            r['end'] = rs.fields(s)
    return r


def rewritten(p):
    """Blocks and tables DCS wrote to since the recordings of the list began, by the guard's last line and the two lines of the recordings after it."""
    g = rs.fields(p['guard']) if p['guard'] else {}
    return max(int(g.get('block_writes', 0)) + int(g.get('table_writes', 0)), p.get('before', 0)) + p.get('tail', 0)


def no_judge(p):
    """Why a wrong draw in the recordings after it says nothing about the list, or ''."""
    n = rewritten(p)
    if n:
        return f'DCS rewrote {n} blocks or tables in between'
    if p.get('ended'):
        return 'the write watch ended during them'
    return '' if 'tail' in p else 'the log does not say whether DCS rewrote a block until their end'


def few_flats(made):
    """The flat shadow's calls among those made (a call is known by its pass, shading and number): why they are too few, or ''. Only those with an item left out count."""
    n = len({c['call'] for c in made if c['pass'] == 'flat' and int(c['left_out'])})
    return f'{n} flat shadow calls of {FLATS} with an item left out' if n < FLATS else ''


def differs(p, after):
    """Why this is a KILL, or ''."""
    for c in p['checks']:
        if c['made'] and any(int(c[k]) for k in ('diff', 'order', 'rows_other', 'end_fixed')):
            return f'the check found a difference: call {c["call"]}, diff {c["diff"]}, order {c["order"]}, rows {c["rows_other"]}, end {c["end_fixed"]} ({c.get("end", "not named")}), first {c["first"]}'
    if p['killed'] and not p['killed'].startswith(OUTSIDE):
        return p['killed']
    if int(after.get('wrong') or 0) and not no_judge(p):
        return f'{after["wrong"]} draws of the recordings after it were called empty and were not'
    return ''


def unfit(p, after):
    """Why the start says nothing."""
    out = []
    if not p['on']:
        return ['the module did not start' + (f': {p["no"]}' if p['no'] else '')]
    if p['killed']:
        out.append(f'ended: {p["killed"]}')
    elif p['end'] and int(p['end'].get('killed', 0)):
        out.append('ended, and the log has no reason')
    if int(after.get('wrong') or 0) and no_judge(p):
        out.append(f'{after["wrong"]} draws of the recordings after it were called empty and were not, but {no_judge(p)}: the recordings cannot judge')
    calls = max([int(d['calls']) for d in p['done']] or [1])
    if 2 * p.get('control', 0) < calls:
        out.append(f"no control: {p.get('control', 0)} of DCS's {calls} calls were made twice")
    phases = {int(d['phase']): d for d in p['done']}
    for ph, name in ((1, 'before'), (5, 'after')):
        d = phases.get(ph)
        if not d:
            out.append(f'the check {name} the blocks is not through')
            continue
        want = int(d['calls']) * int(d['rounds'])
        made = [c for c in p['checks'] if int(c['phase']) == ph and c['made'] and not int(c['blind']) and not int(c['targets_blind'])]
        if int(d['rounds']) != ROUNDS or 2 * len(made) < want or not sum(int(c['left_out']) for c in made) or not sum(int(c['both']) for c in made):
            out.append(f'the check {name} the blocks compared {len(made)} of {want} calls')
        views = {c['depth'] for c in made if c['pass'] == 'gbuffer' and int(c['left_out'])}
        miss = [x for x in CASCADES if x not in {c['pass'] for c in made}]
        if not any(c['pass'] == 'flat' for c in made):
            miss.append('flat')
        idle = [x for x in CASCADES + ('flat',) if x not in miss and not sum(int(c['left_out']) for c in made if c['pass'] == x)]
        if idle:
            out.append(f'the check {name} the blocks saw no item left out in {", ".join(idle)}')
        if few_flats(made) and 'flat' not in miss:
            out.append(f'the check {name} the blocks compared {few_flats(made)}')
        if len(views) < VIEWS or miss:
            out.append(f'the check {name} the blocks compared {len(views)} G-buffer views of {VIEWS} with an item left out' + (f' and no call of {", ".join(miss)}' if miss else ''))
    b = p['blocks']
    if sorted(b) != list(range(BLOCKS)) or any(int(b[i]['on']) != with_items(i) for i in b):
        out.append(f'{len(b)} blocks of {BLOCKS}')
        return out
    cut = [i for i in b if with_items(i) and float(b[i].get('cut') or 0)]
    if cut:
        out.append(f'blocks in which an item of another class was drawn right behind one left out: {cut}')
    starts = {i: sum(int(n) for n in b[i]['chains'].split('/')) / max(1, int(b[i]['frames'])) for i in b if with_items(i)}
    if abs(statistics.mean(starts.values()) - STARTS) > CALLS + 1e-9:
        out.append(f'not {STARTS} chain starts a frame: {statistics.mean(starts.values()):.3f}')
    few = [i for i in b if int(b[i]['frames']) < MIN_FRAMES]
    if few:
        out.append(f'blocks with fewer than {MIN_FRAMES} frames: {few}')
    calls = [statistics.mean(float(b[i]['judged']) for i in b if i >= NOISE and with_items(i) == w) for w in (True, False)]
    if not calls[1] or abs(calls[0] - calls[1]) > CALLS + 1e-9:
        out.append(f'{calls[0]:.3f} terrain calls a frame of the judged passes with, {calls[1]:.3f} without')
    if not p['end'] or int(p['end']['copies']) < MIN_COPIES:
        out.append(f'{p["end"]["copies"] if p["end"] else "no"} read-backs, {MIN_COPIES} wanted')
    elif 99 * (int(p['end']['lost']) + int(p['end']['not_copied'])) > int(p['end']['copies']):
        out.append(f'{p["end"]["lost"]} read-backs lost and {p["end"]["not_copied"]} not made, of {p["end"]["copies"]}')
    if after.get('why') or not after.get('draws'):
        out.append(f'the recordings after it were not checked: {after.get("why") or "none"}')
    else:
        miss = short_of(after)
        none = [k for k in CHAINS if int((after.get('usable') or {}).get(str(k), 0)) < USABLE]
        if none and not miss:
            miss.append(f'fewer than {USABLE} the list may be used for of chain {", ".join(map(str, none))}')
        if int(after.get('unproven') or 0):
            miss.append(f'{after["unproven"]} draws the list calls empty that their own proof does not')
        if int(after.get('other_bucket') or 0):
            miss.append(f'{after["other_bucket"]} draws with another bucket than the list has at their place')
        if miss:
            out.append('the recordings after it: ' + '; '.join(miss))
    return out


def value(b):
    """[ms saved, net] a quad."""
    ms = {i: float(x['loop_ms']) + (float(x['watch_ms']) if with_items(i) else 0.0) for i, x in b.items()}
    out = []
    for q in range(QUADS):
        a = NOISE + 4 * q
        out.append((ms[a + 1] + ms[a + 2]) / 2 - (ms[a] + ms[a + 3]) / 2)
    return out


def verdict(p, after, faults=()):
    """(word, why)."""
    why = differs(p, after)
    if why:
        return 'KILL', why
    out = list(faults) + unfit(p, after)
    if out:
        return 'INVALID', '; '.join(out)
    b, d = p['blocks'], value(p['blocks'])
    m, half = statistics.mean(d), T7 * statistics.stdev(d) / QUADS ** 0.5
    left = statistics.mean(float(b[i]['left_out']) for i in b if with_items(i))
    say = f'{m:+.3f} ms a frame net ({m - half:+.3f} to {m + half:+.3f}, 95 % to each side), {left:.0f} items left out'
    if m - half >= LINE_MS:
        return 'GO', say
    if left < MIN_ITEMS:
        return 'INVALID', f'{say}: {MIN_ITEMS} wanted, the lever did not act'
    return ('CLOSED' if m + half < LINE_MS else 'OPEN'), say


def stopped(arm):
    """Why the watchdog's second look ended the start, or ''. The rig then closes DCS, which the module logs as a mission event."""
    f = os.path.join(arm, 'early', 'early-out.txt')
    s = open(f, encoding='utf-8', errors='replace').read() if os.path.isfile(f) else ''
    m = re.search(r'EARLY ABORT: (.*)', s)
    return m.group(1).strip() if m else ''


def counted(p):
    """What the first check says of the items left out: notes."""
    ls = [c for c in p['checks'] if int(c['phase']) == 1]
    made = {int(c['call']): c for c in ls if c['made']}
    if not made:
        return []
    out = ['first check, call by call: ' + ', '.join(f'{i} {c["pass"]} {c["left_out"]} left out, cut {c["cut"]}, refused {c["refused"]}' for i, c in sorted(made.items()) if int(c['left_out']))]
    miss = [f'{c["call"]} {c["pass"]}' for c in ls if not c['made']]
    return out + ([f'not made, the list could not be used: call {", ".join(miss)}'] if miss else [])


def judge(run, folder, counter):
    r = dict(notes=[], verdict='NO DATA: no start with this module')
    for arm, ls in rs.arms_with(run, SAY)[:1]:
        p = parse(rb.timed(arm, ls))
        lg, ses, after = legs(rb.marks(arm)), sessions(folder), {}
        for s in ses[1:]:
            c = tool(counter, os.path.join(folder, s), '--check', os.path.join(folder, LIST)) if counter else json.load(open(os.path.join(folder, s + '.check.json'), encoding='utf-8'))
            r['notes'].append(f'{s} against the list: {json.dumps(c)}')
            was, after = after, {'why': after.get('why') or c.get('why', '')}
            after.update({k: int(was.get(k) or 0) + int(c.get(k) or 0) for k in ('wrong', 'draws', 'unproven', 'bad', 'other_bucket')})
            after.update({k: {str(n): int((was.get(k) or {}).get(str(n), 0)) + int((c.get(k) or {}).get(str(n), 0)) for n in CHAINS} for k in ('per', 'usable')})
        bad, ex = rs.broken(arm, run, ls)
        r['notes'].append(f'{os.path.basename(arm)}, exit {ex}')
        kill = differs(p, after)
        if bad and not kill:
            r['verdict'] = 'INVALID: ' + bad[0]
            return r
        faults = [f'no leg `{k}`' for k in ('empties parked', 'skip', 'empties after') if k not in lg]
        if 'skip' in lg:
            off = rb.dcs_not_front(arm, *lg['skip'])
            if off:
                faults.append(off)
        by = stopped(arm)
        if by and not kill:
            faults.insert(0, f'the second look ended the start: {by}')
        r['verdict'] = '%s: %s' % verdict(p, after, faults)
        if by and not kill:                                                  # said last: what the module logged decides, not these words
            r['verdict'] = r['verdict'].replace('ended: a mission event', 'DCS was closed for that (logged as "a mission event")')
        r['notes'] += counted(p)
        b = p['blocks']
        if sorted(b) == list(range(BLOCKS)):
            r['quads'] = [round(x, 4) for x in value(b)]

            def mean(key, w, first=NOISE):
                return statistics.mean(float(b[i][key]) for i in b if i >= first and with_items(i) == w)
            r['seen'] = {'loop without': mean('loop_ms', False), 'loop with': mean('loop_ms', True), 'hooks with': mean('watch_ms', True), 'interval without': mean('interval_ms', False),
                         'interval with': mean('interval_ms', True), 'noise blocks': [float(b[i]['loop_ms']) for i in range(NOISE)]}
            r['with'] = {k: b[NOISE][k] for k in ('calls', 'judged', 'writes', 'items', 'left_out', 'late', 'other', 'cut', 'reqs', 'missed', 'unchecked', 'refused', 'chains')}
            r['seen'].update({f'{k} calls {w}': mean(k, w == 'with') for k in ('calls', 'judged') for w in ('without', 'with')})
        if p['guard']:
            r['notes'].append(p['guard'])
        r['notes'].append('not compared by the check: vertex strides and offsets, targets, viewports and scissors at a call\'s end; the first mip chain DCS makes for a texture it is first asked for')
        r['notes'].append(f'control: {p.get("control", 0)} of DCS\'s own calls made twice')
        r['notes'].append(f'{len(p["checks"])} check lines, {sum(int(c.get("tokens", 0)) for c in p["checks"])} commands and {sum(int(c.get("cbytes", 0)) for c in p["checks"])} bytes of constants compared, '
                          f'slots other at a call\'s end (counted only): {sum(int(c.get("end_slots", 0)) for c in p["checks"])}')
    return r


def watch_says(arm):
    """What the module said last about its watch over DCS's writes, or ''."""
    out = ''
    for l in rb.lines(rb.qvlog(arm)):
        m = re.search(r'empty items count: (the write watch .*|recorded without the write watch.*)', l)
        out = m.group(1).strip() if m else out
    return out


def early_check(arm, folder):
    """First look, parked: the recordings are whole and the list is made. Second, behind the first check: the module runs and has not ended itself."""
    if any(l == 'skip on' for _, l in rb.marks(arm)):
        probs, info = early.common(arm, None, module=True, need_marks=False)
        p = parse(rb.timed(arm, rb.lines(rb.qvlog(arm))))
        if not p['on']:
            probs.append('the module did not start' + (f': {p["no"]}' if p['no'] else ''))
        elif p['killed']:
            probs.append(f'it ended itself: {p["killed"]}')
        elif 1 not in {int(d['phase']) for d in p['done']}:
            probs.append('the first check is not through')
        on = [x for i, x in p['blocks'].items() if with_items(i)]
        chains_note = ''
        if len(on) > 1:                                                      # the last two: a block DCS rewrites is judged within a second
            # READER FIX 2026-12-21, after round 20261221-1400 (labelled; no rule limit changed): this was a stop, a wrong guard. Chains the
            # module refuses only leave fewer items out, which can only make the measured gain smaller, never larger; it is a report line now.
            n, f = max((([int(x) for x in b['chains'].split('/')], max(1, int(b['frames']))) for b in on[-2:]), key=lambda x: x[0][0] / x[1])
            if n[0] / f < len(CHAINS) - CALLS:
                why = ', '.join(f'{w} {x / f:.2f}' for w, x in zip(WHYS, n) if x and w != 'ok')
                chains_note = f'REPORT: the proof holds for {n[0] / f:.2f} of {len(CHAINS)} chains a frame; refused: {why} (fewer items left out: the gain measured can only be smaller)'
        if not probs and on and float(on[0]['left_out']) < MIN_ITEMS and int(on[0]['missed']) >= int(on[0]['frames']):      # every frame: not a dispatch the hook lost now and then
            probs.append(f'{on[0]["left_out"]} items left out a frame, {MIN_ITEMS} wanted: {on[0]["missed"]} calls in {on[0]["frames"]} frames refused for a chain or producer not seen')
        cut = [i for i, x in p['blocks'].items() if with_items(i) and float(x.get('cut') or 0)]
        if cut:
            probs.append(f'blocks in which an item of another class was drawn right behind one left out: {cut}')
        first = [c for c in p['checks'] if int(c['phase']) == 1 and c['made']]
        idle = [x for x in CASCADES + ('flat',) if not sum(int(c['left_out']) for c in first if c['pass'] == x)]
        if not probs and idle:
            probs.append(f'the first check saw no item left out in {", ".join(idle)}')
        if not probs and few_flats(first):
            probs.append(f'the first check compared {few_flats(first)}')
        views = {c['depth'] for c in first if c['pass'] == 'gbuffer' and int(c['left_out'])}
        if not probs and len(views) < VIEWS:
            probs.append(f'the first check compared {len(views)} G-buffer views of {VIEWS} with an item left out')
        if not probs and on and float(on[0]['left_out']) < FLOOR:  # fewer than wanted may still be a GO, fewer than this cannot
            probs.append(f'{on[0]["left_out"]} items left out a frame, {FLOOR} needed for the line at all; calls refused for a chain or producer not seen: {on[0]["missed"]} in {on[0]["frames"]} frames')
        return probs, info + [f'{len(p["blocks"])} blocks, {len(on)} with items left out, {sum(int(x["missed"]) for x in on)} calls refused there for a chain or producer not seen'] + ([chains_note] if chains_note else [])
    probs, info = ei.early_check(arm, folder)
    ses, says = sessions(folder), watch_says(arm)
    if not says.startswith('the write watch stands'):
        probs.insert(0, f'the guard refuses: {says or "it has not seen every table yet"}')
    info.append(says)
    if not probs:
        with open(os.path.join(folder, COUNTER), encoding='utf-8-sig') as fh:
            counter = fh.read().strip()
        part, whole = os.path.join(folder, LIST + '.part'), os.path.join(folder, LIST)
        c = tool(counter, os.path.join(folder, ses[0]), '--list', part)
        if c.get('why') or not int(c.get('proven') or 0):
            probs.append(f'no list: {c.get("why") or "nothing proven"}')
        elif not int(c.get('watch') or 0):
            probs.append('no list: recorded without the write watch')
        elif short_of(c):
            probs.append('no list: ' + '; '.join(short_of(c)))
        else:
            os.replace(part, whole)
            info.append(f'{c["proven"]} of {c["places"]} places proven, {c["cams"]} cameras')
    return probs, info


def guarded(argv, a):
    """Without a list nothing can be measured: an error ends this start, unlike other readers' looks."""
    try:
        return early.finish(*early_check(a.arm, a.plan))
    except Exception as x:
        return early.finish([f'the look failed: {type(x).__name__}: {x}'], [])


def main(argv=None):
    ap = argparse.ArgumentParser()
    for n in ('--run', '--count', '--counter', '--arm', '--plan'):
        ap.add_argument(n, default='')
    ap.add_argument('--early', action='store_true')
    a, _ = ap.parse_known_args(argv)
    if a.early:
        return guarded(argv, a)
    if not a.run:
        ap.error('--run')
    r = judge(a.run, a.count, a.counter)
    with open(os.path.join(a.run, 'readout-emptyskip.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    for k, v in r.get('seen', {}).items():
        print(f'SEEN {k:<20} {v if isinstance(v, list) else round(v, 3)}{"" if "calls" in k else " ms"} a frame')
    if r.get('with'):
        print(f'A BLOCK WITH {r["with"]} (refused: place/idle/number/shader/texture/swap/behind; chains: ok/no input/layout/zoom/origin/cell/block/written/tables/producer)')
        print(f'QUADS {r["quads"]}')
    for n in r['notes']:
        print('NOTE ' + n)
    print('VERDICT ' + r['verdict'])
    return 1 if r['verdict'].startswith(('KILL', 'INVALID')) else 0


if __name__ == '__main__':
    sys.exit(main())
