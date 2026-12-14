"""Synthetic test of readout_rtfi.py (Q11) and readout_pboost.py (Q12): fake heavy ABBA starts in the real line formats
(engine perf / small exact2, "config: ini reloaded", "rt lean: RtLeanOff=N (...)", the G-buffer recorder's 10 s "cockpit
items" line, the worker's "stats: ... boost=on|off" line, marks "aa k" / "block k off|on"), the final verdicts and the --early
watchdog. No flight, no DCS.
  py -3 -I test_readout_rtfi.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_rtfi as rq     # noqa: E402
import readout_pboost as rp   # noqa: E402
import readout_fastrej as rf_  # noqa: E402

DAY = dt.datetime(2026, 12, 12)
ST = '1212-1300'
T0 = 13 * 3600
PAT = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
BS, AA = 40, 45
fails = passes = 0
EMPTY_LOGS = tempfile.mkdtemp(prefix='rtfi-dcslogs-')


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


def make_arm(rig, scen, arm, kind, n=24, eff=0.0, noise=0.05, base_ft=17.0, verdict='CPU', seed=1, ck_lines=True,
             ck_confirm_skip=(), rtl_stuck=False, boost_layout_bad=False, end_at=None, fr_parked=1800.0, fr_spread=8):
    """One fake start. kind: 'rtl' (RtLeanOff mask of rq.MASKS / set), 'b3' (cockpit key only), 'set' (both), 'pb' (boost), 'fr' (fast reject)."""
    random.seed(seed)
    d = os.path.join(rig, f'{scen}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(T0 - 100), 'fly': iso(T0 - 60)})
    sch = schedule(n)
    marks = [(T0 - 30, 'settle')] + [(s, lab) for lab, s in sch]
    if end_at is not None:
        marks = [m for m in marks if m[0] <= end_at] + [(end_at, 'early-now')]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    ev = [(T0 - 40, 'rig autostart: flying')]
    rtl = kind in ('rtl', 'set')
    ck = kind in ('b3', 'set')
    mask = rq.rtl_mask(arm) if rtl else 0
    off_v, on_v = rq.SHIPPED | mask, rq.SHIPPED
    if rtl:
        ev.append((T0 - 70, f'rt lean: RtLeanOff={off_v} (ownship scan prefetch off, ...)'))
    if ck:     # loaded with 1, switched to 0 during the settle
        ev.append((T0 + 5, 'config: ini reloaded at x, keys changed: Model.GBufferRecorderCockpit 1->0 (1 keys, 1 engine)'))
    if kind == 'pb' and boost_layout_bad:
        ev.append((T0 - 50, 'partition boost: unexpected scene layout (value 0); disabled'))
    state = [(T0 - 200, 'on' if ck else 'off'), (T0 + 5, 'off')]     # the cockpit state over time (b3 / set)
    prev = 'off'
    k = 0
    for lab, s in sch:
        if not lab.startswith('block'):
            continue
        k += 1
        w = lab.split()[-1]
        if w != prev:
            sw = s - 0.3
            on = w == 'on'
            if rtl:
                a_, b_ = (off_v, on_v) if on else (on_v, off_v)
                ev.append((sw + 0.1, f'config: ini reloaded at x, keys changed: D3D.RtLeanOff {a_}->{b_} (1 keys, 0 engine)'))
                if not rtl_stuck:
                    ev.append((sw + 0.4, f'rt lean: RtLeanOff={b_} (ownship scan prefetch ..., prefilter size cache ...)'))
            if ck and k not in ck_confirm_skip:
                ev.append((sw + 0.15, f'config: ini reloaded at x, keys changed: Model.GBufferRecorderCockpit {"0->1" if on else "1->0"} (1 keys, 1 engine)'))
            if ck:
                state.append((sw, w))
            if kind == 'pb':
                ev.append((sw + 0.1, f'config: ini reloaded at x, keys changed: Scene.PartitionBoost {"0->1" if on else "1->0"} (1 keys, 1 engine)'))
                state.append((sw, w))
            if kind == 'fr':
                ev.append((sw + 0.1, f'config: ini reloaded at x, keys changed: D3D.BillboardFastReject {"0->1" if on else "1->0"} (1 keys, 1 engine)'))
                if not on:     # the ON state's partial window closes just after the mark of the OFF block
                    ev.append((sw + 0.6, f'vb spread fast reject: block=0 [D3D] BillboardFastReject=1 | passes parking 8.00/f | negative checks in the hook 5.0/f (of which in parking passes 5.0/f) | verdicts outside it computed 90.0/f, cached 1700.0/f | entry parked {fr_parked:.1f}/f, hook back 30.0/f'))
                state.append((sw, w))
        prev = w

    def st_at(t):
        x = 'off'
        for tt, w in state:
            if t >= tt:
                x = w
        return x

    def word(t):
        w = 'off'
        for lab, s in sch:
            if t >= s and lab.startswith('block'):
                w = lab.split()[-1]
        return w
    t_end = sch[-1][1] if end_at is None else end_at
    t = T0 - 30.0
    while t <= t_end + 1:
        on = word(t) == 'on' and t >= T0 + 20 + 2 * AA
        ft = base_ft + (eff if on else 0.0) + random.gauss(0, noise)
        fps = 1000.0 / ft
        cap_txt = 'verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)' if verdict == 'CPU' else 'verdict=GPU (2 s GPU, 0 CPU, 0 capped, 0 mixed of 2)'
        ev.append((t, f'perf: fps={fps:.1f} ft p50/p95={ft:.1f}/{ft + 3:.1f} ms render-thread busy=97% gpu util=70% (dcs 64%) {cap_txt} engine=on governor=0 views=4'))
        ev.append((t + 0.5, f'small exact2: 2.0 s block=0 frames={int(2000 / ft)} rt_us/f={ft * 900:.1f}'))
        if kind == 'fr' and int(t) % 6 == 0:
            w_on = st_at(t - 5) == 'on' and st_at(t) == 'on'
            if w_on or (st_at(t - 5) == 'off' and st_at(t) == 'off'):
                sp = fr_spread if w_on else 8
                ev.append((t + 0.9, f'vb spread: 5.0 s block=0 stride=256 passes=0x5 timing=0 | frames=250 | draws seen=17000 (68.0/f) spread={sp * 250} stock=0 near-miss=0 | x | pack K=16 packed=15000 (60.0/f, 88 % of seen) stock: vs=0'))
                if w_on:
                    ev.append((t + 0.91, f'vb spread fast reject: block=0 [D3D] BillboardFastReject=1 | passes parking 8.00/f | negative checks in the hook 5.0/f (of which in parking passes 5.0/f) | verdicts outside it computed 90.0/f, cached 1700.0/f | entry parked {fr_parked:.1f}/f, hook back 30.0/f'))
        if int(t) % 10 == 0:
            if ck and ck_lines and st_at(t - 10) == 'on' and st_at(t) == 'on':
                ev.append((t + 0.7, '  gbuffer recorder 10 s cockpit items: 140/frame, 9/frame residual for their shader; shaders made DCS\'s by ...'))
            if kind == 'pb':
                b = 'on' if st_at(t) == 'on' and not boost_layout_bad else 'off'
                ev.append((t + 0.8, f'stats: ON boost={b} cull=on engine=on slabs=on texdedupe=on timer=cache refresh/s=90 keep=0.50'))
        t += 2.0
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))
    write(d, 'dcs.log', '2026-12-12 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n'
          '2026-12-12 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        print(f'{DAY + dt.timedelta(seconds=max(s for s, _ in marks) + 27):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally', file=fh)
    return d


def new_run(tag):
    d = tempfile.mkdtemp(prefix=f'rtfi-{tag}-')
    os.makedirs(os.path.join(d, 'rig'))
    return d, os.path.join(d, 'rig')


def read(mod, run, extra=()):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        mod.main(['--run', run, '--engine-dir', HERE, '--dcs-logs', EMPTY_LOGS] + list(extra))
    item = mod.ITEM
    j = json.load(open(os.path.join(run, f'readout-{item}.json'), encoding='utf-8'))
    md = open(os.path.join(run, f'readout-{item}.md'), encoding='utf-8').read()
    return j, md


def early(mod, arm, name):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        code = mod.main(['--early', '--arm', arm, '--item', mod.ITEM, '--arm-name', name, '--engine-dir', HERE])
    return code, buf.getvalue()


if __name__ == '__main__':
    # ------------------------------------------------------------------------------------ Q11 stage 1 (set)
    run, rig = new_run('setgo')
    make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3)
    j, md = read(rq, run)
    check(j['verdict'] == 'GO (set)', 'set: 0.3 ms faster -> GO (set)', j['verdict'] + '\n' + md)
    check('C1: every cockpit-key switch confirmed' in md, 'set: C1 reported', md)

    run, rig = new_run('setpass')
    make_arm(rig, 'rtfi', 'set', 'set', eff=0.0, noise=0.03)
    j, md = read(rq, run)
    check(j['verdict'].startswith('PASS (set'), 'set: no effect, tight -> PASS (set, non-inferior)', j['verdict'] + '\n' + md)

    run, rig = new_run('setkill')
    make_arm(rig, 'rtfi', 'set', 'set', eff=+0.5)
    j, md = read(rq, run)
    check(j['verdict'].startswith('KILL (set): stage 2 owed'), 'set: 0.5 ms slower -> KILL, stage 2 owed', j['verdict'] + '\n' + md)

    run, rig = new_run('setnr')
    make_arm(rig, 'rtfi', 'set', 'set', eff=+0.06, noise=1.2, seed=7)
    j, md = read(rq, run)
    check(j['verdict'].startswith('NOT RESOLVED (set: no frame-interval effect'), 'set: wide CI, 12 pairs -> NOT RESOLVED (closes)', j['verdict'] + '\n' + md)

    run, rig = new_run('setnock')
    make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, ck_lines=False)
    j, md = read(rq, run)
    check(j['verdict'] == 'INVALID' and 'ON not engaged' in md, 'set: no cockpit items in ON -> INVALID (C2)', j['verdict'] + '\n' + md)

    run, rig = new_run('setconf')
    make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, ck_confirm_skip=(5,))
    j, md = read(rq, run)
    check(j['verdict'] == 'INVALID' and 'GBufferRecorderCockpit -> ' in md, 'set: a cockpit switch not confirmed -> INVALID (C1)', j['verdict'] + '\n' + md)

    run, rig = new_run('setstuck')
    make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, rtl_stuck=True)
    j, md = read(rq, run)
    check(j['verdict'] == 'INVALID' and 'ON not engaged' in md, 'set: "rt lean:" never changes -> INVALID', j['verdict'] + '\n' + md)

    run, rig = new_run('setgpu')
    make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, verdict='GPU')
    j, md = read(rq, run)
    check(j['verdict'] == 'INVALID' and 'not CPU-bound' in md, 'set: GPU-bound A/A -> INVALID', j['verdict'] + '\n' + md)

    run, rig = new_run('setfew')
    make_arm(rig, 'rtfi', 'set', 'set', n=8, eff=-0.3)
    j, md = read(rq, run)
    check(j['verdict'] == 'NOT RESOLVED (too few pairs)', 'set: 4 pairs -> NOT RESOLVED (too few pairs), stays queued', j['verdict'] + '\n' + md)

    # ------------------------------------------------------------------------------------ Q11 stage 2 (lever arms)
    run, rig = new_run('stage2')
    make_arm(rig, 'rtfi', 'memo', 'rtl', eff=-0.25, seed=2)
    make_arm(rig, 'rtfi', 'b3', 'b3', eff=+0.5, seed=3)
    j, md = read(rq, run)
    check(j['arms']['memo']['verdict'] == 'GO' and j['arms']['b3']['verdict'].startswith('KILL'),
          'stage 2: memo GO, b3 KILL, read separately', json.dumps(j) + '\n' + md)
    j, md = read(rq, run, ['--arm', 'memo'])
    check(list(j['arms']) == ['memo'], 'stage 2: --arm memo reads that arm only', json.dumps(j))

    # ------------------------------------------------------------------------------------ Q11 --early
    run, rig = new_run('early')
    d = make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(rq, d, 'set')
    check(code == 0 and 'EARLY OK' in out, 'early set: 4 closed blocks, all confirmed -> OK', out)
    run, rig = new_run('earlybad')
    d = make_arm(rig, 'rtfi', 'set', 'set', eff=-0.3, ck_confirm_skip=(2,), end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(rq, d, 'set')
    check(code == 3 and 'GBufferRecorderCockpit' in out, 'early set: cockpit switch not confirmed -> ABORT', out)

    # ------------------------------------------------------------------------------------ Q12
    run, rig = new_run('pbgo')
    make_arm(rig, 'pboost', 'pb', 'pb', eff=-0.3)
    j, md = read(rp, run)
    check(j['verdict'] == 'GO', 'pboost: 0.3 ms faster -> GO', j['verdict'] + '\n' + md)

    run, rig = new_run('pbpass')
    make_arm(rig, 'pboost', 'pb', 'pb', eff=0.0, noise=0.03)
    j, md = read(rp, run)
    check(j['verdict'].startswith('PASS'), 'pboost: no effect, tight -> PASS', j['verdict'] + '\n' + md)

    run, rig = new_run('pbkill')
    make_arm(rig, 'pboost', 'pb', 'pb', eff=+0.5)
    j, md = read(rp, run)
    check(j['verdict'].startswith('KILL') and 'default off' in j['verdict'], 'pboost: 0.5 ms slower -> KILL (propose off)', j['verdict'] + '\n' + md)

    run, rig = new_run('pbnr')
    make_arm(rig, 'pboost', 'pb', 'pb', eff=+0.06, noise=1.2, seed=7)
    j, md = read(rp, run)
    check(j['verdict'].startswith('NOT RESOLVED (no frame-interval effect'), 'pboost: wide CI, 12 pairs -> NOT RESOLVED (closes)', j['verdict'] + '\n' + md)

    run, rig = new_run('pblayout')
    make_arm(rig, 'pboost', 'pb', 'pb', eff=-0.3, boost_layout_bad=True)
    j, md = read(rp, run)
    check(j['verdict'] == 'INVALID' and 'unexpected scene layout' in md, 'pboost: layout refusal -> INVALID, reported', j['verdict'] + '\n' + md)

    run, rig = new_run('pbearly')
    d = make_arm(rig, 'pboost', 'pb', 'pb', eff=-0.3, boost_layout_bad=True, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(rp, d, 'pb')
    check(code == 3 and 'scene layout' in out, 'pboost early: layout refusal -> ABORT', out)

    # ------------------------------------------------------------------------------------ BillboardFastReject
    for tag, kw, want, what in (
            ('frgo', dict(eff=-0.3), 'GO', '0.3 ms faster -> GO'),
            ('frpass', dict(eff=0.0, noise=0.03), 'PASS', 'no effect, tight -> PASS'),
            ('frkill', dict(eff=+0.5), 'KILL', '0.5 ms slower -> KILL'),
            ('frnoeng', dict(eff=-0.3, fr_parked=0.0), 'INVALID', 'nothing parked in ON -> INVALID'),
            ('frexact', dict(eff=-0.3, fr_spread=7), 'NO-GO (visible loss', 'one spread draw per frame fewer -> NO-GO')):
        run, rig = new_run(tag)
        make_arm(rig, 'fastrej', 'fr', 'fr', **kw)
        j, md = read(rf_, run)
        check(j['verdict'].startswith(want), 'fastrej: ' + what, j['verdict'] + '\n' + md)
    run, rig = new_run('frearly')
    d = make_arm(rig, 'fastrej', 'fr', 'fr', eff=-0.3, end_at=T0 + 20 + 2 * AA + 4 * BS + 5)
    code, out = early(rf_, d, 'fr')
    check(code == 0 and 'EARLY OK' in out, 'fastrej early: 4 closed blocks -> OK', out)

    print(f'\n{passes} passed, {fails} failed')
    sys.exit(1 if fails else 0)
