"""Synthetic test of readout_refly.py (no flight): fake refly starts in the real line formats (engine perf / small exact2 /
"config: ini reloaded" / "vb pin:" / "vb spread" / prefilter lines, Cheeky worker and live-reload lines, Quad Views coverage
lines, marks "aa k" / "block k off|on" / "post v" / "fdcheck 1"), the final verdicts and the --early watchdog.
  py -3 -I test_readout_refly.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_refly as rr  # noqa: E402

DAY = dt.datetime(2026, 12, 8)
ST = '1208-1300'
T0 = 13 * 3600
PAT = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
BS, AA = 40, 45
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2500:] if detail else ''))


def ts(s):
    s = s % 86400
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def write(d, rel, data):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(data if isinstance(data, str) else json.dumps(data))
    return p


def schedule(n):
    out = [('aa 1', T0 + 20), ('aa 2', T0 + 20 + AA)]
    t = T0 + 20 + 2 * AA
    for i in range(1, n + 1):
        out.append((f'block {i} {PAT[(i - 1) % 8]}', t)); t += BS
    out.append(('end', t))
    return out


def make_arm(rig, scen, arm, n=24, eff=0.0, noise=0.05, base_ft=24.0, verdict='CPU', busy=97, aa_shift=0.0, confirm=True,
             engage='ok', lever='pack', capped=False, gpu_on=0, end_at=None, seed=1, extra_marks=(), cheeky_stop=False, exit_ok=True):
    """One fake start. lever: 'pack' (vbpin_p), 'packu' (vbpin_u), 'pf' (prefilter), 'a1' (Cheeky worker). engage: 'ok',
    'none' (ON never engaged), 'leak' (OFF engaged). exit_ok (rev3): a closed dcs.log and the rig's "DCS closed normally" note
    27 s after the last mark (exitrule rev3 reads an arm without dcs.log 'unresolved'; it was 'nolog', silently clean)."""
    random.seed(seed)
    d = os.path.join(rig, f'{scen}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100)})
    sch = schedule(n)
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch] + list(extra_marks)
    if end_at is not None:
        marks = [m for m in marks if m[0] <= end_at] + [(end_at, 'early-now')]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    ev, ck = [(T0 - 40, 'rig autostart: flying')], []
    state = {}
    for lab, s in sch:
        state[lab] = s
    t_end = sch[-1][1] if end_at is None else end_at
    word_at = []
    prev = 'off'
    for lab, s in sch:
        w = 'on' if lab.endswith(' on') else 'off'
        word_at.append((s, w, lab))
        if lab.startswith('block') and w != prev:
            tgt_on = w == 'on'
            sw = s - 0.3
            if lever in ('pack', 'packu'):
                if confirm:
                    ev.append((sw + 0.1, f'config: ini reloaded (1 change): D3D.BillboardPack {"272->0" if tgt_on else "0->272"}'))
                if lever == 'pack' and engage != 'none':
                    ev.append((sw + 0.2, 'vb pin: spread per-draw hook ' + ('out (every billboard VB pinned)' if tgt_on else 'back in')))
            elif lever == 'pf':
                if confirm:
                    ev.append((sw + 0.1, f'config: ini reloaded (1 change): D3D.BillboardPrefilterCache {"0->1" if tgt_on else "1->0"}'))
                ev.append((sw + 0.2, 'vb spread prefilter: size cache ' + ('4-way' if (tgt_on and engage != 'none') or engage == 'leak' else 'direct-mapped')))
            elif lever == 'a1' and confirm:
                ck.append((sw + 0.5, f'[T1] DCS Control live reload: applied DcsTransportWorker={1 if tgt_on else 0}; next start: none'))
        if lab.startswith('block'):
            prev = w

    def word(t):
        w = 'off'
        for s, x, lab in word_at:
            if t >= s and lab.startswith('block'):
                w = x
            elif t >= s and lab.startswith('aa'):
                w = 'off'
        return w
    t = T0 - 30.0
    while t <= t_end + 1:
        w = word(t)
        on = w == 'on' and t >= T0 + 20 + 2 * AA
        ft = base_ft + (eff if on else 0.0) + random.gauss(0, noise)
        if T0 + 20 + AA <= t < T0 + 20 + 2 * AA:
            ft += aa_shift
        fps = 1000.0 / ft
        cap_txt = f'verdict=capped {fps:.1f} fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)' if capped else \
            (f'verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)' if verdict == 'CPU' else 'verdict=GPU (2 s GPU, 0 CPU, 0 capped, 0 mixed of 2)')
        dcs = 64 + (gpu_on if on else 0)
        ev.append((t, f'perf: fps={fps:.1f} ft p50/p95={ft:.1f}/{ft + 3:.1f} ms render-thread busy={busy if not capped else 60}% gpu util={dcs + 6}% (dcs {dcs}%) {cap_txt} engine=on governor=0 views=4'))
        ev.append((t + 0.5, f'small exact2: 2.0 s block=0 frames={int(2000 / ft)} rt_us/f={ft * 900:.1f}'))
        if lever in ('pack', 'packu') and int(t) % 5 == 0:
            packed = 0 if (lever == 'packu' and on) or lever == 'pack' else 4000
            spread = 0 if lever == 'pack' and (on if engage == 'ok' else False) else 2000
            if lever == 'packu' and engage == 'none' and on:
                packed = 4000
            if lever == 'pack' and engage == 'leak' and not on:
                spread = 0
            ev.append((t + 1, f'vb spread: 5.0 s block=0 stride=256 passes=0x5 timing=0 | frames=200 | draws seen=10000 (50.0/f) spread={spread} stock=0 | pack K=16 packed={packed} (1.0/f)'))
        if lever == 'pf' and int(t) % 5 == 0:
            hits = 17000 if (on and engage != 'none') or (not on and engage == 'leak') else 0
            ev.append((t + 1, f'vb spread prefilter: block=0 on | prefiltered=46316 (2573.1/f) of which by size {hits} ({hits / 18:.1f}/f, cache on) | DrawPre cpu not measured'))
            ev.append((t + 1, 'vb spread prefilter passed on: block=0 | no note 0.0/f (size cache ' + ('4-way' if hits else 'direct-mapped') + ')'))
        if lever == 'a1':
            n_ev = 95 if (on and engage != 'none') or (not on and engage == 'leak' and t >= T0 + 20 + 2 * AA) else 0
            if n_ev:
                ck.append((t + 0.2, f'[T1] DCS transport worker: {n_ev} focus evaluations off the render thread in 1.00 s (inline 0, first frames of new features or textures inline 0, render thread waited for the worker 1 times, 900 us in all, longest 900 us; since start: failures 0, frames 99)'))
        t += 2.0
    if cheeky_stop:
        ck.append((T0 + 300, '[T1] DCS transport worker: deferred done waiter gave up after 100 ms'))
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    if ck:
        write(d, 'cheeky/CheekyFoveatedDLSS-Standalone.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ck, key=lambda z: z[0])))
    if exit_ok:
        write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n'
              '2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n')
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{DAY + dt.timedelta(seconds=max(s for s, _ in marks) + 27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)
    return d


EMPTY_LOGS = tempfile.mkdtemp(prefix='refly-dcslogs-')     # rev3: --dcs-logs defaults to the real Saved Games folder


def read(run, item, extra=()):
    buf = io.StringIO()
    extra = list(extra) + ([] if '--dcs-logs' in extra else ['--dcs-logs', EMPTY_LOGS])
    with contextlib.redirect_stdout(buf):
        rr.main(['--run', run, '--item', item] + extra)
    j = json.load(open(os.path.join(run, f'readout-refly-{item}.json'), encoding='utf-8'))
    md = open(os.path.join(run, f'readout-refly-{item}.md'), encoding='utf-8').read()
    return j['verdict'], md


def early(arm, item, name, min_fps=None):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = rr.main(['--early', '--arm', arm, '--item', item, '--arm-name', name] + (['--min-fps', str(min_fps)] if min_fps else []))
    return code, buf.getvalue()


def new_run(tag):
    d = tempfile.mkdtemp(prefix=f'refly-{tag}-')
    os.makedirs(os.path.join(d, 'rig'))
    return d, os.path.join(d, 'rig')


# ------------------------------------------------------------------------------------------------ final verdicts
run, rig = new_run('vbgo')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, gpu_on=2)
make_arm(rig, 'vbpin', 'vbpin_u', n=16, lever='packu', eff=-0.1, seed=2)
v, md = read(run, 'vbpin')
check(v == 'GO', 'vbpin: ON 0.4 ms faster -> GO', v + '\n' + md)
check('the pin alone' in md and 'difference of the in-start effects' in md, 'vbpin: the pin (S2 - S1) and the difference reported', md)
check('DCS GPU use % ON - OFF: mean +1.' in md or 'DCS GPU use % ON - OFF: mean +2.' in md, 'vbpin: DCS GPU use change reported', md)

run, rig = new_run('vbpass')
make_arm(rig, 'vbpin', 'vbpin_p', eff=0.0, noise=0.03)
v, md = read(run, 'vbpin')
check(v == 'PASS (non-inferior)', 'vbpin: no effect, tight -> PASS (non-inferior)', v + '\n' + md)

run, rig = new_run('vbkill')
make_arm(rig, 'vbpin', 'vbpin_p', eff=+0.5)
v, md = read(run, 'vbpin')
check(v == 'KILL', 'vbpin: ON 0.5 ms slower -> KILL', v + '\n' + md)

run, rig = new_run('vbgpu')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, verdict='GPU')
v, md = read(run, 'vbpin')
check(v == 'INVALID' and 'not CPU-bound' in md, 'vbpin: GPU-bound A/A -> INVALID (not CPU-bound)', v + '\n' + md)

run, rig = new_run('vbcap')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, capped=True)
v, md = read(run, 'vbpin')
check(v == 'INVALID' and 'capped' in md, 'vbpin: capped A/A -> INVALID', v + '\n' + md)

run, rig = new_run('vbaa')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, aa_shift=0.8)
v, md = read(run, 'vbpin')
check(v == 'INVALID' and 'A/A disagrees' in md, 'vbpin: A/A off by 0.8 ms -> INVALID', v + '\n' + md)

run, rig = new_run('vbeng')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, engage='none')
v, md = read(run, 'vbpin')
check(v == 'INVALID' and 'ON not engaged' in md, 'vbpin: hook never out -> INVALID (not engaged)', v + '\n' + md)

run, rig = new_run('vbconf')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, confirm=False)
v, md = read(run, 'vbpin')
check(v == 'INVALID' and 'not confirmed' in md, 'vbpin: no "ini reloaded" -> INVALID (switch not confirmed)', v + '\n' + md)

run, rig = new_run('vbfew')
make_arm(rig, 'vbpin', 'vbpin_p', n=8, eff=-0.4)
v, md = read(run, 'vbpin')
check(v == 'NOT RESOLVED (too few pairs)', 'vbpin: 4 pairs -> NOT RESOLVED (too few pairs)', v + '\n' + md)

run, rig = new_run('pfgo')
make_arm(rig, 'prefilter', 'prefilter', lever='pf', eff=-0.3)
v, md = read(run, 'prefilter')
check(v == 'GO', 'prefilter: engaged, faster -> GO', v + '\n' + md)

run, rig = new_run('pfleak')
make_arm(rig, 'prefilter', 'prefilter', lever='pf', eff=-0.3, engage='leak')
v, md = read(run, 'prefilter')
check(v == 'INVALID' and 'OFF engaged' in md, 'prefilter: size-cache hits in OFF -> INVALID', v + '\n' + md)

run, rig = new_run('a1go')
a1 = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5, extra_marks=[(T0 + 2000, 'post 0'), (T0 + 2020, 'post 1')])
make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', eff=0.0, capped=True, seed=3)
write(a1, 'a1live_post_0.png', 'x'); write(a1, 'a1live_post_1.png', 'x')
write(a1, 'tap/cap01_a1live_post_0/done.txt', 'done'); write(a1, 'tap/cap02_a1live_post_1/done.txt', 'done')
v, md = read(run, 'a1live')
check(v.startswith('GO') and 'PILOT CHECK' in v, 'a1live: worker faster -> GO + PILOT CHECK', v + '\n' + md)
check('post 0: shot yes, headset capture complete' in md and 'latency sanity (ON windows)' in md, 'a1live: post shots / captures and worker waits reported', md)
check('a1fg (REPORT' in md and 'DCS GPU busy ms per frame ON - OFF' in md and 'cadence ON' in md, 'a1live: a1fg headroom reported', md)

run, rig = new_run('a1stop')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5, cheeky_stop=True)
v, md = read(run, 'a1live')
check(v.startswith('KILL'), 'a1live: "deferred done waiter gave up" -> KILL', v + '\n' + md)

run, rig = new_run('a1inert')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5, engage='none')
v, md = read(run, 'a1live')
check(v.startswith('INVALID'), 'a1live: no worker evaluations in ON -> INVALID', v + '\n' + md)

run, rig = new_run('abort')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'error': 'watchdog ABORT (INVALID): capped: frame interval cannot move'})
v, md = read(run, 'vbpin')
check('INVALID' in v, 'vbpin: watchdog-aborted arm -> INVALID', v + '\n' + md)

# ------------------------------------------------------------------------------------------------ review rev1 (2026-12-09)
def _prepend_cheeky(d, lines):
    """An appended Cheeky log (as the rig copies it): lines of an earlier start before this start's."""
    p = os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log')
    old = open(p, encoding='utf-8').read() if os.path.exists(p) else ''
    write(d, 'cheeky/CheekyFoveatedDLSS-Standalone.log', ''.join(f'{ts(s)} {x}\n' for s, x in lines) + old)


# #10: a stale "waiter gave up" line of the previous start (60 s before this start's "started", inside the old 240 s lead)
run, rig = new_run('a1stale')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_prepend_cheeky(d, [(T0 - 200, '[T9] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit'),
                    (T0 - 160, '[T9] DCS transport worker: deferred done waiter gave up after 100 ms')])
v, md = read(run, 'a1live')
check(v.startswith('GO') and 'waiter gave up' not in md, 'rev1 #10: a "waiter gave up" line of the previous start (before run.json started) is not this start\'s: GO, no KILL (old reader: KILL)', v + '\n' + md)
# the same line AFTER "started" (this start's) still kills
run, rig = new_run('a1stale2')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_prepend_cheeky(d, [(T0 - 90, '[T9] DCS transport worker: deferred done waiter gave up after 100 ms')])
v, md = read(run, 'a1live')
check(v.startswith('KILL'), 'rev1 #10: the same stop line after run.json started (this start) -> KILL', v + '\n' + md)
# from the first "Standalone initializing" at / after started: a line after started but before this process's Cheeky came up is not its
run, rig = new_run('a1init')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_prepend_cheeky(d, [(T0 - 95, '[T9] DCS transport worker: deferred done waiter gave up after 100 ms'),
                    (T0 - 90, '[T1] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit')])
v, md = read(run, 'a1live')
check(v.startswith('GO'), 'rev1 #10: a line after "started" but before this process\'s first "Standalone initializing" is dropped -> GO', v + '\n' + md)
# #11 (refly side): no run.json started -> INVALID, never a read of mixed starts
run, rig = new_run('a1nost')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
write(d, 'run.json', {'run': os.path.basename(d)})
v, md = read(run, 'a1live')
check(v.startswith('INVALID') and 'no "started"' in md, 'rev1 #10/#11: a1v without run.json started -> INVALID (Cheeky lines cannot be cut)', v + '\n' + md)
# #13: the REPORT arm aborted -> the verdict arm stands, the report section is dropped
run, rig = new_run('a1fgabort')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
fg = make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', eff=0.0, capped=True, seed=3)
write(fg, 'run.json', {'run': os.path.basename(fg), 'started': iso(T0 - 100), 'error': 'watchdog ABORT (INVALID): frozen'})
v, md = read(run, 'a1live')
check(v.startswith('GO') and 'report section dropped' in md and 'DCS GPU busy ms per frame ON - OFF' not in md,
      'rev1 #13: a1fg (REPORT arm) aborted by the watchdog: a1v stays GO, the a1fg section is dropped (old reader: INVALID)', v + '\n' + md)
run, rig = new_run('vbuabort')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, gpu_on=2)
u = make_arm(rig, 'vbpin', 'vbpin_u', n=16, lever='packu', eff=-0.1, seed=2)
write(u, 'run.json', {'run': os.path.basename(u), 'started': iso(T0 - 100), 'error': 'VRAM gate: 900 MB free'})
v, md = read(run, 'vbpin')
check(v == 'GO' and 'report section dropped' in md and 'the pin alone' not in md, 'rev1 #13: vbpin_u (REPORT arm) aborted (VRAM gate): vbpin stays GO (old reader: NO DATA (VRAM))', v + '\n' + md)
# the VERDICT arm aborted still voids the item
run, rig = new_run('a1vabort')
a = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
write(a, 'run.json', {'run': os.path.basename(a), 'started': iso(T0 - 100), 'stopError': 'DCS gone'})
v, md = read(run, 'a1live')
check(v.startswith('NO DATA'), 'rev1 #13: the verdict arm aborted -> NO DATA (aborted), as before', v + '\n' + md)
# #14: the exit rule's notes are in the read-out; an exception in it -> NOT RESOLVED with the message
run, rig = new_run('a1exnotes')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
v, md = read(run, 'a1live')
check('exit (a1v): exit:' in md, 'rev1 #14: the exit rule\'s notes are printed (old reader: dropped)', md)
import exitrule as _er  # noqa: E402
_judge = _er.judge
def _boom(*a, **k):
    raise RuntimeError('synthetic exit rule failure')
_er.judge = _boom
try:
    run, rig = new_run('a1exerr')
    make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
    v, md = read(run, 'a1live')
finally:
    _er.judge = _judge
check(v.startswith('NOT RESOLVED') and 'synthetic exit rule failure' in v + md, 'rev1 #14: exitrule.judge raises -> NOT RESOLVED with the message (old reader: GO, silent)', v + '\n' + md)

# rev2 (2026-12-09 evening): exitrule 'unresolved' (a dcs.log, but no "DCS closed normally" note) caps GO / PASS at NOT RESOLVED
def exit_files(d, close='DCS closed normally', closed=True):
    """rev2: a dcs.log (closed or open) and the rig's close note 27 s after the arm's last mark (None = no note)."""
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n'
          + ('2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n' if closed else '2026-12-08 14:00:00.000 INFO    EDCORE (Main): running\n'))
    sp = os.path.join(os.path.dirname(d), 'steps.log')           # rev3: drop make_arm's default close note of this arm
    if os.path.exists(sp):
        keep = [l for l in open(sp, encoding='utf-8') if f' {os.path.basename(d)} ' not in l]
        open(sp, 'w', encoding='utf-8').write(''.join(keep))
    if close:
        with open(os.path.join(os.path.dirname(d), 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{rr.rb.marks(d)[-1][0] + dt.timedelta(seconds=27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {close}', file=fh)


run, rig = new_run('vbunres')
exit_files(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), close=None)
v, md = read(run, 'vbpin')
check(v.startswith('NOT RESOLVED (exit not proven clean') and 'the statistics alone said GO' in md and 'no rig close note' in md,
      'rev2: vbpin GO, dcs.log closed, no rig close note (unresolved) -> NOT RESOLVED "exit not proven clean"', v + '\n' + md)
run, rig = new_run('vbclean')
exit_files(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4))
v, md = read(run, 'vbpin')
check(v == 'GO' and 'not proven clean' not in md, 'rev2 control: vbpin GO with "DCS closed normally" -> GO', v + '\n' + md)
run, rig = new_run('pfunres')
exit_files(make_arm(rig, 'prefilter', 'prefilter', lever='pf', eff=-0.4), close='DCS closed in the cleanup')
v, md = read(run, 'prefilter')
check(v.startswith('NOT RESOLVED (exit not proven clean') and 'cleanup' in md, 'rev2: prefilter GO with a cleanup close (unresolved) -> NOT RESOLVED', v + '\n' + md)
run, rig = new_run('a1unres')
exit_files(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), close=None, closed=False)
v, md = read(run, 'a1live')
check(v.startswith('NOT RESOLVED (exit not proven clean') and 'PILOT CHECK' in v, 'rev2: a1live GO, open log, no close note -> NOT RESOLVED (+ PILOT CHECK kept)', v + '\n' + md)
run, rig = new_run('vbslowunres')
exit_files(make_arm(rig, 'vbpin', 'vbpin_p', eff=0.4), close=None)
v, md = read(run, 'vbpin')
check(v == 'KILL', 'rev2: vbpin slower with the exit unresolved stays KILL', v + '\n' + md)
run, rig = new_run('vbkilled')
exit_files(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), close='DCS did not close in 90 s: killed')
v, md = read(run, 'vbpin')
check(v == 'KILL', 'rev2 control: the rig killed DCS -> exit evidence, KILL', v + '\n' + md)

# rev3 (review 2): an arm without dcs.log is 'unresolved' (was 'nolog': silently GO); the lever spec of each LEVERS entry
run, rig = new_run('vbnolog')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
os.remove(os.path.join(d, 'dcs.log'))
v, md = read(run, 'vbpin')
check(v.startswith('NOT RESOLVED (exit not proven clean') and 'no dcs.log' in md, 'rev3 #3: vbpin GO without dcs.log -> NOT RESOLVED "exit not proven clean (no dcs.log)" (was GO)', v + '\n' + md)
run, rig = new_run('a1nolog')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
os.remove(os.path.join(d, 'dcs.log'))
v, md = read(run, 'a1live')
check(v.startswith('NOT RESOLVED (exit not proven clean') and 'PILOT CHECK' in v, 'rev3 #3: a1live GO without dcs.log -> NOT RESOLVED (+ PILOT CHECK kept)', v + '\n' + md)
check(rr.exit_lever(rr.LEVERS['vbpin_p']) == {'D3D.BillboardPack': dict(off='272', on='0', ini='engine', absent='0')}
      and rr.exit_lever(rr.LEVERS['a1v'])['CheekyFoveatedDLSS.DcsTransportWorker']['ini'] == 'cheeky',
      'rev3 #9: the exit lever spec carries the ini file, on / off and the absent default', str(rr.exit_lever(rr.LEVERS['vbpin_p'])))
run, rig = new_run('levspec')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
write(d, 'engine-ini-end.ini', '[D3D]\nBillboardVbSpread=256\n')
check(_er.lever_at_exit(d, rr.exit_lever(rr.LEVERS['vbpin_p']))[0] == 'engaged',
      'rev3 #9: vbpin, no writes, BillboardPack absent from the end ini = 0 = ON -> engaged (rev1: off)')
write(d, 'engine-ini-end.ini', '[D3D]\nBillboardPack=272\n')
check(_er.lever_at_exit(d, rr.exit_lever(rr.LEVERS['vbpin_p']))[0] == 'off', 'rev3 #9: vbpin, BillboardPack=272 in the end ini -> off')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
write(d, 'engine-ini-end.ini', '[D3D]\nBillboardPack=272\n')
lv = _er.lever_at_exit(d, rr.exit_lever(rr.LEVERS['a1v']))
check(lv[0] == 'no writes' and 'cheeky-ini' in lv[1], 'rev3 #9: a1v, no writes, only the engine ini -> unknown (rev1: off from the engine ini)', str(lv))
write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=1\n')
check(_er.lever_at_exit(d, rr.exit_lever(rr.LEVERS['a1v']))[0] == 'engaged', 'rev3 #9: a1v, cheeky-ini-flown.ini DcsTransportWorker=1 -> engaged')
write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nOther=1\n')
check(_er.lever_at_exit(d, rr.exit_lever(rr.LEVERS['a1v']))[0] == 'off', 'rev3 #9: a1v, key absent from the Cheeky ini = default 0 -> off')
check(_er.lever_at_exit(d, {'CheekyFoveatedDLSS.DcsTransportWorker': '0'})[0] == 'no writes',
      'rev3 #9: a plain off value without the absent default -> unknown, never off')

# ------------------------------------------------------------------------------------------------ --early
E3 = T0 + 20 + 2 * AA + 2 * BS + 3     # in block 3's settle (the watchdog step)
run, rig = new_run('e-ok')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, end_at=E3)
code, out = early(d, 'vbpin', 'vbpin_p')
check(code == 0 and 'EARLY OK' in out and '2 closed block(s)' in out, 'early vbpin_p: clean -> OK, blocks 1-2 checked', out)
run, rig = new_run('e-conf')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, end_at=E3, confirm=False)
code, out = early(d, 'vbpin', 'vbpin_p')
check(code == 3 and 'not confirmed' in out, 'early vbpin_p: no "ini reloaded" -> ABORT', out)
run, rig = new_run('e-cap')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, end_at=E3, capped=True)
code, out = early(d, 'vbpin', 'vbpin_p')
check(code == 3 and 'capped' in out, 'early vbpin_p: capped A/A -> ABORT', out)
run, rig = new_run('e-gpu')
d = make_arm(rig, 'prefilter', 'prefilter', lever='pf', end_at=E3, verdict='GPU')
code, out = early(d, 'prefilter', 'prefilter')
check(code == 3 and 'not CPU-bound' in out, 'early prefilter: GPU-bound -> ABORT', out)
run, rig = new_run('e-aa')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', end_at=E3, aa_shift=0.9)
code, out = early(d, 'a1live', 'a1v')
check(code == 3 and 'A/A disagrees' in out, 'early a1v: A/A off by 0.9 ms -> ABORT', out)
run, rig = new_run('e-a1eng')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', end_at=E3, engage='none')
code, out = early(d, 'a1live', 'a1v')
check(code == 3 and 'ON not engaged' in out, 'early a1v: no worker evaluations in block 2 -> ABORT', out)
run, rig = new_run('e-a1fg')
d = make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', end_at=E3, capped=True)
code, out = early(d, 'a1live', 'a1fg')
check(code == 0, 'early a1fg (report arm, FG capped): no cap abort -> OK', out)
run, rig = new_run('e-u')
d = make_arm(rig, 'vbpin', 'vbpin_u', n=16, lever='packu', end_at=E3)
code, out = early(d, 'vbpin', 'vbpin_u')
check(code == 0, 'early vbpin_u: spread only in ON, packed in OFF -> OK', out)
run, rig = new_run('e-u-bad')
d = make_arm(rig, 'vbpin', 'vbpin_u', n=16, lever='packu', end_at=E3, engage='none')
code, out = early(d, 'vbpin', 'vbpin_u')
check(code == 3 and 'ON not engaged' in out, 'early vbpin_u: packed in ON -> ABORT', out)
run, rig = new_run('e-name')
d = make_arm(rig, 'vbpin', 'vbpin_p', end_at=E3)
code, out = early(d, 'prefilter', 'vbpin_p')
check(code == 3 and 'is not an arm of' in out, 'early: arm of another item -> ABORT', out)


# ------------------------------------------------------------------------------------------------ fardepth early
def fd_arm(tag, pct, cap=True, qv=True, mask=True):
    run, rig = new_run(tag)
    d = os.path.join(rig, f'fardepth_fardepth_{ST}_off'); os.makedirs(d)
    early_d = os.path.join(d, 'early'); os.makedirs(early_d)
    t_cap = T0 + 50
    marks = [(T0, 'fd on'), (T0 + 92, 'fdcheck 1'), (T0 + 93, 'early-now')]
    write(early_d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t0\t{lab}\n' for s, lab in marks))
    ev = [(T0 - 40, 'rig autostart: flying')] + [(T0 - 30 + 2 * i, 'perf: fps=45.0 ft p50/p95=22.2/25.0 ms render-thread busy=60% gpu util=80% (dcs 74%) verdict=capped 45.0 fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2) governor=0') for i in range(62)]
    if mask:
        ev.append((T0 - 20, 'far depth: overlay mask on (FarDepthOverlayMask=1)'))
    ev.append((T0 + 10, 'far depth: frames 900 overlay arms 3'))
    write(early_d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev)))
    if qv:
        q = DAY + dt.timedelta(seconds=t_cap + 20)
        write(early_d, 'qv_Quad-Views-Foveated.log', f'{q:%Y-%m-%d %H:%M:%S} +0100: DCSVR Far depth: 1350 frames, mask 1 overlay coverage 1350 frames, {pct:.2f}% of the focus view drawn by overlays (1350 samples)\n')
    if cap:
        p = write(d, 'tap/cap01_hud1/done.txt', 'done')
        tc = (DAY + dt.timedelta(seconds=t_cap)).timestamp()
        os.utime(p, (tc, tc))
    return early_d


# the Quad Views time stamp is read as local time with its offset: write it in this machine's local offset
_off = dt.datetime.now().astimezone().strftime('%z')


def fd_patch(early_d):
    p = os.path.join(early_d, 'qv_Quad-Views-Foveated.log')
    if os.path.exists(p):
        txt = open(p, encoding='utf-8').read().replace('+0100', _off)
        open(p, 'w', encoding='utf-8').write(txt)
    return early_d


code, out = early(fd_patch(fd_arm('fd-ok', 0.68)), 'fardepth', 'fardepth')
check(code == 0 and 'HUD in focus' in out, 'early fardepth: 0.68 % after capture 1 -> OK', out)
code, out = early(fd_patch(fd_arm('fd-ext', 0.02)), 'fardepth', 'fardepth')
check(code == 3 and 'HUD not in a focus view' in out, 'early fardepth: 0.02 % (external view) -> ABORT', out)
code, out = early(fd_patch(fd_arm('fd-noqv', 0.68, qv=False)), 'fardepth', 'fardepth')
check(code == 3 and 'no Quad Views overlay coverage line' in out, 'early fardepth: no Quad Views line -> ABORT', out)
code, out = early(fd_patch(fd_arm('fd-nocap', 0.68, cap=False)), 'fardepth', 'fardepth')
check(code == 3 and 'capture 1' in out, 'early fardepth: capture 1 incomplete -> ABORT', out)
code, out = early(fd_patch(fd_arm('fd-nomask', 0.68, mask=False)), 'fardepth', 'fardepth')
check(code == 3 and 'mask is not on' in out, 'early fardepth: no mask line -> ABORT', out)

# ---- rev4 (review 3, 2026-12-09 night): crash / not-running rig errors pass to the exit verdict; heavy-mission override skipped on KILL
CRASH_PATH = 'D:\\DCS-logs\\dcs.20261209-153012.crash'
ERR_CRASH = f'DCS crashed during the flight ({CRASH_PATH})'


def set_rj(d, **kv):
    p = os.path.join(d, 'run.json'); j = json.load(open(p, encoding='utf-8')); j.update(kv); write(d, 'run.json', j)
    return d


run, rig = new_run('r4crash')
set_rj(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), error=ERR_CRASH, crash=CRASH_PATH)
v, md = read(run, 'vbpin')
check(v == 'KILL' and 'read through to its exit' in md, 'rev4 #1: vbpin_p "DCS crashed during the flight (...)" -> KILL (was NO DATA (aborted))', v + '\n' + md)
run, rig = new_run('r4crashinv')
set_rj(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4, aa_shift=1.5), error=ERR_CRASH, crash=CRASH_PATH)
v, md = read(run, 'vbpin')
check(v == 'KILL' and 'the read-out alone said INVALID' in md, 'rev4 #1: vbpin_p A/A INVALID + crash error -> KILL (the exit decides)', v + '\n' + md)
run, rig = new_run('r4notrun')
d = make_arm(rig, 'prefilter', 'prefilter', lever='pf', eff=-0.4)
exit_files(set_rj(d, error='DCS not running at stop (the flight did not end with DCS running)', stopError='not running at stop'), close='DCS was not running at stop')
write(d, 'dcs.20261208-133000.crash', 'crash\n')
v, md = read(run, 'prefilter')
check(v == 'KILL', 'rev4 #1: prefilter "not running at stop" + crash file -> KILL (was NO DATA (aborted))', v + '\n' + md)
run, rig = new_run('r4notrunclean')
d = make_arm(rig, 'prefilter', 'prefilter', lever='pf', eff=-0.4)
exit_files(set_rj(d, error='DCS not running at stop (the flight did not end with DCS running)', stopError='not running at stop'), close='DCS was not running at stop')
v, md = read(run, 'prefilter')
check(v == 'NO DATA (aborted)', 'rev4 #1 control: "not running at stop", no evidence -> NO DATA (aborted)', v + '\n' + md)
run, rig = new_run('r4vram')
set_rj(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), error='VRAM gate: 900 MB free; ' + ERR_CRASH, crash=CRASH_PATH)
v, md = read(run, 'vbpin')
check(v == 'NO DATA (VRAM)', 'rev4 #1 control: VRAM gate + crash -> NO DATA (VRAM)', v + '\n' + md)
run, rig = new_run('r4mission')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
write(d, 'dcs.20261208-133000.crash', 'crash\n')
v, md = read(run, 'vbpin', ['--heavy-mission', 'C:\\x\\other_heavy.miz'])
check(v == 'KILL' and 'not applied: the exit verdict is a KILL' in md, 'rev4 #1: vbpin_p on another mission + crash file -> KILL, mission note printed (was NO DATA)', v + '\n' + md)
run, rig = new_run('r4missionclean')
make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
v, md = read(run, 'vbpin', ['--heavy-mission', 'C:\\x\\other_heavy.miz'])
check(v == 'NO DATA', 'rev4 #1 control: vbpin_p on another mission, clean exit -> NO DATA', v + '\n' + md)

# ---- rev5 (exitrule REVIEW 4): a crash before the lever was switched on is NO DATA; a heavy arm without a mission line is noted


def load_crash(tag, flown, item='vbpin', arm='vbpin_p'):
    run, rig = new_run(tag)
    d = set_rj(make_arm(rig, item, arm, eff=-0.4, **({'lever': 'pf'} if item == 'prefilter' else {})), error='DCS exited during the mission load')
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n')
    write(d, 'dcs.20261208-133000.crash', 'crash\n')
    if flown is not None:
        write(d, 'engine-ini-flown.ini', flown)
    return run


v, md = read(load_crash('r5load', '[D3D]\nBillboardPack=272\n'), 'vbpin', ['--heavy-mission', 'C:\\x\\heavy_germany_f4.miz'])
check(v == 'NO DATA (crashed before the lever was switched)' and 'DCS died during the mission load' in md and 'D3D.BillboardPack=272 in engine-ini-flown.ini' in md
      and 'not applied: crashed before the lever was switched' in md and 'read through to its exit' in md
      and 'D3D.BillboardPinAtCreation=0 absent from engine-ini-flown.ini = module default 0' in md,
      'rev5 #3 / rev9: vbpin_p mission-load crash, nothing pre-set (pin / spread absent = 0), BillboardPack 272 (= off), no on-write -> NO DATA', v + '\n' + md)
# rev9: the real vbpin_p start (refly\vbpin.json): BillboardPinAtCreation=1 (acts in the load) and BillboardVbSpread=256 pre-set
_VBPIN_FLOWN = '[D3D]\nBillboardVbSpread=256\nBillboardPrefilterCache=0\nBillboardPack=272\nBillboardPinAtCreation=1\n'
v, md = read(load_crash('r9loadpin', _VBPIN_FLOWN), 'vbpin', ['--heavy-mission', 'C:\\x\\heavy_germany_f4.miz'])
check(v == 'KILL' and 'already on at the start' in md and 'D3D.BillboardPinAtCreation=1 in engine-ini-flown.ini' in md
      and 'D3D.BillboardVbSpread=256 in engine-ini-flown.ini' in md and 'crashed before the lever was switched ->' not in md,
      'rev9 #1: vbpin_p mission-load crash with the pin and the spread pre-set (they act during the load) -> KILL (rev8: NO DATA)', v + '\n' + md)
v, md = read(load_crash('r9loadspread', '[D3D]\nBillboardVbSpread=256\nBillboardPack=272\n'), 'vbpin')
check(v == 'KILL' and 'D3D.BillboardVbSpread=256 in engine-ini-flown.ini' in md, 'rev9 #1: the spread alone pre-set -> KILL', v + '\n' + md)
v, md = read(load_crash('r9pfpin', _VBPIN_FLOWN, 'prefilter', 'prefilter'), 'prefilter', ['--heavy-mission', 'C:\\x\\heavy_germany_f4.miz'])
check(v == 'KILL' and 'already on at the start' in md and 'D3D.BillboardPinAtCreation=1 in engine-ini-flown.ini' in md,
      'rev9 #1: prefilter mission-load crash with the pin and the spread pre-set -> KILL (rev8: NO DATA)', v + '\n' + md)
v, md = read(load_crash('r9pfnone', '[D3D]\nBillboardPack=272\nBillboardPrefilterCache=0\n', 'prefilter', 'prefilter'), 'prefilter')
check(v == 'NO DATA (crashed before the lever was switched)', 'rev9 #1 control: prefilter mission-load crash, nothing pre-set -> NO DATA', v + '\n' + md)
_bl = rr.before_lever('vbpin_p')
check(set(_bl) == {'D3D.BillboardPack', 'D3D.BillboardPinAtCreation', 'D3D.BillboardVbSpread'} and rr.exit_lever(rr.LEVERS['vbpin_p']) == {'D3D.BillboardPack': dict(off='272', on='0', ini='engine', absent='0')}
      and set(rr.before_lever('a1v')) == {'CheekyFoveatedDLSS.DcsTransportWorker'} and set(rr.START_KEYS) == set(rr.LEVERS),
      'rev9 #1: before_lever = exit lever + START_KEYS (every LEVERS arm listed); exit_lever unchanged', str(_bl))
# rev9: lever_at_exit / the baseline keep the lever key alone: pin=1 / spread=256 in the end ini do not make an arm "engaged" at exit
_d9 = os.path.join(tempfile.mkdtemp(prefix='rr9'), 'x'); os.makedirs(_d9)
write(_d9, 'engine-ini-end.ini', '[D3D]\nBillboardPack=272\nBillboardPinAtCreation=1\nBillboardVbSpread=256\n')
import exitrule as _er9
check(_er9.lever_at_exit(_d9, rr.exit_lever(rr.LEVERS['vbpin_p']))[0] == 'off',
      'rev9 #1: lever at exit still reads BillboardPack alone (pin / spread in the end ini do not count)')
# the judge call: off = exit lever (lever_at_exit, baseline), lever = before_lever (before-lever check only)
_calls = []
_orig_judge = _er9.judge
_er9.judge = lambda *a, **k: (_calls.append(k), _orig_judge(*a, **k))[1]
try:
    read(load_crash('r9call', _VBPIN_FLOWN), 'vbpin')
finally:
    _er9.judge = _orig_judge
check(bool(_calls) and all(set(k['off']) == {'D3D.BillboardPack'} and set(k['lever']) == set(_bl) for k in _calls),
      'rev9 #1: judge gets off = the lever key, lever = lever + start keys', str(_calls))
v, md = read(load_crash('r5loadon', '[D3D]\nSubmitThread=1\n'), 'vbpin')
check(v == 'KILL' and 'already on at the start' in md and 'absent from engine-ini-flown.ini = module default 0' in md,
      'rev5 #3: the same crash with BillboardPack absent = module default 0 = ON at the start -> KILL', v + '\n' + md)
run, rig = new_run('r5nomission')
d = make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4)
write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n')
v, md = read(run, 'vbpin', ['--heavy-mission', 'C:\\x\\heavy_germany_f4.miz'])
check(v == 'NO DATA' and 'no "loadMission" line in dcs.log' in md, 'rev5 #6: heavy arm without a loadMission line -> NO DATA with the note (rev4: silently judged)', v + '\n' + md)
run, rig = new_run('r5gone')
d = set_rj(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), error='DCS is gone during a wait')
write(d, 'dcs.20261208-133000.crash', 'crash\n')
v, md = read(run, 'vbpin')
check(v == 'KILL' and 'read through to its exit' in md, 'rev5 #1: "DCS is gone during a wait" + crash file -> KILL (rev4: NO DATA (aborted))', v + '\n' + md)
run, rig = new_run('r5awake')
set_rj(make_arm(rig, 'vbpin', 'vbpin_p', eff=-0.4), error='headset fell asleep / session left FOCUSED at leg 1 FLY+300 s (x; source: y): arm aborted', awakeAbort='x', cleanupKilled=True)
v, md = read(run, 'vbpin')
check(v == 'NO DATA (aborted)' and 'no hard evidence' in md, 'rev5 #1: awake abort + cleanupKilled only -> NO DATA (aborted), no KILL', v + '\n' + md)

# ------------------------------------------------------------------------------------------------ rev15 (2026-12-10)
# block5's DLSS 5 latch rule for a1live (the user's decision): device lost inside the blocks -> KILL; else only the blocks
# before the latch's block are judged; fewer pairs than MIN_PAIRS -> NOT RESOLVED naming the latch
_NRL = ('[T1] DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
        'deviceRemovedReason=0x00000000; the game\'s DLSS image is used without DLSS 5')
_NRLOST = ('[T1] DLSS-NR stopped for this session after 1 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
           'deviceRemovedReason=0x887A0005; the game\'s DLSS image is used without DLSS 5')


def _add_cheeky(d, lines):
    """Stamped Cheeky lines added to the start's log in time order (a real log is in time order)."""
    p = os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log')
    old = open(p, encoding='utf-8').read().splitlines() if os.path.exists(p) else []
    write(d, 'cheeky/CheekyFoveatedDLSS-Standalone.log', '\n'.join(sorted(old + [f'{ts(s)} {x}' for s, x in lines])) + '\n')


def _blk(i):        # the mark of "block i" in schedule()
    return T0 + 20 + 2 * AA + (i - 1) * BS


run, rig = new_run('r15late')
_add_cheeky(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), [(_blk(20) + 10, _NRL)])
v, md = read(run, 'a1live')
check(v.startswith('GO') and 'DLSS 5 (DLSS-NR) latch inside the blocks' in md and 'in block 20 off' in md and 'only the 19 block(s) fully before it are judged' in md
      and '9 clean pairs of 9,' in md,
      'rev15: a1live, a DLSS 5 latch inside block 20: the 19 blocks before it (9 pairs >= 8) are judged -> GO, the latch named', v + '\n' + md)
run, rig = new_run('r15early')
_add_cheeky(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), [(_blk(10) + 10, _NRL)])
v, md = read(run, 'a1live')
check(v.startswith('NOT RESOLVED (too few pairs before the DLSS 5 latch)') and 'under the minimum 8' in md,
      'rev15: a1live, the latch inside block 10 (4 pairs before it < 8) -> NOT RESOLVED naming the latch', v + '\n' + md)
run, rig = new_run('r15lost')
_add_cheeky(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), [(_blk(20) + 10, _NRLOST)])
v, md = read(run, 'a1live')
check(v.startswith('KILL') and 'device lost: 0x887A0005' in md and 'a KILL whatever the blocks before it show' in md,
      'rev15: a1live, a device-lost latch inside block 20 (enough pairs before it) -> KILL', v + '\n' + md)
run, rig = new_run('r15after')
_add_cheeky(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), [(_blk(25) + 30, _NRLOST)])
v, md = read(run, 'a1live')
check(v.startswith('GO') and 'DLSS 5 (DLSS-NR) latch inside the blocks' not in md,
      'rev15: a1live, a device-lost latch after the last block -> not inside the blocks, the verdict stands (GO)', v + '\n' + md)

# ------------------------------------------------------------------------------------------------ rev16 (2026-12-10, review 14)
run, rig = new_run('r16line')
_add_cheeky(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), [(_blk(20) + 10, _NRLOST)])
v, md = read(run, 'a1live')
check(v.startswith('KILL') and '- kill: DLSS-NR stopped for this session after 1 consecutive failed evaluations' in md,
      'rev16 #8: the device-lost KILL names the latch line ("kill: <line>")', v + '\n' + md)
WDE = 'watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16'


def _err_arm(d, error, wd_at=None, failed=None, now=None, cut_at=None):
    """The rig's error on an arm: run.json error (+ watchdog "at" of an abort), the rig's FAILED line, the snapshot's early-now
    (<arm>\\early\\marks.tsv); cut_at: the arm's marks end at that block mark (the watchdog stopped the start inside it)."""
    if cut_at is not None:
        rows = open(os.path.join(d, 'marks.tsv'), encoding='utf-8').read().splitlines()
        write(d, 'marks.tsv', '\n'.join([rows[0]] + [x for x in rows[1:] if dt.datetime.fromisoformat(x.split('\t')[0]) <= DAY + dt.timedelta(seconds=cut_at)]) + '\n')
    if now is not None:
        write(d, 'early/marks.tsv', f'time\tqpc\tlabel\n{iso(now)}\t0\tearly-now\n')
    set_rj(d, error=error, **({'watchdog': {'at': iso(wd_at), 'exit': 3, 'out': 'EARLY ABORT: x'}} if wd_at is not None else {}))
    if failed is not None:
        with open(os.path.join(os.path.dirname(d), 'steps.log'), 'a', encoding='utf-8') as fh:
            fh.write(f'{(DAY + dt.timedelta(seconds=failed)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} FAILED: {error}\n')
    return d


# #1 / #2: a1v cut by the watchdog inside block 12 (marks end at its mark): a device-lost latch 10 s into that open block
run, rig = new_run('r16cut')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_add_cheeky(d, [(_blk(12) + 10, _NRLOST)])
_err_arm(d, WDE, wd_at=_blk(12) + 20.2, failed=_blk(12) + 21, now=_blk(12) + 20, cut_at=_blk(12))
v, md = read(run, 'a1live')
check(v.startswith('KILL') and 'in block 12 off' in md and 'device lost: 0x887A0005' in md and 'the KILL stands (rev15' in md
      and 'early-now' in md,
      'rev16 #1/#2: a1v cut inside block 12, a device-lost latch in that open block before the abort -> KILL, kept through the watchdog error', v + '\n' + md)
run, rig = new_run('r16cutnone')
_err_arm(make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5), WDE, wd_at=_blk(12) + 20.2, failed=_blk(12) + 21, now=_blk(12) + 20, cut_at=_blk(12))
v, md = read(run, 'a1live')
check(v.startswith('INVALID (watchdog') and 'the KILL stands' not in md, 'rev16 control: the same cut start without a latch -> INVALID (watchdog)', v + '\n' + md)
# #4: a full start, the latch in block 20 + 10 s; the watchdog's abort time after it (kept) / before it (not kept)
for tag, wd_at, want_, needle, what in (('r16before', _blk(20) + 15, 'KILL', 'came before it', 'the latch, then an unrelated watchdog abort -> KILL stands'),
                                        ('r16after', _blk(20) + 5, 'INVALID (watchdog', 'not before the rig\'s error', 'the latch AFTER the watchdog\'s abort time -> not kept')):
    run, rig = new_run(tag)
    d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
    _add_cheeky(d, [(_blk(20) + 10, _NRLOST)])
    _err_arm(d, WDE, wd_at=wd_at)
    v, md = read(run, 'a1live')
    check(v.startswith(want_) and needle in md, f'rev16 #4: a1live, {what}', v + '\n' + md)
run, rig = new_run('r16vram')
d = make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_add_cheeky(d, [(_blk(20) + 10, _NRLOST)])
set_rj(d, error='VRAM gate: 900 MB free under 1500 MB', closeStarted=iso(_blk(25) + 2))
v, md = read(run, 'a1live')
check(v == 'NO DATA (VRAM)' and "not read over the rig's VRAM error" in md and '0x887A0005' in md,
      'rev16 #4: a1live, a device-lost latch + VRAM gate error -> NO DATA (VRAM) stands, the latch named', v + '\n' + md)
# #6: the REPORT arm a1fg reads the same rule (the lever is on there too)
run, rig = new_run('r16fglost')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_add_cheeky(make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', eff=0.0, capped=True, seed=3), [(_blk(6) + 10, _NRLOST)])
v, md = read(run, 'a1live')
check(v.startswith('KILL') and 'a1fg: the device-lost DLSS 5 latch inside its blocks is a KILL for a1live' in md and '(report arm a1fg) DLSS 5 (DLSS-NR) latch inside the blocks' in md
      and 'kill (a1fg): DLSS-NR stopped' in md and 'the a1v read-out alone said GO' in md,
      'rev16 #6: a device-lost latch inside a1fg\'s blocks -> KILL for a1live (a1v alone: GO)', v + '\n' + md)
run, rig = new_run('r16fgcut')
make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
_add_cheeky(make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', eff=0.0, capped=True, seed=3), [(_blk(6) + 10, _NRL)])
v, md = read(run, 'a1live')
check(v.startswith('GO') and '(report arm a1fg) DLSS 5 (DLSS-NR) latch inside the blocks' in md and 'in block 6 off' in md
      and 'only the 5 block(s) fully before it are judged' in md and '(2 clean pairs)' in md,
      'rev16 #6: a latch (no device-lost code) inside a1fg\'s block 6: its blocks from 6 on are cut (2 pairs left), the latch named, the verdict GO', v + '\n' + md)
for tag, err, kw, want_, needle, what in (
        ('r16fgabort', WDE, dict(wd_at=_blk(6) + 30), 'KILL', 'came before it', 'a1fg aborted by the watchdog after its device-lost latch -> KILL (section dropped)'),
        ('r16fgvram', 'VRAM gate: 900 MB free under 1500 MB', {}, 'GO', "not read over the rig's VRAM error", 'a1fg refused by the VRAM gate with a device-lost latch -> not a KILL, named')):
    run, rig = new_run(tag)
    make_arm(rig, 'a1live', 'a1v', lever='a1', eff=-0.5)
    fg = make_arm(rig, 'a1live', 'a1fg', n=8, lever='a1', eff=0.0, capped=True, seed=3)
    _add_cheeky(fg, [(_blk(6) + 10, _NRLOST)])
    _err_arm(fg, err, **kw)
    v, md = read(run, 'a1live')
    check(v.startswith(want_) and needle in md and 'report section dropped' in md, f'rev16 #6: {what}', v + '\n' + md)

# rev15 (item 6): the header names the post-hoc rule only while its verdict is the final one (st_rule)
import readout_block3 as _rb3h  # noqa: E402
_sv_scout = _rb3h.r_a2scout


def _fake_scout(c, it):
    c.posthoc = 'scout2'
    return _rb3h.A2_SCOUT_MODEL_GO, ['(test) the model said GO'], [os.path.join(c.rig, f'a2scout_a2_scout_{ST}_off')]


try:
    _rb3h.r_a2scout = _fake_scout
    run, rig = new_run('r15hdr')
    os.makedirs(os.path.join(rig, f'a2scout_a2_scout_{ST}_off'))
    write(os.path.join(rig, f'a2scout_a2_scout_{ST}_off'), 'run.json', {'run': 'x', 'started': iso(T0 - 100)})
    v, md = read(run, 'a2scout')
    j = json.load(open(os.path.join(run, 'readout-refly-a2scout.json'), encoding='utf-8'))
    check(v == _rb3h.A2_SCOUT_MODEL_GO and 'post-hoc rule: scout2' in md and j.get('posthoc') == 'scout2',
          'rev15 header: the scout2 GO stands -> "post-hoc rule: scout2" under the verdict and in the json', v + '\n' + md)
    run, rig = new_run('r15hdr2')
    os.makedirs(os.path.join(rig, f'a2scout_a2_scout_{ST}_off'))
    write(os.path.join(rig, f'a2scout_a2_scout_{ST}_off'), 'run.json', {'run': 'x', 'started': iso(T0 - 100), 'error': 'watchdog ABORT (INVALID): fps median 12.0'})
    v, md = read(run, 'a2scout')
    j = json.load(open(os.path.join(run, 'readout-refly-a2scout.json'), encoding='utf-8'))
    check(not v.startswith('GO') and 'post-hoc rule: scout2' not in md and 'post-hoc rule scout2 gave GO' in md and 'posthoc' not in j,
          'rev15 header: the rig aborted the scout start (the verdict is not the rule\'s GO) -> no "post-hoc rule" header, a note says what the rule gave', v + '\n' + md)
finally:
    _rb3h.r_a2scout = _sv_scout

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
