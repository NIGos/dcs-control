"""Synthetic test of readout_lrp.py --exit-check3 (lx3, exit check v3, rules pre-registered 2026-12-09) and of the generated
lrpexit3 scenario (gen-lrpexit3.ps1 output). The arm folders mimic the 20261209-1729 lrpexit arms: run.json (FG off), dcs.log
open ("VISUALIZER (n): render thread has stopped") or closed, DcsQvCull.log (loader / payload / "lr periphery:" lines),
marks.tsv, live-writes.tsv, engine-ini-flown.ini / engine-ini-end.ini ([Views] LrPeriphery), the rig's steps.log close notes.
No flight, no DCS, no machine-wide reads (DCSC_EXIT_SYSTEM=0).
  py -3 -I test_readout_lrpexit3.py"""
import contextlib, datetime as dt, io, json, os, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_lrp as rl  # noqa: E402

DAY = dt.datetime(2026, 12, 9)
T0 = 17 * 3600 + 32 * 60          # the first arm's "settle", as 1729
MIS = 'census_f4_germany_f2.miz'
FGOFF = {'ofxrInstalledSha256': 'none (frame generation off)', 'ofxrFlownSha256': 'none'}
LIVE_PAY = r'E:\x\live\engine-lrp\payload\DcsQvCullPayload.dll'
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-3000:] if detail else ''))


def ts(s):
    s = s % 86400
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat() + '+01:00'


def write(d, rel, data):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(data if isinstance(data, str) else json.dumps(data))
    return p


def ini(v):
    return f'; Written by DCS Control\n[General]\nBeeps=0\n\n[Views]\nLrPeriphery={v}\nThreeViews=0\n'


def arm(rig, name, t0, closed=False, crash=False, killed=False, close_s=28, hang_line=False, mission=MIS, rj=None,
        engage=None, writes=None, payload=LIVE_PAY, end_ini=None, error=None, marks=None, how=None, steps=(), close_started=None,
        no_writes_file=False, flown_ini=True, end_ini_file=True):
    """One lrpexit3 arm. name x2: key 2 from "engaged" (t0 + 5) to the close; n0 / n0b: key 0 at "hold" (never engaged).
    engage: override whether the engine logs the lever engaged; writes: [(offset, value)] override of live-writes.tsv.
    rev1: how = the close note text (None: by killed; '' = no close note); steps = [(seconds after "end", text)] rig notes before
    the close; close_started = seconds after "end" of run.json closeStarted; no_writes_file / flown_ini / end_ini_file: drop files
    ('nokey' for an ini without [Views] LrPeriphery)."""
    is_x2 = name == 'x2'
    engage = is_x2 if engage is None else engage
    d = os.path.join(rig, f'lrpexit3_{name}_1209-1730_off'); os.makedirs(d, exist_ok=True)
    te, tend = t0 + 5, t0 + 40
    j = {'run': os.path.basename(d), 'scenario': 'lrpexit3', 'arm': name, 'started': iso(t0 - 140), 'flyConfirmed': True, 'keepDcsFront': True}
    j.update(FGOFF); j.update(rj or {})
    if error:
        j['error'] = error
    if close_started is not None:
        j['closeStarted'] = iso(tend + close_started)
    write(d, 'run.json', j)
    lab = 'engaged' if is_x2 else 'hold'
    mk = marks if marks is not None else [(t0 - 5, 'orbit seq 1 F1'), (t0, 'settle'), (te, lab), (tend, 'end')]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{l}\n' for s, l in sorted(mk)))
    kv = writes if writes is not None else [(te - 0.1, 2 if is_x2 else 0)]
    if not no_writes_file:
        write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(f'{iso(t)}\tE:\\x\\live\\engine-lrp\\DcsQvCull.ini\t[Views] LrPeriphery={v}\n' for t, v in kv))
    nokey = '; Written by DCS Control\n[General]\nBeeps=0\n'
    if flown_ini:
        write(d, 'engine-ini-flown.ini', nokey if flown_ini == 'nokey' else ini(0))
    if end_ini_file:
        write(d, 'engine-ini-end.ini', nokey if end_ini_file == 'nokey' else ini(end_ini if end_ini is not None else (2 if is_x2 else 0)))
    ev = [(t0 - 130, f'loader: payload source {payload}'), (t0 - 129.4, 'loader: starting payload active_201050843.dll (generation 1)'),
          (t0 - 129.4, 'payload: started')]
    if engage:
        ev.append((te + 0.6, 'lr periphery: ENGAGED mode 2 (one-pass ceiling: the right periphery\'s world and cockpit culled to its outer strip NDC x >= 0.550)'))
        ev.append((te + 0.6, 'three views: ENGAGED; collect: strip volumes 0, refused 0, cockpit collections kept 0'))
        X = P = 0; tt = te + 0.6
        while tt < tend + 20:
            ev.append((tt, f'lr periphery: mode 2 ENGAGED; strip volumes {X}, refused 0, cockpit kept 0 culled 0; terrain chain patches {P} (not matched 0, kernel ok)'))
            X += 550; P += 8000; tt += 10
    tt = t0 + 1
    while tt < tend:
        ev.append((tt, 'perf: fps=45.00 ft p50/p95=20.0/24.0 ms views=4 render-thread busy=60% gpu util=88% (dcs 88%) governor=0')); tt += 2
    ev.append((tend + 5, 'payload: simulation stopped; recorder jobs in flight are dropped'))
    ev.append((tend + 26, 'loader: DCS is shutting down (Lua state closing); quiescing the payload'))
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {t}\n' for s, t in sorted(ev, key=lambda x: x[0])))
    # rev5: dcs.log stamps are UTC and follow the arm's own times (exitrule.last_alive places the crash against the lever writes;
    # the old fixed 16:3x stamps put every later arm's last line before its own "engaged" write)
    u = lambda s: (DAY + dt.timedelta(seconds=s)).astimezone(dt.timezone.utc).strftime('%Y-%m-%d %H:%M:%S.%f')[:23]
    log = f'{u(t0 - 120)} INFO    Dispatcher (Main): loadMission E:\\x\\missions\\{mission}\n'
    log += f'{u(tend + 24)} INFO    EDCORE (31728): some line\n'
    if hang_line:
        log += f'{u(tend + 25)} WARNING VISUALIZER (31728): rendering thread is stopping unexpectedly long time\n'
    log += (f'{u(tend + 26)} INFO    EDCORE (Main): === Log closed.\n' if closed else
            f'{u(tend + 24.676)} INFO    VISUALIZER (31728): render thread has stopped\n')
    write(d, 'dcs.log', log)
    if crash:
        write(d, 'dcs.20261209-163400.crash', 'crash\n')
    how = ('DCS did not close in 90 s: killed' if killed else 'DCS closed normally') if how is None else how
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        for s, txt in [(0, 'mark: end')] + list(steps) + ([(close_s, how)] if how else []):
            fh.write(f'{DAY + dt.timedelta(seconds=tend + s):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {txt}\n')
    return d


def run3(kw=None, skip=(), wer=None, prior=False):
    """kw = {arm: kwargs}; -> (verdict, md). Fly order n0, x2, n0b, 240 s apart. prior (rev1): two closed never-engaged arms in an
    EARLIER run folder of the same runs root (exitrule's baseline controls; the run's own arms no longer are)."""
    kw = kw or {}
    root = tempfile.mkdtemp(prefix='rlrpx3_'); run_ = os.path.join(root, '20261209-1729'); rig = os.path.join(run_, 'rig'); os.makedirs(rig)
    logs = os.path.join(root, 'no-dcs-logs'); os.makedirs(logs)
    if prior:
        rig0 = os.path.join(root, '20261209-1600', 'rig'); os.makedirs(rig0)
        for i, n in enumerate(('n0', 'n0b')):
            arm(rig0, n, T0 - 3000 + 600 * i, closed=True)
    for i, n in enumerate(('n0', 'x2', 'n0b')):
        if n not in skip:
            arm(rig, n, T0 + 240 * i, **kw.get(n, {}))
    out = os.path.join(run_, 'readout-lrpexit3.md')
    old = rl.er.wer_events
    if wer is not None:
        rl.er.wer_events = wer if callable(wer) else (lambda t0, t1, pid=None, **k: list(wer))     # rev4 (review 3 item 7): the real signature
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            rl.main(['--exit-check3', '--run', run_, '--out', out, '--dcs-logs', logs])
    finally:
        rl.er.wer_events = old
    md = open(out, encoding='utf-8').read()
    row = next((l for l in md.splitlines() if l.startswith('| lrp-exit3')), '')
    return (row.split('**')[1] if '**' in row else ''), md


def want(kw, verdict, what, extra=None, **k):
    v, md = run3(kw, **k)
    check(v == verdict and (extra is None or extra in md), f'exit check v3: {what} -> {verdict} (got {v})', md)


OPEN3 = {}                                     # the 1729 picture: every log open, normal close ~28 s, no evidence
CLOSED_CTL = {'n0': dict(closed=True), 'n0b': dict(closed=True)}

# ---- the three pre-registered outcomes
want(OPEN3, 'PASS', 'all three open, no evidence (1729 picture with real controls): baseline, report-only open log',
     extra='open log is the shape/mission baseline, not the lever: exit check PASS (report-only open log)')
want(CLOSED_CTL, 'NOT RESOLVED', 'n0 and n0b closed cleanly, x2 open: lever-linked open log',
     extra='lever-linked open log: NOT RESOLVED -> investigate (no KILL without evidence per exitrule)')
want(CLOSED_CTL, 'NOT RESOLVED', 'exitrule\'s baseline KILL on x2 (controls from an earlier run) is labelled printed-only', extra='reads NOT RESOLVED here', prior=True)
want(CLOSED_CTL, 'NOT RESOLVED', 'rev1 item 9: the run\'s own n0 / n0b are not exitrule baseline controls (0 of 0, no baseline KILL printed)',
     extra='0 of 0 control arms also open')
want({'x2': dict(crash=True)}, 'KILL', 'crash file in x2, controls clean', extra='the never-engaged controls are clean')
want({'x2': dict(killed=True, close_s=92)}, 'KILL', 'the rig killed x2', extra='the rig killed DCS')
want({'x2': dict(close_s=75)}, 'KILL', 'x2 hang: 75 s from "end" to the rig\'s close note (> 60 s)', extra='exit hang: 75 s')
want({'x2': dict(close_s=59)}, 'PASS', 'x2 close 59 s after "end": not a hang (limit 60 s)', extra='report-only open log')
want({'x2': dict(hang_line=True)}, 'KILL', 'x2 dcs.log hang line', extra='rendering thread is stopping unexpectedly long time')
want({}, 'KILL', 'WER / Application Error event for DCS.exe in x2\'s window', extra='WER / Application Error', wer=['Application Error 1000 at 2026-12-09T16:34:00Z'])
want({**CLOSED_CTL, 'x2': dict(crash=True)}, 'KILL', 'crash in x2, controls closed', extra='exit evidence in x2')
want({'x2': dict(crash=True), 'n0': dict(crash=True)}, 'KILL', 'crash in x2 and in n0: still KILL (exitrule), controls named',
     extra='the controls had evidence too (n0)')

# ---- the other cases
want({'x2': dict(closed=True)}, 'PASS', 'x2 closed, controls open', extra='x2 (LrPeriphery 2 engaged at exit) closed dcs.log')
want({'x2': dict(closed=True), **CLOSED_CTL}, 'PASS', 'all three closed', extra='n0 closed; n0b closed')
want({'n0b': dict(closed=True)}, 'NOT RESOLVED', 'controls split (n0 open, n0b closed), x2 open', extra='the controls split')
want({'n0': dict(crash=True)}, 'NOT RESOLVED', 'evidence in n0 only, x2 open', extra='a control has exit evidence of its own')
want({'n0': dict(killed=True, close_s=92), 'x2': dict(closed=True)}, 'PASS', 'n0 killed, x2 closed: PASS with the control printed', extra='n0 evidence:')

# ---- INVALID: an arm not flown as designed
want({'n0': dict(engage=True)}, 'INVALID', 'n0 logs the lever engaged', extra='the lever engaged in a control')
want({'n0b': dict(writes=[(T0 + 480 + 4.9, 0), (T0 + 480 + 20, 2)])}, 'INVALID', 'n0b writes LrPeriphery=2', extra='a control writes 0 only')
want({'n0': dict(payload=r'E:\x\trial-r9\files\components\dcsqvcull\DcsQvCullPayload.dll')}, 'INVALID', 'n0 with the trial\'s payload, not the research one',
     extra='not the deployed research payload')
want({'n0': dict(payload='')}, 'INVALID', 'n0 without a payload source line', extra='the research payload was not loaded')
want({'n0b': dict(end_ini=2)}, 'INVALID', 'n0b engine-ini-end.ini LrPeriphery=2', extra='engine-ini-end.ini: LrPeriphery=2 (want 0)')
want({'n0': dict(marks=[(T0, 'settle'), (T0 + 40, 'end')])}, 'INVALID', 'n0 without the "hold" mark', extra='marks missing ("hold", "end")')
want({'x2': dict(writes=[(T0 + 240 + 4.9, 2), (T0 + 240 + 39.9, 0)])}, 'INVALID', 'x2 key back at 0 before the close', extra='the key was not 2 at exit')
want({'x2': dict(engage=False)}, 'INVALID', 'x2 never engaged', extra='the lever was not engaged')
want({'x2': dict(end_ini=0)}, 'INVALID', 'x2 engine-ini-end.ini LrPeriphery=0', extra='want 2 at the close')
want({'x2': dict(mission='heavy_germany_f4.miz')}, 'INVALID', 'x2 on another mission', extra='flew heavy_germany_f4.miz')
want({'n0': dict(rj={'ofxrInstalledSha256': 'afdb18'})}, 'INVALID', 'n0 flown FG on', extra='regime FG on')
want({}, 'NO DATA', 'n0b missing', skip=('n0b',))
want({'x2': dict(error='VRAM gate: 9000 MiB used')}, 'NO DATA (aborted)', 'x2 aborted by the rig', extra='aborted by the rig')

# ---- rev1 (review 1, 2026-12-09 evening)
CRASH_ERR = 'DCS crashed during the flight (dcs.20261209-163400.crash)'
want({'x2': dict(crash=True, error=CRASH_ERR)}, 'KILL', 'rev1 item 1: x2 "DCS crashed during the flight" + crash file -> KILL (was NO DATA)',
     extra='read through to its exit evidence')
want({'x2': dict(crash=True, error=CRASH_ERR, marks=[(T0 + 240, 'settle'), (T0 + 245, 'engaged')])}, 'KILL',
     'rev1 item 1: the crash cut the "end" mark: still KILL, the design problems printed', extra='arm problems printed, not an INVALID')
want({'x2': dict(error='VRAM gate: 9000 MiB used; ' + CRASH_ERR, crash=True)}, 'NO DATA (aborted)', 'rev1 item 1: VRAM gate + crash stays NO DATA (aborted)')
want({'n0': dict(crash=True, error=CRASH_ERR)}, 'NOT RESOLVED', 'rev1 item 1: a crash in n0 (x2 open): the control has evidence -> NOT RESOLVED (was NO DATA)',
     extra='a control has exit evidence of its own')
want({'x2': dict(how='DCS was not running at stop', rj={'stopError': 'not running at stop'})}, 'NOT RESOLVED',
     'rev1 item 1: x2 "not running at stop" without a crash file -> read, NOT RESOLVED (not NO DATA, not PASS)', extra='was not running when the rig stopped')
want({'x2': dict(closed=True, how='')}, 'NOT RESOLVED', 'rev1 item 2: x2 closed but no rig close note -> NOT RESOLVED (was PASS)', extra='no rig close note')
want({'n0b': dict(how='DCS closed in the cleanup')}, 'NOT RESOLVED', 'rev1 item 2: all open, n0b closed in the cleanup -> NOT RESOLVED (was the baseline PASS)',
     extra='the absence of evidence is not shown')
want({'x2': dict(closed=True)}, 'NOT RESOLVED', 'rev1 item 5: WER not readable -> NOT RESOLVED (was PASS)', extra='WER not readable',
     wer=lambda t0, t1, pid=None: (_ for _ in ()).throw(rl.er.WerUnreadable('wevtutil exit 5')))
want({'x2': dict(steps=[(0.5, 'FLY+40 s: watchdog {"do":"watchdog"}'), (78, 'watchdog: exit 0 EARLY OK'), (78, 'perf lines: ')], close_s=103)}, 'PASS',
     'rev1 item 3: the 1849 shape in x2 (watchdog after "end", closed normally 103 s after it) -> no hang, baseline PASS (was KILL)', extra='report-only open log')
want({'x2': dict(close_started=78, close_s=103)}, 'PASS', 'rev1 item 3: run.json closeStarted 25 s before the close note -> no hang', extra='closeStarted')
want({'x2': dict(close_started=20, close_s=103)}, 'KILL', 'rev1 item 3: closeStarted 83 s before the close note -> exit hang', extra='exit hang: 83 s')
want({'x2': dict(rj={'exitKilled': False, 'exitCode': 3221225477})}, 'KILL', 'rev1 item 4: x2 nonzero exit code, not killed -> KILL', extra='DCS exit code 3221225477')
want({'n0': dict(rj={'exitKilled': False, 'exitCode': 0})}, 'PASS', 'rev1 item 4: exit code 0 is no evidence')
v_, md_ = run3(OPEN3)
check(v_ == 'PASS' and rl.COCKPIT_OFF_NOTE in md_ and 'Scope: the strip-volume (world) half of mode 2 only' in md_,
      'rev1 item 7: x2 "cockpit kept 0 culled 0" (the 1729 / 1834 lines): the PASS is said for the strip volumes only', md_)
want({'n0': dict(no_writes_file=True)}, 'INVALID', 'rev1 item 8: n0 without live-writes.tsv -> INVALID', extra='no live-writes.tsv')
want({'n0b': dict(writes=[])}, 'INVALID', 'rev1 item 8: n0b live-writes.tsv without an LrPeriphery write -> INVALID', extra='no LrPeriphery write')
want({'n0': dict(flown_ini=False)}, 'INVALID', 'rev1 item 8: n0 without engine-ini-flown.ini -> INVALID', extra='no engine-ini-flown.ini')
want({'n0b': dict(end_ini_file=False)}, 'INVALID', 'rev1 item 8: n0b without engine-ini-end.ini -> INVALID', extra='no engine-ini-end.ini')
want({'n0': dict(end_ini_file='nokey')}, 'INVALID', 'rev1 item 8: n0 engine-ini-end.ini without the key -> INVALID', extra='has no [Views] LrPeriphery')

# ---- rev1: the real runs, when present (read only; no machine-wide sources)
RUNS = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs'
a1849 = os.path.join(RUNS, '20261209-1849', 'rig', 'issue34_i34_ni85_1_1209-1851_off')
if os.path.isdir(a1849):
    x = rl.er.arm_exit(a1849, None, None, with_system=False)
    check(not x['evidence'] and x['how'] == 'normal' and x['exit_s'] is not None and x['exit_s'] < 60,
          f'rev1 real 20261209-1849 i34_ni85_1 (watchdog after "end", closed normally, exit 0, log closed): no exit hang now ({x["exit_s"]} s from {x["exit_basis"]})', str(x))
else:
    print('SKIP real 20261209-1849 not present')
a1834 = os.path.join(RUNS, '20261209-1834', 'rig', 'lrpexit3_x2_1209-1835_off')
if os.path.isdir(a1834):
    b = rl.er.baseline(a1834, RUNS, 'census_f4_germany_f2.miz', 'FG off', rl.er.arm_exit(a1834, None, None, with_system=False)['start'], {rl.LRP_KEY: "0"})
    allb = sum(b.values(), [])
    check(not any(n.startswith('20261209-1834') for n in allb), 'rev1 real 1834 x2: its own run\'s n0 / n0b are not in its baseline', str(b))
else:
    print('SKIP real 20261209-1834 not present')

# ---- the v1 reader still reads its own scenario (xc_arm's role parameter is backward compatible)
check(rl.xc_arm.__defaults__ == (None,) and rl.XC_ENGAGED == ('x2a', 'x2b') and rl.XC_ARMS == ('x2a', 'x0', 'x2b'), 'v1 exit check constants and xc_arm default role unchanged')
check(rl.er.EXIT_HANG_S == 60 and rl.er.CTL_MIN == 2, 'exitrule semantics unchanged (hang 60 s, CTL_MIN 2)')
check(rl.XC3_ARMS == ('n0', 'x2', 'n0b') and rl.XC3_CONTROLS == ('n0', 'n0b'), 'v3 arms n0, x2, n0b; controls n0, n0b')

# ---- the generated scenario (gen-lrpexit3.ps1 output), when present
scen = os.path.join(HERE, 'lrpexit3', 'lrpexit3.json')
v1 = os.path.join(HERE, 'lrpexit', 'lrpexit.json')
if os.path.exists(scen):
    s = json.load(open(scen, encoding='utf-8-sig'))
    names = [a['name'] for a in s['arms']]
    check(names == ['n0', 'x2', 'n0b'] and s.get('flyOrder') == ['n0', 'x2', 'n0b'], f'lrpexit3.json arms / fly order n0, x2, n0b (got {names}, {s.get("flyOrder")})')

    def keys(a):
        cur, at, seen = str(s['engineIniPre']['Views']['LrPeriphery']), {}, []
        for x in a['schedule']:
            if x['do'] == 'engineini':
                cur = str(x['set']['LrPeriphery']); seen.append(cur)
            if x['do'] == 'mark':
                at[x['label']] = cur
        return at, seen, cur

    ok = True; why = []
    for a in s['arms']:
        at, seen, cur = keys(a)
        if a['name'] == 'x2':
            ok &= at.get('engaged') == '2' and cur == '2' and at.get('settle') == '0'
        else:
            ok &= set(seen) <= {'0'} and cur == '0' and 'hold' in at and 'engaged' not in at
        ok &= a['mission'] == '@@HEAVY_MISSION@@' and a['profileOverrides'].get('frameGen') == 'Off'
        why.append(f'{a["name"]}: {at} end {cur}')
    check(ok, 'lrpexit3.json: x2 key 2 from "engaged" through the close; n0 / n0b 0 only, "hold"; mission placeholder; FG off', '; '.join(why))
    po = s['profileOverrides']
    check(po.get('freeVram') is False and po.get('lowerMonitor') is False and s.get('keepDcsFront') is True
          and all(a['profileOverrides'].get('freeVram') is False and a['profileOverrides'].get('lowerMonitor') is False for a in s['arms']),
          'lrpexit3.json test flags freeVram=false lowerMonitor=false keepDcsFront=true')
    if os.path.exists(v1):
        o = json.load(open(v1, encoding='utf-8-sig'))
        w = lambda a: [(x['do'], x.get('seconds'), x.get('label')) for x in a['schedule'] if x['do'] in ('wait', 'orbit')]
        x2a = next(a for a in o['arms'] if a['name'] == 'x2a')
        same = all(w(a) == w(x2a) and a['seconds'] == x2a['seconds'] for a in s['arms'])
        check(same, 'lrpexit3.json: every arm has the short shape and timings of x2a (1729)')
        check(s['engineIniPre'] == o['engineIniPre'], 'lrpexit3.json engineIniPre as lrpexit.json')
else:
    print('SKIP lrpexit3.json not generated (pwsh -NoProfile -File gen-lrpexit3.ps1)')

# ---- rev5 (exitrule REVIEW 4) / rev8 (REVIEW 7): only a mission-load crash with the lever off at the start and no live-writes.tsv line
# for DcsQvCull.ini is NO DATA (crashed before); a crash during the flight keeps its KILL (rev5-rev7: NO DATA without an on-write)
want({'x2': dict(crash=True, writes=[], error='DCS crashed during the flight (dcs.20261209-163400.crash)')}, 'KILL',
     'rev8: x2 crash file during the flight, no LrPeriphery on-write, LrPeriphery 0 at the start -> KILL (rev5: NO DATA)', extra='exit evidence in x2')
want({'x2': dict(crash=True, writes=[], error='DCS exited during the mission load')}, 'NO DATA (crashed before the lever was switched)',
     'rev8: x2 mission-load crash, no live-writes.tsv line, LrPeriphery 0 at the start', extra='DCS died during the mission load')
want({'x2': dict(crash=True, error='DCS crashed during the flight (dcs.20261209-163400.crash)')}, 'KILL',
     'rev5 #3 control: x2 crash after its on-write -> KILL', extra='exit evidence in x2')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
