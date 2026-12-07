"""Synthetic tests of tools\\bench (rigplan, launchvar, passtab, nightrun). Usage: py -3 -I tools\\bench\\test_bench.py"""
import datetime as dt, json, os, random, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-3000:] if detail else ''))


def run(tool, args):
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, tool)] + args, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


TEMPLATE = {'name': 'tpl', 'mission': 'C:\\m\\census.miz', 'seconds': 10, 'engineDevIni': 'C:\\e\\DcsQvCull.ini',
            'profileOverrides': {'freeVram': True, 'frameGen': 'Off', 'neuralRendering': False, 'engineDevMode': True},
            'engineIniPre': {'General': {'Beeps': '0'}}, 'tapEnv': {'DCSC_RIG_EXT': 'C:\\r\\rig_orbit.lua'},
            'arms': [{'name': 'x'}], 'schedule': [], 'flyOrder': ['x']}


def qv_time(t):
    return t.strftime('%H:%M:%S.%f')[:-3]


def launch(root, name, mean, sd_in, n_win=6, rng=None):
    """An aa5 arm folder: marks "win k aa" every 20 s and a small exact2 line every 2 s."""
    d = os.path.join(root, name); os.makedirs(d)
    t0 = dt.datetime(2026, 12, 7, 12, 0, 0)
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n')
        for k in range(n_win):
            fh.write(f'{(t0 + dt.timedelta(seconds=20 * k)).isoformat()}\t0\twin {k + 1} aa\n')
        fh.write(f'{(t0 + dt.timedelta(seconds=20 * n_win)).isoformat()}\t0\tend\n')
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        for k in range(n_win):
            wv = mean + rng.gauss(0, sd_in)
            for j in range(10):
                t = t0 + dt.timedelta(seconds=20 * k + 2 * (j + 1))
                fh.write(f'{qv_time(t)} small exact2: 2.0 s block=0 master=on (PassInfoCache on, CheckBoundCache on, census off) | '
                         f'frames=60 rt_us/f={wv * 1000:.1f}\n')
    return d


with tempfile.TemporaryDirectory() as root:
    tpl = os.path.join(root, 'tpl.json'); json.dump(TEMPLATE, open(tpl, 'w'))
    # ---- rigplan
    out = os.path.join(root, 'plans')
    c, o = run('rigplan.py', ['aa5', '--template', tpl, '--out', out, '--playlist'])
    sc = json.load(open(os.path.join(out, 'aa5.json')))
    marks = [x['label'] for x in sc['arms'][0]['schedule'] if x['do'] == 'mark']
    check(c == 0 and len(sc['arms']) == 5 and sc['profileOverrides']['freeVram'] is False and marks[:2] == ['win 1 aa', 'win 2 aa']
          and len(marks) == 7 and sc['engineIniPre']['D3D']['SmallExactLogSec'] == '2',
          'rigplan aa5: 5 arms, freeVram false, 6 windows + end, small exact2 lines on', o)
    ats = [x['at'] for x in sc['arms'][0]['schedule']]
    check(ats == sorted(ats) and len(set(ats)) == len(ats), 'rigplan aa5: the schedule is strictly ordered (sequential "at")')
    pl = json.load(open(os.path.join(out, 'playlist.json')))
    check(len(pl['items']) == 1 and pl['items'][0]['arms'].count(',') == 4, 'rigplan aa5: playlist with the 5 arms')
    check(sc.get('fgMode') == 'foveated' and sc['engineIniPre']['Log']['VramIntervalSec'] == '10',
          'rigplan aa5: fgMode foveated by default (the pilot FG), payload vram line every 10 s', o)
    c, o = run('rigplan.py', ['cadence', '--template', tpl, '--out', out, '--profile', 'pilot', '--fg', 'normal'])
    sc = json.load(open(os.path.join(out, 'cadence.json')))
    check(c == 0 and sc.get('fgMode') == 'normal' and sc['profileOverrides'].get('frameGen') == 'Nvidia',
          'rigplan --fg normal: fgMode normal written', o)
    c, o = run('rigplan.py', ['cadence', '--template', tpl, '--out', out])
    sc = json.load(open(os.path.join(out, 'cadence.json')))
    check([a['profileOverrides']['frameGenFactor'] for a in sc['arms']] == [2, 3, 3, 2] and sc['profileOverrides']['frameGen'] == 'Nvidia'
          and sc['engineIniPre']['Suite']['GpuPassTiming'] == '1', 'rigplan cadence: ABBA 2/3/3/2, FG on, GPU pass timing', o)
    c, o = run('rigplan.py', ['heavy', '--template', tpl, '--out', out, '--tools', 'C:\\t\\etw'])
    sc = json.load(open(os.path.join(out, 'heavy.json')))
    side = [x for x in sc['arms'][0]['schedule'] if x['do'] == 'sidescript']
    check([x['args'].get('Profile') for x in side] == ['mainstacks', 'dpcisr', 'gpuqueue', 'rtmiss', None]
          and all(x['args']['Export'] == 'later' for x in side), 'rigplan heavy: 4 ETW captures then nsys, exports after the flight', o)
    lv = json.dumps([{'name': 'a', 'kind': 'frameab', 'mask': 2048}, {'name': 'b', 'kind': 'ini', 'section': 'D3D', 'key': 'K', 'a': '0', 'b': '1', 'block': 60},
                     {'name': 'c', 'kind': 'frameab', 'mask': 64}])
    c, o = run('rigplan.py', ['night', '--template', tpl, '--out', out, '--levers', lv, '--lever-minutes', '8'])
    np_ = json.load(open(os.path.join(out, 'night-plan.json')))
    s1 = json.load(open(os.path.join(out, 'night1.json')))['arms'][0]['schedule']
    blocks = [x['label'] for x in s1 if x['do'] == 'mark' and x['label'].startswith('block')]
    check(len(np_['flights']) == 2 and [len(f['levers']) for f in np_['flights']] == [2, 1] and len(blocks) == 8
          and [b.split()[-1] for b in blocks[:4]] == ['off', 'on', 'on', 'off'], 'rigplan night: <= 2 levers per flight, ABBA minute blocks', o)
    labels = [x['label'] for x in s1 if x['do'] == 'mark']
    check(labels[0] == 'aa' and 'aa2' in labels and labels[-1] == 'end', 'rigplan night: A/A first and last')
    # live-prep 2026-12-07: the first live block's plans
    def plan(name, *more):
        c, o = run('rigplan.py', [name, '--template', tpl, '--out', out] + list(more))
        return c, o, json.load(open(os.path.join(out, f'{name}.json')))
    c, o, sc = plan('instr', '--holdpose')
    bb = [x['set']['BlackBox'] for x in sc['arms'][0]['schedule'] if x['do'] == 'engineini' and 'BlackBox' in x.get('set', {})]
    check(c == 0 and bb[:4] == ['0', '1', '1', '0'] and sc['profileOverrides']['frameGen'] == 'Off',
          'rigplan instr: black box ABBA 0/1/1/0 through engineini, FG off (lab)', o)
    c, o, sc = plan('g9copy', '--profile', 'pilot')
    check(c == 0 and [a['fgMode'] for a in sc['arms']] == ['normal', 'foveated'] and sc['diagnostics'].get('copy_timers') == '1'
          and sc['diagnostics'].get('logging_enabled') == '1', 'rigplan g9copy: normal and foveated arms, copy_timers on', o)
    c, o, sc = plan('vramreg', '--profile', 'pilot')
    s0 = sc['arms'][0]['schedule']; ri = [i for i, x in enumerate(s0) if x['do'] == 'restart']
    check(c == 0 and sc['diagnostics'].get('vram_registry') == '1' and len(ri) == 1 and all(x.get('leg') == 2 for x in s0[ri[0] + 1:])
          and not any(x.get('leg') for x in s0[:ri[0]]), 'rigplan vramreg: registry on, one mission restart, later actions leg 2', o)
    c, o, sc = plan('lazyevict', '--profile', 'pilot')
    check(c == 0 and sc['ofxr'].get('lazy_runtime_evict_ms') == '3000' and any(x['do'] == 'restart' for x in sc['arms'][0]['schedule']),
          'rigplan lazyevict: lazy_runtime_evict_ms=3000 with the registry flight', o)
    c, o, sc = plan('fardepth', '--profile', 'pilot', '--mission2', r'C:\m\low.miz')
    check(c == 0 and sc['engineIniPre']['Perception']['FarDepthOverlayMask'] == '1' and sc['arms'][0]['mission'] == r'C:\m\low.miz'
          and len([x for x in sc['arms'][0]['schedule'] if x['do'] == 'shot']) == 3, 'rigplan fardepth: mask on, F-16 mission, 3 HUD shots', o)
    c, o, sc = plan('trim', '--profile', 'pilot')
    check(c == 0 and sc['engineIniPre']['Dev']['TrimAfterFlySec'] == '70' and sc['seconds'] >= 160, 'rigplan trim: TrimAfterFlySec=70, flight past +10 s', o)
    c, o, sc = plan('vramhog', '--profile', 'pilot', '--repo', r'C:\r')
    side = [x for x in sc['arms'][0]['schedule'] if x['do'] == 'sidescript']
    check(c == 0 and len(side) == 1 and side[0]['script'] == r'C:\r\tools\vram\hog-side.ps1' and side[0]['args']['Steps'].startswith('0:2048'),
          'rigplan vramhog: hog-side sidescript from --repo, ramp from 2 GB', o)
    c, o, sc = plan('dfr', '--mission2', r'C:\m\low.miz')
    po = [a['profileOverrides'] for a in sc['arms']]
    check(c == 0 and len(sc['arms']) == 6 and sc['profileOverrides']['frameGen'] == 'Off'
          and [p['quadViews'] for p in po[:3]] == ['QuadViewsFoveated', 'None', 'None'] and [p['foveatedDlss'] for p in po[:3]] == [False, True, False]
          and sc['arms'][3]['mission'] == r'C:\m\low.miz' and sc['engineIniPre']['Suite']['GpuPassTiming'] == '1',
          'rigplan dfr: 3 arms (QV / foveated SR / plain DLSS) x 2 scenes, FG off, GPU pass timing', o)

    # ---- launchvar: 5 launches, between sd 0.30 ms, within (window) sd 0.10 ms
    rng = random.Random(7)
    arms = [launch(root, f'aa5_{i}', 20.0 + m, 0.10, n_win=6, rng=rng) for i, m in enumerate([-0.4, 0.1, 0.35, -0.2, 0.15], 1)]
    c, o = run('launchvar.py', arms + ['--metric', 'rt', '--settle', '1'])
    m = re.search(r'within-launch sd ([\d.]+) ms.*?between-launch sd ([\d.]+) ms, ICC ([\d.]+)', o)
    check(c == 0 and m and 0.05 < float(m.group(1)) < 0.16 and 0.2 < float(m.group(2)) < 0.4 and float(m.group(3)) > 0.7,
          f'launchvar: within ~0.10, between ~0.30, ICC > 0.7 (got {m.groups() if m else None})', o)
    check('inside one launch' in o and 'launches per arm' in o, 'launchvar: MDE of both designs and launches needed', o)
    c, o = run('launchvar.py', arms[:2])
    check(c == 3 and 'INVALID' in o, 'launchvar: 2 launches -> INVALID', o)

    # ---- passtab: 2 flights x2 and x3
    def ptab(name, gb, cpu, period):
        d = os.path.join(root, name); os.makedirs(d)
        with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
            for k in range(6):
                t = dt.datetime(2026, 12, 7, 13, 0, 0) + dt.timedelta(seconds=30 * k)
                ts = qv_time(t)
                fh.write(f'{ts}   gpu frame: period {period:.2f} ms (p95 1), passes span 20.00 ms (p95 1), of which between top-level passes 1.500 ms (p95 2)\n')
                fh.write(f'{ts}   gpu passes: {gb + 5:.2f} ms/frame exclusive GPU time in passes, 2 kinds (CPU: pass_timing)\n')
                fh.write(f'{ts}     pass kind                                      GPU ms     p95     incl   calls  ms/call   CPU ms\n')
                fh.write(f'{ts}     GBufferPassData                                {gb:6.3f}   7.038    6.158     8.0   0.7702    {cpu:.3f}\n')
                fh.write(f'{ts}     PassData                                        5.000   6.908    5.942    20.0   0.2971    6.025\n')
                fh.write(f'{ts}   gpu passes by call order within the frame (exclusive GPU ms per frame; kinds with several calls, >= 0.05 ms):\n')
        return d
    a = [ptab('c_x2_1', 6.0, 5.0, 22.0), ptab('c_x2_2', 6.2, 5.1, 22.1)]
    b = [ptab('c_x3_1', 6.8, 5.0, 33.0), ptab('c_x3_2', 7.0, 5.0, 33.2)]
    c, o = run('passtab.py', ['--a'] + a + ['--b'] + b + ['--names', 'x2', 'x3', '--skip', '30'])
    row = next((l for l in o.splitlines() if 'GBufferPassData' in l), '')
    check(c == 0 and '+0.800' in row and row.rstrip().endswith('B higher'), 'passtab: G-buffer +0.800 ms at x3, consistent (every x3 flight above every x2)', o)
    check(re.search(r'frame period ms\s+x2\s+22\.050\s+x3\s+33\.100', o) is not None, 'passtab: frame period 22.05 vs 33.10', o)
    check('PassData' in o and re.search(r'PassData\s+5\.000\s+5\.000\s+\+0\.000', o) is not None, 'passtab: an unchanged kind reads +0.000', o)
    c, o = run('passtab.py', [a[0]])
    check(c == 0 and '4 tables' in o, 'passtab one flight: tables from 60 s on (4 of 6)', o)

    # ---- nightrun: a fake frame_ab and the real ab_verdict on an ini-block arm
    rr = os.path.join(root, 'round'); os.makedirs(rr)
    na = os.path.join(rr, 'night1_night1_1207-0100_off'); os.makedirs(na)
    fake = os.path.join(root, 'fake_frame_ab.py')
    open(fake, 'w').write("print('run 1 RtLeanOff A/A on=0 off=0 32/4 rt: ON-OFF = +0.0010 ms [CI 95 % -0.0100..+0.0120], 40 batches of 4 pair(s), sd 0.03, MDE 0.0200, sign 20-/20+, frame 25.00 ms -> A/A PASS')\n"
                          "print('run 2 RtLeanOff A/B on=2048 off=0 32/4 rt: ON-OFF = -0.1500 ms [CI 95 % -0.1800..-0.1200], 120 batches of 4 pair(s), sd 0.05, MDE 0.0150, sign 100-/20+, frame 25.00 ms -> GO')\n")
    t0 = dt.datetime(2026, 12, 7, 1, 0, 0)
    pat = ['off', 'on', 'on', 'off'] * 2
    with open(os.path.join(na, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n')
        for k, w in enumerate(pat):
            fh.write(f'{(t0 + dt.timedelta(seconds=60 * k)).isoformat()}\t0\tblock {k + 1} b {w}\n')
        fh.write(f'{(t0 + dt.timedelta(seconds=60 * len(pat))).isoformat()}\t0\tend\n')
    rng = random.Random(3)
    with open(os.path.join(na, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        prev = None
        for k, w in enumerate(pat):
            v = '1' if w == 'on' else '0'
            if v != prev:
                t = t0 + dt.timedelta(seconds=60 * k + 1)
                fh.write(f'{qv_time(t)} config: ini reloaded at {qv_time(t)}, keys changed: D3D.K {prev or "1"}->{v} (1 keys, 1 engine)\n')
                prev = v
            for j in range(1, 30):
                t = t0 + dt.timedelta(seconds=60 * k + 2 * j)
                rt = 20.0 + (-0.2 if w == 'on' else 0) + rng.gauss(0, 0.05)
                fh.write(f'{qv_time(t)} small exact2: 2.0 s block=0 master=on (x) | frames=60 rt_us/f={rt * 1000:.1f}\n')
    plan = {'plan': 'night', 'flights': [{'arm': 'night1', 'minutes': 60, 'levers': [
        {'name': 'a', 'kind': 'frameab', 'mask': 2048, 'metric': 'rt'},
        {'name': 'b', 'kind': 'ini', 'key': 'D3D.K', 'group': 'b', 'metric': 'rt', 'settle': 6}]}]}
    pp = os.path.join(root, 'night-plan.json'); json.dump(plan, open(pp, 'w'))
    c, o = run('nightrun.py', ['report', pp, rr, '--frame-ab', fake])
    la = next((l for l in o.splitlines() if l.strip().startswith('a ') and 'frame-block' in l), '')
    lb = next((l for l in o.splitlines() if l.strip().startswith('b ') and 'minute-block' in l), '')
    check(c == 0 and 'GO' in la and 'ship ON' in la and 'A/A control: A/A PASS' in o, 'nightrun: frame-block lever GO -> ship ON, A/A control read', o)
    check('GO' in lb and 'NO-GO' not in lb and re.search(r'-0\.2\d\d', lb), 'nightrun: minute-block lever (ab_verdict) GO about -0.2 ms', o)
    c, o = run('nightrun.py', ['report', pp, os.path.join(root, 'plans'), '--frame-ab', fake])
    check(c == 3 and 'ARM FOLDER NOT FOUND' in o, 'nightrun: a missing arm folder -> exit 3', o)

    # ---- loadprobe: layer at -4.4 s, Lua loader at +36 s (local = UTC + 1 h)
    lp = os.path.join(root, 'lp'); os.makedirs(lp)
    open(os.path.join(lp, 'dcs.log'), 'w').write('=== Log opened UTC 2026-12-06 07:12:56\n'
        '2026-12-06 07:13:12.287 INFO    VISUALIZER (Main): [x][Info   ] OpenXR: Available Extensions: (17)\n'
        '2026-12-06 07:13:14.238 INFO    DX11BACKEND (1): Driver Concurrent Creates - 1\n'
        '2026-12-06 07:13:16.877 INFO    DX11BACKEND (1): DX11ShaderBinaries::loadCache bazar/shaders/fxo/fxo\n'
        '2026-12-06 07:13:17.777 INFO    DX11BACKEND (1): DX11ShaderBinaries::loadCache done. Loaded 297/2644.\n')
    open(os.path.join(lp, 'PupilShift.log'), 'w').write('08:13:12.434 XR_APILAYER_DCSVR_pupil_shift loaded\n')
    open(os.path.join(lp, 'DcsQvCull.log'), 'w').write('08:13:53.270 DcsQvCull loader started from X\n')
    c, o = run('loadprobe.py', [lp, '--utc-offset', '1'])
    check(c == 0 and 'API layer loaded: BEFORE the first loadCache by 4.443 s' in o and 'Lua hook path): after the first loadCache by 36.393 s' in o,
          'loadprobe: our API layer 4.443 s before loadCache, the Lua loader 36.393 s after', o)

    # ---- ofxrpath: 20 frames, work 29 ms, xrEndFrame 9 ms (synth 1, downstream 5, hold 3), gap 0.5 -> period 38.5
    def ofxr_log(path, presenter, short_every=0, menu_every=0, work=29.0):
        with open(path, 'w') as fh:
            seq = [0]
            def rec(t, tid, ph, op, dur=0, b=0):
                seq[0] += 1
                fh.write(f'seq={seq[0]} ms={t:.3f} tid={tid} phase={ph} op={op} result=0 dur_us={int(dur * 1000)} a=0 b={b} c=0\n')
            t = 1000.0
            for k in range(21):
                rec(t, 9, 'E', 'app_wait_frame', 0.01, 33333333)
                rec(t, 5, 'B', 'app_begin_frame'); rec(t + 0.002, 5, 'E', 'app_begin_frame', 0.002)
                eb = t + work
                short = short_every and k % short_every == 0        # xrEndFrame = synthesis + 0.5 ms only
                if menu_every and k % menu_every == 0:                # a menu frame: no synthesis, xrEndFrame 0.3 ms
                    rec(eb, 5, 'B', 'app_end_frame'); rec(eb + 0.3, 5, 'E', 'app_end_frame', 0.3)
                    t = eb + 0.8
                    continue
                rec(eb, 5, 'B', 'app_end_frame')
                rec(eb + 1.0, 5, 'E', 'synthesis_pair', 1.0)
                rec(eb + 1.01, 5, 'I', 'nvidia_gpu_total', 0, 4000)
                if not short:
                    rec(eb + 6.0, 5, 'E', 'downstream_first_end_frame', 5.0)
                rec(eb + (1.5 if short else 9.0), 5, 'E', 'app_end_frame', 1.5 if short else 9.0)
                if presenter:                                         # the presenter thread: runtime calls, 0.33 ms end frame
                    for q in range(3):
                        rec(t + 11 * q + 10.0, 7, 'E', 'internal_wait_frame', 10.0)
                        rec(t + 11 * q + 10.5, 7, 'E', 'internal_end_frame', 0.33)
                t = eb + (2.0 if short else 9.5)
    op_ = os.path.join(root, 'ofxr-bridge-flight-20261207-010000-pid1.log')
    ofxr_log(op_, presenter=False)
    c, o = run('ofxrpath.py', [op_])
    check(c == 0 and '20 application frames' in o and 'over the slot by +5.17 ms (mean)' in o and "without OFXR's hold" not in o
          and 'no presenter thread' in o,
          'ofxrpath, no presenter: work 29 + xrEndFrame 9 (hold 3) + gap 0.5 = 38.5 ms, +5.17 over a 33.33 slot; no counterfactual line', o)
    check('need (work + synth + gap + down) fits the next lower cadence (declared period - 1 refresh of 11.11 ms) in 0.0 % / 0.0 % / 0.0 % of 20 frames' in o
          and 'synthgpu' in o and 'not DCS' in o and ' gpu' not in o.split('all frames')[1].split('\n')[1],
          'ofxrpath: need 35.5 ms never fits 22.22 ms; the GPU column is named synthgpu and annotated as OFXR synthesis', o)
    pd_ = os.path.join(root, 'pres'); os.makedirs(pd_)
    ofxr_log(os.path.join(pd_, 'ofxr-bridge-flight-20261207-010000-pid2.log'), presenter=True)
    c, o = run('ofxrpath.py', [pd_])
    check(c == 0 and 'presenter mode' in o and 'OFXR pacing hold 5.00' in o and 'over the slot by +5.17 ms (mean)' in o
          and "without OFXR's hold" not in o
          and 'the longer FG ones: need (work + synth + gap) fits the next lower cadence' in o and 'in 0.0 % / 0.0 % / 0.0 % of 20 frames' in o,
          'ofxrpath, presenter mode: downstream relabelled OFXR pacing hold; need 30.5 ms vs lower cadence 22.22: 0 % at every margin', o)
    check('internal_end_frame median 0.330 ms' in o and 'internal_wait_frame median 10.000 ms' in o and 'in 0 of 20 FG frames = 0.0 %' in o,
          'ofxrpath, presenter mode: runtime cost from the presenter thread (end frame 0.33 ms); A4 metric 0 % (end - synth = 8 ms)', o)
    pa_ = os.path.join(root, 'pres4'); os.makedirs(pa_)
    ofxr_log(os.path.join(pa_, 'ofxr-bridge-flight-20261207-010000-pid3.log'), presenter=True, short_every=4)
    c, o = run('ofxrpath.py', [pa_])
    check(c == 0 and re.search(r'app_end_frame - synthesis_pair < 0.8 ms in 5 of 20 FG frames = 25\.0 %', o) is not None,
          'ofxrpath A4 metric: frames with app_end_frame - synthesis_pair = 0.5 ms count (5 of 20 = 25 %)', o)
    # Review 3: A4 counts FG frames only. Ten of the twenty frames are menu frames (no synthesis, xrEndFrame 0.3 ms):
    # counted before, they made the share 50 %; FG only it is 0 of 10.
    pm_ = os.path.join(root, 'menu'); os.makedirs(pm_)
    ofxr_log(os.path.join(pm_, 'ofxr-bridge-flight-20261207-010000-pid4.log'), presenter=True, menu_every=2)
    c, o = run('ofxrpath.py', [pm_])
    check(c == 0 and re.search(r'A4 re-check \(FG frames only, synth > 0\): app_end_frame - synthesis_pair < 0.8 ms in 0 of 10 FG '
                               r'frames = 0\.0 % \(10 frames without synthesis left out', o) is not None,
          'ofxrpath A4: menu frames (no synthesis) left out: 0 of 10 FG frames, not 10 of 20', o)
    # Review 3: the lower-cadence share at 0 / 2 / 3 ms margin. Work 20 ms, presenter: need 20 + 1 + 0.5 = 21.5 ms vs
    # 33.33 - 11.11 = 22.22 ms: fits at 0 margin, not at 2 or 3.
    pl_ = os.path.join(root, 'lower'); os.makedirs(pl_)
    ofxr_log(os.path.join(pl_, 'ofxr-bridge-flight-20261207-010000-pid5.log'), presenter=True, work=20.0)
    c, o = run('ofxrpath.py', [pl_])
    check(c == 0 and 'FG frames: need (work + synth + gap) fits the next lower cadence (declared period - 1 refresh of 11.11 ms) '
          'in 100.0 % / 0.0 % / 0.0 % of 20 frames at 0 / 2 / 3 ms margin' in o,
          'ofxrpath lower-cadence share: need 21.5 ms fits 22.22 ms at 0 margin only (100 / 0 / 0 %)', o)

print(f'{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
