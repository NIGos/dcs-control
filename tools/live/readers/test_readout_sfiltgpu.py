"""Synthetic test of readout_sfiltgpu.py (Q43): fake starts in the real line formats (engine perf lines with the verdict
counts and "gpu util=X% (dcs Y%)", "config: ini reloaded ... D3D.SplitFilter a->b, D3D.SplitFilterOps x->y", "split filter:
DCS context ..., table ... hooked; filtered ops 0x...", the SplitFilterVerify suite's counter tables, marks "aa k" /
"block k <arm>", rig tap captures), the verdicts of sgx / sgv / sgf / sgs, the regime gate and the --early watchdog.
No flight, no DCS.
  py -3 -I test_readout_sfiltgpu.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_sfiltgpu as rs   # noqa: E402

DAY = dt.datetime(2026, 12, 12)
ST = '1212-1300'
T0 = 13 * 3600
PAT_V = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
PAT_F = ['off', 'c', 'c', 'f', 'f', 'c', 'c', 'off']
PAT_S = ['c', 's', 's', 'c', 'c', 't', 't', 'c']
BS, AA = 40, 45
fails = passes = 0
EMPTY_LOGS = tempfile.mkdtemp(prefix='sfgpu-dcslogs-')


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


def write(d, rel, data, mode='w'):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, mode, **({} if 'b' in mode else {'encoding': 'utf-8'})) as fh:
        fh.write(data if isinstance(data, (str, bytes)) else json.dumps(data))
    return p


def state_of(w):
    """(SplitFilter, ops) of an arm word; 'on' = F (sgv)."""
    if w == 'off':
        return '0', None
    return '1', rs.MASK['f' if w == 'on' else w]


def make_arm(rig, arm, pat, n, eff=None, gpu_eff=None, noise=0.05, base_ft=25.0, verdict='GPU', seed=1, skip_confirm=(),
             wrong_mask_block=None, end_at=None, latch_at=None, checked=True):
    """One fake start of arm sgv / sgf / sgs. eff / gpu_eff: {arm word: ms added to the frame interval / to DCS GPU busy}."""
    random.seed(seed)
    eff = eff or {}; gpu_eff = gpu_eff or {}
    d = os.path.join(rig, f'{rs.ITEM}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'fly': iso(T0 - 60)})
    sch = [('aa 1', T0 + 20), ('aa 2', T0 + 20 + AA)]
    t = T0 + 20 + 2 * AA
    for i in range(1, n + 1):
        sch.append((f'block {i} {pat[(i - 1) % len(pat)]}', t)); t += BS
    sch.append(('end', t))
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch]
    if end_at is not None:
        marks = [m for m in marks if m[0] <= end_at] + [(end_at, 'early-now')]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    ev = [(T0 - 40, 'rig autostart: flying')]
    if checked:
        ev.append((T0 - 90, 'split filter: 14 call sites and 6 FX call-table entries checked'))
        ev.append((T0 - 60, 'split filter: DCS context 000001D9ED981BA8, table 000001D9ED981BB0 hooked; filtered ops 0x4ff'))
    key, ops = '1', rs.MASK['f']
    k = 0
    cur = 'aa'
    word_at = []
    for lab, s in sch:
        if not lab.startswith('block'):
            continue
        k += 1
        w = lab.split()[-1]
        nk, nops = state_of(w)
        if nops is None:
            nops = ops
        if k == wrong_mask_block:
            nops = 0x400
        parts = []
        if nk != key:
            parts.append(f'D3D.SplitFilter {key}->{nk}')
        if nops != ops:
            parts.append(f'D3D.SplitFilterOps {ops}->{nops}')
        if parts and k not in skip_confirm:
            ev.append((s - 0.3, f'config: ini reloaded at x, keys changed: {", ".join(parts)} ({len(parts)} keys, {len(parts)} engine)'))
        if parts and nk == '1':
            ev.append((s - 0.2, f'split filter: DCS context 000001D9ED981BA8, table 000001D9ED981BB0 hooked; filtered ops 0x{nops:x}'))
        key, ops = nk, nops
        word_at.append((s, w))
    if latch_at is not None:
        ev.append((latch_at, 'split filter: off for this session (verify mismatch or fault)'))

    def word(tt):
        w = 'aa'
        for s, x in word_at:
            if tt >= s:
                w = x
        return w
    t_end = sch[-1][1] if end_at is None else end_at
    tt = T0 - 30.0
    while tt <= t_end + 1:
        w = word(tt)
        ft = base_ft + eff.get(w, 0.0) + random.gauss(0, noise)
        gb = 0.9 * base_ft + gpu_eff.get(w, 0.0) + random.gauss(0, noise)
        dcs = max(1, min(99, round(100 * gb / ft)))
        util = dcs + 6
        fps = 1000.0 / ft
        v = {'GPU': 'verdict=GPU (2 s GPU, 0 CPU, 0 capped, 0 mixed of 2)', 'CPU': 'verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)',
             'mixed': 'verdict=mixed (0 s GPU, 0 CPU, 0 capped, 2 mixed of 2)'}[verdict]
        busy = 80 if verdict == 'GPU' else 97
        ev.append((tt, f'perf: fps={fps:.1f} ft p50/p95={ft:.1f}/{ft + 3:.1f} ms render-thread busy={busy}% gpu util={util}% (dcs {dcs}%) {v} engine=on governor=0 views=4'))
        ev.append((tt + 0.5, f'small exact2: 2.0 s block=0 frames={int(2000 / ft)} rt_us/f={ft * 700:.1f}'))
        tt += 2.0
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    write(d, 'dcs.log', '2026-12-12 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n2026-12-08 12:59:00.000 INFO    DcsQvCull (Main): rig autostart: flying\n'
          '2026-12-12 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        print(f'{DAY + dt.timedelta(seconds=max(s for s, _ in marks) + 27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)
    return d


SUITE = """{t1} -- split-path D3D11 state filter (R15 F5): every skip checked against d3d11 (10 s), then 5 s filtered --
{t1}   split filter (verify): ops {ops}, {fr} frames, live; site calls 120000/frame, skipped 90000/frame (75.0%), foreign calls 300/frame, foreign invalidations 2.0/frame, table rewrites found at a site 1.0/frame (re-hooks 400, implementation switches 0, refused over another hook of ours 0), other context or not live 0/frame, verify mismatches {mism}
{t1}     VS       site calls/frame    9000  skipped  60.0%  foreign calls/frame      0  mismatches 0
{t1}     PS       site calls/frame    9000  skipped  55.0%  foreign calls/frame      0  mismatches 0
{t1}     VS CB    site calls/frame   14000  skipped  91.0%  foreign calls/frame      0  mismatches 0
{t1}     PS CB    site calls/frame   10000  skipped  95.0%  foreign calls/frame      0  mismatches 0
{t1}     raster   site calls/frame   14000  skipped  96.0%  foreign calls/frame      0  mismatches {mism}
{t1}     per site calls/frame: 67ff1=0 68022=0
{t1}     estimate at the offline ns per redundant call: 0.300 ms/frame saved by the skips (filter overhead not included)
{t1}   verify: {vword}
{t2}   split filter (5 s filtered): ops {ops}, 300 frames, live; site calls 120000/frame, skipped 90000/frame (75.0%), foreign calls 300/frame, foreign invalidations 2.0/frame, table rewrites found at a site 1.0/frame (re-hooks 200, implementation switches 0, refused over another hook of ours 0), other context or not live 0/frame, verify mismatches 0
{t2}     VS       site calls/frame    9000  skipped  60.0%  foreign calls/frame      0  mismatches 0
{t2}     VS CB    site calls/frame   14000  skipped  91.0%  foreign calls/frame      0  mismatches 0
{t2}     topo     site calls/frame   14000  skipped  97.0%  foreign calls/frame      0  mismatches 0
{t2}     per site calls/frame: 67ff1=0
{t2}     estimate at the offline ns per redundant call: 0.300 ms/frame saved by the skips (filter overhead not included)
"""


def make_cap(arm, n, tag, imgs, nopix=False):
    d = os.path.join(arm, 'tap', f'cap{n:02d}_{tag}')
    os.makedirs(d, exist_ok=True)
    lines = [json.dumps({'header': {'v': 1}, **({'noPixels': 'session is not D3D12'} if nopix else {})})]
    for i, img in enumerate(imgs):
        views = []
        for v in range(2):
            f = f's{i}_L0_v{v}.rgba'
            if not nopix:
                write(d, f, (img + str(v)).encode() * 16, 'wb')
            views.append({'file': None if nopix else f, 'w': 4, 'h': 4})
        lines.append(json.dumps({'n': i, 'layers': [{'type': 'projection', 'views': views}]}))
    lines.append(json.dumps({'end': 'frames'}))
    write(d, 'capture.jsonl', '\n'.join(lines) + '\n')
    write(d, 'done.txt', 'done\n')


def make_sgx(rig, mism=0, frames=362, imgs=None, latch=None, nopix=False, suite2_latch=False, no_suite=False):
    d = os.path.join(rig, f'{rs.ITEM}_sgx_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'fly': iso(T0 - 60)})
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + f'{iso(T0)}\t0\tverify suite 1\n{iso(T0 + 300)}\t0\tend\n')
    log = [f'{ts(T0 - 90)} split filter: 14 call sites and 6 FX call-table entries checked',
           f'{ts(T0 - 60)} split filter: DCS context 000001D9ED981BA8, table 000001D9ED981BB0 hooked; filtered ops 0x4ff']
    if not no_suite:
        log.append(SUITE.format(t1=ts(T0 + 10), t2=ts(T0 + 15), ops='0x4ff', fr=frames, mism=mism,
                                vword='0 mismatches' if not mism else 'mismatches found -> split filter NOT SAFE, latched off for this session').rstrip('\n'))
        log.append(SUITE.format(t1=ts(T0 + 200), t2=ts(T0 + 205), ops='0x7ff', fr=300, mism=1 if suite2_latch else 0,
                                vword='0 mismatches' if not suite2_latch else 'mismatches found -> split filter NOT SAFE, latched off for this session').rstrip('\n'))
    if latch is not None:
        log.append(f'{ts(latch)} split filter: off for this session (verify mismatch or fault)')
    if suite2_latch:
        log.append(f'{ts(T0 + 201)} split filter: off for this session (verify mismatch or fault)')
    log.sort(key=lambda x: x[:12])
    write(d, 'DcsQvCull.log', '\n'.join(log) + '\n')
    imgs = imgs if imgs is not None else {'img_f_a': ['a', 'b'], 'img_f_b': ['a', 'b'], 'img_c': ['a', 'b'], 'img_f_c': ['b', 'a'], 'img_off': ['x', 'y']}
    for i, (tag, im) in enumerate(imgs.items()):
        make_cap(d, i + 1, tag, im, nopix)
    write(d, 'dcs.log', '2026-12-12 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n2026-12-12 13:00:01.000 INFO    DcsQvCull (Main): rig autostart: flying\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        print(f'{DAY + dt.timedelta(seconds=T0 + 327):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)
    return d


def new_run(tag):
    d = tempfile.mkdtemp(prefix=f'sfgpu-{tag}-')
    os.makedirs(os.path.join(d, 'rig'))
    return d, os.path.join(d, 'rig')


def read(run, extra=()):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rs.main(['--run', run, '--engine-dir', HERE, '--dcs-logs', EMPTY_LOGS] + list(extra))
    j = json.load(open(os.path.join(run, f'readout-{rs.ITEM}.json'), encoding='utf-8'))
    md = open(os.path.join(run, f'readout-{rs.ITEM}.md'), encoding='utf-8').read()
    return j, md


def early(arm, name):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = rs.main(['--early', '--arm', arm, '--item', rs.ITEM, '--arm-name', name, '--engine-dir', HERE])
    return code, buf.getvalue()


def V(j, arm):
    return j['arms'][arm]['verdict']


if __name__ == '__main__':
    # ------------------------------------------------------------------------------------ unit: state machine, model
    rb, rb2, rr, cc = rs.load_engine(HERE)
    t = DAY
    tl = [(t, 'x split filter: DCS context 1, table 2 hooked; filtered ops 0x4ff'),
          (t + dt.timedelta(seconds=10), 'config: ini reloaded at x, keys changed: D3D.SplitFilterOps 1279->1152 (1 keys, 1 engine)'),
          (t + dt.timedelta(seconds=10.1), 'split filter: DCS context 1, table 2 hooked; filtered ops 0x480'),
          (t + dt.timedelta(seconds=20), 'config: ini reloaded at x, keys changed: D3D.SplitFilter 1->0 (1 keys, 1 engine)')]
    st = rs.sf_states(tl)
    check([x for _, x in st] == [('on', 0x4ff), ('pending', 0x480), ('on', 0x480), ('off', None)], 'state machine: on / pending / on new mask / off', str(st))
    check(rs.window_state(tl, t + dt.timedelta(seconds=12), t + dt.timedelta(seconds=18), 0x480)[0], 'window on 0x480')
    check(not rs.window_state(tl, t + dt.timedelta(seconds=12), t + dt.timedelta(seconds=18), 0x4ff)[0], 'window wrong mask is not 0x4ff')
    check(rs.window_state(tl, t + dt.timedelta(seconds=22), t + dt.timedelta(seconds=30), None)[0], 'window off')
    check(not rs.window_state(tl, t + dt.timedelta(seconds=5), t + dt.timedelta(seconds=30), None)[0], 'window with an on part is not OFF')
    miss = rs.confirmed_keys(tl, t + dt.timedelta(seconds=10.3), {'SplitFilterOps': '1152', 'SplitFilter': '1'}, 2, 10)
    check(miss == {'SplitFilter': '1'}, 'confirmation: the unchanged key is reported missing only when asked', str(miss))
    cm = rs.cpu_model({'VS CB': (10000, 91.0, 0, 0), 'blend': (10000, 96.0, 0, 0)})
    check(cm['VS CB'][0] < 0 < cm['blend'][0], 'CPU model: a CB skip saves, a blend skip costs (stock 1.8 ns < filter 2.5 ns)', str(cm))

    # ------------------------------------------------------------------------------------ sgv
    run, rig = new_run('sgvgo')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, gpu_eff={'on': -1.5})
    j, md = read(run)
    check(V(j, 'sgv').startswith('GO (GPU-limited'), 'sgv: 0.4 ms faster, GPU-limited -> GO', V(j, 'sgv') + '\n' + md)
    check('secondary DCS GPU busy ms/frame ON - OFF: mean -1.' in md, 'sgv: GPU busy secondary reported', md)

    run, rig = new_run('sgvpass')
    make_arm(rig, 'sgv', PAT_V, 24, eff={}, noise=0.03)
    j, md = read(run)
    check(V(j, 'sgv').startswith('PASS'), 'sgv: no effect, tight -> PASS', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvkill')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': +0.5})
    j, md = read(run)
    check(V(j, 'sgv').startswith('KILL'), 'sgv: 0.5 ms slower -> KILL', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvnr')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': +0.06}, noise=1.2, seed=7)
    j, md = read(run)
    check(V(j, 'sgv').startswith('NOT RESOLVED (no frame-interval effect'), 'sgv: wide CI, 12 pairs -> NOT RESOLVED (no effect shown)', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvcpu')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, verdict='CPU')
    j, md = read(run)
    check(V(j, 'sgv') == 'INVALID' and 'not GPU-limited (CPU-bound)' in md, 'sgv: CPU-bound A/A -> INVALID (next rung)', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvmixed')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, verdict='mixed')
    j, md = read(run)
    check(V(j, 'sgv') == 'INVALID' and 'not GPU-limited (mixed)' in md, 'sgv: mixed A/A -> INVALID', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvconf')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, skip_confirm=(1,))
    j, md = read(run)
    check(V(j, 'sgv') == 'INVALID' and 'block 1: switch SplitFilter -> 0 not confirmed' in md, 'sgv: block 1 switch 1 -> 0 not confirmed -> INVALID', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvlatch')
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, latch_at=T0 + 20 + 2 * AA + 5 * BS + 20)
    j, md = read(run)
    check(V(j, 'sgv').startswith('KILL'), 'sgv: latch inside the blocks -> KILL', V(j, 'sgv') + '\n' + md)

    run, rig = new_run('sgvfew')
    make_arm(rig, 'sgv', PAT_V, 8, eff={'on': -0.4})
    j, md = read(run)
    check(V(j, 'sgv') == 'NOT RESOLVED (too few pairs)', 'sgv: 4 pairs -> NOT RESOLVED (too few pairs)', V(j, 'sgv') + '\n' + md)
    check(j['verdict'].startswith('stays queued'), 'summary: sgv without a verdict keeps Q43 queued', j['verdict'])

    # ------------------------------------------------------------------------------------ sgf
    run, rig = new_run('sgfcoup')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3, 'c': 0.0, 'f': 0.0}, gpu_eff={'off': +0.8, 'c': 0.0, 'f': 0.0})
    j, md = read(run)
    check(V(j, 'sgf') == 'COUPLINGS' and not j['arms']['sgf']['sgs_owed'], 'sgf: only C-OFF saves GPU -> COUPLINGS, sgs not owed', V(j, 'sgf') + '\n' + md)
    check(j['arms']['sgf']['contrasts']['C-OFF']['n'] == 8 and j['arms']['sgf']['contrasts']['F-C']['n'] == 8, 'sgf: 8 pairs per contrast', json.dumps(j['arms']['sgf']))

    run, rig = new_run('sgfboth')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3, 'f': -0.2}, gpu_eff={'off': +0.8, 'f': -0.6})
    j, md = read(run)
    check(V(j, 'sgf') == 'BOTH' and j['arms']['sgf']['sgs_owed'], 'sgf: both save -> BOTH, sgs owed', V(j, 'sgf') + '\n' + md)
    check('sgs owed' in j['verdict'], 'summary: sgs owed and not flown keeps Q43 queued', j['verdict'])

    run, rig = new_run('sgfstate')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, gpu_eff={'off': +0.8}, wrong_mask_block=4)
    j, md = read(run)
    check(V(j, 'sgf') == 'INVALID' and 'not in its state' in md, 'sgf: a block hooked with the wrong mask -> INVALID', V(j, 'sgf') + '\n' + md)

    run, rig = new_run('sgfconf')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, gpu_eff={'off': +0.8}, skip_confirm=(2,))
    j, md = read(run)
    check(V(j, 'sgf') == 'INVALID' and 'not confirmed' in md, 'sgf: a switch not confirmed -> INVALID', V(j, 'sgf') + '\n' + md)

    run, rig = new_run('sgfcpu')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, gpu_eff={'off': +0.8}, verdict='CPU')
    j, md = read(run)
    check(V(j, 'sgf') == 'INVALID' and 'not GPU-limited' in md, 'sgf: CPU-bound A/A -> INVALID', V(j, 'sgf') + '\n' + md)

    run, rig = new_run('sgffew')
    make_arm(rig, 'sgf', PAT_F, 16, eff={'off': +0.3}, gpu_eff={'off': +0.8})
    j, md = read(run)
    check(V(j, 'sgf') == 'NOT RESOLVED (too few pairs)', 'sgf: 4 pairs per contrast -> NOT RESOLVED', V(j, 'sgf') + '\n' + md)

    # ------------------------------------------------------------------------------------ sgs
    run, rig = new_run('sgs')
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3, 'f': -0.2}, gpu_eff={'off': +0.8, 'f': -0.6})
    make_arm(rig, 'sgs', PAT_S, 32, eff={'s': -0.25, 't': +0.3}, gpu_eff={'s': -0.6}, seed=4)
    j, md = read(run)
    check('S-C (shaders + constant buffers): KEEP' in V(j, 'sgs') and 'T-C (samplers + input layout): CANDIDATE TO DROP' in V(j, 'sgs'),
          'sgs: S saves GPU -> KEEP; T slower with GPU n.s. -> CANDIDATE TO DROP', V(j, 'sgs') + '\n' + md)
    check('additivity (REPORT, across starts)' in md, 'sgs: additivity reported against sgf F-C', md)

    # ------------------------------------------------------------------------------------ sgx
    run, rig = new_run('sgxexact')
    make_sgx(rig)
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx') == 'EXACT (verify + GPU images)', 'sgx: 0 mismatches, images F = C = F -> EXACT (verify + GPU images)', V(j, 'sgx') + '\n' + md)
    check('| VS CB | 14000 | 91.0 |' in md and 'img_off vs F (REPORT, couplings included): differ' in md, 'sgx: counter table and OFF report', md)

    run, rig = new_run('sgxjitter')
    make_sgx(rig, imgs={'img_f_a': ['a', 'b'], 'img_f_b': ['c', 'd'], 'img_c': ['a', 'b'], 'img_f_c': ['a', 'b']})
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx').startswith('EXACT (verify only; GPU image check NOT RESOLVED (instrument: paused frames not reproducible'),
          'sgx: A/A images differ -> EXACT (verify only), images NOT RESOLVED', V(j, 'sgx') + '\n' + md)

    run, rig = new_run('sgxdiff')
    make_sgx(rig, imgs={'img_f_a': ['a', 'b'], 'img_f_b': ['a', 'b'], 'img_c': ['p', 'q'], 'img_f_c': ['a', 'b']})
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx') == 'FAIL', 'sgx: deterministic A/A, C differs, F reproduces -> FAIL (images differ)', V(j, 'sgx') + '\n' + md)

    for cut in ('steps.log', 'dcs.log'):      # 2026-12-14: an EXACT needs the exit and the flying line
        run, rig = new_run('sgx' + cut[:3])
        d = make_sgx(rig)
        os.remove(os.path.join(rig if cut == 'steps.log' else d, cut))
        j, md = read(run, ['--arm', 'sgx'])
        check(V(j, 'sgx').startswith('NOT RESOLVED (start not proven'), f'sgx: no {cut} -> NOT RESOLVED', V(j, 'sgx') + '\n' + md)

    run, rig = new_run('sgxmism')
    make_sgx(rig, mism=3, latch=T0 + 11)
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx') == 'FAIL' and 'V1 FAIL: 3 verify mismatches' in md, 'sgx: verify mismatches -> FAIL', V(j, 'sgx') + '\n' + md)

    run, rig = new_run('sgxs2')
    make_sgx(rig, suite2_latch=True)
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx') == 'EXACT (verify + GPU images)' and 'verify at ops 0x7ff (REPORT): 300 frames, mismatches 1' in md,
          'sgx: a blend / depth mismatch in suite 2 is REPORT, not a FAIL of the shipped mask', V(j, 'sgx') + '\n' + md)

    run, rig = new_run('sgxnopix')
    make_sgx(rig, nopix=True)
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx').startswith('EXACT (verify only; GPU image check NOT RESOLVED (instrument:') and 'noPixels' in md,
          'sgx: no pixels (D3D11 session) -> images NOT RESOLVED (instrument)', V(j, 'sgx') + '\n' + md)

    run, rig = new_run('sgxnosuite')
    make_sgx(rig, no_suite=True)
    j, md = read(run, ['--arm', 'sgx'])
    check(V(j, 'sgx') == 'NO DATA', 'sgx: no verify line -> NO DATA', V(j, 'sgx') + '\n' + md)

    # ------------------------------------------------------------------------------------ all four: Q43 closes
    run, rig = new_run('all')
    make_sgx(rig)
    make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, gpu_eff={'on': -1.5})
    make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, gpu_eff={'off': +0.8}, seed=3)
    j, md = read(run)
    check(j['verdict'].startswith('closes:'), 'summary: sgx EXACT, sgv GO, sgf COUPLINGS (sgs not owed) -> Q43 closes', j['verdict'] + '\n' + md)

    # ------------------------------------------------------------------------------------ --early
    run, rig = new_run('earlyv')
    d = make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(d, 'sgv')
    check(code == 0 and 'EARLY OK' in out, 'early sgv: GPU-limited, 4 closed blocks -> OK', out)
    run, rig = new_run('earlyvcpu')
    d = make_arm(rig, 'sgv', PAT_V, 24, eff={'on': -0.4}, verdict='CPU', end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(d, 'sgv')
    check(code == 3 and 'not GPU-limited' in out, 'early sgv: CPU-bound A/A -> ABORT (next rung)', out)
    run, rig = new_run('earlyf')
    d = make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(d, 'sgf')
    check(code == 0 and 'EARLY OK' in out, 'early sgf: 4 closed blocks, switches and states -> OK', out)
    run, rig = new_run('earlyfbad')
    d = make_arm(rig, 'sgf', PAT_F, 32, eff={'off': +0.3}, skip_confirm=(2,), end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(d, 'sgf')
    check(code == 3 and 'not confirmed' in out, 'early sgf: a switch not confirmed -> ABORT', out)
    run, rig = new_run('earlynochk')
    d = make_arm(rig, 'sgf', PAT_F, 32, checked=False, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(d, 'sgf')
    check(code == 3 and 'refused' in out, 'early: no "checked" line -> ABORT', out)

    print(f'\n{passes} passed, {fails} failed')
    sys.exit(1 if fails else 0)
