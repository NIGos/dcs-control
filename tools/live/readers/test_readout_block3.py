"""Synthetic test of readout_block3.py's verdicts (no flight needed): fake arm folders in the real line formats (as
test_readout_block2.py: payload, OFXR, Cheeky, dcs.log, the rig's steps.log / run.json / tap\\capNN_<tag>). ab_verdict.py
of --repo runs for real.
  py -3 -I test_readout_block3.py [--repo <checkout with tools\\abtest\\ab_verdict.py>]"""
import datetime as dt, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[sys.argv.index('--repo') + 1] if '--repo' in sys.argv else r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ'
DAY = dt.datetime(2026, 12, 8)
T = 13 * 3600
ST = '1208-1300'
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
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def write(d, rel, text):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(text if isinstance(text, str) else json.dumps(text))
    return p


def arm_dir(rig, scen, arm, fly=None, **rj):
    d = os.path.join(rig, f'{scen}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    j = {'run': os.path.basename(d)}
    if fly is not None:
        j['fly'] = iso(fly); j['started'] = iso(fly - 100)
    j.update(rj)
    write(d, 'run.json', j)
    return d


def fgtsv(d, t0, t1, proc, dcs=False, step=2, off=()):
    """The rig's foreground sampler (process names; titles never read). off: [(s, e)] where proc is in front instead of DCS
    (dcs=True otherwise)."""
    rows = []
    for t in range(int(t0), int(t1), step):
        o = any(a <= t <= b for a, b in off)
        pr, fd = (proc, False) if (o or not dcs) else ('DCS', True)
        rows.append(f'{iso(t)}\t{pr}\tx\t{fd}\t{pr}\tFalse\n')
    write(d, 'foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n' + ''.join(rows))


def steps_user(rig, arm_name, times):
    """The runner's "user was active" notes in the rig's steps.log (last input = note time - 5 s)."""
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        for t in times:
            fh.write(f'{(DAY + dt.timedelta(seconds=t + 5)):%Y-%m-%d %H:%M:%S} {arm_name} note: the user was active 5 s ago (the arm goes on)\n')


def qv(d, events):
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {txt}\n' for s, txt in sorted(events, key=lambda x: x[0])))


def mk(d, pairs):
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(pairs)))


def ofxr(d, t0, recs):
    name = f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=t0)):%Y%m%d-%H%M%S}-pid1.log'
    write(d, name, ''.join(f'seq={i + 1} ms={s * 1000:.1f} tid=1 phase=I op={op} result={r} dur_us=0 a={a} b={b} c={c}\n'
                           for i, (s, op, r, a, b, c) in enumerate(sorted(recs, key=lambda x: x[0]))))


def se(s, rt_us):
    return (s, f'small exact2: 2.00 s blocks=1 frames=90 rt_us/f={rt_us:.1f}')


def perf(s, fps=45.0, p95=25.0):
    return (s, f'perf: fps={fps:.1f} ft p50/p95=22.0/{p95:.1f} ms render-thread busy=60% gpu util=90% (dcs 88%) governor=0')


def reload(s, changes):
    return (s, 'config: ini reloaded at ' + ts(s)[:8] + ', keys changed: ' + ', '.join(f'{k} {a}->{b}' for k, a, b in changes)
            + f' ({len(changes)} keys, {len(changes)} engine)')


def vbline(s, block, gb_per, casc_ms, flat_per, partial=False):
    return (s, f'vb spread: 5.0 s{" (partial: setting changed)" if partial else ""} block={block} stride=256 passes=0x5 timing=1 | frames=225 | '
               f'draws seen=1000 (4.4/f) spread=900 stock=100 near-miss=0 | source VBs=10 (non-immutable 0) copies=10 recopies=0 failures=0 '
               f'capped=0 | verify ok=1 fail=0 pending=0 | gpu frames=220 dropped=0 disjoint=0 gbuffer_ms={4 * gb_per:.4f} (4.00 passes/f) '
               f'billboard_ms=0.5000 (100.0 draws/f) cascade_ms={casc_ms:.4f} (3.00 passes/f) | passes armed=10 refused=0, arms lost=0 | '
               f'indirect=0 (0.0/f) rearm points full=0 partial=0 rearms=0 held=0 | flat time-passes=0x2 passes=225 (1.00/f) draws seen=10 '
               f'(0.0/f) spread=10 stock=0 indirect=0 (0.0/f) flat_ms={flat_per:.4f} (1.00 passes/f) flat_billboard_ms=0.1000 (10.0 draws/f)')


def blocks(t0, words, sec, group, key, values, ev, mk_pairs, rt_of=None, vb_of=None, start_block=1, jit=0.0, vbkey=False):
    prev = None
    for i, w in enumerate(words):
        s = t0 + sec * i; k = start_block + i
        mk_pairs.append((s, f'block {k} {group} {w}'))
        ch = []
        if values[w] != prev and prev is not None:
            ch.append((key, prev, values[w]))
        if vbkey:
            ch.append(('D3D.BillboardVbSpreadBlock', str(k - 1), str(k)))
        if ch:
            ev.append(reload(s + 0.4, ch))
        if vbkey:
            ev.append(vbline(s + 0.4, k - 1, 1.0, 1.0, 1.0, partial=True))
        prev = values[w]
        if rt_of:
            for j in range(int(sec // 2)):
                ev.append(se(s + 2 * (j + 1), rt_of[w] + (jit if j % 2 else -jit)))
        if vb_of:
            for j in range(int(sec // 5)):
                ev.append(vbline(s + 0.4 + 5 * (j + 1), k, *vb_of[w]))
    return t0 + sec * len(words)


ITEMS = [('vbpin', ['vbpin_c', 'vbpin_b'], False), ('a2slots', ['a2_a1', 'a2_b1', 'a2_c1', 'a2_c2', 'a2_b2', 'a2_a2'], False),
         ('a1worker', ['a1_on3', 'a1_off3'], False), ('a1live', ['a1live'], False), ('emptyskip2', ['emptyskip2'], True),
         ('fardepth', ['fardepth'], False), ('trim2', ['trim2_ctl', 'trim2_on'], False), ('exitcheck', ['exit_1', 'exit_2', 'exit_3'], False)]
JUDDER_STUB = "import json, sys\njson.dump({'table': {'today': {'step_sd': 3.0}}}, open(sys.argv[1], 'w'))\n"



def plan(path):
    with open(path, 'w', encoding='utf-8') as fh:
        json.dump({'blocks': {'block3': {'items': [{'name': n, 'optional': o, 'arms': [{'name': a} for a in arms]} for n, arms, o in ITEMS]}}}, fh)


# ---------------------------------------------------------------------------------------------------- fixtures
def vbpin(rig, gain=0.5, **rj):
    """S2 only matters for the verdict (S1 adds notes): 16 RT blocks b / cp."""
    d = arm_dir(rig, 'vbpin', 'vbpin_b', **rj); t0 = T + 100
    ev = [(t0 + 1, 'vb pin: CreateBuffer hook in (shared device table), mode 1 (720-byte IMMUTABLE VBs get a fast address)'),
          (t0 + 3, 'vb pin: load total: 5000 billboard-size VBs (720 B IMMUTABLE), 5000 pinned to a fast address, 0 fallback (no fast address 0, budget 0, probe failed 0, create failed 0); in flight 0'),
          (t0 + 4, 'vb pin: spread per-draw hook out: every billboard VB is pinned (DCS\'s binding, fast address)')]
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    words = ['b', 'cp', 'cp', 'b'] * 4
    t = t0 + 30
    for i, w in enumerate(words):
        if i and w != words[i - 1]:
            ev.append((t + 45 * i + 0.6, 'vb pin: spread per-draw hook ' + ('out: every billboard VB is pinned' if w == 'b' else 'back in: not every billboard VB is pinned')))
    t = blocks(t, words, 45, 'vbrt', 'D3D.BillboardPack', {'b': '0', 'cp': '272'}, ev, m, rt_of={'b': 9000 - 1000 * gain, 'cp': 9000}, jit=5)
    t = blocks(t, ['b', 'cp', 'cp', 'b', 'b', 'cp'], 30, 'vbgpu', 'D3D.BillboardPack', {'b': '0', 'cp': '272'}, ev, m,
               vb_of={'b': (1.01, 1.2, 0.81), 'cp': (1.0, 1.2, 0.8)}, start_block=17, vbkey=True)
    m.append((t, 'end')); qv(d, ev); mk(d, m)


def es2(rig, covered=1):
    d = arm_dir(rig, 'emptyskip2', 'emptyskip2'); t0 = T + 2000
    ev = []
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    words = ['off', 'on', 'on', 'off'] * 3
    t = blocks(t0 + 30, words, 45, 'es2rt', 'RtMeasure.EmptySkip2', {'off': '0', 'on': '1'}, ev, m, rt_of={'off': 9000, 'on': 8600}, jit=20)
    ev += [(t0 + 75.5, 'empty skip2: on (cascades c0-c2, region 0.5 m / 1 deg, every skipped draw read back)'),
           (t0 + 75.6, 'empty skip2: vt[8] +0x100..+0x200, vt[6] +0x300..+0x400 (MetaMaterial_Instancer2 vtable +0x14f4f8)')]
    for i, w in enumerate(words):
        if w == 'on':
            for j in range(9):
                s = t0 + 30 + 45 * i + 5 * (j + 1) + 0.2
                ev.append((s, 'empty skip2: callers vf8=100 vf6=10 other=0; skipped=200 (outside vt[8] 0) noArgsBuffer=0; copies=200 bytes=4000; managers=3'))
                ev.append((s, f'empty skip2 watch: live=1 covered={covered} epoch=3 gaps=0 (last: none) repairs=0'))
    t = blocks(t, ['off', 'on', 'on', 'off', 'off', 'on', 'on', 'off'], 30, 'es2gpu', 'RtMeasure.EmptySkip2', {'off': '0', 'on': '1'}, ev, m,
               vb_of={'off': (1.0, 1.20, 0.8), 'on': (1.0, 1.21, 0.8)}, start_block=13, vbkey=True)
    m += [(t, 'shots'), (t + 30, 'reload es2 on'), (t + 70, 'leg 2 FLY (es2 on)'), (t + 85, 'leg2 es2 on'), (t + 135, 'end')]
    qv(d, ev); mk(d, m)


def a2(rig, rt_b=(0.1, 0.1), a3=True, rep=30, b_sd1=3.0, c_sd1=3.6, fg=None):
    """Six starts A1 B1 C1 C2 B2 A2 (each 6 x 50 s windows, "win k a2 <a|b|c>"). B's render thread over A by rt_b[0] in
    B1, rt_b[1] in B2. Real-frame judder sd (41 a=1): A 3.0, B b_sd1, C c_sd1 ms. fg: {start: process} in front."""
    starts = [('a2_a1', 'a', None), ('a2_b1', 'b', 0), ('a2_c1', 'c', None), ('a2_c2', 'c', None), ('a2_b2', 'b', 1), ('a2_a2', 'a', None)]
    for i, (n, w, pair) in enumerate(starts):
        d = arm_dir(rig, 'a2slots', n, visibRange='medium', visibRangeFrom='pilot profile', keepDcsFront=False); t0 = T + 4000 + 700 * i
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 50 * k, f'win {k + 1} a2 {w}') for k in range(6)] + [(t0 + 330, 'end')]
        rt = 24000 + (1000 * rt_b[pair] if pair is not None else 0)
        ev = [perf(t0 + 30 + 2 * k, 45.0) for k in range(150)] + [se(t0 + 30 + 2 * k, rt + (10 if k % 2 else -10)) for k in range(150)]
        conf = {'a': (40, 41), 'b': (40, 41, 42), 'c': (41,)}[w]
        recs = [(1.0, 'adaptive_switch', r, 0, 0, 0) for r in conf]
        sd1 = {'a': 3.0, 'b': b_sd1, 'c': c_sd1}[w]
        for k in range(30, 330):
            r_ = (rep // 6 if k % 50 == 10 else 0)
            recs.append((k + 0.5, 'submission_timing', 1, 45 | (45 << 16) | (r_ << 48), (rep // 6 if k % 50 == 11 else 0), 0))
            recs.append((k + 0.6, 'adaptive_switch', 41, 1, 45, int(sd1 * 1000)))
            recs.append((k + 0.65, 'adaptive_throughput', 6, (20 << 16) | (25 << 32), 0, 0))
            if w == 'b' and a3:
                recs.append((k + 0.8, 'adaptive_switch', 41, 3, 90, 2500))
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
        if fg:
            fgtsv(d, t0, t0 + 330, fg.get(n, 'msedge'))


def a1_arms(rig, names, gain=0.3, odd=None, watchdog=None, t_base=T + 8000, create_wait=None, off_stall=False, fg=None):
    """Cross-start A1 arms (5 + 2 windows, a restart); window 1 is 3 ms slower in every start (warm-up)."""
    allck = []
    for i, n in enumerate(names):
        on = '_on' in n; w = 'on' if on else 'off'
        d = arm_dir(rig, 'a1worker', n, fly=t_base + 1000 * i + 5); t0 = t_base + 1000 * i
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 40 * k, f'win {k + 1} a1 {w}') for k in range(5)] + [(t0 + 230, f'reload a1 {w}'),
             (t0 + 290, f'leg 2 FLY (a1 {w})')] + [(t0 + 300 + 40 * k, f'win {k + 6} a1 {w}') for k in range(2)] + [(t0 + 380, 'end')]
        rt = 9000 - (1000 * (2.0 if n == odd else gain) if on else 0)
        ev = [se(t0 + 30 + 2 * k, rt + (3000 if k < 20 else 0) + (15 if k % 2 else -15)) for k in range(176)] + [perf(t0 + 30 + 2 * k) for k in range(176)]
        recs = [(k + 0.5, 'adaptive_throughput', 1, 20000, 20000, 0) for k in range(30, 380)]
        napp = 22 if n == odd else 20
        recs += [(k + j / napp, 'app_begin_frame', 0, 0, 0, 0) for k in range(30, 380) for j in range(napp)]
        recs += [(k + j / 30, 'presenter_submission', 0, 0, 0, 0) for k in range(30, 380) for j in range(30)]
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
        if fg:
            fgtsv(d, t0, t0 + 380, fg.get(n, 'msedge'))
        write(d, 'cheeky-ini-flown.ini', f'[CheekyFoveatedDLSS]\nDcsTransportWorker={1 if on else 0}\n')
        ck = [f'{ts(t0 - 30)} [T1] Cheeky start']
        if on:
            ck.append(f'{ts(t0 - 29)} [T1] DCS transport worker engaged: focus DLSS runs on thread 5; the render thread keeps the D3D11 fence signal, wait and composite')
        if on and watchdog == n:
            ck += [f'{ts(t0 + 100)} [T1] DCS transport worker watchdog: the render thread has waited 101.3 ms for the worker (thread 5)',
                   f'{ts(t0 + 100.5)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 610.8 ms (worker idle)']
        if on and create_wait == n:   # 01e798a5 wording; the first DLSS 5 frame + the NR create on the worker just before
            ck += [f'{ts(t0 + 100.0)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts',
                   f'{ts(t0 + 100.4)} [T5] DLSS-NR feature 18 created (1952x1928)',
                   f'{ts(t0 + 100.42)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 610.8 ms (the worker finished its queued work)']
        if not on and off_stall:      # OFF: the render thread creates the feature itself, 730 ms after "DLSS 5 starts"
            ck += [f'{ts(t0 + 100.0)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts',
                   f'{ts(t0 + 100.73)} [T1] DLSS-NR feature 18 created (1952x1928)']
        allck += ck
        write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), '\n'.join(allck) + '\n')


def a1live(rig, gain=0.6, watchdog=False, create_wait=False, spikes_on=0, user=False, keep_front=None):
    """spikes_on: perf p95 spikes (200 ms) in that many ON blocks, one each (merged events > 4 s apart). user: the user
    active in every block (steps.log). keep_front: None (no flag, no foreground.tsv); 'ok' (keepDcsFront, DCS in front);
    'lost' (keepDcsFront, DCS not in front in every block)."""
    rj = {'keepDcsFront': True, 'fgShare': 0.97} if keep_front else {}
    d = arm_dir(rig, 'a1live', 'a1live', fly=T + 15000, **rj); t0 = T + 15000
    words = ['off', 'on', 'on', 'off'] * 3
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    ev = []
    ck = [f'{ts(t0 - 30)} [T1] Cheeky start']
    prev = 'off'
    for i, w in enumerate(words):
        s = t0 + 30 + 40 * i
        m.append((s, f'block {i + 1} a1live {w}'))
        if w != prev:
            ck.append(f'{ts(s + 1.0)} [T7] DCS Control live reload: applied DcsTransportWorker={1 if w == "on" else 0}; next start: none')
            if w == 'on' and i == 1:
                ck.append(f'{ts(s + 1.1)} [T1] DCS transport worker engaged: focus DLSS runs on thread 5')
        prev = w
        on_k = sum(1 for x in words[:i + 1] if x == 'on')
        for j in range(20):
            ev.append(se(s + 2 * (j + 1), 9000 - (1000 * gain if w == 'on' else 0) + (8 if j % 2 else -8)))
            ev.append(perf(s + 2 * (j + 1), p95=200.0 if (w == 'on' and on_k <= spikes_on and j == 10) else 25.0))
        if user:
            steps_user(os.path.dirname(d), os.path.basename(d), [s + 10])
    if watchdog:
        ck.append(f'{ts(t0 + 80)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 250.0 ms (worker idle)')
    if create_wait:   # OFF block 1: render-thread create 730 ms; ON block 2: a 250 ms wait at the worker's create
        ck += [f'{ts(t0 + 40)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts', f'{ts(t0 + 40.73)} [T1] DLSS-NR feature 18 created (1952x1928)',
               f'{ts(t0 + 80)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts', f'{ts(t0 + 80.3)} [T5] DLSS-NR feature 19 created (1952x1928)',
               f'{ts(t0 + 80.32)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 250.0 ms (the worker finished its queued work)']
        ck.sort()
    m.append((t0 + 30 + 40 * 12, 'end'))
    if keep_front:
        fgtsv(d, t0, t0 + 520, 'msedge', dcs=True, off=[(t0 + 30 + 40 * i + 8, t0 + 30 + 40 * i + 30) for i in range(12)] if keep_front == 'lost' else ())
    recs = [(k + 0.5, 'adaptive_throughput', 1, 20000, 20000, 0) for k in range(30, 520)]
    ofxr(d, t0, recs); qv(d, ev); mk(d, m)
    write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=0\n')
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), '\n'.join(ck) + '\n')


def fardepth(rig, caps=3):
    d = arm_dir(rig, 'fardepth', 'fardepth', fly=T + 17000); t = T + 17000
    qv(d, [(t + 20, 'far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes a 1952x1928 R8 mask instead of the HDR pair'),
           (t + 60, 'far depth: frames 2090 (wanted 2090, mask 0xc), copies 4180, pre-overlay on: overlay arms 2090, copies 0'),
           (t + 120, 'far depth: frames 5400 (wanted 5400, mask 0xc), copies 10800, pre-overlay on: overlay arms 5400, copies 0')])
    mk(d, [(t + 5, 'F2'), (t + 20, 'F1'), (t + 30, 'fd on'), (t + 210, 'end')])
    for k in range(1, 4):
        write(d, f'hud{k}.png', '')
        if k <= caps:
            write(d, os.path.join('tap', f'cap{k - 1:02d}_hud{k}', 'capture.jsonl'), '{}\n')
            write(d, os.path.join('tap', f'cap{k - 1:02d}_hud{k}', 'done.txt'), 'complete: 2 of 2 submissions\n')


def trim2(rig, at=180, d2=-2500, d10=-2600):
    for n, t0, trim in (('trim2_ctl', T + 18000, False), ('trim2_on', T + 19000, True)):
        d = arm_dir(rig, 'trim2', n, fly=t0)
        ev = [perf(t0 + 2 * k) for k in range(1, 140)]
        for k in range(0, 28):   # vram every 10 s; DCS's own release at FLY +60 in both starts
            v = 24000 if k * 10 < 60 else 21500
            if trim and k * 10 >= at + 10:
                v += d10
            ev.append((t0 + k * 10 + 1, f'vram: DCS uses {v} of 31419 MB local budget (70%), non-local 440 MB'))
        if trim:
            ev += [(t0 + at, f'dxgi trim: #1 at flight +{at} s: local usage 21500 MB -> 21480 MB (budget 31419 MB), non-local 439 -> 366 MB, Trim 45298 us'),
                   (t0 + at + 2, f'dxgi trim: #1 +2 s: local usage {21500 + d2} MB ({d2:+d} MB vs before the call)'),
                   (t0 + at + 10, f'dxgi trim: #1 +10 s: local usage {21500 + d10} MB ({d10:+d} MB vs before the call)')]
        qv(d, ev); mk(d, [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 40 + 20 * k, f'win {k + 1} trim2') for k in range(12)] + [(t0 + 280, 'end')])


def exitcheck(rig, logs, clean=True, crash=False, killed=False, forgot=False, n=3, bad=None, **rj):
    """exit_1 .. exit_n (block 3 rig): marks "win 1..4 exit" then "end". clean/crash/killed apply to exit `bad` (default
    every exit for clean=False / killed; the crash file falls in the last exit's window)."""
    os.makedirs(logs, exist_ok=True)
    z = None
    for k in range(1, n + 1):
        t0 = T + 21000 + 400 * (k - 1)
        me = bad is None or bad == k
        d = arm_dir(rig, 'exitcheck', f'exit_{k}', fly=t0, pid=4242 + k, **rj)
        mk(d, [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 20 * w, f'win {w + 1} exit') for w in range(4)] + [(t0 + 110, 'end')])
        ok = clean or not me
        tail = '2026-12-08 12:52:00.000 INFO    APP (Main): exit\n=== Log closed.\n' if ok else \
            '2026-12-08 12:52:00.000 ERROR   VISUALIZER (Main): rendering thread is stopping unexpectedly long time\n'
        pth = write(d, 'dcs.log', '2026-12-08 12:40:00.000 INFO    EDCORE (Main): log start\n' + tail)
        end = (DAY + dt.timedelta(seconds=t0 + 120)).timestamp(); os.utime(pth, (end, end))
        write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS_crash.log'), '=== 2026-12-08 13:00:00.000 process 1 (DCS.exe) ===\nHOOKDBG EXCEPTION first_chance code=0xC0000005\n'
              f'=== 2026-12-08 14:52:00.000 process {4242 + k} (DCS.exe) ===\nHOOKDBG EXCEPTION first_chance code=0xC0000005 flags=0x0\n')
        if forgot:
            write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), f'{ts(t0 - 30)} [T1] Cheeky start\n'
                  f'{ts(t0 + 112)} [T1] DCS deferred DX11 DLSS shutdown1: forgot 4 DLSS feature(s) DCS never released\n')
        note = 'DCS did not close in 90 s: killed' if (killed and me) else 'DCS closed normally'
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            fh.write(f'2026-12-08 14:52:10 {os.path.basename(d)} {note}\n')
        z = write(logs, f'dcs.log-20261208-1352{k:02d}.zip', '')   # every exit writes one: not evidence
        os.utime(z, (end, end))
    if crash:
        c = write(logs, 'dcs.20261208-135201.crash', 'crash')
        os.utime(c, (end + 30, end + 30))
    old = write(logs, 'dcs.20261201-100000.crash', 'old crash, outside the window')
    os.utime(old, (end - 7 * 86400, end - 7 * 86400))


def readout(root, name, extra=()):
    out = os.path.join(root, name, 'readout-block3.md')
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'readout_block3.py'), '--run', os.path.join(root, name), '--repo', REPO,
                        '--plan', os.path.join(root, 'plan3.json'), '--out', out, '--dcs-logs', os.path.join(root, name, 'dcslogs'),
                        '--judder', os.path.join(root, 'judder_stub.py')] + list(extra),
                       capture_output=True, text=True)
    return p, (open(out, encoding='utf-8').read() if os.path.exists(out) else '')


def row(md, item):
    return next((l for l in md.splitlines() if l.startswith(f'| {item} |')), '')


def section(md, item):
    s = md.find(f'### {item}:')
    return md[s:md.find('\n### ', s + 4)] if s >= 0 else ''


with tempfile.TemporaryDirectory() as root:
    plan(os.path.join(root, 'plan3.json')); write(root, 'judder_stub.py', JUDDER_STUB)
    # block 2's a1worker round: OFF ON ON OFF; a1_on1 at another FG cadence AND with DCRealistic in front (its fake -2 ms
    # must be left out, for the foreground: the coordinator's rule 2026-12-08)
    b2 = os.path.join(root, 'block2round'); a1_arms(os.path.join(b2, 'rig'), ['a1_off1', 'a1_on1', 'a1_on2', 'a1_off2'], odd='a1_on1', t_base=T - 9000,
                                                    fg={'a1_on1': 'DCRealistic'})
    # ---- run 1: pass paths
    rig = os.path.join(root, 'run1', 'rig'); logs = os.path.join(root, 'run1', 'dcslogs')
    vbpin(rig, gain=0.1); a2(rig); a1_arms(rig, ['a1_on3', 'a1_off3'], create_wait='a1_on3', off_stall=True); a1live(rig, create_wait=True)
    fardepth(rig); trim2(rig); exitcheck(rig, logs, forgot=True)
    p, md = readout(root, 'run1', ['--block2-run', b2])
    check(p.returncode == 0 and md, 'run1 read-out written', p.stdout + p.stderr)
    check('**PASS**' in row(md, 'vbpin') and 'exact lever' in section(md, 'vbpin'), 'vbpin: -0.1 ms, CI below 0 -> PASS (exact lever, no "below 0.3 ms" kill)', section(md, 'vbpin'))
    sec = section(md, 'a2slots')
    check('**PASS (+ PILOT CHECK)**' in row(md, 'a2slots') and 'C1/B1' in sec and 'C2/B2' in sec and '0.83 x' in sec,
          'A2 (A1 B1 C1 C2 B2 A2): step sd B 3.0 vs C 3.6 (0.83 x) in both C/B pairs, guards pass -> PASS', sec)
    check('repeats per window (clock time)' in sec and 'judder.py has no time range' in sec and 'visibRange medium (from pilot profile)' in sec,
          'A2: repeats per window reported; the judder.py model is a report (I4); visibRange printed', sec)
    check('kill > 3.27 ms' in sec, 'A2: render-thread guard limit 0.5 + 1.96 sqrt(2) x 1 ms floor = 3.27 ms (I5)', sec)
    check('NOT FLOWN' in row(md, 'emptyskip2'), 'optional item not flown -> NOT FLOWN', row(md, 'emptyskip2'))
    sec = section(md, 'a1worker')
    check('pooled with block 2' in sec and '4 start(s)' in sec, 'A1: block 2\'s four starts pooled (--block2-run)', sec)
    lo = sec.split('left out (outside cause)')[1].split('\n')[0] if 'left out (outside cause)' in sec else ''
    check('b2:a1_on1' in lo and 'DCRealistic' in lo and 'cadence' not in lo,
          'A1: block 2\'s a1_on1 left out for its foreground (DCRealistic), not for its cadence', sec)
    check('outcome, FG cadence' in sec and 'b2:a1_on1 1.36' in sec, 'A1: every start\'s cadence reported as an outcome (a1_on1 1.36 kept in the line)', sec)
    check('left out, for information: b2:a1_on1' in sec, 'A1: the left-out start\'s own ON - OFF on its own line (M10)', sec)
    check('foreground unknown (no foreground.tsv): a1_on3, a1_off3' in sec, 'A1: block 3 starts without foreground.tsv: unknown, not excluded', sec)
    check('**NOT RESOLVED**' in row(md, 'a1worker') and 'starts per arm' in sec and 'floor 1.0 ms' in sec,
          'A1 pooled: -0.3 ms with the 1 ms sd floor -> NOT RESOLVED, starts needed stated', sec)
    check('(window 1 11.8' in sec and 'RT windows 2.. 9.000' in sec, 'A1: window 1 (warm-up, ~3 ms slower) dropped from the start means', sec)
    check('KILL' not in row(md, 'a1worker') and 'a1_on3' in sec.split('reported, not judged')[-1] and '611 ms (DLSS 5 starts + feature create on the worker)' in sec,
          'A1: 610.8 ms wait (new wording) with "DLSS 5 starts" + worker create 0.4 s before -> reported, not judged, no KILL', sec)
    check('a1_off3' in sec.split('OFF, the same event')[-1] and '730 ms' in sec.split('OFF, the same event')[-1],
          'A1: OFF start "DLSS 5 starts" -> render-thread "DLSS-NR feature 18 created" 730 ms later reported as the equivalent', sec)
    sec = section(md, 'a1live')
    check('PASS (+ PILOT CHECK' in row(md, 'a1live'), 'a1live: live switches confirmed, -0.6 ms CI below 0 -> PASS', sec)
    check('250 ms (DLSS 5 starts + feature create on the worker)' in sec and '730 ms' in sec.split('OFF, the same event')[-1],
          'a1live: 250 ms wait at a worker create reported (not a KILL), OFF render-thread create 730 ms reported', sec)
    check('**PILOT CHECK**' in row(md, 'fardepth') and 'cap02_hud3' in section(md, 'fardepth') and 'frames 5400' in section(md, 'fardepth'),
          'far depth: 3 complete captures listed, the LAST "far depth:" lines quoted -> PILOT CHECK', section(md, 'fardepth'))
    check('**PASS**' in row(md, 'trim2') and 'control at FLY +180' in section(md, 'trim2'), 'trim2: +2 s -2500 MB, net vs control -2600 MB -> PASS', section(md, 'trim2'))
    check('**PASS**' in row(md, 'exitcheck') and 'not crash evidence' in section(md, 'exitcheck') and 'all 3 exits clean' in section(md, 'exitcheck'),
          'exitcheck: 3 exits with "=== Log closed.", no crash file (zip and old crash ignored) -> PASS', section(md, 'exitcheck'))
    check('positive sign (not required)' in section(md, 'exitcheck') and 'shutdown1: forgot 4' in section(md, 'exitcheck'),
          'exitcheck: Cheeky "shutdown1: forgot" line in the arm span -> reported as a positive sign', section(md, 'exitcheck'))
    # ---- run 2: kill / defect paths
    rig = os.path.join(root, 'run2', 'rig'); logs = os.path.join(root, 'run2', 'dcslogs')
    vbpin(rig, gain=-0.3); a2(rig, rt_b=(4.0, 3.8)); a1_arms(rig, ['a1_on3', 'a1_off3'], watchdog='a1_on3'); a1live(rig, watchdog=True)
    es2(rig, covered=0); trim2(rig, at=70); exitcheck(rig, logs, clean=False, crash=True, killed=True)
    p, md = readout(root, 'run2', ['--block2-run', b2])
    check('**KILL**' in row(md, 'vbpin'), 'vbpin: slower (CI above 0) -> KILL', section(md, 'vbpin'))
    check('**KILL**' in row(md, 'a2slots') and 'render thread' in section(md, 'a2slots').split('kill (both pairs agree)')[-1],
          'A2: B render thread +4.0 / +3.8 ms over A in both pairs (> 3.27 ms) -> KILL (I5)', section(md, 'a2slots'))
    check('KILL (defect)' in row(md, 'a1worker') and 'a1_on3 611 ms' in section(md, 'a1worker'),
          'A1 pooled: watchdog wait 610.8 ms (worker idle) -> KILL (defect)', section(md, 'a1worker'))
    check('KILL (defect)' in row(md, 'a1live'), 'a1live: watchdog wait 250 ms, no create or DLSS 5 start before -> KILL (defect)', section(md, 'a1live'))
    check('**INVALID**' in row(md, 'emptyskip2') and 'covered=0' in section(md, 'emptyskip2'), 'emptyskip2: watch covered=0 -> INVALID', section(md, 'emptyskip2'))
    check('**NO DATA**' in row(md, 'trim2') and 'before +150' in section(md, 'trim2'), 'trim2: trim at FLY +70 s -> NO DATA (not this design)', section(md, 'trim2'))
    sec = section(md, 'exitcheck')
    check('**FAIL**' in row(md, 'exitcheck') and 'dcs.20261208-135201.crash' in sec and 'killed' in sec and 'dcs.20261201' not in sec,
          'exitcheck: unclosed dcs.log + crash file in the window + killed -> FAIL (old crash outside the window ignored)', sec)
    check('**INVALID**' in row(md, 'emptyskip2') and 'not judged' in section(md, 'emptyskip2'),
          'emptyskip2: covered=0 -> INVALID before any KILL; the render thread is printed as not judged (I1)', section(md, 'emptyskip2'))
    # ---- run 3: the pairs disagree; a clean tail but a crash file; a=3 missing
    rig = os.path.join(root, 'run3', 'rig'); logs = os.path.join(root, 'run3', 'dcslogs')
    a2(rig, rt_b=(1.0, 0.9), c_sd1=3.6, b_sd1=3.0); exitcheck(rig, logs, clean=True, crash=True)
    p, md = readout(root, 'run3', [])
    sec = section(md, 'a2slots')
    check('KILL' not in row(md, 'a2slots') and 'render thread (B vs A)' in sec and '-> pass' in sec.split('render thread (B vs A)')[1].split('\n')[0],
          'A2: B render thread +1.0 / +0.9 ms with no launch term would have killed; under 3.27 ms it does not (I5)', sec)
    check('**FAIL**' in row(md, 'exitcheck') and 'crash file' in section(md, 'exitcheck'), 'exitcheck: "=== Log closed." but a crash file in the window -> FAIL', section(md, 'exitcheck'))
    check('no "DCS deferred DX11 DLSS shutdown1: forgot" line' in section(md, 'exitcheck'), 'exitcheck: no shutdown1 line -> said, verdict unaffected', section(md, 'exitcheck'))
    check('block 2 not given' in section(md, 'a1worker') or '**NO DATA**' in row(md, 'a1worker'), 'A1: no block 3 arms, no block 2 -> NO DATA', row(md, 'a1worker'))
    rig = os.path.join(root, 'run4', 'rig')
    a2(rig, rt_b=(4.0, 4.0), a3=False); fardepth(rig, caps=0); a1_arms(rig, ['a1_on3', 'a1_off3'], create_wait='a1_on3')
    p, md = readout(root, 'run4', ['--block2-run', b2])
    sec = section(md, 'a1worker')
    check('KILL' not in row(md, 'a1worker') and 'no equivalent line in the OFF start(s)' in sec,
          'A1: ON wait at a create, no OFF start with the render-thread create line -> "no equivalent line" said', sec)
    check('**NO DATA**' in row(md, 'a2slots') and '41 a=3' in section(md, 'a2slots') and 'would kill' in section(md, 'a2slots'),
          'A2: no record 41 a=3 in B -> NO DATA (the kill it would give is printed)', section(md, 'a2slots'))
    check('NO DATA (no headset capture)' in row(md, 'fardepth'), 'far depth: shots but no OpenXR capture -> NO DATA (no headset capture)', section(md, 'fardepth'))
    # ---- run 5: A2 primary disagrees / foreground; aborted arms (I3); a1live user (I2), hitches (I6), keepDcsFront
    rig = os.path.join(root, 'run5', 'rig'); logs = os.path.join(root, 'run5', 'dcslogs')
    a2(rig, fg={'a2_c1': 'claude'})
    vbpin(rig, gain=-0.3, stopError='the rig stopped the arm: DCS window lost')
    a1live(rig, spikes_on=5)
    exitcheck(rig, logs, awakeAbort='frozen', frozenWhy='no perf line for 30 s')
    p, md = readout(root, 'run5', [])
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'foreground differs' in section(md, 'a2slots') and 'C1/B1' in section(md, 'a2slots').split('foreground differs')[1],
          'A2: C1 with another top process than B1 -> NOT RESOLVED (foreground differs)', section(md, 'a2slots'))
    check('**NO DATA (aborted)**' in row(md, 'vbpin') and 'would have said KILL' in section(md, 'vbpin'),
          'vbpin: a KILL from an arm with run.json stopError -> NO DATA (aborted) (I3)', section(md, 'vbpin'))
    check('**PASS**' in row(md, 'exitcheck') and 'awakeAbort: frozen' in section(md, 'exitcheck'),
          'exitcheck: awakeAbort does not void the exit verdict (it judges the exit itself)', section(md, 'exitcheck'))
    sec = section(md, 'a1live')
    check('**KILL**' in row(md, 'a1live') and 'more hitches' in sec and 'ON 5 in' in sec and 'OFF 0 in' in sec,
          'a1live: 5 merged hitch events in ON, 0 in OFF (p 0.031) -> KILL (I6)', sec)
    rig = os.path.join(root, 'run6', 'rig')
    a1live(rig, spikes_on=3)
    a2(rig, b_sd1=3.0, c_sd1=3.2)
    p, md = readout(root, 'run6', [])
    sec = section(md, 'a1live')
    check('PASS (+ PILOT CHECK' in row(md, 'a1live') and 'ON 3 in' in sec and '-> no kill' in sec,
          'a1live: 3 hitch events in ON, 0 in OFF (p 0.125) -> no KILL, -0.6 ms PASS (I6)', sec)
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'primary (step sd) open' in section(md, 'a2slots'),
          'A2: step sd 3.0 vs 3.2 (0.94 x) in both C/B pairs -> primary open -> NOT RESOLVED', section(md, 'a2slots'))
    rig = os.path.join(root, 'run7', 'rig')
    a1live(rig, user=True)
    p, md = readout(root, 'run7', [])
    check('**NO DATA**' in row(md, 'a1live') and 'user active at' in section(md, 'a1live'),
          'a1live: the user active in every block (steps.log, 30 s lead) -> no clean pair, NO DATA (I2)', section(md, 'a1live'))
    rig = os.path.join(root, 'run8', 'rig')
    a1live(rig, keep_front='lost')
    p, md = readout(root, 'run8', [])
    check('**NO DATA**' in row(md, 'a1live') and 'DCS not in front' in section(md, 'a1live'),
          'a1live: keepDcsFront arm with DCS not in front > 10 % of every block -> all pairs dirty, NO DATA', section(md, 'a1live'))
    rig = os.path.join(root, 'run9', 'rig')
    a1live(rig, keep_front='ok')
    p, md = readout(root, 'run9', [])
    check('PASS (+ PILOT CHECK' in row(md, 'a1live') and 'keepDcsFront' in section(md, 'a1live'),
          'a1live: keepDcsFront arm with DCS in front -> clean, PASS', section(md, 'a1live'))
print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
