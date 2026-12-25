"""readout_emptyskip_flight.py (2026-12-21): the per-phase readout of the empty items flight test ([D3D] EmptyItemSkip=1 with
EmptyItemSkipFlight=1; native/dcsqvcull/notes/empty-items-flight.md §8; fly-r12-eifflight.ps1). The pass / fail rule is
specs/emptyskip_flight_20261221.json (readout_logcheck.py); this reader repeats its exactness gates and adds what the rule
does not count: per phase of the flight, the lists made (along the way, their speed, path and time to make), items left out
a frame, the refusals, chains by reason, unchecked calls, and the time from each list to its check done.

  py -3 -I readout_emptyskip_flight.py --run <round or arm folder> [--arm <name or path>] [--out <dir>]

Phases. The AI aircraft's own mission script (tools/live/rig/missions/make_eif_miz.py) writes "EIFPHASE <name> t=<s>" in
dcs.log at each phase change (parked, taxi, takeoff, lowpass1, climb, high, descent, turn360, lowpass2, lowpass2_90,
recover, land, lost); dcs.log stamps are UTC and read as local time here. Every mission load starts a leg (after a
restart the phases are named r1:parked, ...). The rig's marks (marks.tsv) whose label starts with "view " (view f10,
view f2, view follow) override the phase while they last. A module line belongs to the phase whose start is the last one
at or before it (the module's lines of the lever are written by the worker, up to about a second after the frames).

Verdict. FAIL: the lever was ended (KILLED), or any check or control line shows a difference (diff, order, rows_other,
blind, targets_blind, end_fixed above 0). NO DATA: no "empty items lever: on, ... flight=1" line, no run line, or the route's
phases lowpass1, climb, turn360 and lowpass2_90 not all seen (the aircraft did not fly the test). Else PASS. Exit 0 for any
verdict, 2 for bad arguments. Writes <out>/readout-emptyskip-flight.md / .json. Read only; standard library only."""
import argparse
import datetime as dt
import json
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402  (its verdict is exactness: background flights are judged, their times are not)

ARM_RX = re.compile(r'^eifflight_')
MOD_TS = re.compile(r'^(\d\d):(\d\d):(\d\d(?:\.\d+)?) ')
DCS_TS = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d(?:\.\d+)?) ')
ON = re.compile(r'empty items lever: on, move=(\d+) m flight=(\d) ahead=(\d+) s')
KILL = re.compile(r'empty items skip: KILLED: (.*)')
CHECK = re.compile(r'empty items skip: (check|control) phase=')
DONE = re.compile(r'empty items skip: check done ')
LIST = re.compile(r'empty items lever: list (\d+) made in ([\d.]+) ms')
ALONG = re.compile(r'empty items lever: list (\d+) along the way made in ([\d.]+) ms: speed=([\d.]+) m/s path=([\d.]+) m proven=(\d+) by reach [\d/ m]+: ([\d/]+)')
NOLIST = re.compile(r'empty items lever: no list along the way: (.*)')
RUN = re.compile(r'empty items skip: run frames=(\d+) list=(\d+) .*? items=([\d.]+) left_out=([\d.]+) .*? unchecked=(\d+) refused=([\d./]+) chains: (.*?); zoom by call: (.*)$')
EVENTS = {'rerecord': re.compile(r'empty items lever: (?:most chains list blocks|chains are refused for what) the recordings did not have'),
          'new_list_refused': re.compile(r"empty items lever: the new list's own chains are refused"),
          'quiet': re.compile(r'empty items lever: quiet: '),
          'back': re.compile(r'empty items lever: back after '),
          'mission_event': re.compile(r'empty items lever: a mission event'),
          'guard_ended': re.compile(r'empty items lever: (?:the list goes|recordings ended): the guard ended'),
          'no_recording': re.compile(r'empty items lever: no recording in'),
          'cannot_judge': re.compile(r'the check cannot judge'),
          # since 2026-12-22: a checked call that differed while DCS's own calls beside it differed too is asked again, 16 times at most; no verdict, no difference of the lever's
          'not_judged': re.compile(r'empty items skip: not judged phase='),
          'call_not_used': re.compile(r'empty items skip: call=\d+ .* is not used with this list'),
          'cut_by_dcs': re.compile(r'empty items skip: cut by DCS: '),
          'list_not_taken': re.compile(r'empty items skip: list \d+ was compared in no call')}
COST = re.compile(r'empty items skip: check cost list=(\d+) (through|given up|left behind) (.*)')
RESTS = re.compile(r'empty items lever: ((?:quiet: |back after ).*)')
WHY = re.compile(r'empty items lever: (list \d+ places=\d+ of the recorded draws .*)')
DIFFERS = re.compile(r'empty items skip: (differs call=.*)')
PHASE = re.compile(r'EIFPHASE (\S+) t=([\d.]+)')
AP = re.compile(r'EIFAP t=([\d.]+) phase=(\S+) leg=\d+ alt=(-?\d+) agl=(-?\d+) spd=([\d.]+) vy=(-?[\d.]+) hdg=\d+ bank=(-?\d+) rate=(-?[\d.]+)')
LOAD = re.compile(r'rig autostart: flying')
REFUSED = ('place', 'idle', 'number', 'shader', 'texture', 'swap', 'behind')
BAD_KEYS = ('diff', 'order', 'rows_other', 'blind', 'targets_blind', 'end_fixed')
ROUTE = ('lowpass1', 'climb', 'turn360', 'lowpass2_90')


def lines(path):
    if not path or not os.path.exists(path):
        return []
    with open(path, 'rb') as fh:
        b = fh.read()
    for enc in ('utf-8-sig', 'utf-16'):
        try:
            return b.decode(enc).splitlines()
        except UnicodeDecodeError:
            continue
    return b.decode('latin-1').splitlines()


def first(arm, *rel):
    for r in rel:
        p = os.path.join(arm, r)
        if os.path.exists(p):
            return p
    return None


def find_arm(run, arm):
    if arm:
        return arm if os.path.isdir(arm) else os.path.join(run, 'rig', arm)
    if first(run, 'DcsQvCull.log', os.path.join('live-logs', 'DcsQvCull.log')):
        return run
    base = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    c = [os.path.join(base, d) for d in (os.listdir(base) if os.path.isdir(base) else []) if ARM_RX.match(d)]
    c = [d for d in c if first(d, 'DcsQvCull.log', os.path.join('live-logs', 'DcsQvCull.log'))]
    return max(c, key=os.path.getmtime) if c else None


def utc_local(s):
    t = dt.datetime.fromisoformat(s.replace(' ', 'T'))
    return t.replace(tzinfo=dt.timezone.utc).astimezone().replace(tzinfo=None)


def marks(arm):
    out = []
    for l in lines(os.path.join(arm, 'marks.tsv')):
        p = l.split('\t')
        if len(p) >= 3 and p[0][:4].isdigit():
            try:
                t = dt.datetime.fromisoformat(p[0].strip())
                out.append((t.astimezone().replace(tzinfo=None) if t.tzinfo else t, p[2].strip()))
            except ValueError:
                pass
    return out


def timeline(dcs, mk):
    """[(local start, phase name)] sorted, and the AI's status lines [(local, phase, agl, speed, bank, rate)]."""
    ph, ap, leg = [], [], -1
    for l in dcs:
        m = DCS_TS.match(l)
        if not m:
            continue
        t = utc_local(m.group(1))
        if LOAD.search(l):
            leg += 1
        p = PHASE.search(l)
        if p:
            ph.append((t, (p.group(1) if leg <= 0 else 'r%d:%s' % (leg, p.group(1)))))
        a = AP.search(l)
        if a:
            ap.append((t, a.group(2) if leg <= 0 else 'r%d:%s' % (leg, a.group(2)), int(a.group(4)), float(a.group(5)), int(a.group(7)), float(a.group(8))))
    views = [(t, l) for t, l in mk if l.startswith('view ')]
    # a view mark holds until the next view mark; "view follow" gives the AI's phases back
    out = list(ph)
    for i, (t, l) in enumerate(views):
        if l == 'view follow':
            before = [x for x in ph if x[0] <= t]
            if before:
                out.append((t, before[-1][1]))
        else:
            out.append((t, l.replace('view ', 'view:')))
    return sorted(out), ap


def phase_at(tl, t):
    name = 'before'
    for s, n in tl:
        if s <= t:
            name = n
        else:
            break
    return name


def kv(line):
    return {k: v for k, v in re.findall(r'(\w+)=([^\s;]+)', line)}


def read(arm):
    mod = lines(first(arm, 'DcsQvCull.log', os.path.join('live-logs', 'DcsQvCull.log')))
    dcs = lines(first(arm, 'dcs.log', os.path.join('live-logs', 'dcs.log')))
    mk = marks(arm)
    tl, ap = timeline(dcs, mk)
    ref = mk[0][0] if mk else (tl[0][0] if tl else dt.datetime.now())
    day = dt.datetime.combine(ref.date(), dt.time(0))

    def clock(m):
        t = day + dt.timedelta(hours=int(m.group(1)), minutes=int(m.group(2)), seconds=float(m.group(3)))
        if t < ref - dt.timedelta(hours=12):
            t += dt.timedelta(days=1)
        return t
    r = {'on': None, 'kills': [], 'bad_checks': [], 'checks': 0, 'controls': 0, 'checks_done': 0, 'events': {k: 0 for k in EVENTS},
         'phases': {}, 'no_list_why': {}, 'phase_order': [], 'differs': [], 'check_cost': [], 'rests': [], 'draws': []}
    pending = []   # (time, phase) of lists not yet checked
    for l in mod:
        m = MOD_TS.match(l)
        if not m:
            continue
        t = clock(m)
        ph = phase_at(tl, t)
        P = r['phases'].setdefault(ph, {'frames': 0, 'items': 0.0, 'left_out': 0.0, 'refused': [0.0] * 7, 'unchecked': 0, 'chains': {},
                                       'lists': 0, 'lists_along': 0, 'list_ms': [], 'speeds': [], 'paths': [], 'check_s': [], 'runs': 0, 'zoom': 0})
        if ph not in r['phase_order']:
            r['phase_order'].append(ph)
        if (x := ON.search(l)):
            r['on'] = {'move': int(x.group(1)), 'flight': int(x.group(2)), 'ahead': int(x.group(3))}
        if (x := KILL.search(l)):
            r['kills'].append(x.group(1))
        if (x := DIFFERS.search(l)) and len(r['differs']) < 40:
            r['differs'].append({'phase': ph, 'line': x.group(1)})
        if CHECK.search(l):
            d = kv(l.split('phase=', 1)[1])
            r['checks' if ' check phase=' in l else 'controls'] += 1
            bad = {k: d[k] for k in BAD_KEYS if k in d and d[k].isdigit() and int(d[k]) > 0}
            if bad:
                r['bad_checks'].append({'phase': ph, 'line': l[:200], 'bad': bad})
        if (x := COST.search(l)):
            r['check_cost'].append({'phase': ph, 'list': int(x.group(1)), 'end': x.group(2), **{k: float(v) for k, v in kv(x.group(3)).items()}})
        if (x := RESTS.search(l)):
            r['rests'].append({'phase': ph, 'at': m.group(0).strip(), 'line': x.group(1)})
        if (x := WHY.search(l)):
            r['draws'].append({'phase': ph, 'line': x.group(1)})
        if DONE.search(l):
            r['checks_done'] += 1
            for t0, p0 in pending:
                r['phases'].setdefault(p0, P)['check_s'].append((t - t0).total_seconds())
            pending = []
        if (x := ALONG.search(l)):
            P['lists'] += 1
            P['lists_along'] += 1
            P['list_ms'].append(float(x.group(2)))
            P['speeds'].append(float(x.group(3)))
            P['paths'].append(float(x.group(4)))
            pending.append((t, ph))
        elif (x := LIST.search(l)):
            P['lists'] += 1
            P['list_ms'].append(float(x.group(2)))
            pending.append((t, ph))
        if (x := NOLIST.search(l)):
            r['no_list_why'][x.group(1)[:80]] = r['no_list_why'].get(x.group(1)[:80], 0) + 1
        if (x := RUN.search(l)):
            f = int(x.group(1))
            P['runs'] += 1
            P['frames'] += f
            P['items'] += float(x.group(3)) * f
            P['left_out'] += float(x.group(4)) * f
            P['unchecked'] += int(x.group(5))
            for i, v in enumerate(x.group(6).split('/')[:7]):
                P['refused'][i] += float(v) * f
            for k, v in re.findall(r'(\w+)=(\d+)', x.group(7)):
                P['chains'][k] = P['chains'].get(k, 0) + int(v)
            P['zoom'] += sum(int(v) for v in re.findall(r'=(\d+)', x.group(8)))
        for k, rx in EVENTS.items():
            if rx.search(l):
                r['events'][k] += 1
    for ph, P in r['phases'].items():
        f = P['frames']
        P['left_out_per_frame'] = round(P['left_out'] / f, 1) if f else None
        P['items_per_frame'] = round(P['items'] / f, 1) if f else None
        P['refused_per_frame'] = {n: round(v / f, 2) for n, v in zip(REFUSED, P['refused'])} if f else {}
        P['list_ms_median'] = round(statistics.median(P['list_ms'])) if P['list_ms'] else None
        P['check_s_median'] = round(statistics.median(P['check_s']), 1) if P['check_s'] else None
        P['speed_median'] = round(statistics.median(P['speeds'])) if P['speeds'] else None
        a = [x for x in ap if x[1] == ph]
        if a:
            P['ai'] = {'agl_median': statistics.median(x[2] for x in a), 'speed_median': round(statistics.median(x[3] for x in a)),
                       'bank_max': max(abs(x[4]) for x in a), 'turn_rate_max': max(abs(x[5]) for x in a)}
        del P['items'], P['left_out'], P['refused']
    seen = {n.split(':')[-1] for _, n in tl}
    r['route_phases_seen'] = sorted(seen)
    if r['kills'] or r['bad_checks'] or r['events']['cannot_judge']:
        r['verdict'], r['why'] = 'FAIL', str((r['kills'][:1] or ['a difference in %s: %s' % (x['phase'], x['bad']) for x in r['bad_checks'][:1]] or ['the check cannot judge'])[0])
    elif not r['on'] or r['on']['flight'] != 1:
        r['verdict'], r['why'] = 'NO DATA', 'no "empty items lever: on, ... flight=1" line: not a flight of the flight mode'
    elif not any(P['runs'] for P in r['phases'].values()):
        r['verdict'], r['why'] = 'NO DATA', 'no run line: the lever never left items out'
    elif not all(p in seen for p in ROUTE):
        r['verdict'], r['why'] = 'NO DATA', 'the route was not flown: phases seen %s' % ', '.join(sorted(seen))
    else:
        r['verdict'], r['why'] = 'PASS', 'no kill, every check and control without a difference; the route flown'
    r['arm'], r['background'] = arm, bool(bgrule.record(arm))
    return r


def markdown(r):
    o = ['# Empty items flight test: %s' % r['verdict'], '', r['why'], ''] + ([bgrule.NOTE, ''] if r.get('background') else []) + [
         'Lever: %s; checks %d, controls %d, checks done %d; events %s' % (r['on'], r['checks'], r['controls'], r['checks_done'],
                                                                        ', '.join('%s %d' % kv for kv in r['events'].items() if kv[1])), '',
         '| phase | frames | items/frame | left out/frame | lists (along) | list ms | speed m/s | check s | unchecked | chains | refused/frame | AI agl / speed / bank max |',
         '|---|---|---|---|---|---|---|---|---|---|---|---|']
    for ph in r['phase_order']:
        P = r['phases'][ph]
        ch = ' '.join('%s=%d' % kv for kv in sorted(P['chains'].items()))
        rf = ' '.join('%s %.1f' % kv for kv in P['refused_per_frame'].items() if kv[1])
        ai = P.get('ai')
        o.append('| %s | %d | %s | %s | %d (%d) | %s | %s | %s | %d | %s | %s | %s |' % (
            ph, P['frames'], P['items_per_frame'], P['left_out_per_frame'], P['lists'], P['lists_along'], P['list_ms_median'], P['speed_median'],
            P['check_s_median'], P['unchecked'], ch or '-', rf or '-', '%s / %s / %s' % (ai['agl_median'], ai['speed_median'], ai['bank_max']) if ai else '-'))
    if r['check_cost']:
        o += ['', 'What the checks cost the render thread:', '', '| list | end | beside a list | frames | ms in all | worst frame ms | frames over 0.5 ms | waited frames (most) | MB read back |', '|---|---|---|---|---|---|---|---|---|']
        o += ['| %d | %s | %s | %d | %.1f | %.2f | %d | %.1f (%d) | %.0f |' % (c['list'], c['end'], 'yes' if c.get('beside_a_list') else 'no', c.get('frames', 0), c.get('render_ms', 0), c.get('worst_frame_ms', 0),
                                                                              c.get('frames_over_half_ms', 0), c.get('waited_frames', 0), c.get('most', 0), c.get('read_back_mb', 0)) for c in r['check_cost']]
    if r['rests']:
        o += ['', 'Quiet and back:'] + ['- %s %s: %s' % (x['at'], x['phase'], x['line']) for x in r['rests']]
    if r['draws']:
        o += ['', 'What keeps empty draws from being proven, by recording:'] + ['- %s: %s' % (x['phase'], x['line']) for x in r['draws']]
    if r['no_list_why']:
        o += ['', 'No list along the way: ' + '; '.join('%s (%d)' % kv for kv in r['no_list_why'].items())]
    if r['bad_checks']:
        o += ['', 'Differences:'] + ['- %s: %s' % (x['phase'], x['bad']) for x in r['bad_checks'][:20]]
    if r['differs']:
        o += ['', 'What differed between the makings of a call:'] + ['- %s: %s' % (x['phase'], x['line']) for x in r['differs']]
    return '\n'.join(o) + '\n'


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', required=True)
    ap.add_argument('--arm')
    ap.add_argument('--out')
    a = ap.parse_args(argv)
    arm = find_arm(a.run, a.arm)
    if not arm or not os.path.isdir(arm):
        r = {'verdict': 'NO DATA', 'why': 'no arm with a module log under %s' % a.run, 'phases': {}, 'phase_order': []}
    else:
        r = read(arm)
    out = a.out or a.run
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'readout-emptyskip-flight.json'), 'w', encoding='utf-8') as fh:
        json.dump(r, fh, indent=1, default=str)
    with open(os.path.join(out, 'readout-emptyskip-flight.md'), 'w', encoding='utf-8') as fh:
        fh.write(markdown(r) if 'checks' in r else '# Empty items flight test: %s\n\n%s\n' % (r['verdict'], r['why']))
    print('%s: %s' % (r['verdict'], r['why']))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
