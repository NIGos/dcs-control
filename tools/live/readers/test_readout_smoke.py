"""Synthetic test of readout_smoke.py (r9c): a fake smoke start in the real line formats (perf, ini reloaded, d3d submit, vb spread,
Cheeky live reload / FEATURE_VRAM, OFXR records, gpu passes, capture done.txt, dcs.log). One PASS start, then one FAIL per check.
  py -3 -I test_readout_smoke.py"""
import contextlib, datetime as dt, io, json, os, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exit1: no machine-wide CrashDumps / WER reads in the synthetic tests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_smoke as rs  # noqa: E402

DAY = dt.datetime(2026, 12, 9)
T0 = 14 * 3600
fails = passes = 0
MARKS = [('smoke aa', 25, 20), ('smoke submit on', 45, 15), ('smoke submit off', 60, 15), ('smoke trees on', 75, 22), ('smoke trees off', 97, 12),
         ('smoke factorial on', 109, 12), ('smoke factorial off', 121, 10), ('smoke cheeky on', 131, 10), ('smoke cheeky off', 141, 8),
         ('smoke tfg on', 149, 20), ('smoke tfg off', 169, 10), ('smoke suite', 179, 25), ('smoke capture', 204, 12), ('end', 216, 0)]


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2000:] if detail else ''))


def ts(s):
    s = s % 86400
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def write(d, rel, text):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(text if isinstance(text, str) else json.dumps(text))
    return p


def build(root, drop=(), fps=45.0, tfg=3, fly=True, cap=True, closed=True, extra_qv=(), repeats=0, aa=2, sw_at=1.6, crash=False,
          close='DCS closed normally'):
    """tfg / aa: real + synthetic images per app frame in "smoke tfg on" / every other window ("smoke aa" included); repeats:
    re-submissions (c=0) per app frame on top (DCS below display / N, smoke 2026-12-09: 562 repeats for 394 real in 2X)."""
    d = os.path.join(root, 'rig', 'smoke_smoke_1209-1400_off'); os.makedirs(d)
    F = T0 + 15                         # the schedule's 0 = FLY + 15 s
    m = {lab: F + s for lab, s, _ in MARKS}
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 200)})
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(F + s)}\t{int((F + s) * 1e7)}\t{lab}\n' for lab, s, _ in MARKS))
    qv = [(T0 - 100, 'd3d submit: ENGAGED on the render thread (tid 1): DCS\'s context calls are replayed by the submit worker (tid 2)')]
    if fly:
        qv.append((T0, 'rig autostart: flying (model time 1.0 s)'))
    qv += [(F + 2 * k, f'perf: fps={fps:.1f} ft p50/p95=22.0/25.0 ms render-thread busy=60% gpu util=90% (dcs 88%) governor=0') for k in range(0, 116)]

    def rl(lab, chg):
        return (m[lab] + 1.2, f'config: ini reloaded at {ts(m[lab] + 1.2)[:8]}, keys changed: {chg} ({chg.count("->")} keys, 1 engine)')
    if 'ini' not in drop:
        qv += [rl('smoke submit on', 'D3D.SubmitThreadPause 1->0'), rl('smoke submit off', 'D3D.SubmitThreadPause 0->1'),
               rl('smoke trees on', 'D3D.BillboardVbSpread 0->256, D3D.BillboardPack 0->272'), rl('smoke trees off', 'D3D.BillboardVbSpread 256->0, D3D.BillboardPack 272->0'),
               rl('smoke factorial on', 'RtMeasure.EmptySkip2 0->1, D3D.BillboardPrefilterCache 0->1'), rl('smoke factorial off', 'RtMeasure.EmptySkip2 1->0, D3D.BillboardPrefilterCache 1->0')]
    if 'switch' not in drop:
        qv += [(m['smoke submit on'] + sw_at, 'd3d submit: SWITCH seq=2 state=ENGAGED qpc=1 qpc_hz=10000000 frame=10 (the render thread, at an xrEndFrame return)'),
               (m['smoke submit off'] + sw_at, 'd3d submit: SWITCH seq=3 state=PAUSED qpc=2 qpc_hz=10000000 frame=20 (the render thread, at an xrEndFrame return)')]
    if 'probe' not in drop:
        qv.append((m['smoke submit off'] + 12, 'd3d submit: mtlock probe: 40 probes in 10.0 s (window closed, d3d11\'s protection on): enter+leave pair, cold median 38.5 ns (p90 60.0)'))
    if 'trees' not in drop:
        for q in (10, 20):
            qv.append((m['smoke trees on'] + q, f'vb spread: 10.0 s block=0 stride=256 passes=0x5 timing=0 | frames=500 | draws seen=9000 (18.0/f) spread=8800 stock=200 near-miss=0 | pack K=16 packed=7000 (14.0/f)'))
    if 'passes' not in drop:
        qv.append((m['smoke suite'] + 12, '  gpu passes: 9.100 ms/frame exclusive GPU time in passes, 2 kinds'))
    qv += list(extra_qv)
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(qv, key=lambda q: q[0])))
    ck = [(T0 - 90, 'VRAM_STAGE DLSS-NR feature create view=0 input=2000x2000 vram_before_mb=8000.0 vram_after_mb=8040.0 delta_mb=+40.0')]
    if 'cheeky' not in drop:
        ck += [(m['smoke cheeky on'] + 1, 'DCS Control live reload: applied DcsTransportWorker=1; next start: none'), (m['smoke cheeky off'] + 1, 'DCS Control live reload: applied DcsTransportWorker=0; next start: none')]
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'), ''.join(f'{ts(s)} [T1] {x}\n' for s, x in ck))
    t0 = T0 - 10; recs = []
    for lab, s, w in MARKS:
        n = tfg if lab == 'smoke tfg on' else aa
        tt = F + s
        while tt < F + s + w - 0.05:
            # the real OFXR shape: app_begin_frame as B + E, presenter_submission c = 1 real / 2 synthetic / 0 repeat (RIG.md)
            recs += [(tt, 'app_begin_frame', 'B', 0), (tt + 0.001, 'app_begin_frame', 'E', 0)]
            recs += [(tt + 0.004 * (j + 1), 'presenter_submission', 'I', 1 if j == 0 else 2) for j in range(n)]
            recs += [(tt + 0.004 * (n + j + 1), 'presenter_submission', 'I', 0) for j in range(repeats)]
            tt += 0.05
    write(d, f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=t0)):%Y%m%d-%H%M%S}-pid1.log',
          ''.join(f'seq={k + 1} ms={(s - t0) * 1000:.1f} tid=1 phase={ph} op={op} result=0 dur_us=0 a=0 b=0 c={c}\n' for k, (s, op, ph, c) in enumerate(recs)))
    if cap:
        write(d, os.path.join('tap', 'cap01_smoke', 'done.txt'), 'complete: 2 of 2 submissions\n')
    log = '2026-12-09 14:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\census_f4_germany_f2.miz\n'
    if fly:
        log += '2026-12-09 14:00:01.000 INFO    WWT (Main): F-4E-45MC\n'
    if closed:
        log += '2026-12-09 15:00:00.000 INFO    EDCORE (Main): === Log closed.\n'
    write(d, 'dcs.log', log)
    if close:       # rev2: the rig's close note (exitrule rev1 needs "DCS closed normally" for a clean exit); None = no note
        with open(os.path.join(root, 'rig', 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{(DAY + dt.timedelta(seconds=m["end"] + 27)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {close}', file=fh)
    if crash:
        write(d, 'dcs.20261209-150000.crash', 'crash\n')
    return d


def run(logs=None, **kw):
    root = tempfile.mkdtemp(prefix='smk_')
    build(root, **kw)
    out = os.path.join(root, 'readout-smoke.md')
    buf = io.StringIO()
    # rev3: --dcs-logs defaults to the real Saved Games folder: the synthetic tests pass an empty one (or theirs)
    with contextlib.redirect_stdout(buf):
        code = rs.main(['--run', root, '--out', out, '--dcs-logs', logs or tempfile.mkdtemp(prefix='smk_logs_')])
    return code, buf.getvalue().strip(), open(out, encoding='utf-8').read()


code, line, md = run()
check(code == 0 and line == 'SMOKE PASS', 'every key engaged, FLY, fps and cadence sane, capture, clean exit -> SMOKE PASS (exit 0)', md)
for what, kw, name in (('no ini reloaded lines', dict(drop=('ini',)), 'ini:'), ('no SWITCH line', dict(drop=('switch',)), 'submit:'),
                       ('no mtlock probe', dict(drop=('probe',)), 'submit:'), ('no vb spread line', dict(drop=('trees',)), 'trees:'),
                       ('no Cheeky reload', dict(drop=('cheeky',)), 'cheeky:'), ('cadence stays 2X in tfg on', dict(tfg=2), 'fg3x:'),
                       ('no pass table', dict(drop=('passes',)), 'passes:'), ('no capture', dict(cap=False), 'capture:'),
                       ('FLY not reached', dict(fly=False), 'fly:'), ('fps 12', dict(fps=12.0), 'fps:'), ('crash file in the arm folder', dict(crash=True), 'exit:'),
                       ('vb spread OFF for this session', dict(extra_qv=[(T0 + 30, 'vb spread: OFF for this session (a test reason)')]), 'trees:')):
    code, line, md = run(**kw)
    check(code == 2 and line.startswith('SMOKE FAIL') and name in line, f'{what} -> SMOKE FAIL naming {name[:-1]} (got {code}: {line[:200]})', md)
# exit1 (2026-12-09, rule changed after seeing data): an open dcs.log without evidence is reported, the exit row passes
code, line, md = run(closed=False)
check(code == 0 and line == 'SMOKE PASS' and 'dcs.log not closed (baseline' in md, f'dcs.log not closed, no evidence: exit row passes with the baseline note (got {code}: {line[:200]})', md)
# rev2 (2026-12-09 evening): exitrule 'unresolved' -> the exit row reads NOT RESOLVED, never PASS; the verdict is not SMOKE PASS
code, line, md = run(close=None)
check(code == 2 and line.startswith('SMOKE NOT RESOLVED') and 'exit not proven clean (no rig close note' in line and '| exit | NOT RESOLVED |' in md,
      f'rev2: no rig close note (exit unresolved) -> exit row NOT RESOLVED, SMOKE NOT RESOLVED (exit 2) (got {code}: {line[:200]})', md)
code, line, md = run(close='DCS closed in the cleanup')
check(code == 2 and line.startswith('SMOKE NOT RESOLVED') and 'cleanup' in line, f'rev2: a cleanup close -> SMOKE NOT RESOLVED (got {code}: {line[:200]})', md)
code, line, md = run(close=None, closed=False)
check(code == 2 and line.startswith('SMOKE NOT RESOLVED'), f'rev2: open dcs.log and no close note (unresolved, not report) -> SMOKE NOT RESOLVED (got {line[:160]})', md)
code, line, md = run(close=None, cap=False)
check(code == 2 and line.startswith('SMOKE FAIL') and 'capture:' in line and 'exit:' in line, f'rev2: a FAIL row plus the unresolved exit -> SMOKE FAIL naming both (got {line[:200]})', md)
code, line, md = run(close='DCS did not close in 90 s: killed')
check(code == 2 and line.startswith('SMOKE FAIL') and 'exit:' in line, f'rev2 control: the rig killed DCS -> exit FAIL (got {line[:160]})', md)
code, line, md = run(fly=True)
check('| cadence | PASS |' in md and 'FG factor 2.00' in md, 'the 2X cadence row reads FG factor 2.00', md)

# ---- smoke 2026-12-09 (trial-r9, 20261209-0932): the three tooling false FAILs, each with its strict counterpart
SCAN = ('bb pack: shader cache scan (313 ms): 477 cache files (0 unreadable), 28 speedtree G-buffer files, 652 shader blobs, 326 vertex '
        'shaders (238 duplicates), 79 patchable, 9 refused; 79 candidates with a stream-output probe')
code, line, md = run(repeats=1, extra_qv=[(T0 + 95, SCAN)])
check(code == 0 and line == 'SMOKE PASS' and 'FG factor 2.00' in md and 'repeats' in md,
      'DCS below 90/2 (one repeat per app frame: 3 submissions per app frame) and the cache scan\'s "9 refused" count -> still SMOKE PASS', md)
code, line, md = run(aa=1, repeats=1)
check(code == 2 and 'cadence:' in line, f'FG not generating in "smoke aa" (real + repeats only) -> cadence FAIL (got {line[:160]})', md)
code, line, md = run(tfg=4)
check(code == 2 and 'fg3x:' in line, f'4 images per real frame in "smoke tfg on" (not 3X) -> fg3x FAIL (got {line[:160]})', md)
code, line, md = run(repeats=2, tfg=3)
check('| fg3x | PASS |' in md, 'repeats in both windows do not move the 3X factor (3.00 vs 2.00) -> fg3x PASS', md)
for what, ln in (('BillboardPack not applied', 'bb pack: [D3D] BillboardPack=272 not applied: it needs [D3D] BillboardVbSpread (Faster distant trees) on'),
                 ('BillboardPack refused', 'bb pack: [D3D] BillboardPack=3 refused (0, or 1, 2, 4, 8, 16, 32, each + 256 for the flat shadow pass too): taken as 0'),
                 ('bb pack latched off', 'bb pack: OFF for this session (a fault in its draw hook or build thread): DCS\'s own tree draws from now on; the spread is not affected'),
                 ('bb pack build fault', 'bb pack: fault in the build thread: nothing packed this session (the spread is not affected)'),
                 ('flat refused on the card', 'bb pack flat: BillboardPack + 256 refused on this graphics card (vendor 0x1002): the flat shadow pass is packed on NVIDIA only'),
                 ('primitive ids', SCAN + ' (packed primitive ids differ: packing refused for this session, trees draw as usual)'),
                 ('status off', 'billboard pack status: off (safety: a fault in its draw hook or build thread; DCS draws the trees as usual)')):
    code, line, md = run(extra_qv=[(T0 + 95, ln)])
    check(code == 2 and 'trees:' in line, f'{what} -> trees FAIL (got {line[:160]})', md)
code, line, md = run(extra_qv=[(T0 + 5, 'd3d submit: KILLED: an OpenXR dispatch entry is no longer the section wrapper; every call goes straight to d3d11 for the rest of the session')])
check(code == 2 and 'submit:' in line and 'no longer the section wrapper' in line, f'KILLED -> submit FAIL naming the reason (got {line[:200]})', md)

# ---- audit1 (2026-12-09): a switch logged just before its own mark is its window's; one past the state-check end is not
code, line, md = run(sw_at=-0.076)
check(code == 0 and line == 'SMOKE PASS', f'audit1: SWITCH 76 ms before its own mark -> submit PASS (got {line[:160]})', md)
code, line, md = run(sw_at=14.95)
check(code == 2 and 'submit:' in line, f'audit1: SWITCH 50 ms before the NEXT mark (past the state-check end) -> submit FAIL (got {line[:160]})', md)
code, line, md = run(sw_at=-3.0)
check(code == 2 and 'submit:' in line, f'audit1: SWITCH 3 s before its own mark (outside the 2 s tolerance) -> submit FAIL (got {line[:160]})', md)

# ---- rev3 (review 2): the DCS log folder's crash files reach the exit row; the ANTIFREEZE FLY proof is named
_logs = tempfile.mkdtemp(prefix='smk_logs_')
_p = os.path.join(_logs, 'dcs.20261209-crash.crash'); open(_p, 'w').write('crash')
_t = (DAY + dt.timedelta(seconds=T0 + 60)).timestamp(); os.utime(_p, (_t, _t))
code, line, md = run(logs=_logs)
check(code == 2 and line.startswith('SMOKE FAIL') and 'exit:' in line and 'crash file' in line,
      f'rev3 #7: a crash file in the DCS log folder inside the window -> exit FAIL (was never looked at: judge got no dcs_logs) (got {line[:200]})', md)
check(rs.check.__defaults__ == (None,) and 'ANTIFREEZE' in rs.__doc__, 'rev3 #10: check() takes dcs_logs; the docstring names the ANTIFREEZE FLY proof')
code, line, md = run(fly=False)
check('ModelTimeQuantizer: ANTIFREEZE ENABLED' in line, f'rev3 #10: the FLY FAIL text names the ANTIFREEZE proof (got {line[:240]})', md)

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
