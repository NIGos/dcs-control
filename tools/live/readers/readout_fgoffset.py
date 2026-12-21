r"""readout_fgoffset.py: OFXR 0237, `[ofxr] release_offset_unfit` 0 / 1 at fixed 2X where DCS does not make 45 frames a second.

  py -3 -I readout_fgoffset.py --run <round> [--dcs-logs <folder>]
  py -3 -I readout_fgoffset.py --log <ofxr flight log>        (the table only, no verdict; any flight with the 237 records)
  py -3 -I readout_fgoffset.py --sha
  py -3 -I readout_fgoffset.py --early --arm <run>\early [--item fgoffset] [--arm-name <arm>]   (the rig's watchdog after the settle)

Writes <round>\readout-fgoffset.md / .json. Exit 0 for any verdict, 2 on bad arguments. Everything is read from OFXR's own
flight log: the blocks lie between its live_settings result=237 records (a = the key's new value), so no
clock of the rig is matched with it.

PRE-REGISTERED (written 2026-12-15, before any flight of this item; amendments only as dated paragraphs written before the
flight they apply to).

AMENDMENT 2026-12-16, 11:50 (before any start of this item counted: the round of 2026-12-16 04:15 ended in a blue screen while loading). 'fgn' is flown behind
the observer of the distant trees' cull (Q66) in one DCS start, fly-r12-rampfg.ps1: 4.5 minutes under Auto with [D3D] TreeCull, which is off again, its hooks out,
before this item begins; cockpit, 20 s to settle, then the schedule below unchanged. No rule changes. The module runs with [Governor] Enabled=0, as Q66 asks, in all blocks
alike. 'fgf' flies only after a GO of 'fgn', in a start of its own (fly-r12-fgoffset.ps1 -Starts fgf -First <round of fgn>); --first names the round that holds the other.

AMENDMENT 2026-12-21 (before the next flight of this item; no limit or verdict rule changes). Round 20261216-1055 ('fgn', the only
one flown) was INVALID by "under 90 % of a block's frames have a release" in 9 of 16 blocks (86-89 %). Cause, from its OFXR log: the
synthesizer refused pairs as busy (synthesis_busy result=1) at 5.4 % of the fixed-2X frames; each refusal leaves its frame and the
next (a prime) without a pair release, so 10-14 % of the frames had none. Not the lever: the refusals were as frequent with the key
at 1 as at 0 (36.5 / 34.1 a block) and began at 2X before any write of the key; 0237 with the key at 0 runs the code of before. Not
this reader: a refused frame has no release (the presenter shows it as a real frame without a pair), and the counts agree with the
records. The PC state of that day: every fixed-2X start of 2026-12-16 (four, cand-res3, driver 617.42) had them and a synthesis
GPU span of 8-10 ms at the median, both fixed-2X starts of 2026-12-15 (cand-r12j) none and 1.7-1.9 ms; Auto in the same starts
had 1.5 ms and none. The key-0 offset was 0.48 ms on the mean there, so a valid start would have been IDLE as well.
  1. 'fgn' flies in a start of its own (fly-r12-fgoffset.ps1 -Starts fgn), as written on 2026-12-15; the Q66 observer before it
     belonged to round 20261216-1055 only, and so did [Governor] Enabled=0 (the module's keys are the package's own, in all
     blocks alike). 'fgf' as amended on 2026-12-16.
  2. Early stop (the rig's, not a verdict): after the 20 s settle at 2X with the key at 0 the rig runs this reader with --early on
     the start so far. With at least 300 frames after the key's last adaptive_switch 228 (its first 4 s left out) it ends the start
     (INVALID, nothing judged) when that record is not 2x, or when under 95 % of those frames have a release; a snapshot that
     cannot tell (no 228, fewer frames) stops nothing. Why 95 and not the blocks' 90: the settle of 20261216-1055 had 91.9 % and
     9 of its 16 blocks then fell under 90 %; both fixed-2X starts of 2026-12-15 had 100 %. It is a forecast (the pilot's rule of
     2026-12-16: a long flight only where its first minutes show it can give a result): it may end a start whose blocks would
     have passed, which costs a start, never a verdict. The blocks are judged only by the rule above.

AMENDMENT 2026-12-21, second (before the next flight; no limit or rule changes): the start runs with `[diagnostics] vram_registry=1` and stands for the 0 side of
readout_fgring.py (OFXR 0258). The registry writes about ten lines every 10 s and wraps the making of runtime swapchains, the same in the blocks of both values.
Behind the last block (this reader does not look there) lie the blocks of `presenter_priority` (0262, readout_fgprio.py) and the trees' rider.

The starts (fly-r12-fgoffset.ps1): F-4E on the ramp, the pilot profile at fixed 2X (the key pressed once from Auto), HoldPose.
  'fgn'  DLSS 5 on: the deciding start (2026-12-15: the frame's own time over two slots in 85 % of the releases)
  'fgf'  DLSS 5 off: the same table, judged for harm only. Its frames are near the limit, where the old guard may drop the
         offset by itself and leave nothing to remove (IDLE), and where the model says the real image can come out up to 3 ms
         older when fewer frames are late: the latency limit is for this
Each: the key at 0 from Auto on, then 16 blocks of 20 s, key 1 0 0 1 0 1 1 0 twice, then a 1 that ends them and a last 0, the
key's default (the layer records changes only: nothing for the first 0, so two blocks alike in a row are one stretch, halved here); the first 4 s of each block are left out (the rule needs up to 64 releases,
1.8 s; the presenter's queue a few frames). Pairs: blocks 1-2, 3-4, ...: 8, four in each order.

Per block, from the records:
  period     mean time between the application's xrEndFrame entries (app_end_frame B), ms
  offset     the release offset slept (presenter_transition 800 / 804 / 806 / 807), mean over the releases, ms
  own        mean time from a release to the next hold's entry, the offset and the wait for the presenter's queue left out, ms (a
             control: the key cannot change it)
  queue      that wait (downstream_first_end_frame: OFXR's bound on the images outstanding; the hand-over itself is in it, 0.004 ms
             at the median), ms per release; without the offset part of the gain can end here
  late       share of the real images shown more than two refreshes after the one before (presenter_submission c=1;
             2 is a synthetic, 0 a repeat), %
  uneven     share of the real images not shown one refresh after a synthetic of their own, % (a real image without one counts)
  repeats    presenter_transition 406 per second (a slot shown again because the pair was not ready)
  latency    mean time from xrWaitFrame's return to the refresh that same frame's real image is shown at, ms: the frame's own
             records (frame, frame_slot: frame_records=1) joined by its number, the display times brought to the log's clock
  latency50, latency95  the same at the median and the 95th percentile (reported). The mean is judged: a quarter of the images a
             refresh older moves it by 2.8 ms and leaves the median where it was
Differences are key 1 - key 0 by pair; the bounds are one-sided 95 % (t with 7 degrees of freedom, 1.895).

A start is INVALID when: a block is missing or has under 300 frames; a 237 record does not match the plan; the key's last
record before the blocks (adaptive_switch 228) is not 2x, or another lies within them; the log lost records the first and the last block; under 90 % of a block's frames have a release or a latency; the releases are not of two
refreshes in more than 2 % of a block's; a stretch with the key at 1 has no 806 (the rule did not act) or the mean offset of the
key-1 blocks is over 0.2 ms; |own| differs by more than 0.5 ms between the arms (the scene moved); the exit rule fails.
It is IDLE when nothing of that is wrong and: the mean offset of the key-0 blocks is under 0.8 ms, or it is less than 0.5 ms above the
key-1 block's in more than two pairs (nothing to remove), or fewer than 10 % of the key-0 releases are behind (the scene makes 45).
A missing 806 is then no fault. All pairs are averaged, with or without contrast.
Deciding start:
  GO     period: upper bound < -0.5 ms, and no harm
  KILL   period: lower bound > -0.3 ms (less than 0.3 ms to be had: the key goes to 0), or harm shown
  else   NOT RESOLVED
No harm: upper bounds of late < +1 point, uneven < +2 points, latency < +1.0 ms. Harm shown: a lower bound above 0 and the mean above
that limit. Neither: unclear, and a GO is NOT
RESOLVED; a KILL by the period stands.
The item is NO-GO when either start shows harm: by latency, when the real image is more than 1.0 ms older on the mean and the lower
bound is above 0. It is GO when 'fgn' is and 'fgf' was read, is not INVALID and meets the no-harm bounds (latency: at most 1.0 ms older
with 95 % confidence); else a GO of 'fgn' is NOT RESOLVED. An IDLE 'fgn' resolves nothing. After a NO-GO the key goes to 0.
Expected, from the flight of 2026-12-15 (estimated): period -1.3 to -1.7 ms (about +2 frames a second), late -8 to -13 points, latency
within 1 ms. It does not reach 45 by itself.
"""
import argparse
import bisect
import glob
import hashlib
import itertools
import json
import math
import os
import re
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
ITEM = 'fgoffset'
PLAN = [1, 0, 0, 1, 0, 1, 1, 0] * 2
SKIP_MS, MIN_FRAMES, T7 = 4000.0, 300, 1.895
GAIN, KILL = -0.5, -0.3
LIMITS = {'late': 1.0, 'uneven': 2.0, 'latency': 1.0}
KEYS = ('period', 'offset', 'own', 'late', 'uneven', 'repeats', 'latency', 'latency50', 'latency95', 'queue')
COVER = 0.9
OPS = ('app_end_frame', 'app_wait_frame', 'internal_wait_frame', 'presenter_submission', 'presenter_transition',
       'presenter_pair_release', 'live_settings', 'frame', 'frame_slot', 'logger',
       'adaptive_switch', 'downstream_first_end_frame')
SYNTHETIC, REAL = 2, 1                  # presenter_submission c (openxr_layer.cpp); 0: a repeat
RX = re.compile(r'ms=([\d.]+) tid=\d+ phase=(.) op=(\w+) result=(-?\d+) dur_us=(\d+) a=(-?\d+) b=(-?\d+) c=(-?\d+)')


def events(lines, ops=OPS):
    out = []
    for line in lines:
        m = RX.search(line)
        if m and m[3] in ops:
            out.append((float(m[1]), m[2], m[3], int(m[4]), int(m[6]), int(m[7]), int(m[8]), int(m[5])))
    return out


def med(v, p=0.5):
    s = sorted(v)
    return s[min(len(s) - 1, int(p * len(s)))] if s else None


def latencies(ev, clock):
    """[(ms of the frame's xrEndFrame entry, xrWaitFrame's return to its real image's refresh)], each by the frame's number."""
    ends = [e for e in ev if e[2] == 'app_end_frame' and e[1] == 'B']
    at = [e[0] for e in ends]
    waited = {}
    for e in ev:
        if e[2] == 'frame' and e[7] and ends:
            k = bisect.bisect_left(at, e[0])
            near = min((j for j in (k - 1, k) if 0 <= j < len(at)), key=lambda j: abs(at[j] - e[0]))
            if abs(at[near] - e[0]) < 0.5:                                        # the entry they both record
                waited[e[3]] = (e[0], e[0] - e[7] / 1000.0, ends[near][5] / 1e6)    # its display time as told
    out = []
    for e in ev:
        if e[2] == 'frame_slot' and e[3] in waited:
            t, back, told = waited.pop(e[3])
            late = (e[4] & 0xFFFFFFFF) / 1000.0 * (-1 if e[4] >> 32 & 1 else 1)
            out.append((t, told + late - clock - back))
    return sorted(out)


def blocks(ev):
    """[(key value, start ms, end ms)] of the plan's blocks, [] when the records are not the plan's: its runs, then 1 and 0."""
    sw = [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == 237]
    runs = [(v, len(list(g))) for v, g in itertools.groupby(PLAN)]
    if [v for _, v in sw] != [v for v, _ in runs] + [1, 0]:
        return []
    out = []
    for (v, n), (t, _), (end, _) in zip(runs, sw, sw[1:]):
        out += [(v, t + i * (end - t) / n, t + (i + 1) * (end - t) / n) for i in range(n)]
    return out


def stretch(ev, t):
    """The start of the key's stretch a block starting at t lies in: the last 237 record up to it."""
    return max([e[0] for e in ev if e[2] == 'live_settings' and e[3] == 237 and e[0] <= t + 0.001], default=t)


def fixed_2x(ev, t0, t1):
    """Whether the frame generation key was at 2x (adaptive_switch 228 a=3) from before t0 to t1."""
    key = [(e[0], e[4]) for e in ev if e[2] == 'adaptive_switch' and e[3] == 228 and e[0] < t1]
    return bool(key) and key[-1][1] == 3 and key[-1][0] <= t0


def table(ev):
    """One dict per block. The offset is followed through the whole log, so a block knows what it starts with."""
    # display clock - log clock: the presenter's xrWaitFrame returns at the refresh; the smallest difference is the steadiest
    off = [e[4] / 1e6 - e[0] for e in ev if e[2] == 'internal_wait_frame' and e[1] == 'E' and e[4] > 0]
    clock = min(off) if off else None
    shown = sorted({e[5] for e in ev if e[2] == 'presenter_submission' and e[6] in (REAL, SYNTHETIC)})
    period_ns = med([b - a for a, b in zip(shown, shown[1:]) if b - a > 4_000_000]) or 11_111_111
    lat_all = latencies(ev, clock) if clock is not None else []
    rel, now, prev, queue = [], 0.0, None, 0.0
    for e in ev:
        if e[2] == 'presenter_transition' and e[3] in (800, 804, 806, 807):
            now = e[5] / 1000.0 if e[3] == 800 else e[4] / 1000.0 if e[3] == 807 else 0.0
            if rel and abs(e[0] - rel[-1]['t']) < 1.0:      # the record follows the release it belongs to
                rel[-1]['offset'] = now
        elif e[2] == 'downstream_first_end_frame' and e[1] == 'E':
            queue += e[7] / 1000.0
        elif e[2] == 'presenter_pair_release':
            entry = e[0] - e[4] / 1000.0
            rel.append(dict(t=e[0], behind=e[3] > 0, frames=e[5] - e[6] - max(e[3], 0), offset=now, queue=queue,
                            own=None if prev is None else entry - prev - queue))
            prev, queue = e[0], 0.0
    out = []
    for val, t0, t1 in blocks(ev):
        a = t0 + SKIP_MS
        w = [e for e in ev if a <= e[0] < t1]
        ends = [e[0] for e in w if e[2] == 'app_end_frame' and e[1] == 'B']
        r = [x for x in rel if a <= x['t'] < t1 and x['own'] is not None]
        sub = [e for e in w if e[2] == 'presenter_submission']
        real = [e[5] for e in sub if e[6] == REAL]
        gap = [round((y - x) / period_ns) for x, y in zip(real, real[1:])]
        step, syn = [], None
        for e in (x for x in ev if x[2] == 'presenter_submission' and a - 100 <= x[0] < t1):      # the first one's synthetic is before a
            if e[6] == SYNTHETIC:
                syn = e[5]
            elif e[6] == REAL:
                if e[0] >= a:
                    step.append(0 if syn is None else round((e[5] - syn) / period_ns))
                syn = None
        lat = [v for t, v in lat_all if a <= t < t1]
        n = len(ends)
        mean = lambda v: sum(v) / len(v) if v else None
        out.append(dict(key=val, start=t0, seconds=(t1 - t0) / 1000, frames=n, releases=len(r),
                        period=(ends[-1] - ends[0]) / (n - 1) if n > 1 else None,
                        offset=mean([x['offset'] for x in r]), queue=mean([x['queue'] for x in r]), own=mean([x['own'] for x in r]),
                        behind=100 * mean([x['behind'] for x in r]) if r else None,
                        not2=100 * mean([x['frames'] != 2 for x in r]) if r else None,
                        late=100 * mean([g > 2 for g in gap]) if gap else None,
                        uneven=100 * mean([s != 1 for s in step]) if step else None,
                        repeats=sum(e[2] == 'presenter_transition' and e[3] == 406 for e in w) / max(1e-9, (t1 - a) / 1000),
                        latency=mean(lat), latency50=med(lat), latency95=med(lat, 0.95), timed=len(lat),
                        acted=any(e[2] == 'presenter_transition' and e[3] == 806 and stretch(ev, t0) <= e[0] < t1 for e in ev),
                        fixed=fixed_2x(ev, t0, t1), lost=sum(e[4] for e in ev if t0 <= e[0] < t1 and e[2] == 'logger' and e[6] == 3)))
    return out


def paired(tab, k):
    """(mean, lower, upper) of key 1 - key 0 over the pairs, one-sided 95 % each."""
    d = []
    for x, y in zip(tab[::2], tab[1::2]):
        one, zero = (x, y) if x['key'] == 1 else (y, x)
        if one[k] is None or zero[k] is None:
            return None
        d.append(one[k] - zero[k])
    m = sum(d) / len(d)
    h = T7 * math.sqrt(sum((v - m) ** 2 for v in d) / (len(d) - 1) / len(d))
    return m, m - h, m + h


def judge(tab, exit_state=('PASS', '')):
    """(state, reasons, differences) of one start: INVALID, IDLE, GO, KILL, NOT RESOLVED; 'harm' in reasons[0] when harm is shown."""
    bad, idle = [], []
    if [b['key'] for b in tab] != PLAN:
        bad.append(f'the 237 records read {[b["key"] for b in tab]}, the plan is {PLAN}')
        return 'INVALID', bad, {}
    for i, b in enumerate(tab, 1):
        if b['frames'] < MIN_FRAMES:
            bad.append(f'block {i}: {b["frames"]} frames')
        missing = [k for k in KEYS if b[k] is None]
        if missing:
            bad.append(f'block {i}: no {", ".join(missing)}')
        elif b['not2'] > 2:
            bad.append(f'block {i}: {b["not2"]:.1f} % of the releases are not of two refreshes')
        elif min(b['releases'], b['timed']) < COVER * b['frames']:
            bad.append(f'block {i}: {b["frames"]} frames, {b["releases"]} releases, {b["timed"]} with a latency')
        if not b['fixed']:
            bad.append(f'block {i}: the frame generation key was not at 2x')
        if b['lost']:
            bad.append(f'block {i}: the log lost {b["lost"]} records')
    if bad:
        return 'INVALID', bad, {}
    arm = lambda v, k: sum(b[k] for b in tab if b['key'] == v) / (len(PLAN) / 2)
    if arm(0, 'offset') < 0.8:
        idle.append(f'offset with the key at 0: {arm(0, "offset"):.2f} ms: nothing to remove')
    flat = sum((y['offset'] - x['offset']) * (1 if x['key'] else -1) < 0.5 for x, y in zip(tab[::2], tab[1::2]))
    if flat > 2:
        idle.append(f'{flat} of 8 pairs without a difference in the offset: nothing to remove')
    if arm(1, 'offset') > 0.2:
        bad.append(f'offset with the key at 1: {arm(1, "offset"):.2f} ms: the rule did not act')
    if arm(0, 'behind') < 10:
        idle.append(f'{arm(0, "behind"):.1f} % of the releases behind: the scene makes its cadence')
    quiet = [i for i, b in enumerate(tab, 1) if b['key'] and not b['acted']]
    if quiet and not idle:
        bad.append(f'no 806 with the key at 1 in block {", ".join(map(str, quiet))}: the rule did not act')
    if abs(arm(1, 'own') - arm(0, 'own')) > 0.5:
        bad.append(f'own time {arm(0, "own"):.2f} / {arm(1, "own"):.2f} ms: the scene moved')
    if exit_state[0] != 'PASS':
        bad.append(f'exit: {exit_state[1]}')
    d = {k: paired(tab, k) for k in KEYS}
    if bad:
        return 'INVALID', bad, d
    harm = [k for k, lim in LIMITS.items() if d[k][1] > 0 and d[k][0] > lim]
    clean = all(d[k][2] < lim for k, lim in LIMITS.items())
    if harm:
        return 'KILL', [f'harm: {", ".join(harm)}'], d
    if idle:
        return 'IDLE', idle, d
    if d['period'][1] > KILL:
        return 'KILL', [f'period lower bound {d["period"][1]:+.2f} ms: under {-KILL} ms to be had'], d
    if d['period'][2] < GAIN and clean:
        return 'GO', [], d
    why = [] if d['period'][2] < GAIN else [f'period upper bound {d["period"][2]:+.2f} ms']
    why += [f'{k} upper bound {d[k][2]:+.2f}' for k, lim in LIMITS.items() if d[k][2] >= lim]
    return 'NOT RESOLVED', why, d


def harmless(d):
    return bool(d) and all(d[k] is not None and d[k][2] < lim for k, lim in LIMITS.items())


def verdict(fgn, fgf):
    """The item's verdict from the two starts' (state, reasons, differences)."""
    if fgn is None:
        return 'NO DATA'
    for name, s in (('on', fgn), ('off', fgf)):
        if s is not None and s[0] == 'KILL' and s[1][0].startswith('harm'):
            return f'NO-GO (DLSS 5 {name}, {s[1][0]})'
    if fgn[0] == 'IDLE':
        return f'NOT RESOLVED (idle: {fgn[1][0]})'
    if fgn[0] != 'GO':
        return fgn[0]
    if fgf is None or fgf[0] == 'INVALID':
        return 'NOT RESOLVED (GO with DLSS 5 on, no valid start with it off)'
    if not harmless(fgf[2]):
        return 'NOT RESOLVED (GO with DLSS 5 on, harm not excluded with it off)'
    return 'GO'


def show(tab):
    out = ['| block | key | frames | ' + ' | '.join(KEYS) + ' | behind % |', '|' + '---|' * (len(KEYS) + 4)]
    f = lambda v: '-' if v is None else f'{v:.2f}'
    for i, b in enumerate(tab, 1):
        out.append(f'| {i} | {b["key"]} | {b["frames"]} | ' + ' | '.join(f(b[k]) for k in KEYS) + f' | {f(b["behind"])} |')
    return out


def read_log(path):
    with open(path, encoding='utf-8', errors='replace') as fh:
        return table(events(fh))


def sha16():
    with open(os.path.abspath(__file__), 'rb') as fh:
        return hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).hexdigest()[:16]


SETTLE_COVER = 0.95                     # amendment of 2026-12-21, 2: the rig's early stop, not a verdict
EARLY_OPS = ('app_end_frame', 'presenter_pair_release', 'live_settings', 'adaptive_switch', 'synthesis_busy')


def settle(ev):
    """(problems, info) of the stretch at 2X before the blocks (amendment of 2026-12-21, 2): the key's last adaptive_switch 228
    must be 2x, and at least SETTLE_COVER of the frames from 4 s after it to the first 237 record (or the log's end) a release.
    A snapshot that cannot tell (no 228 record, under MIN_FRAMES frames after the last one: a copy that failed or was cut short)
    stops nothing: the read-out decides."""
    sw = [e for e in ev if e[2] == 'adaptive_switch' and e[3] == 228]
    if not sw:
        return [], ['no adaptive_switch 228 in the snapshot: not judged here (the read-out decides)']
    a = sw[-1][0] + SKIP_MS
    after = [e[0] for e in ev if e[2] == 'live_settings' and e[3] == 237 and e[0] > sw[-1][0]]
    inside = (lambda t: a <= t < after[0]) if after else (lambda t: a <= t)      # no 237 yet: up to the snapshot's last record
    frames = sum(1 for e in ev if e[2] == 'app_end_frame' and e[1] == 'B' and inside(e[0]))
    rel = sum(1 for e in ev if e[2] == 'presenter_pair_release' and inside(e[0]))
    busy = sum(1 for e in ev if e[2] == 'synthesis_busy' and e[3] == 1 and inside(e[0]))
    info = [f'settle at 2x: {frames} frames, {rel} releases ({100 * rel / max(1, frames):.1f} %), {busy} pairs refused as busy']
    if frames < MIN_FRAMES:
        return [], info + [f'under {MIN_FRAMES} frames after the key\'s last record: not judged here']
    if sw[-1][4] != 3:
        return [f'the frame generation key is at {sw[-1][4]}, not 2x (3), {frames} frames after its last record'], info
    if rel < SETTLE_COVER * frames:
        return [f'{100 * rel / frames:.1f} % of the settle\'s frames have a release (under {100 * SETTLE_COVER:.0f} %; {busy} pairs refused '
                f'as busy): blocks under the rule\'s 90 % are likely (round 20261216-1055: 91.9 % here, 9 of 16 blocks under)'], info
    return [], info


def early_main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    a, _ = ap.parse_known_args(argv)
    import early
    logs = sorted(glob.glob(os.path.join(a.arm, 'ofxr-bridge-flight-*.log')), key=os.path.getsize)
    if not logs:
        return early.finish([], [f'no OFXR flight log in {a.arm}: not judged here (the read-out decides)'])
    with open(logs[-1], encoding='utf-8', errors='replace') as fh:
        ev = events(fh, EARLY_OPS)
    probs, info = settle(ev)
    return early.finish(probs, info + [os.path.basename(logs[-1])])


def main(argv=None):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_main, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--log')
    ap.add_argument('--first', default='', help="the round that holds the start this one has not (amendment of 2026-12-16)")
    ap.add_argument('--dcs-logs', default='')
    ap.add_argument('--sha', action='store_true')
    a = ap.parse_args(argv)
    if a.sha:
        print(f'{sha16()}  {os.path.abspath(__file__)}')
        return 0
    if a.log:
        print('\n'.join(show(read_log(a.log))))
        return 0
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --log <file> is needed')
        return 2
    import readout_verify2933 as v33
    md, res, js = [], {}, {}
    for name in ('fgn', 'fgf'):
        run = a.run
        arms = sorted(glob.glob(os.path.join(run, 'rig', f'{ITEM}_{name}_*')))
        if not arms and a.first:
            run = a.first
            arms = sorted(glob.glob(os.path.join(run, 'rig', f'{ITEM}_{name}_*')))
        logs = sorted((p for q in ('ofxr-bridge-flight-*.log', os.path.join('live', 'ofxr', 'ofxr-bridge-flight-*.log')) for p in glob.glob(os.path.join(arms[-1], q))),
                      key=os.path.getsize) if arms else []
        if not logs:
            res[name] = None
            md += [f'## {name}: NO DATA', '', 'no arm folder' if not arms else f'no OFXR flight log in {arms[-1]}', '']
            continue
        tab = read_log(logs[-1])
        ex, notes = v33.exit_row(arms[-1], run, a.dcs_logs or None)
        st, why, d = judge(tab, ex)
        res[name] = (st, why, d)
        js[name] = dict(state=st, reasons=why, differences=d, blocks=tab, log=logs[-1], exit=ex)
        md += [f'## {name}: {st}' + (f' ({"; ".join(why)})' if why else ''), '', logs[-1], ''] + show(tab)
        if d:
            md += ['', '| key 1 - key 0 | mean | lower | upper |', '|---|---|---|---|'] + [f'| {k} | {v[0]:+.2f} | {v[1]:+.2f} | {v[2]:+.2f} |' for k, v in d.items() if v]
        md += ['', f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes] + ['']
    v = verdict(res['fgn'], res['fgf'])
    md = [f'# readout {ITEM}: {v}', '', f'reader sha16 {sha16()}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, reader_sha16=sha16(), starts=js), fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
