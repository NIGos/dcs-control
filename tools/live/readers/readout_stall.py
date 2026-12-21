"""readout_stall.py (2026-12-11): the r12 start-up stall bisect read-out, pre-registered in stall-bisect-plan.md.

Unit: one DCS start (one rig arm folder rig/<scenario>_<arm>_<stamp>_off with run.json). Arm group = the arm name before
the first '_' (W1, W0, C, D, E, P, P10).

A start is EVALUABLE when the briefing was reached (run.json "briefing"). An autostart failure alone is not a stall.
STALL (per start) = evaluable AND the payload's render-side log (DcsQvCull.log 'perf: fps=' lines, written every ~2 s while
DCS presents frames) is silent for >= 30 s after the briefing, up to the close start (or the log's last line) AND the Pimax server log has >= 2 consecutive
frame indexes "wait rendering complete event failed:258" for that pid. (Silence = the longest gap between the briefing,
the perf lines after it and the close start; other module lines come from timer threads and continue during a stall.)
'stallLike' (reported, not counted): render-silent >= 30 s and >= 10 s of Pimax app fps < 0.5 but < 2 consecutive 258.
Secondary markers per start: Pimax 258 total for the pid; Cheeky 'render thread has waited' count; worker engaged time;
W0 validity: the rig deployed DcsTransportWorker=0 for the start and its Cheeky log has no 'worker engaged' (else INVALID,
not counted; the plan's 'not used: key off' line is never written when the key is off from the start, corrected 07:05).

Stage 1 decision (W1 = r12 as shipped, W0 = r12 + DcsTransportWorker=0):
  W0 >= 1 stall                       -> WORKER NOT SUFFICIENT: stage 2 (C, D, E)
  W0 0/n0 and W1 >= 1 stall           -> one-sided Fisher W0 vs (W1 + tonight's 4/13): p < 0.05 -> H1 CONFIRMED;
                                         p >= 0.05 -> EXTEND W0 to 16 (then test again; at 16 still >= 0.05: NOT CONFIRMED)
  W1 0 and W0 0 stalls                -> NOT RESOLVED: run arm E first
  W1 stops after 3 stalls (counts as complete).
Stage 1 is complete when W0 has 12 evaluable starts and W1 has 12 (or 3 stalls).

  py -3 -I readout_stall.py --run <round> [--run <round> ...] [--out <json>]
  py -3 -I readout_stall.py --early --arm <dir> ...   (rig watchdog: never aborts)

AMENDMENT 2026-12-14 (test audit; labelled; no rule of a stall changed). A start without a stall counts only when the logs could
have shown one: "perf: fps=" lines after the briefing, and, when those are silent for >= 30 s, the Pimax server log of that pid.
Otherwise it is "invalid" and not counted (it read as a clean start). Invalid starts also leave the --candidate, --ec and
--a2ebisect counts.
"""
import argparse, datetime as dt, glob, json, math, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no timing verdict on a background flight)

PIMAX = os.path.join(os.environ.get('USERPROFILE', ''), 'AppData', 'Local', 'Pimax', 'runtime')
LIVE = os.path.dirname(os.path.abspath(__file__))
PRIOR_W1 = (4, 13)   # tonight's r12 worker-on starts (stall-bisect-plan.md)
TS = re.compile(r'^(\d\d):(\d\d):(\d\d)\.(\d{3})\s')


def rd(p):
    try:
        with open(p, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def pdt(s):
    if not s:
        return None
    try:
        return dt.datetime.fromisoformat(re.sub(r'(\.\d{6})\d+', r'\1', s)).replace(tzinfo=None)
    except ValueError:
        return None


def line_times(text, day0):
    """(datetime, line) for every HH:MM:SS.mmm line, the date from day0 (a wrap past midnight adds a day)."""
    out, prev, add = [], None, 0
    for ln in text.splitlines():
        m = TS.match(ln)
        if not m:
            continue
        t = dt.datetime.combine(day0.date(), dt.time(int(m[1]), int(m[2]), int(m[3]), int(m[4]) * 1000))
        if prev is not None and t + dt.timedelta(days=add) < prev - dt.timedelta(hours=12):
            add += 1
        t += dt.timedelta(days=add)
        prev = t
        out.append((t, ln))
    return out


def pimax_258(pid, t0, t1, tb=None):
    """258 lines for pid in the Pimax server logs between t0 and t1: (total, longest run of consecutive frame indexes)."""
    rx = re.compile(r'^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]\[\d+\]\[warn\]\[PSRV\] pid\[%s\] event\[[0-9A-F]+\] frameIndex: (\d+) wait rendering complete event failed:258' % pid)
    idx = []
    files = set(glob.glob(os.path.join(PIMAX, 'pvr_srv_log_*.txt')))
    files |= set(glob.glob(os.path.join(LIVE, 'keep', '*', 'pid%s' % pid, 'pvr_srv_log_*.txt')))
    seen = set()
    for f in sorted(files):
        for ln in rd(f).splitlines():
            if '258' not in ln:
                continue
            m = rx.match(ln)
            if not m:
                continue
            t = dt.datetime.strptime(m[1][:21], '%y-%m-%d %H:%M:%S.%f')
            if t0 and t < t0 - dt.timedelta(seconds=5):
                continue
            if t1 and t > t1 + dt.timedelta(seconds=120):
                continue
            k = (m[1], m[2])
            if k in seen:
                continue
            seen.add(k)
            idx.append(int(m[2]))
    idx.sort()
    # secondary (not the rule): the longest run of Pimax 1 s 'Warning rendering fps:(a:<0.5' lines for the pid (app not
    # submitting), which also catches a no-OFXR stall with a single 258 (20261211-0305 vg_cpu)
    dead = cur = 0
    rxw = re.compile(r'^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d)\.\d+\]\[\d+\]\[info\]\[PSRV\] %s Warning rendering fps:\(a:([0-9.]+)' % pid)
    for f in sorted(glob.glob(os.path.join(PIMAX, 'pvr_srv_log_*.txt'))):
        for ln in rd(f).splitlines():
            m = rxw.match(ln)
            if not m:
                continue
            t = dt.datetime.strptime(m[1], '%y-%m-%d %H:%M:%S')
            if (t0 and t < (tb or t0)) or (t1 and t > t1 + dt.timedelta(seconds=5)):
                continue
            cur = cur + 1 if float(m[2]) < 0.5 else 0
            dead = max(dead, cur)
    best = run = 0
    for i, v in enumerate(idx):
        run = run + 1 if i and v == idx[i - 1] + 1 else 1
        best = max(best, run)
    return len(idx), best, dead


def pimax_read(pid):
    """This pid is named in a Pimax server log we can read."""
    files = glob.glob(os.path.join(PIMAX, 'pvr_srv_log_*.txt')) + glob.glob(os.path.join(LIVE, 'keep', '*', 'pid%s' % pid, 'pvr_srv_log_*.txt'))
    return bool(pid) and any(re.search(r'\b%s\b' % pid, rd(f)) for f in files)


def cheeky(d, round_name, pid, t0, t1):
    texts = []
    for f in glob.glob(os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log')) + \
            glob.glob(os.path.join(LIVE, 'keep', round_name, 'pid%s' % pid, 'CheekyFoveatedDLSS-Standalone.log')):
        texts.append(rd(f))
    lines, seen = [], set()
    for tx in texts:
        for t, ln in line_times(tx, t0):
            if t0 - dt.timedelta(seconds=5) <= t <= (t1 or t0 + dt.timedelta(hours=2)) + dt.timedelta(seconds=30) and ln not in seen:
                seen.add(ln)
                lines.append((t, ln))
    lines.sort()
    eng = next((t for t, ln in lines if 'DCS transport worker engaged' in ln), None)
    return {
        'read': bool(texts),
        'keyOff': any('DCS transport worker not used: key off' in ln for _, ln in lines),
        'engaged': eng.strftime('%H:%M:%S.%f')[:-3] if eng else None,
        'waited': sum('render thread has waited' in ln for _, ln in lines),
        'inlineFirst': sum('first frame of a new' in ln for _, ln in lines),
    }


def start_row(rj):
    d = os.path.dirname(rj)
    round_dir = os.path.dirname(os.path.dirname(d))
    try:
        with open(rj, encoding='utf-8-sig') as fh:
            j = json.load(fh)
    except (OSError, ValueError):
        return None
    arm = str(j.get('arm') or '')
    grp = arm.split('_')[0]
    pid = str(j.get('pid') or '')
    t0, tb, tc = pdt(j.get('started')), pdt(j.get('briefing')), pdt(j.get('closeStarted'))
    err = str(j.get('error') or '')
    r = {'round': os.path.basename(round_dir), 'folder': os.path.basename(d), 'arm': arm, 'group': grp, 'pid': pid,
         'briefing': bool(tb), 'fly': bool(j.get('flyConfirmed') or j.get('fly')), 'error': err[:160]}
    q = line_times(rd(os.path.join(d, 'DcsQvCull.log')), t0 or dt.datetime.now())
    last_any = q[-1][0] if q else None
    end = tc or last_any
    # render-side lines up to the close (the module writes its shutdown summaries at the close: not render progress)
    # render progress = the payload's 'perf: fps=' lines (written about every PerfIntervalSec = 2 s only while DCS presents
    # frames; other lines come from timer threads and summaries and go on during a stall: 20261211-0555)
    render = [t for t, ln in q if ln[13:].startswith('perf: fps=') and (end is None or t <= end)]
    r['renderLast'] = render[-1].strftime('%H:%M:%S') if render else None
    sil = None
    if end and tb:
        pts = [tb] + [t for t in render if t >= tb]
        gaps = [(b - a).total_seconds() for a, b in zip(pts, pts[1:])] + [(end - pts[-1]).total_seconds()]
        sil = round(max(gaps), 1)
    r['renderSilentSec'] = sil
    n258, cons, dead = pimax_258(pid, t0, end, tb) if pid else (0, 0, 0)
    r['pimax258'] = n258
    r['pimax258Consecutive'] = cons
    r['pimaxAppDeadSec'] = dead
    r['cheeky'] = cheeky(d, r['round'], pid, t0 or dt.datetime.now(), end) if t0 else {}
    r['evaluable'] = r['briefing']
    r['stall'] = bool(r['evaluable'] and r['renderSilentSec'] is not None and r['renderSilentSec'] >= 30 and cons >= 2)
    r['stallLike'] = bool(r['evaluable'] and not r['stall'] and sil is not None and sil >= 30 and dead >= 10)
    r['invalid'] = ''
    if r['evaluable'] and not r['stall']:
        seen = [t for t in render if tb and t >= tb]
        if sil is None or not seen or (sil >= 30 and not pimax_read(pid)):
            r['invalid'] = 'not proven: %s' % ('no perf line after the briefing' if not seen or sil is None else 'silent %.0f s, no Pimax log of the pid' % sil)
    # W0 check (corrected 2026-12-11 07:05 after W0_r1_02, before any W0 result was read): Cheeky logs a worker route only
    # once the key has been on (d3d11_d3d12_transport.cpp: note_route needs the key or a previous worker route), so a start
    # with the key off from the beginning never writes "not used: key off". W0 is valid when the rig's runner log says it
    # deployed the ini with DcsTransportWorker=0 for this start AND this start's Cheeky log has no "worker engaged".
    if grp != 'W1':
        dep = any(re.search(re.escape(r['folder']) + r' deployed Cheeky ini .*DcsTransportWorker=0', rd(f)) for f in glob.glob(os.path.join(round_dir, 'runner-*.txt')))
        r['iniKeyOff'] = dep
    if grp == 'W0' and r['evaluable'] and not (r.get('iniKeyOff') and not r['cheeky'].get('engaged') and r['cheeky'].get('read')):
        r['invalid'] = 'W0 start: ini key 0 not deployed, worker engaged, or no Cheeky log'
    r['cleanupKilled'] = bool(j.get('cleanupKilled'))
    if grp == 'W1' and r['evaluable'] and r['cheeky'].get('read') and not r['cheeky'].get('engaged') and not r['stall']:
        r['invalid'] = 'W1 start where the worker never engaged'
    return r


def fisher_zero(n0, s1, n1):
    """One-sided p of 0 stalls in n0 vs s1 in n1 (hypergeometric P(X=0))."""
    N, K = n0 + n1, s1
    if K == 0:
        return 1.0
    return math.comb(N - n0, K) / math.comb(N, K)


def decide(groups):
    w1, w0 = groups.get('W1', {'n': 0, 's': 0}), groups.get('W0', {'n': 0, 's': 0})
    n1, s1, n0, s0 = w1['n'], w1['s'], w0['n'], w0['s']
    w1done = n1 >= 12 or s1 >= 3
    out = {'W1': '%d/%d' % (s1, n1), 'W0': '%d/%d' % (s0, n0)}
    if s0 >= 1:
        out['verdict'] = 'WORKER NOT SUFFICIENT: W0 stalled (%d/%d): stage 2 (C, D, E)' % (s0, n0)
        return out
    if s1 >= 1:
        p = fisher_zero(n0, s1 + PRIOR_W1[0], n1 + PRIOR_W1[1])
        out['fisherP'] = round(p, 4)
        out['fisherAgainst'] = 'W1 %d/%d + tonight %d/%d' % (s1, n1, PRIOR_W1[0], PRIOR_W1[1])
        if n0 < 12 or not w1done:
            out['verdict'] = 'INCOMPLETE (W0 %d/12, W1 %s): p so far %.3f' % (n0, '%d/12' % n1 if not w1done else 'done', p)
        elif p < 0.05:
            out['verdict'] = 'H1 CONFIRMED: the transport worker is needed for the stall (W0 0/%d vs W1+tonight %d/%d, p = %.3f)' % (n0, s1 + PRIOR_W1[0], n1 + PRIOR_W1[1], p)
        elif n0 < 16:
            out['verdict'] = 'EXTEND W0 to 16 starts (p = %.3f >= 0.05)' % p
        else:
            out['verdict'] = 'NOT CONFIRMED at W0 0/%d (p = %.3f >= 0.05)' % (n0, p)
        return out
    if n0 < 12 or not w1done:
        out['verdict'] = 'INCOMPLETE (W0 %d/12, W1 %d/12, no stall yet)' % (n0, n1)
    else:
        out['verdict'] = 'NOT RESOLVED: no stall in either arm: run arm E first'
    return out


def decide_candidate(rows):
    """Candidate (amendments 07:50 / 08:15 / 08:35): every start of the candidate round counts; any stall = NO-GO;
    0 stalls in >= 12 evaluable starts = start-up CLEAN (P = 0.012 at r12's worker-on rate)."""
    ev = [x for x in rows if x['evaluable'] and not x.get('invalid')]
    st = [x for x in ev if x['stall']]
    out = {'starts': len(rows), 'evaluable': len(ev), 'stalls': len(st), 'stallLike': sum(x['stallLike'] for x in ev),
           'workerEngaged': sum(bool((x['cheeky'] or {}).get('engaged')) for x in ev),
           'pimax258': sum(x['pimax258'] for x in ev), 'cleanupKilled': sum(x['cleanupKilled'] for x in rows)}
    if st:
        out['verdict'] = 'NO-GO: %d stall(s) in %d evaluable starts (%s): stage 2 on the candidate' % (len(st), len(ev), ', '.join(x['arm'] for x in st))
    elif len(ev) >= 12:
        out['verdict'] = 'CLEAN: 0 stalls in %d evaluable starts (P = 0.012 at the r12 worker-on rate)' % len(ev)
    else:
        out['verdict'] = 'INCOMPLETE: 0 stalls in %d of 12 evaluable starts' % len(ev)
    return out


def decide_a2ebisect(rows):
    """a2e repro / bisect (amendment ~12:30): arm A = a2e as flown (free_cadence=1), arm B = free_cadence=0, cand-r12,
    worker off, A B A B up to 6 starts per arm, each arm stops at its first stall.
      A >= 1 stall and B 0/6        -> FREE CADENCE IMPLICATED (0219 path)
      A >= 1 stall and B >= 1 stall -> TRIGGER IS FOVEATED FG / OFXR START-UP, not free cadence
      A 0/6                         -> NOT RESOLVED (rate reported; a B stall is reported with it)
      otherwise                     -> INCOMPLETE"""
    ev = [x for x in rows if x['evaluable'] and not x.get('invalid') and x['group'] in ('a2eA', 'a2eB')]
    g = {k: {'n': sum(1 for x in ev if x['group'] == k), 's': sum(1 for x in ev if x['group'] == k and x['stall']),
             'stallLike': sum(1 for x in ev if x['group'] == k and x['stallLike'])} for k in ('a2eA', 'a2eB')}
    a, b = g['a2eA'], g['a2eB']
    out = {'A': a, 'B': b, 'stopA': a['s'] >= 1 or a['n'] >= 6, 'stopB': b['s'] >= 1 or b['n'] >= 6}
    if a['s'] >= 1 and b['s'] >= 1:
        out['verdict'] = 'TRIGGER IS FOVEATED FG / OFXR START-UP, not free cadence: A %d/%d, B %d/%d' % (a['s'], a['n'], b['s'], b['n'])
    elif a['s'] >= 1 and b['n'] >= 6:
        out['verdict'] = 'FREE CADENCE IMPLICATED (0219 path): A %d/%d, B 0/%d' % (a['s'], a['n'], b['n'])
    elif a['s'] == 0 and a['n'] >= 6:
        out['verdict'] = 'NOT RESOLVED: A 0/%d, B %d/%d' % (a['n'], b['s'], b['n'])
    else:
        out['verdict'] = 'INCOMPLETE: A %d/%d, B %d/%d' % (a['s'], a['n'], b['s'], b['n'])
    return out


def decide_ec(rows):
    """E/C round (amendment ~12:45): E = trial-r10 package (c1ab305e), C = cand-r12 (848719232), K_std pilot-profile
    starts, E C E C ..., up to 8 each.
      E >= 1 stall              -> ENVIRONMENT (Pimax runtime / driver / machine state), not r12 code: stop, report
      E 0/8 and C >= 1 stall    -> R12 CODE: next round D = cand-r12 + r10 payload (then the OFXR swap)
      E 0/8 and C 0/8           -> NOT RESOLVED: the cluster ended
      otherwise                 -> INCOMPLETE"""
    ev = [x for x in rows if x['evaluable'] and not x.get('invalid') and x['group'] in ('E', 'C')]
    g = {k: {'n': sum(1 for x in ev if x['group'] == k), 's': sum(1 for x in ev if x['group'] == k and x['stall']),
             'stallLike': sum(1 for x in ev if x['group'] == k and x['stallLike'])} for k in ('E', 'C')}
    e, c = g['E'], g['C']
    out = {'E': e, 'C': c, 'stop': e['s'] >= 1 or (e['n'] >= 8 and c['n'] >= 8)}
    if e['s'] >= 1:
        out['verdict'] = 'ENVIRONMENT, not r12 code: E %d/%d stalled (C %d/%d)' % (e['s'], e['n'], c['s'], c['n'])
    elif e['n'] >= 8 and c['s'] >= 1:
        out['verdict'] = 'R12 CODE: E 0/%d, C %d/%d -> round D (cand-r12 + r10 payload)' % (e['n'], c['s'], c['n'])
    elif e['n'] >= 8 and c['n'] >= 8:
        out['verdict'] = 'NOT RESOLVED: E 0/%d, C 0/%d (the cluster ended)' % (e['n'], c['n'])
    else:
        out['verdict'] = 'INCOMPLETE: E %d/%d, C %d/%d' % (e['s'], e['n'], c['s'], c['n'])
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--run', action='append', default=[])
    ap.add_argument('--out')
    ap.add_argument('--early', action='store_true')
    ap.add_argument('--candidate', action='store_true')
    ap.add_argument('--a2ebisect', action='store_true')
    ap.add_argument('--ec', action='store_true')
    ap.add_argument('--arm'); ap.add_argument('--item'); ap.add_argument('--arm-name'); ap.add_argument('--min-fps'); ap.add_argument('--plan')
    a = ap.parse_args()
    if a.early:
        print('stall watchdog: measurement only, no abort')
        return 0
    rows = []
    for r in a.run:
        for rj in sorted(glob.glob(os.path.join(r, 'rig', '*', 'run.json'))):
            x = start_row(rj)
            if x:
                rows.append(x)
    groups = {}
    for x in rows:
        g = groups.setdefault(x['group'], {'n': 0, 's': 0, 'stallLike': 0, 'notEvaluable': 0, 'invalid': 0, 'pimax258': 0, 'waited': 0})
        if x['invalid']:
            g['invalid'] += 1
        elif x['evaluable']:
            g['n'] += 1
            g['s'] += int(x['stall'])
            g['stallLike'] += int(x['stallLike'])
            g['pimax258'] += x['pimax258']
            g['waited'] += x['cheeky'].get('waited', 0) if x['cheeky'] else 0
        else:
            g['notEvaluable'] += 1
    dec = decide_ec(rows) if a.ec else decide_a2ebisect(rows) if a.a2ebisect else (decide_candidate(rows) if a.candidate else decide(groups))
    res = {'item': 'stall', 'rounds': a.run, 'groups': groups, 'decision': dec, 'verdict': dec['verdict'], 'starts': rows}
    hdr = 'round	arm	pid	brief	fly	stall	like	silent_s	258	258cons	dead_s	keyOff	engaged	waited	invalid	error'
    print(hdr)
    for x in rows:
        c = x['cheeky'] or {}
        print('\t'.join(str(v) for v in (x['round'], x['arm'], x['pid'], int(x['briefing']), int(x['fly']), int(x['stall']), int(x['stallLike']), x['renderSilentSec'],
                                         x['pimax258'], x['pimax258Consecutive'], x['pimaxAppDeadSec'], int(bool(c.get('keyOff') or x.get('iniKeyOff'))), c.get('engaged'), c.get('waited'), x['invalid'][:40], x['error'][:60])))
    print(json.dumps(groups))
    print('VERDICT:', dec['verdict'])
    outs = [a.out] if a.out else []
    if a.run:
        outs.append(os.path.join(a.run[-1], 'readout-stall.json'))
    for o in outs:
        with open(o, 'w', encoding='utf-8') as f:
            json.dump(res, f, indent=1)
    return 0


if __name__ == '__main__':
    sys.exit(main())
