r"""readout_panels.py: OFXR 0241 (GitHub #79), two panels of another program beside the Smoothness buffer, Auto with Only when needed.

  py -3 -I readout_panels.py --run <round> [--dcs-logs <folder>]
  py -3 -I readout_panels.py --early --arm <run>\early --item panels --arm-name off|on     (the rig's watchdog step)
  py -3 -I readout_panels.py --log <ofxr flight log>     (the table only)
  py -3 -I readout_panels.py --check <a log of the report> <a log of ours without panels>

PRE-REGISTERED (2026-12-17, third design, before its flight). Two DCS starts from DCS's menu, 30 s in it, F-16 on autopilot, Auto, Only when needed
(cadence_preference 2), DLSS 5 on, the same OFXR DLL; 'off' has cadence_accountable=0 (the buffer's pacing before 0241), 'on' has 1 (the default).
tools\rig\panel-layer adds two quads to every frame from DCS's first one on, then, switched live, without 45 s, with 60, without 40. OFXR records the layers of
each of the application's frames (app_end_frame c); a stretch "with" has three or more (without the panels: one or two). The first 5 s of a stretch are
left out; of the first one, which holds the menu and the load, its last 60 s are read. Read per stretch, from OFXR's log alone:
  three   share of the application's frames shown over 3 refreshes, %
  late    share of the first synthetics handed over more than 2 ms after their refresh, the presenter's own pacing left out, %
  fps     the application's frames a second;   own   its time between xrEndFrame's return and the next one, p50, ms
  back    the application's frames told a time under half a refresh after the last one's;   latency  from xrWaitFrame's return to its real image's refresh, ms
  holds   the buffer's hold per second (presenter_transition 406); without: the same refused (402);   moved   the releases moved a slot earlier (802)
  left    1X left (adaptive_switch 9, 10, 11), by_load the 11s: the report leaves 1X by the load, after which missed slots alone lead to 3X
INVALID: a start without both stretches "with" of at least 30 s read, the log lost records in them, a 406 in one (the hold worked: the panels did not do
what the report's did), in the first under 5 of the 402 a second (the hold refused), the rig or the exit failed, or |own| apart by more than 1.5 ms between the starts (another scene).
Two questions, both answered by every valid round.
HARM (can 0241 stay; judged whatever 'off' shows). Any of these in 'on' = NO-GO:
  with panels, first or second stretch: late more than 3 points over 'off'; fps more than 2 % under 'off'; latency more than 5.5 ms (half a refresh) over 'on's
  own first stretch without panels, where the buffer's hold works and the latency is the one the buffer is made for, or more than 11.1 ms (one refresh) over 'off';
  without panels, both stretches: late more than 3 points, latency more than 5.5 ms over 'off', fps more than 2 % under, back more than 3 more, the hold over
  3 a second (stuck; rounds of 14 and 16 December: 0 to 2.2);   anywhere: more 802 than times 1X was left, and three.
  three more than 3 points over 'off' with late inside its limit = NOT RESOLVED: round 20261216-1330 went to 3X by itself, without panels, late 2 to 5 %.
  The latency with panels: in round 20261217-0517 62.9 to 64.6 ms with the first synthetics in time and 57.2 to 58.5 late at 7 to 9.5 ms of work, both in one
  'off' start with other release offsets; the call chain gave 0241 107 to 114 ms against 118 and 119 for the buffer without a panel. So about 5 ms over 'off'
  is expected and is an estimate, not a limit.
CURE (only where 'off' shows the fault in the first stretch with the panels; each half by itself):
  late images: 'off' late >= 50 %: 'on' late <= 10 % and at least one 802 since the log's start; late >= 50 % = NO-GO; between = NOT RESOLVED.
  3X: 'off' three >= 50 %: 'on' three <= 10 %; over that with late <= 10 % = NOT RESOLVED (another cause), else NO-GO.
GO: no harm, and both halves shown and cured. CAN STAY: no harm, and a half not shown (the reasons say which); the shown one cured.
Seen before the flight: rounds 20261217-0328 (90 fps, no generated frames) and -0517 ('off' alone: late 100 %, three 0.4 %: the late half was there).
A verdict ends with exit code 0, NO DATA and INVALID with 3. The gate in flight (after the first stretch with) ends a start only for broken data: no panels
seen, a 406 with them, no 402. The fault missing in 'off' ends nothing."""
import argparse, glob, json, os, re, statistics, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
ITEM, SKIP, MIN_S = 'panels', 5000.0, 30.0
WITH = 3                # layers: DCS behind Quad Views gives OFXR one or two, the panels are two more
RX = re.compile(r'ms=([\d.]+) tid=\d+ phase=(.) op=(\w+) result=(-?\d+) dur_us=(\d+) a=(-?\d+) b=(-?\d+) c=(-?\d+)')


def read(path):
    """(application frames [(ms, layers, own ms or None)], real images [(ms, refreshes, late ms)], records [(ms, code)], lost [ms])."""
    app, real, rec, lost = [], [], [], []
    back = wait = None
    pace, shown = 0.0, []
    with open(path, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            m = RX.search(line)
            if not m:
                continue
            t, ph, op, r, a, b, c = float(m[1]), m[2], m[3], int(m[4]), int(m[6]), int(m[7]), int(m[8])
            if op == 'app_end_frame':
                if ph == 'B':
                    app.append((t, c, None if back is None else t - back, b))
                else:
                    back = t
            elif op == 'internal_wait_frame' and ph == 'E':
                wait = t
            elif op == 'presenter_pace':
                pace = a / 1000.0
            elif op == 'presenter_submission' and wait is not None:
                shown.append(t - wait - pace)
                pace = 0.0
                if c == 1:
                    real.append((t, len(shown), shown[0]))
                    shown = []
            elif (op == 'presenter_transition' and r in (402, 406, 802)) or (op == 'adaptive_switch' and r in (9, 10, 11)):
                rec.append((t, r))
            elif op == 'logger' and b == 3 and a:
                lost.append(t)
    return app, real, rec, lost


def stretches(app):
    """[(with panels, start, end)] of the flight. The first one holds the menu and the load: its last 60 s. [] when no frame has the panels."""
    many = [(x[0], x[1] >= WITH) for x in app if x[1]]
    if not any(x for _, x in many):
        return []
    out = []
    for t, x in many:
        if not out or out[-1][0] != x:
            out.append([x, t, t])
        out[-1][2] = t
    out = [s for s in out if s[2] - s[1] > 8000]
    while out and not out[0][0]:            # before the panels: nothing is judged there
        out.pop(0)
    if out:
        out[0][1] = max(out[0][1], out[0][2] - 60_000 - SKIP)
    return [tuple(s) for s in out]


def row(data, t0, t1):
    app, real, rec, lost = data
    a = [x for x in app if t0 <= x[0] < t1]
    r = [x for x in real if t0 <= x[0] < t1]
    made = [x for x in r if x[1] >= 2]
    own = [x[2] for x in a if x[2] is not None]
    s = max(1e-9, (t1 - t0) / 1000)
    pc = lambda v: 100 * sum(v) / len(v) if v else None
    return dict(seconds=s, frames=len(a), three=pc([x[1] >= 3 for x in r]), late=pc([x[2] > 2 for x in made]), fps=len(a) / s,
                own=statistics.median(own) if own else None, holds=sum(c == 406 for t, c in rec if t0 <= t < t1) / s,
                without=sum(c == 402 for t, c in rec if t0 <= t < t1) / s, moved=sum(c == 802 for t, c in rec if t0 <= t < t1),
                back=sum(y[3] - x[3] < 5_000_000 for x, y in zip(a, a[1:])), lost=sum(t0 <= t < t1 for t in lost))


def table(path):
    import readout_fgoffset as fg
    data = read(path)
    with open(path, encoding='utf-8', errors='replace') as fh:
        ev = fg.events(fh)
    off = [e[4] / 1e6 - e[0] for e in ev if e[2] == 'internal_wait_frame' and e[1] == 'E' and e[4] > 0]
    seen = fg.latencies(ev, min(off)) if off else []
    out = []
    start = data[0][0][0] if data[0] else 0.0
    for x, t0, t1 in stretches(data[0]):
        d = row(data, t0 + SKIP, t1)
        d['panels'], d['start'] = x, t0
        lat = [v for t, v in seen if t0 + SKIP <= t < t1]
        d['latency'] = statistics.fmean(lat) if len(lat) > 100 else None
        # a re-phase falls in the first seconds with the panels, which the shares leave out: for the first stretch from the log's start
        d['moved'] = sum(c == 802 for t, c in data[2] if (t0 if out else start) <= t < t1)
        d['left'], d['by_load'] = (sum(c in k for t, c in data[2] if (t0 if out else start) <= t < t1) for k in ((9, 10, 11), (11,)))
        out.append(d)
    return out


def broken(tab, need=2):
    bad, w = [], [x for x in tab if x['panels']]
    if len([x for x in w if x['seconds'] >= MIN_S]) < need:
        bad.append(f'{len(w)} stretches with panels, {need} of {MIN_S:.0f} s wanted')
    if any(x['lost'] for x in w):
        bad.append('the log lost records')
    if any(x['holds'] > 0.2 for x in w):
        bad.append('the hold worked with the panels there (406)')
    if w and w[0]['without'] < 5:
        bad.append('no 402 with the panels there: the hold was not asked for')
    if any(x[k] is None for x in w for k in ('late', 'three', 'own')):
        bad.append('a stretch with panels has no generated frames')
    return bad


def judge(off, on):
    bad = [f'off: {x}' for x in broken(off)] + [f'on: {x}' for x in broken(on)]
    if bad:
        return 'INVALID', bad
    p = lambda t, x: [s for s in t if s['panels'] == x][:2]
    own = [statistics.fmean(s['own'] for s in p(t, True)) for t in (off, on)]
    if abs(own[0] - own[1]) > 1.5:
        return 'INVALID', [f'own time {own[0]:.1f} / {own[1]:.1f} ms: another scene']
    if len(p(off, False)) < 2 or len(p(on, False)) < 2:
        return 'INVALID', ['the stretches without panels are missing']
    no, maybe, said = [], [], []
    plain = p(on, False)[0]['latency']
    for x in (True, False):
        for i, (z, o) in enumerate(zip(p(off, x), p(on, x))):
            n = f'{"with" if x else "without"} {i + 1}:'
            if any(v[k] is None for v in (z, o) for k in ('late', 'three', 'latency')):
                maybe.append(f'{n} no generated frames to compare')
                continue
            if o['late'] > z['late'] + 3:
                no.append(f'harm, {n} late {z["late"]:.1f} -> {o["late"]:.1f} %')
            elif o['three'] > z['three'] + 3:
                maybe.append(f'{n} three {z["three"]:.1f} -> {o["three"]:.1f} % with late {o["late"]:.1f} %')
            if o['fps'] < 0.98 * z['fps']:
                no.append(f'harm, {n} {z["fps"]:.1f} -> {o["fps"]:.1f} fps')
            if o['latency'] > z['latency'] + (11.1 if x else 5.5):
                no.append(f'harm, {n} latency {z["latency"]:.1f} -> {o["latency"]:.1f} ms')
            if x and plain is not None and o['latency'] > plain + 5.5:
                no.append(f'harm, {n} latency {o["latency"]:.1f} ms, without panels {plain:.1f}')
            if x:
                said.append(f'{n} latency {z["latency"]:.1f} -> {o["latency"]:.1f} ms')
            if not x and o['back'] > z['back'] + 3:
                no.append(f'harm, {n} {o["back"]} frames told a time just after the last one (off {z["back"]})')
            if not x and o['holds'] > 3:
                no.append(f'harm, {n} the hold {o["holds"]:.1f} times a second')
    moved, left = sum(s['moved'] for s in on), sum(s['left'] for s in on)
    if moved > left + 3:
        no.append(f'harm: {moved} releases moved, 1X left {left} times')
    z, o, shown = p(off, True)[0], p(on, True)[0], 0
    if z['late'] >= 50:
        shown += 1
        if o['late'] >= 50:
            no.append('not cured: the first synthetics are late with panels')
        elif o['late'] > 10:
            maybe.append(f'late {o["late"]:.1f} % with panels: better, over 10 %')
        elif not o['moved']:
            maybe.append('in time, but no 802: the fix did not act')
    else:
        said.append(f'the late half is not shown by off ({z["late"]:.0f} %)')
    if z['three'] >= 50:
        shown += 1
        if o['three'] > 10:
            (maybe if o['late'] <= 10 else no).append(f'3X {o["three"]:.0f} % with panels')
    else:
        said.append(f'the 3X half is not shown by off ({z["three"]:.0f} %; 1X left by a load {z["by_load"]} times)')
    v = 'NO-GO' if no else 'NOT RESOLVED' if maybe else 'GO' if shown == 2 else 'CAN STAY'
    return v, no + maybe + said


COLS = ('seconds', 'frames', 'three', 'late', 'fps', 'own', 'latency', 'back', 'holds', 'without', 'moved', 'left', 'by_load', 'lost')


def show(tab):
    return ['| panels | ' + ' | '.join(COLS) + ' |', '|' + '---|' * (len(COLS) + 1)] + [
        f'| {"with" if s["panels"] else "without"} | ' + ' | '.join('-' if s[k] is None else f'{s[k]:.1f}' if isinstance(s[k], float) else str(s[k]) for k in COLS) + ' |' for s in tab]


def logs_of(arm):
    return sorted((p for q in ('ofxr-bridge-flight-*.log', os.path.join('live', 'ofxr', 'ofxr-bridge-flight-*.log')) for p in glob.glob(os.path.join(arm, q))), key=os.path.getsize)


def main_early(argv):
    import early as el
    a = el.args(argv)
    probs, info = el.common(a.arm, a.min_fps, module=False, need_marks=False)
    logs = logs_of(a.arm)
    if not logs:
        return el.finish(probs + ['no OFXR flight log'], info)
    tab = table(logs[-1])
    bad = broken(tab, 1)
    return el.finish(probs + ([f'gate: {"; ".join(bad)}'] if bad else []), info + show(tab)[2:])


def windows(path):
    """The 10 s windows of a whole log with generated frames in nearly all of it and over 5 ms of work."""
    d = read(path)
    t, end, out = d[0][0][0] + 40_000, d[0][-1][0] - 15_000, []
    while t < end:
        r = row(d, t, t + 10_000)
        if r['frames'] > 150 and r['late'] is not None and r['own'] and r['own'] > 5:
            out.append(r)
        t += 10_000
    return out, bool(stretches(d[0]))


def check(report, ours):
    """The report has its panels from the first frame on, ours has none: the same two figures have to tell them apart."""
    mid = lambda v, k: statistics.median(x[k] for x in v)
    out = []
    for name, path, ok in (('the report', report, lambda w, p: mid(w, 'late') >= 90 and mid(w, 'three') >= 80 and mid(w, 'without') > 20),
                           ('ours', ours, lambda w, p: not p and mid(w, 'late') <= 10 and mid(w, 'three') <= 10 and mid(w, 'without') < 1)):
        w, p = windows(path)
        out.append((len(w) >= 3 and ok(w, p), f'{name}: {len(w)} windows of 10 s, medians: late {mid(w, "late"):.1f} %, three {mid(w, "three"):.1f} %, without {mid(w, "without"):.1f}/s, own {mid(w, "own"):.1f} ms' if w else f'{name}: no window'))
    return out


def sha16():
    import hashlib
    with open(os.path.abspath(__file__), 'rb') as fh:
        return hashlib.sha256(fh.read().replace(b'\r\n', b'\n')).hexdigest()[:16]


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if '--early' in argv:
        import early as el
        return el.guarded(main_early, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run')
    ap.add_argument('--log')
    ap.add_argument('--check', nargs=2)
    ap.add_argument('--dcs-logs', default='')
    a = ap.parse_args(argv)
    if a.log:
        print('\n'.join(show(table(a.log))))
        return 0
    if a.check:
        rows = check(*a.check)
        st = 'PASS' if all(ok for ok, _ in rows) else 'FAIL'
        os.makedirs(os.path.join(HERE, ITEM), exist_ok=True)
        with open(os.path.join(HERE, ITEM, f'check-{sha16()}.json'), 'w', encoding='utf-8') as fh:
            json.dump(dict(item=ITEM, verdict=st, reader_sha16=sha16(), checks=[t for _, t in rows]), fh, indent=1)
        print('\n'.join(('ok   ' if ok else 'FAIL ') + t for ok, t in rows))
        print(f'CHECK BEFORE THE FLIGHT {ITEM}: {st} {sha16()}')
        return 0 if st == 'PASS' else 1
    if not a.run or not os.path.isdir(a.run):
        print('--run <round>, --log <file> or --check <log> <log> is needed')
        return 2
    import readout_verify2933 as v33
    tabs, md, why = {}, [], []
    for name in ('off', 'on'):
        arms = sorted(p for p in glob.glob(os.path.join(a.run, 'rig', f'{ITEM}_{name}_*')))
        logs = logs_of(arms[-1]) if arms else []
        if not logs:
            why.append(f'{name}: no flight log')
            continue
        tabs[name] = table(logs[-1])
        ex, notes = v33.exit_row(arms[-1], a.run, a.dcs_logs or None)
        if ex[0] != 'PASS':
            why.append(f'{name}: exit: {ex[1]}')
        md += [f'## {name}', '', logs[-1], ''] + show(tabs[name]) + ['', f'exit: {ex[0]} {ex[1]}'] + [f'- {n}' for n in notes] + ['']
    v, r = ('NO DATA' if len(tabs) < 2 else 'INVALID', why) if why else judge(tabs['off'], tabs['on'])
    md = [f'# readout {ITEM}: {v}', '', '; '.join(r), '', f'reader sha16 {sha16()}', ''] + md
    with open(os.path.join(a.run, f'readout-{ITEM}.md'), 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md) + '\n')
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump(dict(item=ITEM, verdict=v, reasons=r, reader_sha16=sha16(), starts=tabs), fh, indent=1)
    print('\n'.join(md))
    print(f'VERDICT {ITEM}: {v}')
    return 3 if v in ('NO DATA', 'INVALID') else 0


if __name__ == '__main__':
    sys.exit(main())
