"""readout_nightgains.py (2026-12-21): what two built levers save in one start (fly-r12-nightgains.ps1), frame generation off:
  es  [D3D] EmptyItemSkip 0 / 1, the view still        ws  [Water] SkipHiddenWater 0 / 3, the view still
  wt  the same water lever while the simulated head turns to and fro

  py -3 -I readout_nightgains.py --run <round or arm folder>      writes readout-nightgains.md / .json there; exit 0 with any verdict

Blocks: marks "<leg> <n> on|off" in the order off on on off; pair = blocks 1-2, 3-4, ... The first SETTLE s of a block are dropped. Window helpers,
"dirty" rule (user active, other GPU load, DCS not in front, stand-stills) and render-thread loop (rt_us of "small exact2") are readout_block1 / 2's.
  An ON block of es counts only from 2 s after the first "empty items skip: run" window that left items out since the key went on; such windows must
  cover half of it. An OFF block: the lever has said off. Water: its last state line says the wanted mode.
Reading (a guide, the numbers stand beside it): loop and interval ON - OFF, mean and one-sided 95 % bounds over the clean pairs.
  NO-GO  an identity difference, a KILL of the lever for a reason of its own, or a fault in its leg; or neither time can save USEFUL ms (lower bounds);
         water also when turning costs time (a lower bound above 0).
  GO     the loop's mean saves USEFUL ms or more and its upper bound is below 0, and the interval does not say the opposite. es: a check compared left-out
         items without a difference. Water: that with the view still, and turning no loss above HARM ms (upper bound of the loop).
  2026-12-22, before any flight: the start has only one cycle of wt now. Without es and ws the reading is COUNTED (what the lever did with the views while the head
         turned) or NO DATA, never a time verdict; NO-GO only at a fault.
  OPEN   anything else, with what is missing. Few pairs widen the bounds; they void nothing.
2026-12-22, after the hitches of round 20261222-1215 (gate below; readout_levers.py uses it too). Lost frames stand beside the gain: the share of the 2 s perf windows more than
2 % under their block's median fps, on and off. Clearly more with the lever on (capcheck.py: 5 points and p < 0.05) is a NO-GO whatever the loop says. Is the scene without
the lever at the headset's frame cap, the loop holds the wait: neither a GO nor a "no useful saving" from it alone, OPEN. No GO beside a KILLED line or an error of the rig."""
import argparse
import datetime as dt
import glob
import json
import math
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import capcheck as cc  # noqa: E402
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
from readout_block3 import T95  # noqa: E402

SETTLE, USEFUL, HARM = 5.0, 0.05, 0.15
LEGS = {'es': 'empty items, still', 'ws': 'hidden water, still', 'wt': 'hidden water, turning'}
RUN = re.compile(r'empty items skip: run frames=(\d+) .*?interval_ms=([\d.]+) .*? items=([\d.]+) left_out=([\d.]+) ')
KILL = re.compile(r'empty items skip: KILLED: (.*)')
OUTSIDE = re.compile(r'a vtable slot|took too long|StreamDedupe is off')  # not the lever's own: no verdict from it
LEVER = re.compile(r'empty items lever: (on, |off)')
LEVER_ON = re.compile(r'empty items lever: on, ')
REFUSED = re.compile(r'empty items lever: (not started: .*|no list from.*|no recording.*|the list goes.*|recordings ended.*|a mission event.*)')
CHECK = re.compile(r'empty items skip: (?:check|control) phase=')
DONE = re.compile(r'empty items skip: check done .*left_out=(\d+)')
BAD_KEYS = ('diff', 'order', 'rows_other', 'blind', 'targets_blind', 'end_fixed', 'cut')
WMODE = re.compile(r'water skip: \[Water\] SkipHiddenWater=(\d) \(')
WPV = re.compile(r'water skip: per view .*?(\| v0 .*?); .*?switches to stock (\d+)')
WGUARD = re.compile(r'left the directions proven dry (\d+)/(\d+)/(\d+)/(\d+)')
FAULT = re.compile(r'EXCEPTION|access violation|C0000005', re.I)
S = lambda x: dt.timedelta(seconds=x)  # noqa: E731


def find_arm(run):
    if os.path.exists(os.path.join(run, 'marks.tsv')):
        return run
    c = [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(run), 'rig', 'nightgains_*', 'marks.tsv'))]
    return max(c, key=os.path.getmtime) if c else None


def stats(d):
    d = [x for x in d if x is not None]
    if len(d) < 2:
        return dict(n=len(d), mean=d[0] if d else None, up=None, dn=None)
    m, n = statistics.fmean(d), len(d)
    h = T95.get(n - 1, 1.70) * statistics.stdev(d) / math.sqrt(n)
    return dict(n=n, mean=m, up=m + h, dn=m - h)


def leg_blocks(mk, leg):
    return [(int(lab.split()[1]), w, s, e, m) for lab, w, s, e, m in rb.block_windows(mk, r'^%s \d+ (?P<w>on|off)$' % leg, SETTLE)]


def state(tl, rx, t):
    """The last match of rx at or before t."""
    out = None
    for x, l in tl:
        if x > t:
            break
        out = rx.search(l) or out
    return out


def runs(tl):
    """[(start, end, items, left out, frames)] of the lever's run windows that left items out. 2026-12-23: not those stamped as the lever goes on (within 0.1 s):
    they are the rest of the window that the 'off' before cut, printed late, so their time is wrong (round 20261223-0230, block 5)."""
    out, on = [], [t for t, l in tl if LEVER_ON.search(l)]
    for t, l in tl:
        m = RUN.search(l)
        if m and any(abs((t - x).total_seconds()) <= 0.1 for x in on):
            continue
        if m and float(m.group(4)) > 0:
            out.append((t - S(int(m.group(1)) * float(m.group(2)) / 1000), t, float(m.group(3)), float(m.group(4)), int(m.group(1))))
    return out


def es_window(ev, rn, w, s, e):
    """(start, why it does not count)"""
    last = [(t, m.group(1)) for t, l in ev for m in [LEVER.search(l)] if m and t <= s]
    on = bool(last) and last[-1][1] != 'off'
    if w == 'off':
        return s, (['the lever has not gone off'] if on or any(a < e and b > s for a, b, *_ in rn) else [])
    mine = [r for r in rn if on and r[0] >= last[-1][0]]
    if not mine or mine[0][0] + S(2) >= e:
        return s, ['no list was running']
    s = max(s, mine[0][0] + S(2))
    cover = sum(max(0.0, (min(b, e) - max(a, s)).total_seconds()) for a, b, *_ in mine)
    return s, ([] if cover >= 0.5 * (e - s).total_seconds() else ['the list ran in %.0f of %.0f s' % (cover, (e - s).total_seconds())])


def outside(arm, tm, s, e, m):
    """rb2.dirty without DCS's own stand-stills: those belong into the count of lost frames."""
    own = rb2.stalls_in(arm, m, e)
    return [x for x in rb2.dirty(tm, s, e, arm, m) if x not in own]


def gate(v, why, g, loop_only=True):
    """(verdict, why) after lost frames and the frame cap; g holds 'lost', 'cap' and 'ft'."""
    if g['lost']['clear']:
        return 'NO-GO', 'loses frames: slow 2 s windows %s; %s' % (g['lost']['text'], why)
    if not g['cap'] or not loop_only or (v == 'GO' and g['ft']['up'] is not None and g['ft']['up'] < 0):
        return v, why
    return ('OPEN' if v in ('GO', 'NO-GO') else v), '%s, the loop time alone decides nothing; %s' % (g['cap'], why)


def read_leg(arm, tl, ev, mk, leg):
    rn, rows, blocks = runs(ev), {}, []
    tm = [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l]
    for k, w, s, e, m in leg_blocks(mk, leg):
        if leg == 'es':
            s, why = es_window(ev, rn, w, s, e)
        else:
            x = state(ev, WMODE, s)
            got, want = x.group(1) if x else '0', '3' if w == 'on' else '0'
            why = [] if got == want else ['SkipHiddenWater is %s, wanted %s' % (got, want)]
        # a lever that is on without a list in use still counts for the lost frames
        x = state(ev, LEVER, s) if leg == 'es' and w == 'on' else None
        if (not why or (x and x.group(1) != 'off')) and not outside(arm, tm, s, e, m):
            blocks.append((w == 'on', s, e))
        why = why + list(rb2.dirty(tm, s, e, arm, m))
        p = [x for x in cc.perf_lines(tm, s + S(2), e) if x['ft']]
        rt, _ = rb2.rt_in(tm, s, e)
        if len(p) < 3 or rt is None:
            why.append('%d perf lines, loop %s' % (len(p), rt))
        rows[k] = dict(k=k, w=w, s=s, e=e, rt=rt, ft=statistics.fmean(x['ft'] for x in p) if p else None, why=why)
    pairs = []
    for k in range(1, len(rows) + 1, 2):
        a, b = rows.get(k), rows.get(k + 1)
        if a and b and a['w'] != b['w']:
            on, off = (a, b) if a['w'] == 'on' else (b, a)
            ok = not on['why'] and not off['why']
            pairs.append(dict(pair=(k + 1) // 2, clean=ok, rt=on['rt'] - off['rt'] if ok else None, ft=on['ft'] - off['ft'] if ok else None,
                              why='; '.join('block %d: %s' % (r['k'], ', '.join(r['why'])) for r in (a, b) if r['why'])))
    spans = [(r['s'], r['e']) for r in rows.values()]
    cpu = n = 0
    for t, l in tm:
        m = cc.VERDICT_RX.search(l)
        if m and m.group(9) and any(s <= t <= e for s, e in spans):
            cpu, n = cpu + int(m.group(6)), n + int(m.group(9))
    busy = [x['busy'] for s, e in spans for x in cc.perf_lines(tm, s, e) if x['busy'] is not None]
    ons = [r for r in rows.values() if r['w'] == 'on']
    return dict(lost=cc.lost_frames(tm, blocks), cap=cc.at_cap(tm, [(s, e) for on, s, e in blocks if not on]), rows=rows, pairs=pairs, rt=stats([p['rt'] for p in pairs]), ft=stats([p['ft'] for p in pairs]), cpu=cpu / n if n else None,
                busy=statistics.fmean(busy) if busy else None, on_runs=[r for r in rn if any(o['s'] <= r[1] <= o['e'] for o in ons)] if leg == 'es' else [])


def es_evidence(ev, g):
    bad, checks, left = [], 0, 0
    for _, l in ev:
        if CHECK.search(l):
            checks += 1
            d = dict(re.findall(r'(\w+)=([^\s;]+)', l))
            b = {k: d[k] for k in BAD_KEYS if d.get(k, '0').isdigit() and int(d.get(k, '0'))}
            if b:
                bad.append('%s in: %s' % (b, l[:160]))
        elif 'cannot judge' in l:
            bad.append(l[:200])
        m = DONE.search(l)
        left += int(m.group(1)) if m else 0
    r, f = g['on_runs'], sum(x[4] for x in g['on_runs'])
    return dict(bad=bad, kills=[m.group(1) for _, l in ev for m in [KILL.search(l)] if m], checks=checks, compared=left,
                events=sorted({m.group(1)[:120] for _, l in ev for m in [REFUSED.search(l)] if m}),
                items=sum(x[2] * x[4] for x in r) / f if f else None, left_out=sum(x[3] * x[4] for x in r) / f if f else None)


def water_evidence(ev, g):
    """What the lever did with the views, from the module's running totals (a line each 10 s, the direction guard's only while the key is on):
    the differences between neighbouring lines inside one stretch of ON blocks."""
    snaps, pv = [], None
    for t, l in ev:
        pv = WPV.search(l) or pv
        gd = WGUARD.search(l)
        if gd and pv:
            v = [[int(x) for x in q] for q in re.findall(r'v\d (\d+)/(\d+)/(\d+)/(\d+)/(\d+)', pv.group(1))]
            snaps.append((t, dict(probed=sum(q[0] for q in v), skipped=sum(q[1] for q in v), stock=sum(q[4] for q in v),
                                  guard=sum(int(x) for x in gd.groups()), switches=int(pv.group(2)))))
    ons, spans = [r for _, r in sorted(g['rows'].items()) if r['w'] == 'on'], []
    for r in ons:
        if spans and (r['s'] - spans[-1][1]).total_seconds() <= SETTLE + 2:
            spans[-1][1] = r['e']
        else:
            spans.append([r['s'], r['e']])
    d = dict.fromkeys(('probed', 'skipped', 'stock', 'guard', 'switches'), 0)
    for s, e in spans:
        x = [q for t, q in snaps if s <= t <= e]
        for k in d:
            d[k] += x[-1][k] - x[0][k] if x else 0
    d['views'] = d['probed'] + d['skipped'] + d['stock'] + d['guard']
    return d


def gain(g):
    r, f = g['rt'], g['ft']
    if r['up'] is None:
        return 'OPEN', 'fewer than 2 clean pairs'
    if r['mean'] <= -USEFUL and r['up'] < 0 and not (f['dn'] is not None and f['dn'] > 0):
        return 'GO', 'saves %.2f ms of loop (bound %+.2f)' % (-r['mean'], r['up'])
    if r['dn'] > -USEFUL and f['dn'] > -USEFUL:
        return 'NO-GO', 'no useful saving: at best %.2f ms of loop' % max(0.0, -r['dn'])
    return 'OPEN', 'loop %+.2f ms, between %+.2f and %+.2f: not resolved' % (r['mean'], r['dn'], r['up'])


def verdicts(r):
    out, g = {}, r['legs']
    if not g['es']['rows'] and not g['ws']['rows']:
        w, n = r['evidence']['wt'], 'hidden water, turning'
        if r['faults']['wt']:
            return {n: ('NO-GO', 'fault: ' + r['faults']['wt'][0])}
        if not w['views']:
            return {n: ('NO DATA', 'no counters in the ON blocks')}
        return {n: ('COUNTED', '%d views: %.0f %% skipped, %.0f %% drawn by the direction guard, %.0f %% drawn because water was seen; %d switches to stock' % (
            w['views'], 100 * w['skipped'] / w['views'], 100 * w['guard'] / w['views'], 100 * w['stock'] / w['views'], w['switches']))}
    e = r['evidence']['es']
    own = [k for k in e['kills'] if not OUTSIDE.search(k)]
    v, why = gate(*gain(g['es']), g['es'])
    if e['bad']:
        v, why = 'NO-GO', 'identity difference: ' + e['bad'][0]
    elif own:
        v, why = 'NO-GO', 'the lever ended itself: ' + own[0]
    elif r['faults']['es']:
        v, why = 'NO-GO', 'fault: ' + r['faults']['es'][0]
    elif v == 'NO-GO' and not e['left_out'] and not g['es']['lost']['clear']:
        v, why = 'OPEN', 'no items were left out'
    elif v == 'GO' and not e['compared']:
        v, why = 'OPEN', why + ', but no check compared left-out items'
    if e['kills'] and not own:
        v = 'OPEN' if v == 'GO' else v
        why += '; ended from outside: ' + e['kills'][0]
    out['empty items'] = (v, why)
    v, why = gate(*gain(g['ws']), g['ws'])
    t, tw = g['wt'], gate(*gain(g['wt']), g['wt'])[1]
    faults = r['faults']['ws'] + r['faults']['wt']
    if faults:
        v, why = 'NO-GO', 'fault: ' + faults[0]
    elif t['lost']['clear']:
        v, why = 'NO-GO', 'while turning: ' + tw
    elif t['rt']['dn'] is not None and ((t['rt']['dn'] > 0 and not t['cap']) or t['ft']['dn'] > 0):
        v, why = 'NO-GO', 'costs time while turning: loop %+.2f ms' % t['rt']['mean']
    elif v == 'GO' and (t['rt']['up'] is None or t['rt']['up'] > HARM or t['cap']):
        v, why = 'OPEN', 'still: %s; turning a loss above %.2f ms is not excluded (%s)' % (why, HARM, tw)
    elif v == 'NO-GO' and not g['ws']['lost']['clear'] and t['rt']['up'] is not None and t['rt']['up'] < 0:
        v, why = 'OPEN', 'still: %s; but turning: %s' % (why, tw)
    else:
        why = 'still: %s; turning: %s' % (why, tw)
    out['hidden water'] = (v, why)
    return out


def read(arm):
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    mk = rb.marks(arm)
    ev = [(t, l) for t, l in tl if 'empty items ' in l or 'water skip' in l]
    r = dict(arm=arm, legs={k: read_leg(arm, tl, ev, mk, k) for k in LEGS}, error=rb.run_json(arm).get('error'))
    r['evidence'] = dict(es=es_evidence(ev, r['legs']['es']), **{k: water_evidence(ev, r['legs'][k]) for k in ('ws', 'wt')})
    # a fault belongs to the leg it falls in ("<leg> start" to the next leg's); outside: reported
    r['faults'] = {k: [] for k in list(LEGS) + ['other']}
    st = [(t, lab.split()[0]) for t, lab in mk if re.match(r'(es|ws|wt|census) start$', lab) or lab in ('still', 'thold census', 'end')]
    dlog = rb.first(os.path.join(arm, 'dcs.log'), os.path.join(arm, 'live-logs', 'dcs.log'))
    dl = []
    for l in rb.lines(dlog) if dlog else []:
        m = re.match(r'(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)', l)
        if m and FAULT.search(l):   # dcs.log is in UTC
            dl.append((dt.datetime.fromisoformat(m.group(1)).replace(tzinfo=dt.timezone.utc).astimezone().replace(tzinfo=None), l))
    for t, l in [(t, l) for t, l in tl if FAULT.search(l)] + dl:
        now = [n for x, n in st if x <= t]
        r['faults'][now[-1] if now and now[-1] in LEGS else 'other'].append(l[:200])
    r['verdicts'] = verdicts(r)
    if r['error']:
        r['verdicts'] = {k: ('OPEN', 'the rig says: %s; %s' % (r['error'], why)) if v == 'GO' else (v, why) for k, (v, why) in r['verdicts'].items()}
    return r


def f(x, n=2):
    return 'n/a' if x is None else '%+.*f' % (n, x)


def markdown(r):
    o = ['# Night gains', ''] + ['- **%s: %s** (%s)' % (k, v, w) for k, (v, w) in r['verdicts'].items()]
    if r['error']:
        o.append('- the rig says: %s' % r['error'])
    o += ['', 'ON minus OFF, ms a frame; bounds are one-sided 95 %.', '',
          '| leg | clean pairs | loop mean (lower, upper) | interval mean (lower, upper) | slow 2 s windows | CPU-limited seconds | render thread busy |', '|---|---|---|---|---|---|---|']
    for k, g in r['legs'].items():
        o.append('| %s | %d of %d | %s (%s, %s) | %s (%s, %s) | %s%s | %s | %s |' % (
            LEGS[k], g['rt']['n'], len(g['pairs']), f(g['rt']['mean']), f(g['rt']['dn']), f(g['rt']['up']), f(g['ft']['mean']), f(g['ft']['dn']), f(g['ft']['up']),
            g['lost']['text'], '; ' + g['cap'] if g['cap'] else '', 'n/a' if g['cpu'] is None else '%.0f %%' % (100 * g['cpu']), 'n/a' if g['busy'] is None else '%.0f %%' % g['busy']))
    e = r['evidence']['es']
    o += ['', 'Empty items: %s of %s items left out a frame; %d check lines, %d with a difference, %d left-out items compared; ended: %s.' % (
        'n/a' if e['left_out'] is None else '%.0f' % e['left_out'], 'n/a' if e['items'] is None else '%.0f' % e['items'], e['checks'], len(e['bad']), e['compared'], e['kills'] or 'no')]
    o += ['- %s' % x for x in e['events']]
    for k in ('ws', 'wt'):
        w = r['evidence'][k]
        o.append('%s: %.0f %% of %d views not drawn, %.0f %% drawn by the direction guard, %.0f %% probed or start guard, %.0f %% drawn because water was seen (%d times).' % (
            LEGS[k], 100 * w['skipped'] / w['views'], w['views'], 100 * w['guard'] / w['views'], 100 * w['probed'] / w['views'],
            100 * w['stock'] / w['views'], w['switches']) if w['views'] else '%s: no counters.' % LEGS[k])
    o += ['', '| pair | loop | interval | not clean |', '|---|---|---|---|']
    o += ['| %s %d | %s | %s | %s |' % (k, p['pair'], f(p['rt'], 3), f(p['ft'], 3), p['why'] or '-') for k, g in r['legs'].items() for p in g['pairs']]
    o += ['', 'Faults: %s' % ({k: v for k, v in r['faults'].items() if v} or 'none')]
    return '\n'.join(o) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    arm = find_arm(a.run)
    if arm:
        r = read(arm)
        md, v = markdown(r), '; '.join('%s %s' % (k, x[0]) for k, x in r['verdicts'].items())
    else:
        r, md, v = {}, '# Night gains: NO DATA\n\nno nightgains arm with marks.tsv\n', 'NO DATA'
    r['verdict'] = v
    with open(os.path.join(a.run, 'readout-nightgains.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    with open(os.path.join(a.run, 'readout-nightgains.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    print(md)
    return 0


if __name__ == '__main__':
    sys.exit(main())
