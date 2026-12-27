"""Synthetic test of readout_fdmask.py (Far depth overlay mask GPU A/B under FG): fake FG-regime ABBA starts in the real
line formats (engine perf lines with "gpu util=..% (dcs ..%)" and a capped verdict, "config: ini reloaded ...
Perception.FarDepthOverlayMask a->b", the module's "far depth: overlay mask on: runs ..." and " vram: DCS uses ..." lines,
Quad Views' 30 s "DCSVR Far depth: ..." line, OFXR adaptive_throughput result=6 cadence records, marks "aa k" /
"block k off|on", the rig's steps.log exit line). No flight, no DCS. Modelled on test_readout_govfg.py.
  py -3 -I test_readout_fdmask.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_fdmask as rf     # noqa: E402

DAY = dt.datetime(2026, 12, 14)
ST = '1214-1300'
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


def make_arm(rig, eff=0.0, noise=0.05, n=24, cad=(0.0, 0.7, 0.3), skip=(), gov_line=False, unavailable=False, failed=0,
             warped=True, rejects=0, cov_on=0.91, vram_on=-105, clean_exit=True, ofxr=True, seed=1, fly=True, qv_to=None, rej_reset=False):
    """eff = DCS GPU busy ms per frame ON - OFF; cov_on = Quad Views' overlay % in ON (OFF 0.91)."""
    random.seed(seed)
    d = os.path.join(rig, f'fdmask_fdm_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'fly': iso(T0 - 60)})
    sch = schedule(n)
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    ev = [(T0 - 40, 'rig autostart: flying')]
    if gov_line:
        ev.append((T0 + 300, 'governor: cadence 90 Hz / 2: GPU-bound in 6 of the last 8 s -> stage 1: ShadowRec split 0x8, GBufferRec helpers 2'))
    if unavailable:
        ev.append((T0 + 140, 'far depth: overlay mask unavailable (CreateComputeShader / CreateBuffer failed): the HDR pair is pushed as before (logged once)'))
    prev, k = 'off', 0
    for lab, s in sch:
        if not lab.startswith('block'):
            continue
        k += 1
        w = lab.split()[-1]
        if w != prev and k not in skip:
            ev.append((s - 0.2, 'config: ini reloaded at x, keys changed: Perception.FarDepthOverlayMask %s (1 keys, 1 engine)'
                       % ('0->1' if w == 'on' else '1->0')))
        prev = w

    def word(t):
        w = 'off'
        for lab, s in sch:
            if t >= s and lab.startswith('block'):
                w = lab.split()[-1]
        return w
    t, t_end = T0 - 30.0, sch[-1][1]
    runs = 0
    while t <= t_end + 1:
        on = word(t) == 'on' and t >= T0 + 20 + 2 * AA
        ft = 22.2 + random.gauss(0, 0.02)
        gb = 20.5 + (eff if on else 0.0) + random.gauss(0, noise)
        dcs = 100.0 * gb / ft
        ev.append((t, f'perf: fps={1000 / ft:.1f} ft p50/p95={ft:.1f}/{ft + 2:.1f} ms render-thread busy=60% gpu util={min(99, dcs + 3):.0f}% '
                      f'(dcs {dcs:.0f}%) verdict=capped 45.0 fps = 90/2 (2 s GPU, 0 CPU, 2 capped, 0 mixed of 2) engine=on '
                      f'governor=0 views=4'))
        ev.append((t + 0.5, f'small exact2: 2.0 s block=0 frames=90 rt_us/f={9.0 * 1000:.1f}'))
        if int(t) % 10 == 0:
            ev.append((t + 0.7, f' vram: DCS uses {9000 + (vram_on if on else 0)} of 31419 MB local budget (29%), non-local 400 MB'))
        if on:
            runs += 90
        if int(t) % 30 == 0 and runs:
            ev.append((t + 0.9, f'far depth: overlay mask on: runs {runs}, failed {failed}, without its shader 0; scratch pairs made 1 '
                                f'(a second one 0 times), scratch not available 0; post read in place {runs} (on), source still an output 0, '
                                f'post scratch made 0'))
        t += 2.0
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    write(d, 'dcs.log', '2026-12-14 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\census_germany_low.miz\n2026-12-08 12:59:00.000 INFO    DcsQvCull (Main): rig autostart: flying\n' if fly else '2026-12-14 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\census_germany_low.miz\n')
    # Quad Views: one line every 30 s covering the 30 s before it
    qv, rej = [], 0
    s = T0 - 25
    while s <= t_end:
        on = word(s - 15) == 'on' and s - 30 >= T0 + 20 + 2 * AA
        if qv_to and s > qv_to:
            break
        if rejects and s > T0 + 600:
            rej = rejects
        if rej_reset and s <= T0 + 600:
            rej = 9
        pct = cov_on if on else 0.91
        stamp = (DAY + dt.timedelta(seconds=s)).strftime('%Y-%m-%d %H:%M:%S') + ' +0100'
        qv.append(f'{stamp}: DCSVR Far depth: 1350 frames, {1350 if warped else 0} warped (0 held), skipped 0 without depth and 0 at gain 0, '
                  f'gain 1.00, steps saccade 0 blink 0 cut 0; engine since start: 9999 pushes accepted, frames rejected missing 0 frame 0 '
                  f'generation 0 flags 0 projection 0 aspect 0 time 0 swap 0 viewport 0 coverage {rej}; overlay coverage 1350 frames, '
                  f'{pct:.2f}% of the focus view drawn by overlays (30 samples, 0 above 40%), 0 frames without it, copy read as its target')
        s += 30
    write(d, 'qv_Quad-Views-Foveated.log', '\n'.join(qv) + '\n')
    if ofxr:
        t0 = T0 - 120
        stamp = (DAY + dt.timedelta(seconds=t0)).strftime('%Y%m%d-%H%M%S')
        recs = []
        for i, s in enumerate(range(T0 - 100, t_end, 1)):
            n1, n2, n3 = (int(round(90 * x)) for x in cad)
            a = n1 | (n2 << 16) | (n3 << 32)
            recs.append(f'seq={i} ms={(s - t0) * 1000.0:.3f} tid=7 phase=I op=adaptive_throughput result=6 dur_us=0 a={a} b=0 c=0')
        write(d, f'ofxr-bridge-flight-{stamp}-pid1.log', '\n'.join(recs) + '\n')
    if clean_exit:
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{DAY + dt.timedelta(seconds=t_end + 27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)
    return d


def run_of(tag, **kw):
    d = tempfile.mkdtemp(prefix=f'fdmask-{tag}-')
    rig = os.path.join(d, 'rig'); os.makedirs(rig)
    make_arm(rig, **kw)
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rf.main(['--run', d, '--engine-dir', HERE, '--dcs-logs', d])   # not this PC's own crash files
    j = json.load(open(os.path.join(d, 'readout-fdmask.json'), encoding='utf-8'))
    md = open(os.path.join(d, 'readout-fdmask.md'), encoding='utf-8').read()
    return j, md


if __name__ == '__main__':
    j, md = run_of('go', eff=-0.2)
    check(j['verdict'].startswith('GO') and j['pairs'] == 12, 'mask -0.2 ms GPU -> GO, 12 pairs', j['verdict'] + '\n' + md)
    check('REPORT VRAM' in md and 'ON - OFF -105 MB' in md and 'X2 overlay coverage' in md, 'VRAM reported, coverage compared', md)
    j, md = run_of('pass', eff=0.0, noise=0.3, seed=2)
    check(j['verdict'].startswith('PASS'), 'mask 0 ms GPU, -105 MB -> PASS (non-inferior + VRAM)', j['verdict'] + '\n' + md)
    j, md = run_of('novram', eff=0.0, noise=0.3, seed=2, vram_on=0)
    check(j['verdict'].startswith('NOT RESOLVED (no GPU or VRAM'), 'mask 0 ms GPU, no VRAM change -> NOT RESOLVED', j['verdict'] + '\n' + md)
    j, md = run_of('kill', eff=+0.3)
    check(j['verdict'].startswith('KILL'), 'mask +0.3 ms GPU -> KILL', j['verdict'] + '\n' + md)
    j, md = run_of('few', eff=-0.2, n=8)
    check(j['verdict'] == 'NOT RESOLVED (too few pairs)', '4 pairs -> too few', j['verdict'] + '\n' + md)
    j, md = run_of('nofg', eff=-0.2, cad=(0.6, 0.4, 0.0))
    check(j['verdict'] == 'INVALID' and 'not in the FG regime' in md, '1X 0.60 -> INVALID (V1)', j['verdict'] + '\n' + md)
    j, md = run_of('noofxr', eff=-0.2, ofxr=False)
    check(j['verdict'] == 'NO DATA', 'no OFXR cadence records -> NO DATA', j['verdict'] + '\n' + md)
    j, md = run_of('conf', eff=-0.2, skip=(4,))
    check(j['verdict'] == 'INVALID' and 'V3' in md, 'one switch unconfirmed -> INVALID (V3)', j['verdict'] + '\n' + md)
    j, md = run_of('unavail', eff=-0.2, unavailable=True)
    check(j['verdict'] == 'INVALID' and 'V4' in md, 'mask unavailable -> INVALID (V4)', j['verdict'] + '\n' + md)
    j, md = run_of('failed', eff=-0.2, failed=3)
    check(j['verdict'] == 'INVALID' and 'did not run as switched' in md, 'mask runs failed -> INVALID (V4)', j['verdict'] + '\n' + md)
    j, md = run_of('nowarp', eff=-0.2, warped=False)
    check(j['verdict'] == 'INVALID' and 'V5' in md, 'Far depth not warping -> INVALID (V5)', j['verdict'] + '\n' + md)
    j, md = run_of('gov', eff=-0.2, gov_line=True)
    check(j['verdict'] == 'INVALID' and 'V6' in md, 'governor stepped -> INVALID (V6)', j['verdict'] + '\n' + md)
    j, md = run_of('reject', eff=-0.2, rejects=4)
    check(j['verdict'].startswith('NO-GO (Quad Views refused'), 'coverage rejects rise -> NO-GO (X1)', j['verdict'] + '\n' + md)
    j, md = run_of('cov', eff=-0.2, cov_on=0.60)
    check(j['verdict'].startswith('NO-GO (overlay coverage'), 'coverage ON 0.60 vs OFF 0.91 -> NO-GO (X2)', j['verdict'] + '\n' + md)
    j, md = run_of('nofly', eff=-0.2, fly=False)
    check(j['verdict'].startswith('NOT RESOLVED (no "rig autostart'), 'never flew -> NOT RESOLVED', j['verdict'] + '\n' + md)
    j, md = run_of('qvcut', eff=-0.2, qv_to=T0 + 300)
    check(j['verdict'] == 'INVALID' and 'V5' in md, 'Quad Views lines stop after two blocks -> INVALID (V5)', j['verdict'] + '\n' + md)
    j, md = run_of('restart', eff=-0.2, rejects=4, rej_reset=True)
    check(j['verdict'].startswith('NO-GO (Quad Views refused'), 'the reject count restarts at 0 -> still NO-GO (X1)', j['verdict'] + '\n' + md)
    j, md = run_of('exit', eff=-0.2, clean_exit=False)
    check(j['verdict'] == 'NOT RESOLVED (exit not proven clean)', 'no clean exit line -> NOT RESOLVED', j['verdict'] + '\n' + md)
    for tag, kw, want in (('early-ok', {}, 0), ('early-gov', {'gov_line': True}, 3), ('early-unavail', {'unavailable': True}, 3)):
        d = tempfile.mkdtemp(prefix=f'fdmask-{tag}-'); rig = os.path.join(d, 'rig'); os.makedirs(rig)
        arm = make_arm(rig, eff=-0.2, **kw)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            try:
                rc = rf.main(['--early', '--arm', arm, '--item', 'fdmask', '--arm-name', 'fdm', '--engine-dir', HERE])
            except SystemExit as x:
                rc = x.code
        check(rc == want, f'--early {tag} -> exit {want}', buf.getvalue())
    print(f'\n{passes} passed, {fails} failed')
    sys.exit(1 if fails else 0)
