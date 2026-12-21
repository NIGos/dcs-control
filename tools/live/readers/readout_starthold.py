r"""readout_starthold.py: OFXR 0238, `[ofxr] start_hold_us` 0 / 8000 at fixed 2X on the F-4E ramp, alone and then with busy_wait_us 2000.

  py -3 -I readout_starthold.py --run <round> [--dcs-logs <folder>]
  py -3 -I readout_starthold.py --check <OFXR flight log of 20261216-1055> <the one of 20261216-1239>     (before the flight, below)
  py -3 -I readout_starthold.py --early --arm <run>\early --item starthold     (the rig's watchdog step, twice in the start)

--run writes <round>\readout-starthold.md / .json, exit 0 for any verdict, 2 on bad arguments. --check writes
starthold\check-<sha16 of this file>.json beside this file, exit 0 PASS, 1 FAIL: fly-r12-starthold.ps1 does not fly without a PASS of
the very reader that will judge. Everything is read from OFXR's flight log; the blocks lie between its live_settings 238 records.

PRE-REGISTERED (written 2026-12-16, before any flight of this item; amendments only as dated paragraphs written before the flight
they apply to).

The question. A busy pair costs two synthetic images and a hold of 24-35 ms; the wait for it (busy_wait_us) took 70 % of the refusals
away and made the real images 2.9 ms older (flight 20261216-1239, KILL). DCS waits about 15 ms in its frame for its own threads: held
back at xrWaitFrame it reads the head's position later, and the time comes out of that waiting. Does the hold alone make the image
younger (part A), and do both together refuse fewer pairs without an older image (part B)?

The start 'sh' (fly-r12-starthold.ps1): F-4E ramp, the pilot profile with DLSS 5, the frame generation key pressed once from Auto (2X),
the head not held by the rig (a held pose would hide which xrLocateViews a frame used). In order: 20 s at 2X, a try of the hold for
8 s, the gate; part A: 8 blocks of 20 s, the hold 1 0 0 1 0 1 1 0 (1 = 8000 us, busy_wait_us 0 throughout); its check; part B: 16
blocks, the same order twice, 1 = hold 8000 and busy wait 2000, 0 = 0 and 0. The first 4 s of a block are left out (the display time
DCS is told does not move with the hold, so its world steps once by the hold's length where the key changes). Pairs: blocks 1-2, 3-4, ...

Per block:
  pose       mean time from the xrLocateViews call whose pose the frame was rendered with to the refresh its real image is due at, ms
             (the slot the presenter took it for; what the compositor did with it is not in the log). One way for a whole part: the
             one call that returned the submitted orientation when at least 90 % of all frames of each of its blocks have exactly one;
             else, for every frame of the part, the newest call for the frame's display time
  refused    frames refused as busy (generation_prepare 19), per second
  period     mean time between the application's xrEndFrame entries, ms
  late       share of the real images handed over without an error more than two refreshes after the one before, %
  reported, not judged: latency (xrWaitFrame's return to the image: the hold shortens it by itself), holds (xrEndFrame held over
  20 ms, per second), unpaired, repeats (per second), held (mean xrEndFrame time, ms), heldstart (share of the frames held, %), read
  (xrWaitFrame's return to the pose's call, ms), calls (xrLocateViews calls for the frame's display time), missing (frames without a pose, %),
  kept (pairs the busy wait saved, per second)
Differences are key 1 - key 0 by pair; bounds are one-sided 95 % (t with n-1 degrees of freedom), 97.5 % where harm is looked for.

THE GATE (watchdog after the try, about 4 minutes into the start). It ends when a later block could not count. Asked of the 16 s before
the try and of the try without its first second, each by itself: frames at fixed 2X; a pose, joined to its image, for 90 % of the frames.
Of the try: at least 40 % of the frames held, none back before its 8 ms. Before it: no frame held, and at least 0.5 refused frames a
second (1055 and 1239 with the key at 0: never under 0.73 in any 15 s). The busy wait not switched on.
PART A'S CHECK (after its last block) ends the start, as planned, when the answer is already no, "part A: ...":
  the image is less than 2.0 ms younger on the mean (the pose is not read later, for a hold of 8 ms), or harm in period or late as below.
That start's verdict is KILL by part A, it is not flown again. Anything wrong with the start (an error of the rig, the early checks
every start shares, an exit not proven clean) makes it INVALID all the same.

INVALID: the 238 records are not the plan's, value by value and to the last; a 145 record before part B, or one in it that is not 2000 / 0
within 1 s of its 238; a block has under 300 frames, or a pose for under 90 % of them, or a figure missing; not every frame but 1 % was
at fixed 2X by its own record (frame c); a frame that read another value of the key than its block's, or a refusal with another bound
than the block's busy wait; the log lost records in a block; a block with the key at 1 held under 40 % of its frames or let one go
early, or one with the key at 0 held any; calls differs by 0.3 or more between the keys where the newest call is taken; the exit fails.
IDLE: part B with the key at 0 under 1.0 refused frames a second on the mean.
PART B
KILL    harm shown: a lower bound (97.5 %) above 0 of pose, or of period or late with a mean above its limit; or the refusals are not
        halved: the lower bound of refused(1) - 0.5 x refused(0) is above 0
GO      upper bounds: halved < 0, pose < 0 (97.5 %), period < +0.2 ms, late < +2.0 points; and pose still < 0 (97.5 %) when every frame
        without a pose is taken as one refresh older than its block's mean with the key at 1 and one younger at 0
else    NOT RESOLVED
A GO says that both together are better than neither here. The keys stay off by default: 8 ms fits this scene's waiting, not every
scene's, and the hold moves the moment the controls are read as well.

Where the limits come from. Pose 0 is the pilot's: no choice between the two. Period +0.2 ms as in readout_busywait.py. Late: its pair
differences in 1055 and 1239 scatter so that +2 points is passed by a key that changes nothing in about 95 % of flights.

THE CHECK BEFORE THE FLIGHT (--check; criteria written before it was run). 1055 flew a key that changed nothing here, 1239 the busy
wait. There is no pose record in either: `latency` stands in for it, whose scatter is the same refresh of the image.
  entry        the rules above that need neither key nor pose record pass on both flights
  no false verdict   each flight's key effect taken out, every one of the 256 ways to call one side of each pair "key 1": GO in none,
               harm in at most 13 (5 %)
  resolution   the same with 70 % of the refusals gone (what the busy wait did) and the pose 3 ms younger: GO in at least 80 %;
               with the refusals gone and the pose as it was: GO in at most 5 %
  part A       on the first 8 blocks the same way (16 ways): with nothing changed it goes on in at most 1 of 16, with the pose 3 ms
               younger in at least 13

AMENDMENT 2026-12-16 (1), chosen AFTER the check on 1055 and 1239 and before any flight of this item. As first written (sha16
afe51c1b18f5dd57) the reader failed two of the criteria above, which stand. With the pose as it was, GO came in 16 and 15 of 256 (12
allowed): the bound of pose for a GO is 97.5 % now, not 95 %. Part A stopped where the 95 % upper bound of pose was not below 0: with 4
pairs it stopped the 3 ms case in 9 of 16 on 1239, so it goes by the mean now, 2.0 ms
(1.0 and 1.5 were tried on the way: with nothing changed 3 and 2 of 16 went on, on 1239). A hold of 8 ms in two thirds of the frames, as
many as keep their slot here, should give about 5. Going on for nothing costs 6 minutes, a wrong
stop the whole start; part B judges pose by itself.

AMENDMENT 2026-12-16 (2), after a review (Codex) and before any flight of this item. The frame generation key gives fixed 2X, where the
layer as first built held nothing; it holds there now. The record has both calls of a frame, so one way of finding the pose serves the
whole flight (it mixed the two before, and left frames out), and an orientation that fits several calls counts as none. New: the
frames' own cadence and key value, the exact busy wait, the frames without a pose against the GO, the two halves of the gate by
themselves, real errors of the start before part A's word. The limits and the criteria of the check are as they were.

AMENDMENT 2026-12-16 (3), after the second review (Codex) of OFXR 0238 and before any flight of this item. No limit, no criterion changes.
- Part A's stop is a planned end now: the rig closes DCS its normal way (run.json endedBy) and reports no error for it. So every error
  of the rig and every exit that is not proven (exitrule: anything but clean or report) makes the start INVALID, also a stopped one.
  Before, an error joined to the watchdog's was lost, and the rig's forced close, which the exit rule never resolves, passed.
- The way the pose is found is chosen for each part by itself (the gate for its two windows), by all its frames, those without an image
  as well, before any is left out, and stands in the result. The look at part A in flight and the final reading choose it from the same
  frames.
- An image counts only when its hand-over to the runtime succeeded: the presenter_submission after its slot record.
- Fixed 2X means adaptive 2X/3X off too (bit 9 of the frame's record): adaptive 2X passed for it.
- The gate asks every frame for the value of the key it read.
OFXR 0239 goes with it: at fixed 2X no hold after a lost slot or a switch of the mode. In 1055 and 1239 that leaves 61 % of the frames
to hold (the rule is at least 40 %).
"""
import argparse
import glob
import itertools
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_busywait as bw  # noqa: E402   the figures both flights share

ITEM, ARM = 'starthold', 'sh'
PLAN_A = [1, 0, 0, 1, 0, 1, 1, 0]
PLAN_B = PLAN_A * 2
HOLD, HOLD_US, BUSY, BUSY_US = 238, 8000, 145, 2000
MIN_HELD, MIN_REFUSED_TRY, COVER, MIN_FRAMES = 0.4, 0.5, 0.9, 300
T95 = {3: 2.353, 7: 1.895}
T975 = {3: 3.182, 7: 2.365}
MIN_YOUNGER = 2.0
LIMITS = {'pose': 0.0, 'period': 0.2, 'late': 2.0}
JUDGED = ('pose', 'refused', 'period', 'late')
SHOWN = ('latency', 'holds', 'unpaired', 'repeats', 'held', 'heldstart', 'read', 'calls', 'missing', 'kept')
REFRESH_MS = 1000 / 90
OPS = bw.OPS + ('presenter_submission', 'frame_start', 'frame_pose')


def events(lines):
    out = []
    for line in lines:
        m = bw.RX.search(line)
        if m and m[3] in OPS:
            out.append((float(m[1]), m[2], m[3], int(m[4]), int(m[6]), int(m[7]), int(m[8]), int(m[5])))
    return out


def read_events(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return events(fh)


def runs(plan):
    return [(v, len(list(g))) for v, g in itertools.groupby(plan)]


def stretches():
    """What the 238 records have to be: the try, part A, the end of its last block, part B, the end of that."""
    end = [(1, 0), (0, 0)]
    return end + runs(PLAN_A) + end + runs(PLAN_B) + end


def switches(ev, setting=HOLD):
    return [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == setting]


def blocks(ev, part):
    """[(key, start, start of what is judged, end)] of part 'A' or 'B'; [] when the records up to its end are not the plan's."""
    want, sw = stretches(), switches(ev)
    first = 2 if part == 'A' else 2 + len(runs(PLAN_A)) + 2
    last = first + len(runs(PLAN_A if part == 'A' else PLAN_B))
    if len(sw) < last + 2 or [v for _, v in sw] != [HOLD_US if v else 0 for v, _ in want][:len(sw)]:
        return []
    out = []
    for i in range(first, last):
        v, n = want[i]
        t, end = sw[i][0], sw[i + 1][0]
        out += [(v, t + j * (end - t) / n, t + j * (end - t) / n + bw.SKIP_MS, t + (j + 1) * (end - t) / n) for j in range(n)]
    return out


def busy_wrong(ev):
    """'' when the busy wait went with the hold in part B, and was never on before."""
    sw, busy = switches(ev), switches(ev, BUSY)
    first = 2 + len(runs(PLAN_A)) + 2
    part = sw[first:]
    if len(busy) != len(part) or any(abs(a[0] - b[0]) >= 1000 or b[1] != (BUSY_US if a[1] else 0) for a, b in zip(part, busy)):
        return f'the {BUSY} records ({len(busy)}) do not go with the {len(part)} of part B'
    return ''


def delivered(ev):
    """The events without the slot records whose image the runtime did not take: the presenter's next hand-over is the slot's own."""
    drop, slot = set(), None
    for i, e in enumerate(ev):
        if e[2] == 'frame_slot':
            if slot is not None:
                drop.add(slot)
            slot = i
        elif e[2] == 'presenter_submission' and slot is not None:
            if e[6] != 1 or e[3] < 0:
                drop.add(slot)
            slot = None
    if slot is not None:
        drop.add(slot)
    return [e for i, e in enumerate(ev) if i not in drop] if drop else ev


def poses(ev):
    """[(ms of the xrEndFrame entry, {way: the pose's age when the image is due}, {way: return to the call, ms}, calls, the ways found)] of
    every frame with a pose record; the ages are empty for a frame without an image, or one whose xrWaitFrame the log does not know."""
    shown = {round(t, 3): v for t, v in bw.latencies(delivered(ev))}
    back = {e[3]: (e[0], e[7] / 1000.0) for e in ev if e[2] == 'frame'}      # the frame's entry, and its time since the return (0: not known)
    out = []
    for e in ev:
        if e[2] == 'frame_pose':
            t, since = back.get(e[3], (e[0], 0))
            v = shown.get(round(t, 3))
            before = {}
            if e[7] and not e[6] >> 16 & 255:
                before['one'] = e[7] / 1000.0       # one call gave the submitted orientation
            if e[4]:
                before['newest'] = e[4] / 1000.0
            out.append((t, {k: v - since + b for k, b in before.items()} if v is not None and since else {},
                        {k: since - b for k, b in before.items()} if since else {}, e[6] >> 8 & 255, set(before)))
    return out


def frames_in(ev, a, b):
    return sum(e[2] == 'app_end_frame' and e[1] == 'B' and a <= e[0] < b for e in ev)


def way_of(ev, windows):
    """How the poses of these windows are found: 'one' when at least 90 % of all frames of every one have exactly one call, shown or
    not, else 'newest'."""
    ps = poses(ev)
    ok = all(sum('one' in x[4] for x in ps if a <= x[0] < b) >= COVER * max(1, frames_in(ev, a, b)) for a, b in windows)
    return 'one' if ok else 'newest'


def not_fixed_2x(ev, a, b):
    """Frames whose own record is not fixed 2X: the multiplier in bits 0-7, adaptive cadence's bit 8, adaptive
    2X/3X bit 9, generation off bit 10."""
    f = [e[6] for e in ev if e[2] == 'frame' and a <= e[0] < b]
    return (sum(c & 0x7FF != 2 for c in f), len(f))


def table(ev, bl, way='newest'):
    """One dict per block: readout_busywait.py's figures and this flight's own."""
    tab = bw.table(delivered(ev), bl)
    ps = poses(ev)
    stamps = sorted({e[5] for e in ev if e[2] == 'presenter_submission' and e[6] in (1, 2)})
    steps = sorted(b - a for a, b in zip(stamps, stamps[1:]) if b - a > 4_000_000)
    refresh = steps[len(steps) // 2] if steps else 11_111_111
    for b, (_, t0, a, t1) in zip(tab, bl):
        real = [e[5] for e in ev if a <= e[0] < t1 and e[2] == 'presenter_submission' and e[6] == 1 and e[3] >= 0]
        gap = [round((y - x) / refresh) for x, y in zip(real, real[1:])]
        start = [e for e in ev if a <= e[0] < t1 - 100 and e[2] == 'frame_start']      # a frame at the very switch may have read the next key
        p = [x for x in ps if a <= x[0] < t1 and way in x[1]]
        wrong, n = not_fixed_2x(ev, a, t1)
        b.update(late=100 * bw.mean([g > 2 for g in gap]) if gap else None, pose=bw.mean([x[1][way] for x in p]), posed=len(p),
                 missing=100 * max(0, b['frames'] - len(p)) / b['frames'] if b['frames'] else None,
                 read=bw.mean([x[2][way] for x in p]), calls=bw.mean([x[3] for x in p]), other_mode=wrong / n if n else 1.0,
                 heldstart=100 * sum(e[3] == 0 for e in start) / len(start) if start else None,
                 other_key=sum(e[6] != (HOLD_US if b['key'] else 0) for e in start),
                 short=sum(e[3] == 0 and e[5] < HOLD_US - 100 for e in start))
    return tab


def entry(tab, part, pose=True, way='newest'):
    """(reasons for INVALID, reasons for IDLE). pose False: a flight of before 0238."""
    bad, idle = [], []
    if not tab or pose and [b['key'] for b in tab] != (PLAN_A if part == 'A' else PLAN_B):
        return [f'part {part}: the {HOLD} records are not the plan\'s'], idle
    for i, b in enumerate(tab, 1):
        n = f'part {part} block {i}: '
        missing = [k for k in (JUDGED if pose else JUDGED[1:] + ('latency',)) if b[k] is None]
        if b['frames'] < MIN_FRAMES:
            bad.append(f'{n}{b["frames"]} frames')
        if missing:
            bad.append(f'{n}no {", ".join(missing)}')
        if (b['posed'] if pose else b['timed']) < COVER * b['frames']:
            bad.append(f'{n}{b["frames"]} frames, {b["posed"] if pose else b["timed"]} with {"a pose" if pose else "a latency"}')
        if not b['fixed'] or b['other_mode'] > 0.01:
            bad.append(f'{n}not at fixed 2X ({100 * b["other_mode"]:.0f} % of the frames at something else{"" if b["fixed"] else ", the key is not at 2x"})')
        if b['lost']:
            bad.append(f'{n}the log lost {b["lost"]} records')
        if pose and (b['heldstart'] is None or (b['heldstart'] < 100 * MIN_HELD if b['key'] else b['heldstart'] > 0)):
            bad.append(f'{n}{b["heldstart"] or 0:.0f} % of the frames held with the key at {b["key"]}')
        if pose and b['short']:
            bad.append(f'{n}{b["short"]} held frames came back before their {HOLD_US} us')
        if pose and b['other_key']:
            bad.append(f'{n}{b["other_key"]} frames read another value of the key')
        if pose and any(x != (BUSY_US if b['key'] and part == 'B' else 0) for x in b['bounds']):
            bad.append(f'{n}refusals with a busy wait of {b["bounds"]} us')
    if pose and not bad and way == 'newest':
        c = [bw.mean([b['calls'] for b in tab if b['key'] == v]) for v in (1, 0)]
        if abs(c[0] - c[1]) >= 0.3:
            bad.append(f'part {part}: the newest call is taken, but there are {c[0]:.2f} calls a frame with the key and {c[1]:.2f} without')
    zero = [b['refused'] for b in tab if not b['key'] and b['refused'] is not None]
    if part == 'B' and zero and bw.mean(zero) < bw.MIN_REFUSED:
        idle.append(f'{bw.mean(zero):.2f} refused frames a second with the key at 0')
    return bad, idle


def bound(d, t=T95):
    m = bw.mean(d)
    h = t[len(d) - 1] * math.sqrt(sum((v - m) ** 2 for v in d) / (len(d) - 1) / len(d))
    return m, m - h, m + h


def differences(pr, keys=JUDGED):
    """{figure: (mean, lower 95 %, upper 95 %, lower 97.5 %, upper 97.5 %)}"""
    d = {k: [o[k] - z[k] for o, z in pr] for k in keys}
    d['halved'] = [o['refused'] - 0.5 * z['refused'] for o, z in pr]
    if 'missing' in pr[0][0]:
        d['pose, missing against it'] = [o['pose'] - z['pose'] + REFRESH_MS * (o['missing'] + z['missing']) / 100 for o, z in pr]
    return {k: (*bound(v), *bound(v, T975)[1:]) for k, v in d.items()}


def harm(d, keys):
    return [f'{k} {d[k][0]:+.2f}' for k in keys if d[k][3] > 0 and d[k][0] > LIMITS[k]]


def decide_a(d):
    """[] when part B is worth flying, else why not."""
    h = harm(d, ('period', 'late'))
    return ([f'the pose is not read later: the image is {d["pose"][0]:+.2f} ms older with the hold'] if d['pose'][0] > -MIN_YOUNGER else []) + ([f'harm: {", ".join(h)}'] if h else [])


def decide_b(d):
    h = harm(d, ('pose', 'period', 'late'))
    if h:
        return 'KILL', [f'harm: {", ".join(h)}']
    if d['halved'][1] > 0:
        return 'KILL', ['the refused frames are not halved']
    up = {k: d[k][4 if k.startswith('pose') else 2] for k in ('halved', *LIMITS, 'pose, missing against it') if k in d}
    why = [f'{k} upper bound {v:+.2f}' for k, v in up.items() if v >= LIMITS.get(k, 0.0)]
    return ('NOT RESOLVED', why) if why else ('GO', [])


def full(tab):
    return bool(tab) and all(b[k] is not None for b in tab for k in JUDGED)


def part(ev, name):
    """(table, reasons for INVALID, for IDLE, differences, the way its poses are found) of one part."""
    bl = blocks(ev, name)
    way = way_of(ev, [(a, t1) for _, _, a, t1 in bl] or [(0, 0)])
    tab = table(ev, bl, way) if bl else []
    bad, idle = entry(tab, name, way=way)
    return tab, bad, idle, differences(bw.pairs(tab)) if full(tab) else {}, way


def judge(ev, exit_state=('PASS', ''), stopped=''):
    """(verdict, reasons, {part: (table, differences, way)}). stopped: why the start was ended early: part A's check (the planned
    end) or the watchdog's word."""
    a, bad_a, _, da, way = part(ev, 'A')
    out = {'A': (a, da, way)}
    broken = [f'exit: {exit_state[1]}'] if exit_state[0] != 'PASS' else []
    if stopped.startswith('part A:'):
        if any(v for _, v in switches(ev, BUSY)):
            broken.append('the busy wait was on in part A')
        why = decide_a(da) if da and not bad_a else []
        if bad_a or broken or not why:
            return 'INVALID', bad_a + broken or ['part A stopped the start, read here it goes on'], out
        return 'KILL', ['part A: ' + '; '.join(why), 'part B not flown'], out
    if stopped:
        return 'INVALID', [stopped], out
    b, bad_b, idle, db, way = part(ev, 'B')
    out['B'] = (b, db, way)
    bad = bad_a + bad_b + broken
    if b and busy_wrong(ev):
        bad.append(busy_wrong(ev))
    if bad:
        return 'INVALID', bad, out
    if decide_a(da):
        return 'KILL', ['part A: ' + '; '.join(decide_a(da))], out
    if idle:
        return 'IDLE', idle, out
    return (*decide_b(db), out)


def gate(ev):
    """(reasons to end the start, what was seen) after the try."""
    sw = switches(ev)
    if [v for _, v in sw] != [HOLD_US, 0]:
        return [f'the try of the hold is not in the log: {HOLD} records {[v for _, v in sw]}'], []
    (t0, _), (t1, _) = sw
    bad, seen = [], []
    windows = {'before the try': (t0 - 16000, t0 - 100), 'in the try': (t0 + 1000, t1 - 100)}
    way, ps = way_of(ev, windows.values()), poses(ev)
    if not bw.fixed_2x(ev, t0 - 16000, t1):
        bad.append('the frame generation key is not at 2x')
    for name, (a, b) in windows.items():
        n, mine = frames_in(ev, a, b), [x for x in ps if a <= x[0] < b and way in x[1]]
        wrong, of = not_fixed_2x(ev, a, b)
        start = [e for e in ev if e[2] == 'frame_start' and a <= e[0] < b]
        held = [e for e in start if e[3] == 0]
        key = HOLD_US if name == 'in the try' else 0
        other = sum(e[6] != key for e in start)
        if other:
            bad.append(f'{name} {other} of {len(start)} frames read another value of the key than {key}')
        seen.append(f'{name} {n} frames, {len(mine)} poses ({way}), {len(held)} of {len(start)} held')
        if not of or wrong > 0.01 * of:
            bad.append(f'{name} {wrong} of {of} frames not at fixed 2X')
        if not n or len(mine) < COVER * n:
            bad.append(f'{name} {n} frames, only {len(mine)} with the age of their pose')
        if name == 'in the try':
            if not start or len(held) < MIN_HELD * len(start):
                bad.append(f'{len(held)} of {len(start)} frames held with the key at {HOLD_US}')
            if any(e[5] < HOLD_US - 100 for e in held):
                bad.append(f'a held frame came back before its {HOLD_US} us')
        elif held:
            bad.append(f'{len(held)} frames held with the key at 0')
    if any(v for _, v in switches(ev, BUSY)):
        bad.append('the busy wait is on')
    refused = sum(e[2] == 'generation_prepare' and e[3] == 19 and t0 - 16000 <= e[0] < t0 for e in ev) / 16
    seen.append(f'{refused:.2f} refused frames a second')
    if refused < MIN_REFUSED_TRY:
        bad.append(f'{refused:.2f} refused frames a second: nothing to take away here')
    return bad, seen


def early(ev, stage):
    """The watchdog's two looks; stage: 'gate' or 'partA', the step's plan."""
    if stage == 'gate':
        bad, seen = gate(ev)
        return [f'gate: {"; ".join(bad)}'] if bad else [], seen
    tab, bad, _, d, way = part(ev, 'A')
    if bad or not d:
        return [f'blocks of part A: {"; ".join(bad) or "no figures"}'], []
    why = decide_a(d)
    return [f'part A: {"; ".join(why)}'] if why else [], [f'part A ({way}): {k} {v[0]:+.2f} [{v[1]:+.2f}, {v[2]:+.2f}]' for k, v in d.items()]


def without_effect(pr):
    eff = {k: bw.mean([o[k] - z[k] for o, z in pr]) for k in JUDGED}
    return [({k: o[k] - eff[k] for k in JUDGED}, {k: z[k] for k in JUDGED}) for o, z in pr]


def relabelled(pr, decide, refused=1.0, younger=0.0):
    """The answers of every choice of which side of each pair is "key 1", with `refused` of its refusals left and its pose `younger` ms younger."""
    out = {}
    for pick in itertools.product((0, 1), repeat=len(pr)):
        chosen = []
        for (x, y), s in zip(pr, pick):
            one, zero = (y, x) if s else (x, y)
            chosen.append((dict(one, refused=one['refused'] * refused, pose=one['pose'] - younger), zero))
        r = decide(differences(chosen))
        st = r if isinstance(r, str) else ('on' if not r else 'stop') if isinstance(r, list) else 'harm' if r[0] == 'KILL' and r[1][0].startswith('harm') else r[0]
        out[st] = out.get(st, 0) + 1
    return out


def check(log, setting, on):
    """The check before the flight on one earlier log: [(ok, line)]."""
    ev = read_events(log) if isinstance(log, str) else log
    bl = bw.blocks(ev, setting, on)
    if not bl:
        return [(False, f'the {setting} records are not the plan\'s')]
    tab = table(ev, bl)
    bad, idle = entry(tab, 'B', pose=False)
    rows = [(not bad and not idle, 'entry: ' + ('; '.join(bad + idle) or 'every rule met'))]
    if bad or idle:
        return rows
    pr = without_effect([(dict(o, pose=o['latency']), dict(z, pose=z['latency'])) for o, z in bw.pairs(tab)])
    n = 2 ** len(pr)
    r = relabelled(pr, decide_b)
    rows.append((not r.get('GO') and r.get('harm', 0) <= 13, f'no false verdict: {r} of {n}'))
    r = relabelled(pr, decide_b, 0.3, 3.0)
    rows.append((r.get('GO', 0) >= 0.8 * n, f'70 % of the refusals gone, the pose 3 ms younger: {r}'))
    r = relabelled(pr, decide_b, 0.3, 0.0)
    rows.append((r.get('GO', 0) <= 0.05 * n, f'70 % of the refusals gone, the pose as it was: {r}'))
    for name, half in (('first', pr[:4]), ('second', pr[4:])):
        half = without_effect(half)
        r = relabelled(half, decide_a)
        rows.append((r.get('on', 0) <= 1, f'part A, {name} 8 blocks, nothing changed: {r}'))
        r = relabelled(half, decide_a, 1.0, 3.0)
        rows.append((r.get('on', 0) >= 13, f'part A, {name} 8 blocks, the pose 3 ms younger: {r}'))
    d = differences(pr)
    rows.append((True, 'half widths (95 %): ' + ', '.join(f'{k} {v[2] - v[0]:.2f}' for k, v in d.items())))
    return rows


def show(tab, d):
    cols = JUDGED + SHOWN
    f = lambda v: '-' if v is None else f'{v:.2f}'
    out = ['| block | key | frames | ' + ' | '.join(cols) + ' |', '|' + '---|' * (len(cols) + 3)]
    out += [f'| {i} | {b["key"]} | {b["frames"]} | ' + ' | '.join(f(b[k]) for k in cols) + ' |' for i, b in enumerate(tab, 1)]
    if d:
        out += ['', '| key 1 - key 0 | mean | lower | upper | lower 97.5 % | upper 97.5 % |', '|---|---|---|---|---|---|'] + [f'| {k} | ' + ' | '.join(f'{x:+.2f}' for x in v) + ' |' for k, v in d.items()]
        more = {k: bound([o[k] - z[k] for o, z in bw.pairs(tab)]) for k in SHOWN if all(b[k] is not None for b in tab)}
        out += [f'| {k} (reported) | ' + ' | '.join(f'{x:+.2f}' for x in v) + ' | | |' for k, v in more.items()]
    return out


def sha16():
    """Of this file and readout_busywait.py, whose figures it judges, with LF."""
    import hashlib
    h = hashlib.sha256()
    for p in (os.path.abspath(__file__), os.path.abspath(bw.__file__)):
        with open(p, 'rb') as fh:
            h.update(fh.read().replace(b'\r\n', b'\n'))
    return h.hexdigest()[:16]


def logs_of(arm):
    return sorted((p for q in ('ofxr-bridge-flight-*.log', os.path.join('live', 'ofxr', 'ofxr-bridge-flight-*.log')) for p in glob.glob(os.path.join(arm, q))), key=os.path.getsize)


def stop_of(run, tag):
    """Why the rig ended this start early, '' when it did not: part A's check is a planned end (run.json endedBy) and no error; the
    watchdog's word is the error it wrote."""
    e = str(run.get('error') or '')
    return str(run.get('endedBy') or '') or (e.split(tag, 1)[1].strip(' :') if tag in e else '')


def main_early(argv):
    import early as el
    a = el.args(argv)
    probs, info = el.common(a.arm, a.min_fps, module=False, need_marks=False)
    logs = logs_of(a.arm)
    if not logs:
        return el.finish(probs + ['no OFXR flight log'], info)
    bad, seen = early(read_events(logs[-1]), a.plan or 'gate')
    return el.finish(probs + bad, info + seen)      # part A's word only when nothing else is wrong: --run knows the start by it


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if '--early' in argv:
        import early as el
        return el.guarded(main_early, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--check', nargs=2)
    ap.add_argument('--dcs-logs', default='')
    ap.add_argument('--sha', action='store_true')
    a = ap.parse_args(argv)
    if a.sha:
        print(f'{sha16()}  {os.path.abspath(__file__)}')
        return 0
    if a.check:
        if not all(os.path.isfile(p) for p in a.check):
            print('no such log')
            return 2
        rows = [(ok, f'{name}: {t}') for name, p, s, on in (('1055', a.check[0], 237, 1), ('1239', a.check[1], BUSY, BUSY_US)) for ok, t in check(p, s, on)]
        st = 'PASS' if all(ok for ok, _ in rows) else 'FAIL'
        lines = [f'{"ok  " if ok else "FAIL"} {t}' for ok, t in rows]
        os.makedirs(os.path.join(HERE, ITEM), exist_ok=True)
        out = os.path.join(HERE, ITEM, f'check-{sha16()}.json')
        with open(out, 'w', encoding='utf-8') as fh:
            json.dump(dict(item=ITEM, verdict=st, reader_sha16=sha16(), checks=lines), fh, indent=1)
        print('\n'.join(lines))
        print(f'CHECK BEFORE THE FLIGHT {ITEM}: {st} -> {out}')
        return 0 if st == 'PASS' else 1
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --check <log> <log> is needed')
        return 2
    arms = sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{ARM}_*')))
    logs = logs_of(arms[-1]) if arms else []
    js = {}
    if not logs:
        v, md = 'NO DATA', ['no arm folder' if not arms else f'no OFXR flight log in {arms[-1]}']
    else:
        import readout_block1 as rb
        import readout_verify2933 as v33
        stopped = stop_of(rb.run_json(arms[-1]), rb.WATCHDOG_TAG)
        ex, notes = v33.exit_row(arms[-1], a.run, a.dcs_logs or None)      # any error of the rig, any exit not proven: never a PASS
        v, why, parts = judge(read_events(logs[-1]), ex, stopped)
        js = dict(reasons=why, parts={k: dict(way=w, blocks=t, differences=d) for k, (t, d, w) in parts.items()}, log=logs[-1], exit=ex, stopped=stopped)
        md = ([f'Reasons: {"; ".join(why)}', ''] if why else []) + [logs[-1], '']
        for k, (t, d, w) in parts.items():
            md += [f'## Part {k}: ' + ('the hold alone' if k == 'A' else 'the hold and the busy wait') + f' (pose: {w})', ''] + (show(t, d) if t else ['no blocks']) + ['']
        md += [f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes]
    md = [f'# readout {ITEM}: {v}', '', f'reader sha16 {sha16()}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, reader_sha16=sha16(), **js), fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
