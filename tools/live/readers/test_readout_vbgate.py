"""Synthetic test of readout_vbgate.py (no flight): fake vbgate starts in the real line formats (engine perf / small exact2 /
"config: ini reloaded" lines, and the gate's lines as trees_by_limit.h EventLine and the r10 patch's perf_mon.h write them),
marks "aa k" / "block k off|on" / "settle" / "gate k", the final verdicts and the --early watchdog.
  py -3 -I test_readout_vbgate.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_vbgate as rv  # noqa: E402

DAY = dt.datetime(2026, 12, 8)
ST = '1208-1300'
T0 = 13 * 3600
PAT = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
BS, AA = 60, 55
fails = passes = 0
# the lines exactly as the product writes them (trees_by_limit.h EventLine, perf_mon.h TreesByLimitTick of the r10 patch)
L_ON = ('trees by limit: on ([D3D] TreesByLimit=1): distant trees stock after 10 s with the render thread >= 85% of the deciding '
        'frame and at least 2.0 ms above the GPU per frame (the switch\'s own shift 1.5 ms + margin 0.5 ms); back on after 10 s with '
        'the GPU within 0.2 ms of it or the render thread (with the trees\' 0.5 ms) below 75%; at least 60 s between switches')
L_OFF = 'trees by limit: off ([D3D] TreesByLimit=0): the distant trees follow their own keys'
L_PIN = ('trees by limit: cost set pinned (every billboard VB pinned at creation: stock = the pinned VB without the spread\'s hook): '
         'GPU 1.00 ms when stock, render thread 0.50 ms when on (shift 1.50 ms; stock at >= 2.00 ms above the GPU, back on at <= 0.25 ms)')
L_UNPIN = ('trees by limit: cost set unpinned (stock = DCS\'s own billboard VB): GPU 2.00 ms when stock, render thread 1.00 ms when on '
           '(shift 3.00 ms; stock at >= 4.00 ms above the GPU, back on at <= 0.50 ms)')
L_STOCK = ('trees by limit: render thread 19.2 ms, GPU 16.7 ms per frame (frame 19.8 ms) for 10 s -> distant trees stock (spread and '
           'packing off: the render thread limits, the GPU has room) (switch 1, dwell now 60 s; shift 1.50 ms, billboard VBs pinned)')
L_BACK = ('trees by limit: render thread 19.0 ms, GPU 19.3 ms per frame (frame 19.6 ms) for 10 s -> distant trees back on (the GPU '
          'limits or the render thread has room) (switch 2, dwell now 120 s, a bounce: dwell doubled; shift 1.50 ms, billboard VBs pinned)')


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


def finish_arm(d, rig, marks, ev):
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n2026-12-08 12:59:00.000 INFO    DcsQvCull (Main): rig autostart: flying\n'
          '2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        print(f'{DAY + dt.timedelta(seconds=max(s for s, _ in marks) + 27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)


def make_arm(rig, arm, n=16, eff=0.0, noise=0.05, base_ft=20.0, verdict='CPU', busy=97, aa_shift=0.0, confirm=True,
             engage_at=12.0, no_engage=(), late=(), back_in=(), pinned=True, leak=False, capped=False, end_at=None, seed=1):
    """One fake vg_cpu / vg_dlss start. engage_at: seconds after an ON block's switch the gate logs "-> distant trees stock"
    (None: never); no_engage: ON block numbers that never engage; late: ON blocks (at a switch to 1) that engage at 40 s (after the 25 s settle; a second
    ON block in a row inherits the state);
    back_in: ON blocks with a back-on line 40 s in; pinned False: "cost set unpinned" instead; leak: a stock line in block 1 (OFF)."""
    random.seed(seed)
    d = os.path.join(rig, f'vbgate_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100)})
    sch = schedule(n)
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch]
    if end_at is not None:
        marks = [m for m in marks if m[0] <= end_at] + [(end_at, 'early-now')]
    ev = [(T0 - 40, 'rig autostart: flying'), (T0 - 35, L_UNPIN if not pinned else L_PIN)]
    stock_iv = []      # (from, to) of the stock state
    prev = 'off'
    for lab, s in sch:
        if not lab.startswith('block'):
            continue
        k = int(lab.split()[1]); w = lab.split()[2]
        if w != prev:
            sw = s - 0.3
            if confirm:
                ev.append((sw + 0.1, f'config: ini reloaded (1 change): D3D.TreesByLimit {"0->1" if w == "on" else "1->0"}'))
            if w == 'on':
                ev.append((sw + 1.0, L_ON)); ev.append((sw + 1.5, L_PIN if pinned else L_UNPIN))
            else:
                ev.append((sw + 1.0, L_OFF))
                if stock_iv and stock_iv[-1][1] is None:
                    stock_iv[-1] = (stock_iv[-1][0], sw + 1.0)
        if w == 'on' and w != prev and engage_at is not None and k not in no_engage:
            at = s + (40.0 if k in late else engage_at)
            ev.append((at, L_STOCK)); stock_iv.append((at, None))
        if w == 'on' and k in back_in:
            ev.append((s + 40.0, L_BACK))
            if stock_iv and stock_iv[-1][1] is None:
                stock_iv[-1] = (stock_iv[-1][0], s + 40.0)
        if leak and k == 1:
            ev.append((s + 30.0, L_STOCK))
        prev = w
    t_end = sch[-1][1] if end_at is None else end_at
    t = T0 - 30.0
    while t <= t_end + 1:
        stock = any(a <= t and (b is None or t < b) for a, b in stock_iv)
        ft = base_ft + (eff if stock else 0.0) + random.gauss(0, noise)
        if T0 + 20 + AA <= t < T0 + 20 + 2 * AA:
            ft += aa_shift
        fps = 1000.0 / ft
        vt = f'verdict=capped {fps:.1f} fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)' if capped else \
            ('verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)' if verdict == 'CPU' else 'verdict=GPU (2 s GPU, 0 CPU, 0 capped, 0 mixed of 2)')
        dcs = 76 + (7 if stock else 0)
        ev.append((t, f'perf: fps={fps:.1f} ft p50/p95={ft:.1f}/{ft + 3:.1f} ms render-thread busy={busy if not capped else 60}% gpu util={dcs + 6}% (dcs {dcs}%) {vt} engine=on governor=0 views=4'))
        ev.append((t + 0.5, f'small exact2: 2.0 s block=0 frames={int(2000 / ft)} rt_us/f={ft * 900:.1f}'))
        t += 2.0
    finish_arm(d, rig, marks, ev)
    return d


def make_fg(rig, switched=False, pinned=True, on=True, end_at=None):
    d = os.path.join(rig, f'vbgate_vg_fg_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100)})
    marks = [(T0 - 30, 'settle')] + [(T0 - 10 + 60 * (k - 1), f'gate {k}') for k in range(1, 7)] + [(T0 + 350, 'end')]
    if end_at is not None:
        marks = [m for m in marks if m[0] <= end_at] + [(end_at, 'early-now')]
    ev = [(T0 - 40, 'rig autostart: flying')]
    if on:
        ev.append((T0 - 60, L_ON))
    ev.append((T0 - 59, L_PIN if pinned else L_UNPIN))
    if switched:
        ev.append((T0 + 100, L_STOCK))
    t = T0 - 30.0
    t_end = T0 + 350 if end_at is None else end_at
    while t <= t_end:
        ev.append((t, 'perf: fps=30.0 ft p50/p95=33.3/36.0 ms render-thread busy=70% gpu util=78% (dcs 72%) verdict=capped 30.0 fps = 90/3 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2) engine=on governor=0 views=4'))
        t += 2.0
    finish_arm(d, rig, marks, ev)
    t0 = T0 - 70      # OFXR cadence 3 seconds: frame generation ran
    write(d, f'ofxr-bridge-flight-{DAY + dt.timedelta(seconds=t0):%Y%m%d-%H%M%S}-pid1.log', ''.join(
        f'seq={i} ms={(s - t0) * 1000.0:.3f} tid=7 phase=I op=adaptive_throughput result=6 dur_us=0 a={30 << 32} b=0 c=0\n' for i, s in enumerate(range(T0 - 60, int(t_end)))))
    return d


EMPTY_LOGS = tempfile.mkdtemp(prefix='vbgate-dcslogs-')


def read(run, extra=()):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rv.main(['--run', run, '--dcs-logs', EMPTY_LOGS] + list(extra))
    j = json.load(open(os.path.join(run, 'readout-vbgate.json'), encoding='utf-8'))
    md = open(os.path.join(run, 'readout-vbgate.md'), encoding='utf-8').read()
    return j['verdict'], md, j


def early(arm, name, min_fps=None):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = rv.main(['--early', '--arm', arm, '--item', 'vbgate', '--arm-name', name] + (['--min-fps', str(min_fps)] if min_fps else []))
    return code, buf.getvalue()


def new_run(tag):
    d = tempfile.mkdtemp(prefix=f'vbgate-{tag}-')
    os.makedirs(os.path.join(d, 'rig'))
    return d, os.path.join(d, 'rig')


def three(tag, cpu=None, dlss=None, fg=None):
    run, rig = new_run(tag)
    make_arm(rig, 'vg_cpu', **(dict(eff=-0.45) | (cpu or {})))
    if dlss is not False:
        make_arm(rig, 'vg_dlss', **(dict(eff=0.0, noise=0.03, verdict='GPU', seed=2, engage_at=None) | (dlss or {})))
    if fg is not False:
        make_fg(rig, **(fg or {}))
    return run, rig


# ------------------------------------------------------------------------------------------------ line formats
tl = [(DAY, L_STOCK), (DAY, L_BACK), (DAY, L_PIN), (DAY, L_ON), (DAY, L_UNPIN), (DAY, L_OFF),
      (DAY, 'trees by limit: distant trees back on (not every billboard VB is pinned any more)'),
      (DAY, 'trees by limit (observe only, nothing switched): render thread 19.2 ms, GPU 16.7 ms per frame (frame 19.8 ms) for 10 s -> distant trees stock (x)')]
k = [x for _, x in rv.gate_events(tl)]
check(k == ['stock', 'back', 'pinned', 'on', 'unpinned', 'off', 'back', 'stock'], 'line formats: stock, back on, cost set pinned, on, unpinned, off, forced back on, observe', str(k))

# ------------------------------------------------------------------------------------------------ final verdicts
run, rig = three('go')
v, md, j = read(run)
check(v.startswith('GO (gate as default'), 'all three as planned -> GO (gate as default)', v + '\n' + md)
check('gate engaged (hook out for the whole measured window) in 8 of 8' in md and 'gate stock at any time in 0 of 8' in md,
      'go: engagement counts reported (vg_cpu 8 / 8, vg_dlss 0 / 8)', md)
check('keeps the pin\'s gain' in md and j['parts'].get('vg_fg') == 'STAYS OFF', 'go: the vbpin_p reference and the FG part reported', md)

# rev14 (pre-registered 2026-12-10, before any vbgate flight): vg_cpu's main test is EVERY clean pair; the gate-engaged-only
# subset is a SECONDARY REPORT (its count and bounds), never a verdict
run, rig = three('noeng', cpu=dict(eff=-0.45, engage_at=None))
v, md, _ = read(run)
check(v.startswith('NOT RESOLVED') and 'vg_cpu PASS (non-inferior)' in v and '8 judged pairs of 8' in md
      and 'gate-engaged-only subset, 0 clean pairs whose ON block was engaged (0 of 8 clean ON blocks engaged; under 6: thin)' in md
      and 'gate engaged in 0 of 8' not in v,
      'rev14 vg_cpu gate never engages: all 8 clean pairs judged (no effect -> PASS non-inferior, not GO), the empty subset reported -> NOT RESOLVED by the parts', v + '\n' + md)

# 2026-12-10: an idle gate's PASS is labelled (verdict unchanged), and every ON block reports the gate's input
check('vg_cpu: idle gate (A/A): PASS with 0 of 8 clean ON blocks engaged' in md and 'vg_cpu PASS (non-inferior)' in v,
      'idle gate: vg_cpu PASS with 0 engaged blocks labelled "idle gate (A/A)", the verdict text unchanged', v + '\n' + md)
rep = [x for x in md.splitlines() if x.startswith('- REPORT block ') and ' ON' in x]
check(len(rep) >= 16 and all('adapter G p50 ' in x and 'other-process GPU share p50 6 pp' in x for x in rep)
      and any(x.endswith('not engaged') for x in rep),
      'gate input: a REPORT line per ON block with the adapter G p50 and the other-process share (6 pp in the fake)', '\n'.join(rep[:4]) + '\n' + md)
run, rig = three('go2')
v2, md2, _ = read(run)
check('vg_cpu: idle gate' not in md2 and v2.startswith('GO (gate'), 'idle gate: no vg_cpu label when its gate engaged (GO run)', v2 + '\n' + md2)

run, rig = three('fiveeng', cpu=dict(eff=-0.45, late=(2, 5, 8)))
v, md, _ = read(run)
check('8 judged pairs of 8' in md and '5 clean pairs whose ON block was engaged (5 of 8 clean ON blocks engaged; under 6: thin)' in md
      and not v.startswith('NOT RESOLVED (gate engaged'),
      'rev14 vg_cpu engaged by the settle end in 5 of 8 ON blocks: all 8 pairs judged, the 5-pair subset a secondary report', v + '\n' + md)

run, rig = three('sixeng', cpu=dict(eff=-0.45, late=(2, 5)))
v, md, _ = read(run)
check(v.startswith('GO (gate') and '8 judged pairs of 8' in md and '6 clean pairs whose ON block was engaged (6 of 8 clean ON blocks engaged; enough to read)' in md,
      'rev14 vg_cpu 6 of 8 engaged: the 8 clean pairs judged -> GO; the 6 engaged pairs a secondary report', v + '\n' + md)

run, rig = three('backin', cpu=dict(eff=-0.45, back_in=(2, 5, 8)))
v, md, _ = read(run)
check('8 judged pairs of 8' in md and '4 clean pairs whose ON block was engaged (4 of 8 clean ON blocks engaged; under 6: thin)' in md
      and not v.startswith('NOT RESOLVED (gate engaged'),
      'rev14 vg_cpu back on inside ON blocks 2, 5, 8 (block 3 inherits it): 4 of 8 engaged, every clean pair judged', v + '\n' + md)

run, rig = three('dlkill', dlss=dict(eff=0.4, engage_at=12.0, verdict='GPU', seed=2))
v, md, _ = read(run)
check(v == 'KILL', 'vg_dlss gate engages and costs 0.4 ms -> KILL', v + '\n' + md)

run, rig = three('dlnr', dlss=dict(eff=0.05, noise=1.0, engage_at=12.0, verdict='GPU', seed=2))
v, md, _ = read(run)
check(v.startswith('NOT RESOLVED') and 'vg_dlss' in v, 'vg_dlss upper bound above +0.15 ms -> NOT RESOLVED', v + '\n' + md)

run, rig = three('dlpin', dlss=dict(eff=0.0, noise=0.03, pinned=False, verdict='GPU', seed=2))
v, md, _ = read(run)
check(v == 'INVALID' and 'cost set pinned' in md, 'vg_dlss without the pinned cost set -> INVALID', v + '\n' + md)

run, rig = three('leak', cpu=dict(eff=-0.45, leak=True))
v, md, _ = read(run)
check(v == 'INVALID' and 'OFF: the gate switched to stock' in md, 'a stock line in an OFF block -> INVALID', v + '\n' + md)

run, rig = three('gpu', cpu=dict(eff=-0.45, verdict='GPU'))
v, md, _ = read(run)
check(v == 'INVALID' and 'not CPU-bound' in md, 'vg_cpu A/A GPU-bound -> INVALID (not CPU-bound)', v + '\n' + md)

run, rig = three('cap', cpu=dict(eff=-0.45, capped=True))
v, md, _ = read(run)
check(v == 'INVALID' and 'capped' in md, 'vg_cpu A/A capped -> INVALID', v + '\n' + md)

run, rig = three('aa', cpu=dict(eff=-0.45, aa_shift=0.8))
v, md, _ = read(run)
check(v == 'INVALID' and 'A/A disagrees' in md, 'vg_cpu A/A off by 0.8 ms -> INVALID', v + '\n' + md)

run, rig = three('conf', cpu=dict(eff=-0.45, confirm=False))
v, md, _ = read(run)
check(v == 'INVALID' and 'not confirmed' in md, 'no "ini reloaded" line -> INVALID', v + '\n' + md)

run, rig = three('fgsw', fg=dict(switched=True))
v, md, j = read(run)
check(v.startswith('GO FG-OFF ONLY') and 'SWITCHED (1)' in v, 'vg_fg gate switched once -> GO FG-OFF ONLY', v + '\n' + md)

run, rig = three('fgnopin', fg=dict(pinned=False))
v, md, _ = read(run)
check(v.startswith('GO FG-OFF ONLY') and 'NO PROOF' in v, 'vg_fg without the pinned cost set -> GO FG-OFF ONLY (NO PROOF)', v + '\n' + md)

run, rig = three('fgmiss', fg=False)
v, md, _ = read(run)
check(v.startswith('GO FG-OFF ONLY') and 'not flown' in v, 'vg_fg not flown -> GO FG-OFF ONLY (not flown)', v + '\n' + md)

run, rig = three('cpupass', cpu=dict(eff=0.0, noise=0.03))
v, md, _ = read(run)
check(v.startswith('NOT RESOLVED') and 'vg_cpu PASS' in v, 'vg_cpu no gain (PASS only) -> NOT RESOLVED', v + '\n' + md)

run, rig = three('cpukill', cpu=dict(eff=0.4))
v, md, _ = read(run)
check(v == 'KILL', 'vg_cpu gate slower -> KILL', v + '\n' + md)

run, rig = three('few', cpu=dict(eff=-0.45, n=8), dlss=dict(eff=0.0, noise=0.03, n=8, verdict='GPU', seed=2, engage_at=None))
v, md, _ = read(run)
check(v.startswith('NOT RESOLVED'), '4 pairs per arm -> NOT RESOLVED', v + '\n' + md)

run, rig = three('nodl', dlss=False)
v, md, _ = read(run)
check(v.startswith('NO DATA') and 'vg_dlss' in v, 'vg_dlss not flown -> NO DATA', v + '\n' + md)

run, rig = three('abort')
d = os.path.join(rig, f'vbgate_vg_cpu_{ST}_off')
write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'error': 'watchdog ABORT (INVALID): block 2 ON: no "trees by limit: cost set pinned" line'})
v, md, _ = read(run)
check(v.startswith('INVALID (watchdog'), 'vg_cpu aborted by the watchdog -> INVALID (watchdog ...)', v + '\n' + md)

# ------------------------------------------------------------------------------------------------ --early
E3 = T0 + 20 + 2 * AA + 2 * BS + 3     # in block 3's settle (the watchdog step)
run, rig = new_run('e-ok')
d = make_arm(rig, 'vg_cpu', eff=-0.45, end_at=E3)
code, out = early(d, 'vg_cpu')
check(code == 0 and 'EARLY OK' in out and 'block 2 ON: gate engaged' in out and '2 closed block(s)' in out, 'early vg_cpu: clean -> OK, block 2 engaged', out)
run, rig = new_run('e-late')
d = make_arm(rig, 'vg_cpu', eff=-0.45, end_at=E3, engage_at=None)
code, out = early(d, 'vg_cpu')
check(code == 0 and 'not engaged by the settle end' in out, 'early vg_cpu: gate not engaged is a result, not an abort', out)
run, rig = new_run('e-pin')
d = make_arm(rig, 'vg_cpu', eff=-0.45, end_at=E3, pinned=False)
code, out = early(d, 'vg_cpu')
check(code == 3 and 'cost set pinned' in out, 'early vg_cpu: unpinned cost set -> ABORT', out)
run, rig = new_run('e-conf')
d = make_arm(rig, 'vg_dlss', end_at=E3, confirm=False, verdict='GPU')
code, out = early(d, 'vg_dlss')
check(code == 3 and 'not confirmed' in out, 'early vg_dlss: no "ini reloaded" -> ABORT', out)
run, rig = new_run('e-gpu')
d = make_arm(rig, 'vg_dlss', end_at=E3, verdict='GPU')
code, out = early(d, 'vg_dlss')
check(code == 0, 'early vg_dlss: GPU-bound A/A is no abort (no CPU gate on this arm)', out)
run, rig = new_run('e-cpu')
d = make_arm(rig, 'vg_cpu', end_at=E3, verdict='GPU')
code, out = early(d, 'vg_cpu')
check(code == 3 and 'not CPU-bound' in out, 'early vg_cpu: GPU-bound A/A -> ABORT', out)
run, rig = new_run('e-cap')
d = make_arm(rig, 'vg_cpu', end_at=E3, capped=True)
code, out = early(d, 'vg_cpu')
check(code == 3 and 'capped' in out, 'early vg_cpu: capped A/A -> ABORT', out)
run, rig = new_run('e-fg')
d = make_fg(rig, end_at=T0 + 125)
code, out = early(d, 'vg_fg', min_fps=15)
check(code == 0, 'early vg_fg: gate on, pinned -> OK', out)
run, rig = new_run('e-fgoff')
d = make_fg(rig, on=False, end_at=T0 + 125)
code, out = early(d, 'vg_fg', min_fps=15)
check(code == 3 and 'gate is not on' in out, 'early vg_fg: no "trees by limit: on" line -> ABORT', out)
# amendment 2026-12-14 (Q7): the vb pin hook line at start; a watchdog call at "settle" (before any block mark)
def with_hook(d, text):
    p = os.path.join(d, 'DcsQvCull.log')
    body = open(p, encoding='utf-8').read()
    write(d, 'DcsQvCull.log', f'{ts(T0 - 90)} {text}\n' + body)
    return d
GAP = ('vb pin: CreateBuffer hook in (shared device table), mode 1 (720-byte IMMUTABLE VBs get a fast address); '
       'a mission began before it: the spread keeps its hook this session')
run, rig = new_run('e-hookgap-settle')
d = with_hook(make_arm(rig, 'vg_cpu', end_at=T0 - 20), GAP)
code, out = early(d, 'vg_cpu')
check(code == 3 and 'coverage lost at start' in out, 'early vg_cpu at settle: hook in after the start-up load -> ABORT', out)
run, rig = new_run('e-hookok-settle')
d = with_hook(make_arm(rig, 'vg_cpu', end_at=T0 - 20),
              'vb pin: pinning from now on, mode 1 (hook in since payload start): no billboard-size VB was created before it')
code, out = early(d, 'vg_cpu')
check(code == 0 and 'before the first block' in out, 'early vg_cpu at settle: clean start hook -> OK (start checks only)', out)
run, rig = new_run('e-hookgap-early2')
d = with_hook(make_arm(rig, 'vg_cpu', end_at=T0 - 20),
              'vb pin: pinning from now on, mode 1 (hook in since payload start); billboard-size VB(s) were created before '
              'the bind: the spread keeps its hook this session')
code, out = early(d, 'vg_cpu')
check(code == 3 and 'coverage lost at start' in out, 'early vg_cpu at settle: start hook counted a missed VB -> ABORT', out)
run, rig = new_run('e-hookgap-blocks')
d = with_hook(make_arm(rig, 'vg_cpu', eff=-0.45, end_at=E3), GAP)
code, out = early(d, 'vg_cpu')
check(code == 3 and 'coverage lost at start' in out, 'early vg_cpu at block 3: the start hook gap is reported too', out)
run, rig = new_run('e-other')
d = make_arm(rig, 'vg_cpu', end_at=E3)
code, out = early(d, 'vbpin_p')
check(code == 3 and 'is not an arm of' in out, 'early: arm of another item -> ABORT', out)

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
