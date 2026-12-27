"""Synthetic test of readout_govfg.py (Q35): fake FG-regime ABBA starts in the real line formats (engine perf lines with
"gpu util=..% (dcs ..%)" and a capped verdict, "config: ini reloaded ... Model.ShadowRecorderSplit / Model.
GBufferRecorderHelpers a->b", OFXR adaptive_throughput result=6 cadence records, marks "aa k" / "block k off|on", the rig's
steps.log exit line). No flight, no DCS. Modelled on test_readout_rtfi.py.
  py -3 -I test_readout_govfg.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_govfg as rg     # noqa: E402

DAY = dt.datetime(2026, 12, 12)
ST = '1212-1300'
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


def make_arm(rig, eff=0.0, noise=0.05, n=24, cad=(0.0, 0.7, 0.3), skip_split=(), gov_line=False, latch=False,
             clean_exit=True, ofxr=True, seed=1, fly=True):
    """eff = DCS GPU busy ms per frame ON - OFF; cad = the 1X / 2X / 3X frame shares."""
    random.seed(seed)
    d = os.path.join(rig, f'govfg_gs2_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'fly': iso(T0 - 60)})
    sch = schedule(n)
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    ev = [(T0 - 40, 'rig autostart: flying')]
    if gov_line:
        ev.append((T0 + 300, 'governor: cadence 90 Hz / 2: GPU-bound in 6 of the last 8 s (DCS\'s GPU 20.5 ms per frame of the '
                             '11.1 ms at 90 Hz / 1, render thread 9.0 ms) -> stage 1: ShadowRec split 0x8, GBufferRec helpers 2'))
    if latch:
        ev.append((T0 + 500, 'gbuffer recorder: disabled for this session (worker fault)'))
    prev, k = 'off', 0
    for lab, s in sch:
        if not lab.startswith('block'):
            continue
        k += 1
        w = lab.split()[-1]
        if w != prev:
            on = w == 'on'
            parts = []
            if k not in skip_split:
                parts.append('Model.ShadowRecorderSplit ' + ('0xf->0' if on else '0->0xf'))
            parts.append('Model.GBufferRecorderHelpers ' + ('2->0' if on else '0->2'))
            ev.append((s - 0.2, f'config: ini reloaded at x, keys changed: {", ".join(parts)} ({len(parts)} keys, {len(parts)} engine)'))
        prev = w

    def word(t):
        w = 'off'
        for lab, s in sch:
            if t >= s and lab.startswith('block'):
                w = lab.split()[-1]
        return w
    t, t_end = T0 - 30.0, sch[-1][1]
    while t <= t_end + 1:
        on = word(t) == 'on' and t >= T0 + 20 + 2 * AA
        ft = 22.2 + random.gauss(0, 0.02)
        gb = 18.0 + (eff if on else 0.0) + random.gauss(0, noise)
        dcs = 100.0 * gb / ft
        ev.append((t, f'perf: fps={1000 / ft:.1f} ft p50/p95={ft:.1f}/{ft + 2:.1f} ms render-thread busy=60% gpu util={min(99, dcs + 8):.0f}% '
                      f'(dcs {dcs:.0f}%) verdict=capped 45.0 fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2) engine=on '
                      f'governor=0 views=4'))
        ev.append((t + 0.5, f'small exact2: 2.0 s block=0 frames=90 rt_us/f={(9.0 + (1.0 if on else 0.0)) * 1000:.1f}'))
        t += 2.0
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    write(d, 'dcs.log', '2026-12-12 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n2026-12-08 12:59:00.000 INFO    DcsQvCull (Main): rig autostart: flying\n' if fly else '')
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
    d = tempfile.mkdtemp(prefix=f'govfg-{tag}-')
    rig = os.path.join(d, 'rig'); os.makedirs(rig)
    make_arm(rig, **kw)
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rg.main(['--run', d, '--engine-dir', HERE, '--dcs-logs', d])   # not this PC's own crash files
    j = json.load(open(os.path.join(d, 'readout-govfg.json'), encoding='utf-8'))
    md = open(os.path.join(d, 'readout-govfg.md'), encoding='utf-8').read()
    return j, md


if __name__ == '__main__':
    j, md = run_of('go', eff=-0.4)
    check(j['verdict'].startswith('GPU GO') and j['pairs'] == 12, 'stage 2 -0.4 ms GPU -> GPU GO, 12 pairs', j['verdict'] + '\n' + md)
    check('REPORT render thread' in md and 'REPORT cadence ON' in md, 'secondaries reported', md)
    j, md = run_of('kill', eff=+0.4)
    check(j['verdict'].startswith('GPU KILL'), 'stage 2 +0.4 ms GPU -> GPU KILL', j['verdict'] + '\n' + md)
    j, md = run_of('nr', eff=0.02, noise=1.5, seed=5)
    check(j['verdict'].startswith('NOT RESOLVED (no GPU saving shown'), 'wide CI, 12 pairs -> NOT RESOLVED (closes)', j['verdict'] + '\n' + md)
    j, md = run_of('few', eff=-0.4, n=8)
    check(j['verdict'] == 'NOT RESOLVED (too few pairs)', '4 pairs -> too few', j['verdict'] + '\n' + md)
    j, md = run_of('nofg', eff=-0.4, cad=(0.6, 0.4, 0.0))
    check(j['verdict'] == 'INVALID' and 'not in the FG regime' in md, '1X 0.60 -> INVALID (V1)', j['verdict'] + '\n' + md)
    j, md = run_of('noofxr', eff=-0.4, ofxr=False)
    check(j['verdict'] == 'NO DATA', 'no OFXR cadence records -> NO DATA', j['verdict'] + '\n' + md)
    j, md = run_of('conf', eff=-0.4, skip_split=(4,))
    check(j['verdict'] == 'INVALID' and 'ShadowRecorderSplit not confirmed' in md, 'one ShadowRecorderSplit switch unconfirmed -> INVALID (V3)', j['verdict'] + '\n' + md)
    j, md = run_of('gov', eff=-0.4, gov_line=True)
    check(j['verdict'] == 'INVALID' and 'V4' in md, 'governor stepped -> INVALID (V4)', j['verdict'] + '\n' + md)
    j, md = run_of('latch', eff=-0.4, latch=True)
    check(j['verdict'] == 'INVALID' and 'V5' in md, 'recorder latch inside the blocks -> INVALID (V5)', j['verdict'] + '\n' + md)
    j, md = run_of('nofly', eff=-0.4, fly=False)
    check(j['verdict'].startswith('NOT RESOLVED (no "rig autostart'), 'never flew -> NOT RESOLVED', j['verdict'] + '\n' + md)
    j, md = run_of('exit', eff=-0.4, clean_exit=False)
    check(j['verdict'] == 'NOT RESOLVED (exit not proven clean)', 'no clean exit line -> NOT RESOLVED', j['verdict'] + '\n' + md)
    for tag, kw, want in (('early-ok', {}, 0), ('early-gov', {'gov_line': True}, 3)):
        d = tempfile.mkdtemp(prefix=f'govfg-{tag}-'); rig = os.path.join(d, 'rig'); os.makedirs(rig)
        arm = make_arm(rig, eff=-0.4, **kw)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            try:
                rc = rg.main(['--early', '--arm', arm, '--item', 'govfg', '--arm-name', 'gs2', '--engine-dir', HERE])
            except SystemExit as x:
                rc = x.code
        check(rc == want, f'--early {tag} -> exit {want}', buf.getvalue())
    print(f'\n{passes} passed, {fails} failed')
    sys.exit(1 if fails else 0)
