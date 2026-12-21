r"""readout_fgpace.py: two OFXR questions of one start (fly-r12-fgpace.ps1), F-16C on autopilot (qvbench_i23_f16_ap_nomap.miz), read from OFXR's own flight log.

  py -3 -I readout_fgpace.py --run <round>
  py -3 -I readout_fgpace.py --log <ofxr flight log>      (the tables of a whole log, no verdict; a .prev.log beside it is read first)

Writes <round>\readout-fgpace.md / .json. Exit 0 for any verdict, 2 on bad arguments.

PRE-REGISTERED (written 2026-12-21, before any flight of this item). Every part is cut out by the layer's own records of the key writes (live_settings: 228 the
mode, 1257 triple_depth_keep, 257 cold_busy_wait_us), so no clock of the rig is matched with the log for a verdict.

AMENDED 2026-12-22, before any flight: shorter parts. pacing 6 min each, the last 120 s judged: four late wakes use the depth up, and the log behind the question had two in 50 s.
stutter 6 min each, judged on refused frames and over2x, about 5 a minute in the soaks of 12-14 and 12-17 (209 and 724 refused frames); a stall comes 0.06-0.16 times a minute
there, so stalls and waits are reported and are no condition any more.

1. pacing: `[ofxr] triple_depth_keep` (0257), fixed 3X (triple_frame_gen=1, adaptive_frame_gen=0) with the Smoothness buffer. 6 min at 0, a mission restart, 6 min at 1;
   judged: the last 120 s before the record that ends each part. MEASUREMENTS.md #q-new-dev-ofxr-pacing.
     late  first synthetics handed over late per second (submission_timing result=1, b bits 16-31)
     real  the application's frames per second (the same record, a bits 0-15)
   GO: late >= 5 at 0 and <= 1 at 1, real at 1 no more than 0.3 below 0. IDLE: late at 0 under 1 (the fault did not come; nothing is resolved).
   NO-GO: late >= 5 at 0 and still >= 5 at 1, or late as in GO but real lower by more than 0.3. Else NOT RESOLVED.
   INVALID: under 113 seconds of a window have a record, the layer was not at fixed 3X (latency_status result=3) in 95 % of them, or real at 0 under 28 (no scene of 30 fps).
   Pimax Service's own Missed and Discard per 30 s are reported beside it (its clock is matched by the mark behind each write, 1 s), they decide nothing.
2. stutter: `[ofxr] cold_busy_wait_us` and `prime_busy_wait_us` (0256), both 10000 in leg 1, both 0 in leg 2, 6 min each, a mission restart between them, Auto. The entry in
   MEASUREMENTS.md (#q-new-dev-ofxr-stutters) had the second key at 0 throughout; both together is the order of the night of 2026-12-21, the pass lines are that entry's.
   Left out: from 1 s before each scene change to 20 s after it. Leg 2 begins behind the restart.
     wait     synthesis_busy with flag 16 (a runtime swapchain would be made again): result=2 the wait kept the frame, 1 it ran out
     refused  application frames that passed through (generation_prepare result=19 inside their xrEndFrame), a minute
     stall    an xrEndFrame of 100 ms or more in which a refused frame's runtime swapchain is made again (d3d11_bridge result=9)
     over2x   intervals between xrEndFrame entries over twice the median of the 60 around them, a minute
   PASS: refused in leg 1 at most a fifth of leg 2's, and over2x lower in leg 1: with the counts n1, n2 (the shorter leg's scaled to the longer's time) n2 - n1 at least
   1.645 x sqrt(n1 + n2). FAIL: refused over that fifth, or over2x higher in leg 1 by the same measure. NOT RESOLVED: under 10 refused frames in leg 2 (nothing to stop), or
   over2x not told apart. INVALID: a leg under 5 min.
One bad exit of DCS is named and changes neither: both keys are judged on what the log holds before it.
"""
import argparse, bisect, datetime as dt, glob, json, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)
import readout_fgoffset as fo  # noqa: E402

ITEM = 'fgpace'
WINDOW, FIXED3 = 120.0, 1               # s; live_settings 228's a: 1 triple_frame_gen, 2 adaptive_frame_gen, 4 native_frame_gen
STALL_MS, MIN_LEG = 100.0, 5.0
OPS = ('live_settings', 'submission_timing', 'latency_status', 'scene_change', 'synthesis_busy', 'generation_prepare', 'd3d11_bridge', 'app_end_frame')
WANT = re.compile(r' op=(?:%s) ' % '|'.join(OPS))


def read_log(path):
    """The records of a flight log and of the .prev.log its rotation left, in order of time."""
    prev = re.sub(r'\.log$', '.prev.log', path)
    ev = []
    for p in ([prev] if os.path.exists(prev) else []) + [path]:
        with open(p, encoding='utf-8', errors='replace') as fh:
            ev += fo.events((l for l in fh if WANT.search(l)), OPS)
    return sorted(ev, key=lambda e: e[0])


def key(ev, result):
    """[(ms, new value)] of one live key."""
    return [(e[0], e[4]) for e in ev if e[2] == 'live_settings' and e[3] == result]


def pace(ev, t0, t1):
    """The numbers of one 3X window."""
    s = [e for e in ev if e[2] == 'submission_timing' and e[3] == 1 and t0 <= e[0] < t1]
    m = [e[3] for e in ev if e[2] == 'latency_status' and t0 <= e[0] < t1]
    n = len(s)
    late = [(e[5] >> 16) & 0xFFFF for e in s]
    return dict(t0=t0, t1=t1, seconds=n, late=sum(late) / n if n else None, worst=max(late, default=0), real=sum(e[4] & 0xFFFF for e in s) / n if n else None,
                fixed3=sum(1 for x in m if x == 3) / len(m) if m else 0.0)


def pacing(ev):
    """(verdict, why, windows). The part at 0 ends with the write of 1, the part at 1 with the write that leaves fixed 3X."""
    on = [t for t, v in key(ev, 1257) if v == 1]
    mode = key(ev, 228)
    began = [t for t, v in mode if v == FIXED3]
    if not on or not began:
        return 'NO DATA', 'no write of %s in the log' % ('triple_depth_keep=1' if not on else 'fixed 3X'), []
    off = [t for t, v in mode if t > on[0] and v != FIXED3]
    if not off:
        return 'INVALID', 'the part at 1 has no end in the log', []
    w = [pace(ev, t - WINDOW * 1000, t) for t in (on[0], off[0])]
    a, b = w
    why = 'late %s a second at 0, %s at 1; real frames %s and %s a second' % tuple('-' if x is None else '%.2f' % x for x in (a['late'], b['late'], a['real'], b['real']))
    if began[0] > a['t0']:
        return 'INVALID', 'fixed 3X began less than 2 min before the write of 1', w
    for x, n in zip(w, '01'):
        if x['seconds'] < 113 or x['fixed3'] < 0.95:
            return 'INVALID', 'part %s: %d s with a record, fixed 3X in %.0f %% of them; %s' % (n, x['seconds'], 100 * x['fixed3'], why), w
    if a['real'] < 28:
        return 'INVALID', 'the scene does not hold 30 fps; ' + why, w
    slower = b['real'] < a['real'] - 0.3
    if a['late'] < 1:
        return 'IDLE', why, w
    if a['late'] >= 5 and b['late'] <= 1:
        return ('NO-GO' if slower else 'GO'), why, w
    return ('NO-GO' if a['late'] >= 5 and b['late'] >= 5 else 'NOT RESOLVED'), why, w


def leg(ev, t0, t1):
    """The numbers of one stutter leg from t0 to t1, the scene changes cut out."""
    cut = [(e[0] - e[3] - 1000.0, e[0] + 20000.0) for e in ev if e[2] == 'scene_change']
    ok = lambda t: t0 <= t < t1 and not any(a <= t < b for a, b in cut)
    fr = [(e[0] - e[7] / 1000.0, e[0]) for e in ev if e[2] == 'app_end_frame' and e[1] == 'E']
    fr = [f for f in fr if ok(f[0])]
    at = [f[0] for f in fr]
    def frames(op, result):
        out = set()
        for e in ev:
            if e[2] == op and e[3] == result:
                k = bisect.bisect_right(at, e[0]) - 1
                if k >= 0 and e[0] <= fr[k][1] + 0.5:
                    out.add(k)
        return out
    refused, made = frames('generation_prepare', 19), frames('d3d11_bridge', 9)
    stalls = [fr[k][1] - fr[k][0] for k in sorted(refused & made) if fr[k][1] - fr[k][0] >= STALL_MS]
    gap = [b - a for a, b in zip(at, at[1:])]
    minutes = sum(g for g in gap if g < 1000.0) / 60000.0
    over = sum(1 for i, g in enumerate(gap) if g < 1000.0 and g > 2 * statistics.median(gap[max(0, i - 30):i + 31]))
    cold = [e[3] for e in ev if e[2] == 'synthesis_busy' and e[3] in (1, 2) and (e[5] >> 8) & 16 and ok(e[0])]
    per = lambda n: n / minutes if minutes else 0.0
    return dict(minutes=minutes, frames=len(fr), waits=len(cold), kept=sum(1 for r in cold if r == 2), refused=per(len(refused)), refusedFrames=len(refused),
                stalls=len(stalls), worstStall=max(stalls, default=0.0), over2x=per(over))


def stutter(ev):
    """(verdict, why, legs): leg 1 between the writes of 10000 and 0 of cold_busy_wait_us, leg 2 from the restart behind that to the next write (the end mark) or the log's end."""
    k = key(ev, 257)
    on = [t for t, v in k if v == 10000]
    off = [t for t, v in k if on and t > on[0] and v == 0]
    if not on or not off:
        return 'NO DATA', 'no write of cold_busy_wait_us=%s in the log' % ('10000' if not on else '0 behind it'), []
    end = [t for t, _ in k if t > off[0]]
    sc = [e[0] for e in ev if e[2] == 'scene_change' and off[0] < e[0] < off[0] + 120000]
    a = leg(ev, on[0], off[0])
    b = leg(ev, sc[-1] if sc else off[0], end[0] if end else ev[-1][0])
    f = lambda x: '%d waits (%d kept), %.2f refused, %d stalls (worst %.0f ms), %.2f over 2x' % (x['waits'], x['kept'], x['refused'], x['stalls'], x['worstStall'], x['over2x'])
    why = 'per minute: at 10000 %s; at 0 %s' % (f(a), f(b))
    if min(a['minutes'], b['minutes']) < MIN_LEG:
        return 'INVALID', 'legs of %.1f and %.1f min; %s' % (a['minutes'], b['minutes'], why), [a, b]
    if b['refusedFrames'] < 10:
        return 'NOT RESOLVED', 'under 10 refused frames at 0; ' + why, [a, b]
    m = max(a['minutes'], b['minutes'])
    n1, n2 = a['over2x'] * m, b['over2x'] * m
    line = 1.645 * (n1 + n2) ** 0.5
    if a['refused'] > b['refused'] / 5 or (n1 > n2 and n1 - n2 >= line):
        return 'FAIL', why, [a, b]
    return ('PASS' if n2 > n1 and n2 - n1 >= line else 'NOT RESOLVED'), why, [a, b]


SRV = re.compile(r'\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\].*?fps:\(a:([\d.]+).*?Missed:\(a:(\d+).*?Discard:\(a:(\d+)')


def pimax(arm, ev, windows):
    """Pimax Service's Missed and Discard of the application per 30 s in each window, or [] when a file or the mark is not there."""
    try:
        with open(os.path.join(arm, 'marks.tsv'), encoding='utf-8-sig') as fh:
            mark = {p[2]: p[0] for p in (l.rstrip('\n').split('\t') for l in fh) if len(p) > 2}
        wall = dt.datetime.fromisoformat(re.sub(r'(\.\d{6})\d*(.*)$', r'\1', mark['keep 1']))
        ms = [t for t, v in key(ev, 1257) if v == 1][0]
        out = []
        with open(os.path.join(arm, 'pvr_srv_log.txt'), encoding='utf-8', errors='replace') as fh:
            rows = [(dt.datetime.strptime(m[1], '%y-%m-%d %H:%M:%S.%f'), int(m[3]), int(m[4])) for m in map(SRV.search, fh) if m]
        for w in windows:
            a, b = (wall + dt.timedelta(milliseconds=w[q] - ms) for q in ('t0', 't1'))
            r = [x for x in rows if a <= x[0] < b]
            out.append([30.0 * sum(x[i] for x in r) / len(r) for i in (1, 2)] if len(r) > 60 else None)
        return out
    except (OSError, KeyError, IndexError, ValueError):
        return []


def early_main(argv):
    """The rig's watchdog a minute into fixed 3X, only when the start has no other part: 3X not in force, or no 30 fps, ends it."""
    ap = argparse.ArgumentParser()
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--arm', required=True)
    a, _ = ap.parse_known_args(argv)
    import early
    logs = sorted((p for p in glob.glob(os.path.join(a.arm, 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')), key=os.path.getsize)
    ev = read_log(logs[-1]) if logs else []
    w = pace(ev, ev[-1][0] - 30000, ev[-1][0]) if ev else None
    if not w or w['seconds'] < 20:
        return early.finish([], ['too few records in the snapshot: not judged here (the read-out decides)'])
    said = 'fixed 3X in %.0f %% of the last 30 s, %.1f real frames a second, %.2f late' % (100 * w['fixed3'], w['real'], w['late'])
    return early.finish([said] if w['fixed3'] < 0.9 or w['real'] < 28 else [], [said])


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
    a = ap.parse_args(argv)
    if a.log:
        ev = read_log(a.log)
        x = leg(ev, ev[0][0], ev[-1][0])
        print('whole log: ' + ', '.join('%s %s' % (k, round(v, 2)) for k, v in x.items()))
        m = [(e[0], e[3]) for e in ev if e[2] == 'latency_status']
        i = 0
        while i < len(m):                                                    # each stretch of a minute or more at fixed 3X
            j = i
            while j < len(m) and m[j][1] == m[i][1]:
                j += 1
            if m[i][1] == 3 and m[j - 1][0] - m[i][0] >= 60000:
                print('fixed 3X: ' + ', '.join('%s %s' % (k, round(v, 2)) for k, v in pace(ev, m[i][0], m[j - 1][0]).items()))
            i = j
        print('pacing: %s, %s' % pacing(ev)[:2])
        print('stutter: %s, %s' % stutter(ev)[:2])
        return 0
    if not a.run or not os.path.isdir(a.run):
        print('--run <round> or --log <file> is needed')
        return 2
    arms = sorted(glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_*')))
    logs = [p for p in glob.glob(os.path.join(arms[-1], 'ofxr-bridge-flight-*.log')) if not p.endswith('.prev.log')] if arms else []
    try:
        parts = json.load(open(os.path.join(arms[-1], 'run.json'), encoding='utf-8-sig')) if arms else {}
    except (OSError, ValueError):
        parts = {}
    res = {}
    if logs:
        ev = read_log(max(logs, key=os.path.getsize))
        labels = open(os.path.join(arms[-1], 'marks.tsv'), encoding='utf-8-sig').read() if os.path.exists(os.path.join(arms[-1], 'marks.tsv')) else ''
        for name, fn in (('pacing', pacing), ('stutter', stutter)):
            v, why, w = fn(ev)
            if v == 'NO DATA' and '\t' + name not in labels:
                v, why = 'NOT FLOWN', 'this start had no such part'
            res[name] = dict(verdict=v, why=why, windows=w)
        pm = pimax(arms[-1], ev, res['pacing']['windows'])
        for w, p in zip(res['pacing']['windows'], pm):
            w['pimaxPer30s'] = p
        if any(pm):
            res['pacing']['why'] += '; Pimax Missed / Discard per 30 s: ' + ', '.join('%s: %s' % (n, '-' if p is None else '%.0f / %.0f' % tuple(p)) for n, p in zip(('at 0', 'at 1'), pm))
    v = '; '.join(f'{n} {r["verdict"]}' for n, r in res.items()) or 'NO DATA'
    if res and all(r['verdict'] in ('NO DATA', 'NOT FLOWN') for r in res.values()):
        v = 'NO DATA (' + v + ')'
    md = [f'# readout {ITEM}: {v}', ''] + [f'**{n}: {r["verdict"]}**, {r["why"]}' for n, r in res.items()]
    if parts.get('error'):
        md += ['', f'the rig said: {parts["error"]}']
    for n, r in res.items():
        md += [''] + [f'- {n} {i + 1}: ' + ', '.join(f'{k} {round(x, 2) if isinstance(x, float) else x}' for k, x in w.items()) for i, w in enumerate(r['windows'])]
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, parts=res), fh, indent=1, default=str)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
