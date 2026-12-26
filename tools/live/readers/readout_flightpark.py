"""readout_flightpark.py (2026-12-23, before any flight): [D3D] EmptyItemSkipFlight 1 minus 0, parked and at 8 and 16 m/s, and the out-of-view part after a stop (fly-r12-flightpark.ps1).

  py -3 -I readout_flightpark.py --run <round or arm folder>     writes readout-flightpark.md / .json there; exit 0 with any verdict
  py -3 -I readout_flightpark.py --early --arm <run>\\early       the watchdog: did a list run with each value? exit 3 = stop

Per place, ms a frame of render thread, plus = 1 costs more than 0; blocks 0 11 0 parked, 1 0 0 1 slow, 32 s each, the first 2 s dropped:
  account  DECIDES. The engine's own split: 32 frames with items left out alternate with 32 of DCS's; saved minus the watch (its "net"), minus the render time of the lists' checks ("check cost"), over all
           frames; time without a list counts as nothing saved. Each block is cut in three parts of 10 s, each against the same part (slow: the same piece of the arc) of its neighbour with the other value:
           6 differences a place. Parts of one block are not quite independent.
  loop     GUARD only: the whole render-thread loop (rt_us of "small exact2"), too noisy for 0.05 ms. A mean more than 0.5 ms worse = something the account does not see: the place stays OPEN.
  NOT measured, no verdict on it: what the worker threads take. With 1 they make a new list every few seconds of flight; with 0 only after a stop.
SkipHiddenWater is 3 in all places, as users have it. The gate (--early, before the first block): a list within 60 s of the cockpit, and no log line "past DCS's buffer classes".
Behind the places, parked with value 1: SkipHiddenWater 0 3 3 0, 32 s each: 3 minus 0 of the loop, and the engine's own lines (net, watch) of both. Reported, no verdict.
UPLOADS FAIL: the water skip's upload line (running totals of the start) says for any buffer role that an upload was not kept or an old one put back, or the "past" line came. It goes before all else but a fault.
Rule, written before the flight. A place is
  OK      the account's upper one-sided 95 % bound is at or below 0.05 ms, and the guard is quiet
  LOSES   the account's lower bound is above 0 and its mean above 0.05
  OPEN    else: only that place is flown again (-Places)
STAYS ON: all flown places OK. BY SPEED: a slow place LOSES and parked does not: the engine must choose by speed; the table says where. PARKED LOSES. OPEN: else. FAULT: the lever ended itself, or a fault.
The stop (35 s at 100 m/s, then standing, value 1): BACK when the log says a list with the out-of-view part ('view part: on') within 15 s of the stop and a later log window leaves such items out;
NOT BACK: else; NOT TESTED: the part never went off at 100 m/s, or the lever did not run there. NOT BACK ends as STOP FAILS whatever the places say; NOT TESTED leaves STAYS ON as OPEN."""
import argparse
import glob
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_nightgains as ng  # noqa: E402

LIMIT, GROSS, FIRST_CHECK = 0.05, 0.5, re.compile(r'empty items skip: check done phase=1 ')
ON = re.compile(r'empty items lever: on, .*?flight=(\d)')
RUN = re.compile(r'empty items skip: run frames=(\d+) list=\d+ loop_ms=([\d.]+) interval_ms=([\d.]+) .*? left_out=([\d.]+) ')
SPLIT = re.compile(r'empty items skip: split frames=.*? net=(-?[\d.]+) ')
VIEW = re.compile(r'empty items skip: view frames=(\d+) .*?left_out=([\d.]+) ')
COST = re.compile(r'empty items skip: check cost .*? frames=(\d+) calls_made=\d+ render_ms=([\d.]+)')
SPEED = re.compile(r'along the way made in .*?speed=(\d+) m/s')
KILL = re.compile(r'KILLED: .*|latched off.*', re.I)
PLACES = [('parked', 'fp'), ('8 m/s', 'v8'), ('16 m/s', 'v16')]
PART_ON, BACK_SEC = re.compile(r'empty items lever: list (\d+) view part: on'), 15.0


def lines_of(tl):
    """The lever's log windows [dict(a, b, frames, ms, left, net, view)], not the rest of a cut one that is printed as the lever goes on again; and the checks [(a, b, render ms)]."""
    ons = [t for t, l in tl if ON.search(l)]
    late = lambda t: any(abs((t - x).total_seconds()) <= 0.1 for x in ons)  # noqa: E731
    w, checks, iv = [], [], 18.0
    for t, l in tl:
        if 'empty items skip: ' not in l or late(t):
            continue
        m = RUN.search(l)
        if m:
            iv = float(m.group(3)) or iv
            w.append(dict(a=t - ng.S(int(m.group(1)) * iv / 1000), b=t, frames=int(m.group(1)), left=float(m.group(4)), net=None, view=0.0, loop=float(m.group(2))))
        m = SPLIT.search(l)
        if m and w and (t - w[-1]['b']).total_seconds() < 0.1:
            w[-1]['net'] = float(m.group(1))
        m = VIEW.search(l)
        if m and w and (t - w[-1]['b']).total_seconds() < 0.1:
            w[-1]['view'] = float(m.group(2))
        m = COST.search(l)
        if m:
            checks.append((t - ng.S(int(m.group(1)) * iv / 1000), t, float(m.group(2))))
    return w, checks


def over(a, b, s, e):
    return max(0.0, (min(b, e) - max(a, s)).total_seconds())


def account(w, checks, fps, s, e):
    """What the lever saves a frame in [s, e], or None: the net of the windows wholly inside, for the share of the time a list ran, minus the checks."""
    sec = (e - s).total_seconds()
    ran = sum(over(x['a'], x['b'], s, e) for x in w)
    n = [(over(x['a'], x['b'], s, e), x['net']) for x in w if x['net'] is not None and over(x['a'], x['b'], s, e) >= 0.5 * (x['b'] - x['a']).total_seconds() > 0]
    if sec <= 0 or not fps or (ran > 0.3 * sec and not n):
        return None
    net = sum(a * b for a, b in n) / sum(a for a, _ in n) if n else 0.0
    ms = sum(r * over(a, b, s, e) / max(0.001, (b - a).total_seconds()) for a, b, r in checks)
    return net * min(1.0, ran / sec) - ms / (sec * fps)


def blocks(arm, tl, tm, mk, w, checks, name, settle, parts):
    out = {}
    for lab, word, s, e, m in rb.block_windows(mk, r'^%s \d+ (?P<w>on|off)$' % name, settle):
        k = int(lab.split()[1])
        last = [(t, x.group(1)) for t, l in tl for x in [ON.search(l)] if x and t <= s]
        why = [] if last and last[-1][1] == ('1' if word == 'on' else '0') else ['the lever says flight=%s' % (last[-1][1] if last else 'nothing')]
        if last and not any(last[-1][0] < t <= s for t, l in tl if FIRST_CHECK.search(l)):
            why.append('its first check was not over')
        why += list(rb2.dirty(tm, s, e, arm, m))
        p = rb2.perf_in(tm, s, e)
        fps = statistics.fmean(x['fps'] for x in p) if p else None
        rt, _ = rb2.rt_in(tm, s, e)
        cut = [s + (e - s) * i / parts for i in range(parts + 1)]
        ran = [x for x in w if over(x['a'], x['b'], s, e) > 0]
        out[k] = dict(w=word, why=why, rt=rt, fps=fps, acc=[account(w, checks, fps, a, b) for a, b in zip(cut, cut[1:])], left=statistics.fmean(x['left'] for x in ran) if ran else 0.0,
                      view=statistics.fmean(x['view'] for x in ran) if ran else 0.0, speed=[int(x.group(1)) for t, l in tl if s <= t <= e for x in [SPEED.search(l)] if x])
    return out


def pairs(b, get):
    """1 minus 0 of the neighbours 1-2, 3-4, ..."""
    d = []
    for k in range(1, len(b) + 1, 2):
        x, y = b.get(k), b.get(k + 1)
        if x and y and x['w'] != y['w'] and not x['why'] and not y['why']:
            on, off = (x, y) if x['w'] == 'on' else (y, x)
            d += [i - j for i, j in zip(get(on), get(off)) if i is not None and j is not None]
    return ng.stats(d)


def place(acc, loop, flown):
    if not flown:
        return 'NOT FLOWN'
    if acc['up'] is None:
        return 'OPEN'
    if acc['dn'] > 0 and acc['mean'] > LIMIT:
        return 'LOSES'
    return 'OK' if acc['up'] <= LIMIT and loop['mean'] is not None and loop['mean'] <= GROSS else 'OPEN'


def overall(v):
    v = {k: x for k, x in v.items() if x != 'NOT FLOWN'}
    if v.get('parked') == 'LOSES':
        return 'PARKED LOSES'
    if 'LOSES' in v.values():
        return 'BY SPEED'
    if not v:
        return 'STOP ONLY'
    return 'STAYS ON' if all(x == 'OK' for x in v.values()) else 'OPEN' + ''.join(' ' + k for k, x in v.items() if x == 'OPEN')


def after_stop(tl, mk, w):
    """(BACK | NOT BACK | NOT TESTED, why)"""
    at = {lab: t for t, lab in mk}
    if 'fast' not in at or 'stop' not in at or 'stop over' not in at:
        return 'NOT TESTED', 'not flown'
    stop, end = at['stop'], at['stop over']
    fast = [x for x in w if x['a'] >= at['fast'] + ng.S(15) and x['b'] <= stop]
    if not fast:
        return 'NOT TESTED', 'no log window of the lever at speed'
    if any(x['view'] > 0 for x in fast):
        return 'NOT TESTED', 'the out-of-view part was on at speed'
    on = [t for t, l in tl if stop < t <= end and PART_ON.search(l)]
    if not on:
        return 'NOT BACK', 'no list with the out-of-view part in the %.0f s behind the stop' % (end - stop).total_seconds()
    sec = (on[0] - stop).total_seconds()
    use = [(x['b'] - stop).total_seconds() for x in w if x['b'] > on[0] and x['b'] <= end and x['view'] > 0]
    said = 'list with the part %.1f s after the stop, %s' % (sec, 'items left out by it in the log window that ended at %.1f s' % use[0] if use else 'but it left nothing out')
    return ('BACK' if sec <= BACK_SEC and use else 'NOT BACK'), said


PAST = "past DCS's buffer classes"
UPS = re.compile(r'water skip: uploads in a block, by buffer, kept .*? / not kept / put back old:(.*); from no buffer class (\d+)')
OWN = re.compile(r'empty items skip: own frames=(\d+) watch_ms=([\d.]+)')
WMODE = re.compile(r'water skip: \[Water\] SkipHiddenWater=(\d) \(')


def uploads(tl):
    """(fails or None when the line is missing, what it says)"""
    past = sum(PAST in l for _, l in tl)
    m = [x for _, l in tl for x in [UPS.search(l)] if x]
    if not m:
        return (True if past else None), '%d "past" lines; NO upload line in the log' % past
    role = re.findall(r'\s*([^,]+?) (\d+)/(\d+)/(\d+)', m[-1].group(1))
    bad = any(int(b) or int(c) for _, _, b, c in role) or not role
    return bool(past or bad), '%d "past" lines; kept / not kept / put back old: %s; from no buffer class %s' % (past, ', '.join('%s %s/%s/%s' % x for x in role) or m[-1].group(1)[:200], m[-1].group(2))


def water(arm, tl, tm, mk, w):
    """SkipHiddenWater 3 minus 0 beside the running list: a report, no verdict."""
    b = {}
    for lab, word, s, e, m in rb.block_windows(mk, r'^water \d+ (?P<w>on|off)$', 5.0):
        got = [x.group(1) for t, l in tl if t <= s for x in [WMODE.search(l)] if x]
        why = [] if got and got[-1] == ('3' if word == 'on' else '0') else ['SkipHiddenWater is %s' % (got[-1] if got else 'not in the log')]
        why += list(rb2.dirty(tm, s, e, arm, m))
        q = [x for x in w if x['a'] >= s and x['b'] <= e]
        own = [float(x.group(2)) for t, l in tl if s + ng.S(5) <= t <= e for x in [OWN.search(l)] if x]
        if not any(x['left'] > 0 for x in q):
            why.append('no list was running')
        cut = [s + (e - s) * i / 3 for i in range(4)]
        b[int(lab.split()[1])] = dict(w=word, why=why, rt=[rb2.rt_in(tm, x, y)[0] for x, y in zip(cut, cut[1:])], net=statistics.fmean(x['net'] for x in q if x['net'] is not None) if any(x['net'] is not None for x in q) else None,
                                      own=statistics.fmean(own) if own else None)
    if not b:
        return dict(said='not flown')
    d = pairs(b, lambda x: x['rt'])
    mean = lambda o, q: statistics.fmean([x[q] for x in b.values() if x['w'] == o and x[q] is not None] or [float('nan')])  # noqa: E731
    return dict(loop=d, said='loop %s ms (%s to %s, %d differences), the lever\'s net with 0 / 3 %.3f / %.3f, its watch %.4f / %.4f ms%s' % (ng.f(d['mean'], 3), ng.f(d['dn'], 3), ng.f(d['up'], 3), d['n'], mean('off', 'net'), mean('on', 'net'), mean('off', 'own'),
                mean('on', 'own'), ''.join('; not clean, block %d: %s' % (k, ', '.join(x['why'])) for k, x in b.items() if x['why'])))


def read(arm):
    tl, mk = rb.timed(arm, rb.lines(rb.qvlog(arm))), rb.marks(arm)
    tm = [(t, l) for t, l in tl if 'perf: ' in l or 'small exact2' in l]
    w, checks = lines_of(tl)
    last = next((t for t, lab in mk if lab == 'water warm'), mk[-1][0] if mk else None)   # behind it: the water part, no fault of a place
    r = dict(water=water(arm, tl, tm, mk, w), places={}, error=rb.run_json(arm).get('error'), faults=[l[:220] for t, l in tl if mk and mk[0][0] <= t <= last and ('empty items' in l and KILL.search(l) or ng.FAULT.search(l))])
    for name, mark in PLACES:
        a = b = blocks(arm, tl, tm, mk, w, checks, mark, 2.0, 3)
        acc, lo = pairs(b, lambda x: [None if y is None else -y for y in x['acc']]), pairs(a, lambda x: [x['rt']])
        mean = lambda z, word, q: statistics.fmean([x[q] for x in z.values() if x['w'] == word and x[q] is not None] or [0.0])  # noqa: E731
        saved = {o: statistics.fmean([y for x in b.values() if x['w'] == o and not x['why'] for y in x['acc'] if y is not None] or [0.0]) for o in ('off', 'on')}
        r['places'][name] = dict(verdict=place(acc, lo, bool(b)), account=acc, loop=lo, saved=saved, left={o: mean(b, o, 'left') for o in ('off', 'on')}, view={o: mean(b, o, 'view') for o in ('off', 'on')},
                                 fps=statistics.fmean([x['fps'] for x in a.values() if x['fps']] or [0.0]), speeds=sorted({s for x in list(a.values()) + list(b.values()) for s in x['speed']}),
                                 unclean=['%s %d: %s' % (mark, k, ', '.join(x['why'])) for k, x in b.items() if x['why']])
    r['verdict'] = ('FAULT: ' + r['faults'][0]) if r['faults'] else overall({k: x['verdict'] for k, x in r['places'].items()})
    r['stop'], r['stopWhy'] = after_stop(tl, mk, w)
    if not r['faults']:
        r['verdict'] = 'STOP FAILS (places: %s)' % r['verdict'] if r['stop'] == 'NOT BACK' else 'OPEN (places: STAYS ON; the stop was not tested)' if r['stop'] == 'NOT TESTED' and r['verdict'] == 'STAYS ON' else r['verdict']
    if r['verdict'] == 'STOP ONLY':
        r['verdict'] = 'STOP ' + r['stop']
    r['uploadsFail'], r['uploads'] = uploads(tl)
    if r['uploadsFail'] and not r['faults']:
        r['verdict'] = 'UPLOADS FAIL (else: %s)' % r['verdict']
    r['headsetHz'] = [float(m.group(1)) for _, l in tl for m in [re.search(r'perf: headset at ([\d.]+) Hz', l)] if m][-1:]
    return r


def markdown(r):
    q = lambda s: '%s (%s, %s), %d' % (ng.f(s['mean'], 3), ng.f(s['dn'], 3), ng.f(s['up'], 3), s['n'])  # noqa: E731
    o = ['# EmptyItemSkipFlight 1 against 0: %s' % r['verdict'], '', '1 minus 0, ms a frame of render thread, plus = 1 is worse; (lower, upper one-sided 95 % bound), number of differences. Allowed: 0.05. The account decides, the loop is a guard (0.5). What the worker threads take is not measured.', '',
         '| place | reads | account | loop | the lever saves with 0 / 1 | left out a frame 0 / 1 | of them out of view 0 / 1 | fps | speeds in the log |', '|---|---|---|---|---|---|---|---|---|']
    for k, x in r['places'].items():
        o.append('| %s | %s | %s | %s | %.3f / %.3f | %.0f / %.0f | %.0f / %.0f | %.0f | %s |' % (k, x['verdict'], q(x['account']), q(x['loop']), x['saved']['off'], x['saved']['on'], x['left']['off'], x['left']['on'],
                                                                                        x['view']['off'], x['view']['on'], x['fps'], ' '.join(map(str, x['speeds'])) or '-'))
    o += ['', 'After the stop: %s, %s.' % (r['stop'], r['stopWhy'])]
    o += ['', 'SkipHiddenWater 3 minus 0, parked, value 1: %s.' % r['water']['said'], '', 'Uploads of the water skip, whole start: %s.' % r['uploads']]
    o += ['', 'Headset: %s Hz. The rig says: %s.' % (r['headsetHz'][0] if r['headsetHz'] else '?', r['error'] or 'nothing')] + ['- not clean, %s' % x for p in r['places'].values() for x in p['unclean']] + ['- fault: %s' % x for x in r['faults'][:5]]
    return '\n'.join(o) + '\n'


def early_main(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    w, _ = lines_of(tl)
    ons = [(t, m.group(1)) for t, l in tl for m in [ON.search(l)] if m]
    past = [t for t, l in tl if PAST in l]
    if past:
        probs.append('%d lines "%s", the first at %s' % (len(past), PAST, past[0].time()))
    mk = rb.marks(a.arm)
    seat = next((t for t, lab in mk if re.match(r'orbit seq \d+ F1$', lab)), None)
    made = [t for t, l in tl if re.search(r'empty items lever: list \d+ (?:along the way )?made in ', l)]
    if not made or (seat and (made[0] - seat).total_seconds() > 60):
        probs.append('the first list: %s' % ('none' if not made else '%.0f s after the cockpit' % (made[0] - seat).total_seconds()))
    else:
        info.append('first list at %s' % made[0].time())
    for v in ('01' if any(lab == 'look' for _, lab in mk) else ''):   # the second look: both values have run
        got = [x for x in w if x['left'] > 0 and [y for t, y in ons if t <= x['a']][-1:] == [v]]
        (info if got else probs).append('flight=%s: %s' % (v, '%d windows, %.0f items left out, %.0f of them out of view' % (len(got), got[-1]['left'], got[-1]['view']) if got else 'no list left anything out'))
    probs += [l[:200] for _, l in tl if 'empty items' in l and KILL.search(l)]
    return early.finish(probs, info)


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    a = ap.parse_args(argv)
    arms = [a.run] if os.path.exists(os.path.join(a.run, 'marks.tsv')) else [os.path.dirname(p) for p in glob.glob(os.path.join(glob.escape(a.run), 'rig', 'flightpark_*', 'marks.tsv'))]
    r = read(max(arms, key=os.path.getmtime)) if arms else dict(verdict='NO DATA')
    md = markdown(r) if arms else '# EmptyItemSkipFlight: NO DATA\n'
    with open(os.path.join(a.run, 'readout-flightpark.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    with open(os.path.join(a.run, 'readout-flightpark.md'), 'w', encoding='utf-8') as fh:
        fh.write(md)
    print(md)
    return 0


if __name__ == '__main__':
    if '--early' in sys.argv:
        import early
        sys.exit(early.guarded(early_main, sys.argv[1:]))
    sys.exit(main())
