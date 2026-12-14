"""Synthetic test of readout_block3.py's verdicts (no flight needed): fake arm folders in the real line formats (as
test_readout_block2.py: payload, OFXR, Cheeky, dcs.log, the rig's steps.log / run.json / tap\\capNN_<tag>). ab_verdict.py
of --repo runs for real.
  py -3 -I test_readout_block3.py [--repo <checkout with tools\\abtest\\ab_verdict.py>]"""
import datetime as dt, json, os, subprocess, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exit1: no machine-wide CrashDumps / WER reads in the synthetic tests (inherited by the reader)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[sys.argv.index('--repo') + 1] if '--repo' in sys.argv else r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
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
    """recs: (s, op, result, a, b, c[, phase]) with s seconds after t0 (the file stamp); phase I unless given."""
    name = f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=t0)):%Y%m%d-%H%M%S}-pid1.log'
    write(d, name, ''.join(f'seq={i + 1} ms={x[0] * 1000:.1f} tid=1 phase={x[6] if len(x) > 6 else "I"} op={x[1]} result={x[2]} dur_us=0 a={x[3]} b={x[4]} c={x[5]}\n'
                           for i, x in enumerate(sorted(recs, key=lambda x: x[0]))))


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


def blocks(t0, words, sec, group, key, values, ev, mk_pairs, rt_of=None, vb_of=None, start_block=1, jit=0.0, vbkey=False, rt_add=None):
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
                ev.append(se(s + 2 * (j + 1), rt_of[w] + (rt_add(i, w) if rt_add else 0.0) + (jit if j % 2 else -jit)))
        if vb_of:
            for j in range(int(sec // 5)):
                ev.append(vbline(s + 0.4 + 5 * (j + 1), k, *vb_of[w]))
    return t0 + sec * len(words)


ITEMS = [('vbpin', ['vbpin_c', 'vbpin_b'], False), ('a2scout', ['a2_scout'], False), ('a2slots', ['a2_a1', 'a2_b1', 'a2_c1', 'a2_c2', 'a2_b2', 'a2_a2'], False),
         ('a1worker', ['a1_on3', 'a1_off3'], False), ('a1live', ['a1live'], False), ('emptyskip2', ['emptyskip2'], True),
         ('fardepth', ['fardepth'], False), ('trim2', ['trim2_ctl', 'trim2_on'], False), ('exitcheck', ['exit_1', 'exit_2', 'exit_3'], False)]
JUDDER_STUB = "import json, sys\njson.dump({'table': {'today': {'step_sd': 3.0}}}, open(sys.argv[1], 'w'))\n"



def plan(path):
    with open(path, 'w', encoding='utf-8') as fh:
        json.dump({'blocks': {'block3': {'items': [{'name': n, 'optional': o, 'arms': [{'name': a} for a in arms]} for n, arms, o in ITEMS]}}}, fh)


# ---------------------------------------------------------------------------------------------------- fixtures
def vbpin(rig, gain=0.5, wob=0.0, **rj):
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
    t = blocks(t, words, 45, 'vbrt', 'D3D.BillboardPack', {'b': '0', 'cp': '272'}, ev, m, rt_of={'b': 9000 - 1000 * gain, 'cp': 9000}, jit=5,
               rt_add=lambda i, w: (1000 * wob * (1 if (i // 4) % 2 else -1) if w == 'b' else 0.0))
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


def a2(rig, rt_b=(0.1, 0.1), a3=True, rep=30, b_sd1=3.0, c_sd1=3.6, fg=None, b_sd3=2.5, c_sd3=3.0, c_a3=True, lead_c=70.0, lead_b=73.0, lead=True, caps=3, detail_b=1.0, fell_b=(0, 0), b_gain=(10.0, 10.0)):
    """Six starts A1 B1 C1 C2 B2 A2 (each 6 x 50 s windows, "win k a2 <a|b|c>"). B's render thread over A by rt_b[0] in
    B1, rt_b[1] in B2. Real-frame judder sd (41 a=1): A 3.0, B b_sd1, C c_sd1 ms. Per-refresh step sd (41 a=3): B b_sd3
    (when a3), C c_sd3 (when c_a3). Told lead (app_wait_frame E over internal_wait_frame E, 5 frames a second): base lead_c
    in A / C, lead_b in B, plus 0 1 2 3 8 ms (p50 base + 2, p95 base + 8); slots latency (42 a=1) in B. fg: {start: process}.
    caps: complete a2 captures per start (3 submissions each, a checkerboard; B's contrast detail_b x C's, so detail retained = detail_b).
    fell_b: free cadence fall-backs (40 a=2) in B1 / B2. b_gain: B1 / B2 real frames over C in % (perf fps 45 x (1 + g / 100);
    a2c 2026-12-10: default +10 %, the lever exercised; was 45 fps in every start)."""
    starts = [('a2_a1', 'a', None), ('a2_b1', 'b', 0), ('a2_c1', 'c', None), ('a2_c2', 'c', None), ('a2_b2', 'b', 1), ('a2_a2', 'a', None)]
    for i, (n, w, pair) in enumerate(starts):
        d = arm_dir(rig, 'a2slots', n, visibRange='medium', visibRangeFrom='pilot profile', keepDcsFront=False); t0 = T + 4000 + 700 * i
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 50 * k, f'win {k + 1} a2 {w}') for k in range(6)] + [(t0 + 330, 'end')]
        rt = 24000 + (1000 * rt_b[pair] if pair is not None else 0)
        fps_ = {'b': 45.0 * (1.0 + b_gain[pair] / 100.0)}.get(w, 45.0) if pair is not None else 45.0     # a2c: B's real-frame gain
        ev = [perf(t0 + 30 + 2 * k, fps_) for k in range(150)] + [se(t0 + 30 + 2 * k, rt + (10 if k % 2 else -10)) for k in range(150)]
        conf = {'a': (40, 41), 'b': (40, 41, 42), 'c': (41,)}[w]
        recs = [(1.0, 'adaptive_switch', r, 0, 0, 0) for r in conf]
        sd1 = {'a': 3.0, 'b': b_sd1, 'c': c_sd1}[w]
        for k in range(30, 330):
            r_ = (rep // 6 if k % 50 == 10 else 0)
            recs.append((k + 0.5, 'submission_timing', 1, 45 | (45 << 16) | (r_ << 48), (rep // 6 if k % 50 == 11 else 0), 0))
            recs.append((k + 0.6, 'adaptive_switch', 41, 1, 45, int(sd1 * 1000)))
            recs.append((k + 0.65, 'adaptive_throughput', 6, (20 << 16) | (25 << 32), 0, 0))
            if w == 'b' and a3:
                recs.append((k + 0.8, 'adaptive_switch', 41, 3, 90, int(b_sd3 * 1000)))
            if w == 'c' and c_a3:
                recs.append((k + 0.8, 'adaptive_switch', 41, 3, 90, int(c_sd3 * 1000)))
            if w == 'b':
                recs.append((k + 0.85, 'adaptive_switch', 42, 1, 0, int(30_000 + 1000 * (k % 5))))
            if lead:
                base = lead_b if w == 'b' else lead_c
                for j, off in enumerate((0, 1, 2, 3, 8)):
                    s = k + 0.1 + 0.15 * j; rt_ns = int(5e9 + s * 1e9)
                    recs.append((s, 'internal_wait_frame', 0, rt_ns, 11_111_111, 0, 'E'))
                    recs.append((s + 0.001, 'app_wait_frame', 0, rt_ns + int((base + off + 1.0) * 1e6), 22_222_222, 0, 'E'))
        if w == 'b':
            recs += [(40 + 60 * j, 'adaptive_switch', 40, 2, 0, 0) for j in range(fell_b[pair])]
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
        for k in range(caps):
            a2cap(d, w, k + 1, detail_b if w == 'b' else 1.0)
        if fg:
            fgtsv(d, t0, t0 + 330, fg.get(n, 'msedge'))


def a2cap(d, w, k, amp, size=32, n=3):
    r"""A rig capture tap\capNN_a2_<w>_<k> of n submissions: a grey checkerboard of contrast 80 * amp (both eyes the same file)."""
    f = os.path.join(d, 'tap', f'cap{k:02d}_a2_{w}_{k}'); os.makedirs(f, exist_ok=True)
    lines = [json.dumps({'header': 1})]
    for i in range(n):
        px = bytes(v for y in range(size) for x in range(size) for v in ((lambda g: (g, g, g, 255))(int(128 + (40 if (x + y) % 2 else -40) * amp))))
        with open(os.path.join(f, f's{i}.raw'), 'wb') as fh:
            fh.write(px)
        lines.append(json.dumps({'layers': [{'type': 'projection', 'views': [{'file': f's{i}.raw', 'w': size, 'h': size}] * 2}]}))
    write(d, os.path.join(os.path.relpath(f, d), 'capture.jsonl'), '\n'.join(lines) + '\n')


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


def a1live(rig, gain=0.6, watchdog=False, create_wait=False, spikes_on=0, user=False, keep_front=None, wob=0.0, ck_add=(), evals=90):
    """spikes_on: perf p95 spikes (200 ms) in that many ON blocks, one each (merged events > 4 s apart). user: the user
    active in every block (steps.log). keep_front: None (no flag, no foreground.tsv); 'ok' (keepDcsFront, DCS in front);
    'lost' (keepDcsFront, DCS not in front in every block). ck_add (rev13): extra stamped Cheeky lines."""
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
        if w == 'on':
            ck += [f'{ts(s + 2.05 + j)} [T7] DCS transport worker: {evals} focus evaluations off the render thread in 1.00 s (inline 0)' for j in range(37)]
        on_k = sum(1 for x in words[:i + 1] if x == 'on')
        for j in range(20):
            ev.append(se(s + 2 * (j + 1), 9000 - (1000 * gain if w == 'on' else 0) + (1000 * wob * (1 if on_k % 2 else -1) if w == 'on' else 0) + (8 if j % 2 else -8)))
            ev.append(perf(s + 2 * (j + 1), p95=200.0 if (w == 'on' and on_k <= spikes_on and j == 10) else 25.0))
        if user:
            steps_user(os.path.dirname(d), os.path.basename(d), [s + 10])
    if watchdog:
        ck.append(f'{ts(t0 + 80)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 250.0 ms (worker idle)')
    if create_wait:   # OFF block 1: render-thread create 730 ms; ON block 2: a 250 ms wait at the worker's create
        ck += [f'{ts(t0 + 40)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts', f'{ts(t0 + 40.73)} [T1] DLSS-NR feature 18 created (1952x1928)',
               f'{ts(t0 + 80)} [T1] DLSS 5 warm-up over after 4000.0 ms; DLSS 5 starts', f'{ts(t0 + 80.3)} [T5] DLSS-NR feature 19 created (1952x1928)',
               f'{ts(t0 + 80.32)} [T1] DCS transport worker watchdog: the render thread\'s wait ended after 250.0 ms (the worker finished its queued work)']
    ck += list(ck_add)
    ck.sort()   # rev1 #12: a real log is in time order (a step back of > 120 s = another day / start, dropped)
    m.append((t0 + 30 + 40 * 12, 'end'))
    if keep_front:
        fgtsv(d, t0, t0 + 520, 'msedge', dcs=True, off=[(t0 + 30 + 40 * i + 8, t0 + 30 + 40 * i + 30) for i in range(12)] if keep_front == 'lost' else ())
    recs = [(k + 0.5, 'adaptive_throughput', 1, 20000, 20000, 0) for k in range(30, 520)]
    ofxr(d, t0, recs); qv(d, ev); mk(d, m)
    write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=0\n')
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), '\n'.join(ck) + '\n')


def fardepth(rig, caps=3, off=False, cov=(0.8, 0.7, 0.9), qvlog=True):
    """cov: Quad Views' "% of the focus view drawn by overlays" in the 30 s line right after capture k (captures done at
    FLY +60 / +120 / +180 s, lines at +65 ... +215 s). qvlog False: no Quad Views log in the arm."""
    d = arm_dir(rig, 'fardepth', 'fardepth', fly=T + 17000); t = T + 17000
    if qvlog:
        rows = []
        for j, at in enumerate(range(35, 240, 30)):
            k = (at - 5) // 60 if (at - 5) % 60 == 0 else None
            pct = cov[k - 1] if k and 1 <= k <= 3 else 0.0
            w = DAY + dt.timedelta(seconds=t + at)
            rows.append(f'{w:%Y-%m-%d %H:%M:%S} {w.astimezone():%z}: DCSVR Far depth: 1350 frames, 1350 warped (0 held), skipped 0 without depth and 0 at gain 0, '
                        f'gain 1.00, steps saccade 0 blink 0 cut 0; engine since start: 9632 pushes accepted, frames rejected missing 4 frame 0 generation 0 flags 0 '
                        f'projection 0 aspect 0 time 0 swap 0 viewport 0 coverage 0; overlay coverage 1350 frames, {pct:.2f}% of the focus view drawn by overlays '
                        f'(30 samples, 0 above 40%), 0 frames without it, copy read as the submitted image')
        write(d, 'qv_Quad-Views-Foveated.log', '\n'.join(rows) + '\n')
    qv(d, ([(t + 10, 'far depth: off (the engine found no far-depth target)')] if off else []) + [(t + 20, 'far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes a 1952x1928 R8 mask instead of the HDR pair'),
           (t + 60, 'far depth: frames 2090 (wanted 2090, mask 0xc), copies 4180, pre-overlay on: overlay arms 2090, copies 0'),
           (t + 120, 'far depth: frames 5400 (wanted 5400, mask 0xc), copies 10800, pre-overlay on: overlay arms 5400, copies 0')])
    mk(d, [(t + 5, 'F2'), (t + 20, 'F1'), (t + 30, 'fd on'), (t + 210, 'end')])
    for k in range(1, 4):
        write(d, f'hud{k}.png', '')
        if k <= caps:
            write(d, os.path.join('tap', f'cap{k - 1:02d}_hud{k}', 'capture.jsonl'), '{}\n')
            p = write(d, os.path.join('tap', f'cap{k - 1:02d}_hud{k}', 'done.txt'), 'complete: 2 of 2 submissions\n')
            at = (DAY + dt.timedelta(seconds=t + 60 * k)).timestamp(); os.utime(p, (at, at))


def trim2(rig, at=180, d2=-2500, d10=-2600, pf=True):
    for n, t0, trim in (('trim2_ctl', T + 18000, False), ('trim2_on', T + 19000, True)):
        d = arm_dir(rig, 'trim2', n, fly=t0)
        ev = [perf(t0 + 2 * k) for k in range(1, 140 if pf else 60)]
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


def exitcheck(rig, logs, clean=True, crash=False, killed=False, forgot=False, n=3, bad=None, silent=False, close_notes=None, **rj):
    """exit_1 .. exit_n (block 3 rig): marks "win 1..4 exit" then "end". clean/crash/killed apply to exit `bad` (default
    every exit for clean=False / killed; the crash file falls in the last exit's window). close_notes (rev2): {k: the rig's close
    note of exit k, or None for no note} (default "DCS closed normally" / the kill note)."""
    os.makedirs(logs, exist_ok=True)
    z = None
    for k in range(1, n + 1):
        t0 = T + 21000 + 400 * (k - 1)
        me = bad is None or bad == k
        d = arm_dir(rig, 'exitcheck', f'exit_{k}', fly=t0, pid=4242 + k, **rj)
        mk(d, [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 20 * w, f'win {w + 1} exit') for w in range(4)] + [(t0 + 110, 'end')])
        ok = clean or not me
        tail = '2026-12-08 12:52:00.000 INFO    APP (Main): exit\n=== Log closed.\n' if ok else \
            '2026-12-08 12:52:00.000 INFO    VISUALIZER (Main): render thread has stopped\n' if silent else \
            '2026-12-08 12:52:00.000 ERROR   VISUALIZER (Main): rendering thread is stopping unexpectedly long time\n'
        pth = write(d, 'dcs.log', '2026-12-08 12:40:00.000 INFO    EDCORE (Main): log start\n' + tail)
        end = (DAY + dt.timedelta(seconds=t0 + 120)).timestamp(); os.utime(pth, (end, end))
        write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS_crash.log'), '=== 2026-12-08 13:00:00.000 process 1 (DCS.exe) ===\nHOOKDBG EXCEPTION first_chance code=0xC0000005\n'
              f'=== 2026-12-08 14:52:00.000 process {4242 + k} (DCS.exe) ===\nHOOKDBG EXCEPTION first_chance code=0xC0000005 flags=0x0\n')
        if forgot:
            write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), f'{ts(t0 - 30)} [T1] Cheeky start\n'
                  f'{ts(t0 + 112)} [T1] DCS deferred DX11 DLSS shutdown1: forgot 4 DLSS feature(s) DCS never released\n')
        note = 'DCS did not close in 90 s: killed' if (killed and me) else 'DCS closed normally'
        if close_notes and k in close_notes:
            note = close_notes[k]
        continue_note = note is not None
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            if continue_note: fh.write(f'2026-12-08 14:52:10 {os.path.basename(d)} {note}\n')
        z = write(logs, f'dcs.log-20261208-1352{k:02d}.zip', '')   # every exit writes one: not evidence
        os.utime(z, (end, end))
    if crash:
        c = write(logs, 'dcs.20261208-135201.crash', 'crash')
        os.utime(c, (end + 30, end + 30))
    old = write(logs, 'dcs.20261201-100000.crash', 'old crash, outside the window')
    os.utime(old, (end - 7 * 86400, end - 7 * 86400))


STEP0_STUB = """import json, os, sys
cf = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'step0_stub.json')
if not os.path.exists(cf):
    sys.exit(1)
cfg = json.load(open(cf, encoding='utf-8'))
tag = 'p90' if '--p90' in sys.argv else 'central'
if tag not in cfg:
    sys.exit(1)
gain, hist = cfg[tag]
json.dump({'logs': [{'grid': {'g3': {'gain_pct': gain, 'n_hist': hist}}}]}, open(sys.argv[1], 'w', encoding='utf-8'))
"""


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
    check('**PASS**' in row(md, 'vbpin') and 'non-inferior' in section(md, 'vbpin'), 'vbpin: -0.1 ms -> PASS (non-inferior, margin +0.3 ms; no "below 0.3 ms" kill)', section(md, 'vbpin'))
    sec = section(md, 'a2slots')
    check('**PASS (+ PILOT CHECK)**' in row(md, 'a2slots') and 'C1/B1' in sec and 'C2/B2' in sec and '0.83 x' in sec and 'measured 41 a=3' in sec,
          'A2 (A1 B1 C1 C2 B2 A2): per-refresh step sd (41 a=3) B 2.5 vs C 3.0 (0.83 x) in both C/B pairs, guards pass -> PASS', sec)
    check('repeats per window (clock time)' in sec and 'report (not judged' in sec and 'visibRange medium (from pilot profile)' in sec,
          'A2: repeats per window reported; the real-frame judder sd (41 a=1) is a report line only; visibRange printed', sec)
    check('latency C1/B1: B - C told lead p50 +3.0 ms, p95 +3.0 ms -> pass' in sec and 'latency => PASS' in sec and '+3.4 / +7.5' in sec
          and 'kill p95 > C + 15' in sec and 'record 42 a=1' in sec,
          'A2: latency lines per start, the B - C told lead per pair (+3 ms) under the stated limits (model +3.4 / +7.5; pass +5 / +10, kill +15) -> pass', sec)
    check('kill > 3.27 ms' in sec, 'A2: render-thread guard limit 0.5 + 1.96 sqrt(2) x 1 ms floor = 3.27 ms (I5)', sec)
    check('NOT FLOWN' in row(md, 'emptyskip2'), 'optional item not flown -> NOT FLOWN', row(md, 'emptyskip2'))
    sec = section(md, 'a1worker')
    check('pooled with block 2' in sec and '4 start(s)' in sec, 'A1: block 2\'s four starts pooled (--block2-run)', sec)
    lo = sec.split('left out (outside cause)')[1].split('\n')[0] if 'left out (outside cause)' in sec else ''
    check('b2:a1_on1' in lo and 'DCRealistic' in lo and 'cadence' not in lo,
          'A1: block 2\'s a1_on1 left out for its foreground (DCRealistic), not for its cadence', sec)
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
    # ---- test audit 2026-12-14: no perf line at the trim, one exit of three flown, the worker engaged but idle
    rig = os.path.join(root, 'runp', 'rig'); logs = os.path.join(root, 'runp', 'dcslogs')
    trim2(rig, pf=False); exitcheck(rig, logs, n=1); a1live(rig, evals=0)
    p, md = readout(root, 'runp', [])
    check('**NO DATA**' in row(md, 'trim2') and 'no perf line around the trim' in section(md, 'trim2'), 'trim2: perf lines stop before the trim -> NO DATA', section(md, 'trim2'))
    check('**NO DATA**' in row(md, 'exitcheck') and 'PASS needs all 3' in section(md, 'exitcheck'), 'exitcheck: one of three exits flown -> NO DATA', section(md, 'exitcheck'))
    check('**NO DATA**' in row(md, 'a1live') and 'no focus evaluation' in section(md, 'a1live'), 'a1live: engaged, zero evaluations -> NO DATA', section(md, 'a1live'))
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
    # ---- run 5 (exit1, 2026-12-09, rule changed after seeing data): open dcs.log ending "render thread has stopped", no hang
    # line, no crash, not killed, no controls (the run folder is not stamp-named): reported, the exitcheck passes
    rig = os.path.join(root, 'run5', 'rig'); logs = os.path.join(root, 'run5', 'dcslogs')
    exitcheck(rig, logs, clean=False, silent=True)
    p, md = readout(root, 'run5', [])
    sec = section(md, 'exitcheck')
    check('**PASS**' in row(md, 'exitcheck') and 'dcs.log not closed (baseline' in sec,
          'exitcheck (exit1): 3 silent open logs, no evidence -> PASS with the baseline note', sec)
    # ---- rev2 (2026-12-09 evening): exitrule 'unresolved' (no "DCS closed normally" note, a cleanup close) is NOT RESOLVED, never PASS
    rig = os.path.join(root, 'runx1', 'rig'); logs = os.path.join(root, 'runx1', 'dcslogs')
    exitcheck(rig, logs, close_notes={2: None})
    p, md = readout(root, 'runx1', [])
    sec = section(md, 'exitcheck')
    check('**NOT RESOLVED**' in row(md, 'exitcheck') and '**exitcheck_exit_2_' in sec and 'exit not proven clean (no rig close note' in sec
          and 'exit not proven clean: exitcheck_exit_2_' in sec,
          'rev2: exitcheck, exit 2 closed its log but has no rig close note (unresolved) -> NOT RESOLVED naming exit_2 (was PASS)', sec)
    rig = os.path.join(root, 'runx2', 'rig'); logs = os.path.join(root, 'runx2', 'dcslogs')
    exitcheck(rig, logs, clean=False, silent=True, close_notes={1: 'DCS closed in the cleanup', 2: None, 3: None})
    p, md = readout(root, 'runx2', [])
    sec = section(md, 'exitcheck')
    check('**NOT RESOLVED**' in row(md, 'exitcheck') and 'cleanup' in sec and 'dcs.log not closed (baseline' in sec,
          'rev2: exitcheck, open logs without evidence and no normal close note (unresolved, not report) -> NOT RESOLVED', sec)
    rig = os.path.join(root, 'runx3', 'rig'); logs = os.path.join(root, 'runx3', 'dcslogs')
    exitcheck(rig, logs, killed=True, bad=1, close_notes={2: None})
    p, md = readout(root, 'runx3', [])
    check('**FAIL**' in row(md, 'exitcheck'), 'rev2: exit 1 killed (evidence) + exit 2 unresolved -> FAIL (evidence wins)', section(md, 'exitcheck'))
    rig = os.path.join(root, 'runx4', 'rig'); logs = os.path.join(root, 'runx4', 'dcslogs')
    exitcheck(rig, logs, n=2, close_notes={2: None})
    p, md = readout(root, 'runx4', [])
    check('**NO DATA**' in row(md, 'exitcheck'), 'rev2: 2 of 3 exits flown, one unresolved -> NO DATA (a missing exit stays NO DATA)', section(md, 'exitcheck'))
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
    check(('foreground differs' in section(md, 'a2slots') or 'DCS not in front' in section(md, 'a2slots')) and 'PASS' not in row(md, 'a2slots'),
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
    a2(rig, b_sd3=2.9, c_sd3=3.1)
    p, md = readout(root, 'run6', [])
    sec = section(md, 'a1live')
    check('PASS (+ PILOT CHECK' in row(md, 'a1live') and 'ON 3 in' in sec and '-> no kill' in sec,
          'a1live: 3 hitch events in ON, 0 in OFF (p 0.125) -> no KILL, -0.6 ms PASS (I6)', sec)
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'primary (step sd) open' in section(md, 'a2slots'),
          'A2: per-refresh step sd 2.9 vs 3.1 (0.94 x) in both C/B pairs -> primary open -> NOT RESOLVED', section(md, 'a2slots'))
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
    # ---- live-ready 2026-12-08: the remaining outcomes (vbpin NOT RESOLVED, trim2 KILL / NOT RESOLVED, fardepth KILL)
    rig = os.path.join(root, 'run10', 'rig')
    vbpin(rig, gain=0.0); trim2(rig, d2=0, d10=0); fardepth(rig, off=True)
    p, md = readout(root, 'run10', [])
    check('**PASS**' in row(md, 'vbpin') and 'faster not shown' in section(md, 'vbpin'), 'vbpin: no difference, tight CI -> PASS (non-inferior; the gain is the cumulative A/B)', section(md, 'vbpin'))
    check('**KILL**' in row(md, 'trim2') and 'frees nothing' in section(md, 'trim2'), 'trim2: +2 s 0 MB, net 0 MB -> KILL', section(md, 'trim2'))
    check('**KILL**' in row(md, 'fardepth'), 'far depth: a "far depth: off" line -> KILL', section(md, 'fardepth'))
    rig = os.path.join(root, 'run11', 'rig')
    trim2(rig, d2=-80, d10=-80)
    p, md = readout(root, 'run11', [])
    check('**NOT RESOLVED**' in row(md, 'trim2') and 'between PASS' in section(md, 'trim2'), 'trim2: -80 MB (between -100 and -50) -> NOT RESOLVED (was REPORT)', section(md, 'trim2'))
    # ---- live-ready review I6: non-inferiority (+0.3 ms, one-sided 95 % t) for vbpin and a1live
    rig = os.path.join(root, 'run12', 'rig')
    vbpin(rig, gain=-0.1, wob=0.4); a1live(rig, gain=-0.1, wob=0.4)
    p, md = readout(root, 'run12', [])
    check('**NOT RESOLVED**' in row(md, 'vbpin') and 'non-inferiority not shown' in section(md, 'vbpin'),
          'vbpin: +0.1 ms with pair sd ~0.4 -> upper bound over +0.3, lower under 0 -> NOT RESOLVED', section(md, 'vbpin'))
    check('**NOT RESOLVED**' in row(md, 'a1live') and 'non-inferiority not shown' in section(md, 'a1live'),
          'a1live: +0.1 ms with pair sd ~0.4 -> NOT RESOLVED', section(md, 'a1live'))
    rig = os.path.join(root, 'run13', 'rig')
    vbpin(rig, gain=-0.25); a1live(rig, gain=-0.25)
    p, md = readout(root, 'run13', [])
    check('**KILL**' in row(md, 'vbpin'), 'vbpin: +0.25 ms with a tight CI (lower bound above 0) -> KILL (slower for sure)', section(md, 'vbpin'))
    check('**KILL**' in row(md, 'a1live'), 'a1live: +0.25 ms with a tight CI -> KILL', section(md, 'a1live'))
    rig = os.path.join(root, 'run14', 'rig')
    a1live(rig, gain=0.0)
    p, md = readout(root, 'run14', [])
    check('PASS (+ PILOT CHECK' in row(md, 'a1live') and 'faster not shown' in section(md, 'a1live'),
          'a1live: no difference, tight CI -> PASS (non-inferior)', section(md, 'a1live'))
    # ---- rev13: the shared worker-failure pattern (cheeky_lines.py): the DLSS 5 latch is not a worker kill, the worker's line is
    T15 = T + 15000
    rig = os.path.join(root, 'run14b', 'rig')
    a1live(rig, ck_add=[f'{ts(T15 + 150)} [T1] DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 '
                        f'result=0xBAD00005 deviceRemovedReason=0x00000000; the game\'s DLSS image is used without DLSS 5',
                        f'{ts(T15 + 151)} [T1] DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures'])
    p, md = readout(root, 'run14b', [])
    # rev15 (block5's latch rule for a1live): the latch at block 4's mark leaves 3 blocks (under 2 clean pairs): NOT RESOLVED
    # naming the latch (rev13 expected PASS on all 12 blocks); still never a worker KILL
    check('**NOT RESOLVED**' in row(md, 'a1live') and '- kill:' not in section(md, 'a1live') and 'the DLSS 5 latch cut the start' in section(md, 'a1live'),
          'rev13/rev15: a1live, Cheeky\'s DLSS 5 latch ("DLSS-NR stopped for this session") in block 4 -> not a worker KILL; NOT RESOLVED naming the latch (rev15)', section(md, 'a1live'))
    rig = os.path.join(root, 'run14c', 'rig')
    a1live(rig, ck_add=[f'{ts(T15 + 150)} [T2] DCS transport worker: a deferred done waiter gave up after 60 s: DCS\'s ready value never came (1)'])
    p, md = readout(root, 'run14c', [])
    check('**KILL**' in row(md, 'a1live') and '- kill: ' in section(md, 'a1live') and 'DCS transport worker: a deferred done waiter gave up' in section(md, 'a1live'),
          'rev13: a1live, the worker\'s own give-up line -> KILL', section(md, 'a1live'))
    # ---- run 15: A2 as four starts C B B C (method audit 2026-12-09): arm A dropped, C is the guard reference
    import shutil
    rig = os.path.join(root, 'run15', 'rig')
    a2(rig)
    for d in os.listdir(rig):
        if d.startswith('a2slots_a2_a'):
            shutil.rmtree(os.path.join(rig, d))
    p, md = readout(root, 'run15', [])
    sec = section(md, 'a2slots')
    check('four starts C B B C' in sec and 'not flown' not in sec and ('PASS' in row(md, 'a2slots') or 'NOT RESOLVED' in row(md, 'a2slots')),
          'A2 with only C1 B1 B2 C2 flown: read as four starts, no "not flown" NO DATA', sec)

    def four(rig_, **kw):
        a2(rig_, **kw)
        for d in os.listdir(rig_):
            if d.startswith('a2slots_a2_a'):
                shutil.rmtree(os.path.join(rig_, d))
    # ---- fable strategy audit 2026-12-09 (fg.md c1): per-refresh step in both arms, latency guard, C B B C
    rig = os.path.join(root, 'run16', 'rig')
    four(rig, b_sd1=4.5, c_sd1=3.2)
    p, md = readout(root, 'run16', [])
    sec = section(md, 'a2slots')
    check('**PASS (+ PILOT CHECK)**' in row(md, 'a2slots') and '1.41 x' in sec and 'not judged' in sec,
          'A2 C B B C: real-frame judder sd (41 a=1) B 4.5 vs C 3.2 = 1.41 x (slots decouple real frames: the old primary KILLED) is a report; '
          'the per-refresh step 0.83 x passes', sec)
    rig = os.path.join(root, 'run17', 'rig')
    four(rig, c_a3=False)
    p, md = readout(root, 'run17', [])
    sec = section(md, 'a2slots')
    cut = os.path.join(root, 'run17', 'readout', 'a2slots-a2_c1-clean.log')
    ms = [float(l.split(' ms=')[1].split()[0]) for l in open(cut, encoding='utf-8')] if os.path.exists(cut) else []
    check('**PASS (+ PILOT CHECK)**' in row(md, 'a2slots') and "judder.py 'today' model on C's clean windows" in sec and '0.83 x' in sec,
          'A2: C without record 41 a=3 -> C\'s per-refresh step from judder.py on C\'s clean windows (stub 3.0 ms) -> 0.83 x PASS', sec)
    check(ms and min(ms) >= 30000 + 1000 * 5 and max(ms) <= 330000,
          'A2: judder.py gets C\'s flight log cut to its clean windows (its time range; settle dropped)', f'{len(ms)} lines {ms[:1]} {ms[-1:]}')
    rig = os.path.join(root, 'run18', 'rig')
    four(rig, lead_b=90.0)
    p, md = readout(root, 'run18', [])
    sec = section(md, 'a2slots')
    check('**KILL**' in row(md, 'a2slots') and 'latency' in sec.split('kill (both pairs agree)')[-1] and 'p95 +20.0 ms -> kill' in sec,
          'A2: told lead +20 ms in both pairs (p95 over C + 15) -> KILL on latency although the step passes', sec)
    rig = os.path.join(root, 'run19', 'rig')
    four(rig, lead_b=77.0)
    p, md = readout(root, 'run19', [])
    sec = section(md, 'a2slots')
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'latency => OPEN (PILOT CHECK' in sec,
          'A2: told lead +7 ms (p50 over C + 5, p95 under C + 15) -> latency open -> NOT RESOLVED with a pilot check', sec)
    rig = os.path.join(root, 'run20', 'rig')
    four(rig, lead=False)
    p, md = readout(root, 'run20', [])
    sec = section(md, 'a2slots')
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'not measured, no PASS' in sec,
          'A2: no told-lead records -> latency not measured -> no PASS (NOT RESOLVED)', sec)
    # ---- fg.md c3: far depth needs the HUD inside a focus view (Quad Views' overlay coverage at the captures)
    rig = os.path.join(root, 'run21', 'rig')
    fardepth(rig, cov=(0.03, 0.0, 0.9))
    p, md = readout(root, 'run21', [])
    check('NO DATA (HUD not in focus)' in row(md, 'fardepth') and '1 of 3' in section(md, 'fardepth') and 'NOT in a focus view' in section(md, 'fardepth'),
          'far depth: the HUD in a focus view in 1 of 3 captures (0.03 / 0.00 / 0.90 %) -> NO DATA (HUD not in focus), not PILOT CHECK', section(md, 'fardepth'))
    rig = os.path.join(root, 'run22', 'rig')
    fardepth(rig, qvlog=False)
    p, md = readout(root, 'run22', [])
    check('NO DATA (HUD focus not known)' in row(md, 'fardepth'), 'far depth: no Quad Views coverage line -> NO DATA (HUD focus not known)', section(md, 'fardepth'))
    rig = os.path.join(root, 'run23', 'rig')
    fardepth(rig, cov=(0.6, 0.02, 0.7))
    p, md = readout(root, 'run23', [])
    check('**PILOT CHECK**' in row(md, 'fardepth') and 'HUD in a focus view in 2 of 3' in section(md, 'fardepth'),
          'far depth: the HUD in a focus view in 2 of 3 captures -> PILOT CHECK', section(md, 'fardepth'))
    # ---- fg.md c1 problems 2 / 4 / 5 (2026-12-09): sharpness, the 3-min scout, fall-backs
    sec16 = section(readout(root, 'run16', [])[1], 'a2slots')
    check('sharpness C1/B1: detail retained B / C = 1.000' in sec16 and 'sharpness => PASS' in sec16 and 'fall-back' in sec16,
          'A2: fine detail retained B / C = 1.00 over 3 captures per start -> sharpness pass, fall-backs printed (old reader: no sharpness)', sec16)
    rig = os.path.join(root, 'run24', 'rig')
    four(rig, detail_b=0.90)
    p, md = readout(root, 'run24', [])
    sec = section(md, 'a2slots')
    check('**KILL**' in row(md, 'a2slots') and 'detail retained B / C = 0.900' in sec and 'sharpness => KILL' in sec,
          'A2: B keeps 0.90 of C\'s fine detail in both pairs (< 0.93) -> KILL on sharpness although step and latency pass', sec)
    rig = os.path.join(root, 'run25', 'rig')
    four(rig, detail_b=0.95)
    p, md = readout(root, 'run25', [])
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'sharpness => OPEN' in section(md, 'a2slots'),
          'A2: detail retained 0.95 (between 0.93 and 0.97) -> sharpness open -> NOT RESOLVED', section(md, 'a2slots'))
    rig = os.path.join(root, 'run26', 'rig')
    four(rig, caps=2)
    p, md = readout(root, 'run26', [])
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'under 3 complete captures' in section(md, 'a2slots'),
          'A2: 2 captures per start -> detail retained not measured, no PASS', section(md, 'a2slots'))
    rig = os.path.join(root, 'run27', 'rig')
    four(rig, fell_b=(3, 2))
    p, md = readout(root, 'run27', [])
    sec = section(md, 'a2slots')
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'fall-back => OPEN' in sec,
          'A2: 3 and 2 fall-backs (40 a=2) in ~5 min of B1 / B2 (> 1 per 5 min in both) -> NOT RESOLVED', sec)
    rig = os.path.join(root, 'run28', 'rig')
    four(rig, fell_b=(3, 0))
    p, md = readout(root, 'run28', [])
    check('**PASS (+ PILOT CHECK)**' in row(md, 'a2slots') and 'only a2_b1 over the limit' in section(md, 'a2slots'),
          'A2: fall-backs over the limit in B1 only -> a report, the PASS stands', section(md, 'a2slots'))
    # ---- a2c (pre-registered 2026-12-10): engagement, B's measured real-frame gain over C must reach +2.5 % in a pair
    check('engagement (a2c, pre-registered): B real frames over C C1/B1 +10.0 %, C2/B2 +10.0 %' in sec16 and '-> exercised' in sec16,
          'A2 a2c: B +10 % real frames in both pairs -> exercised, the verdict is the criteria\'s', sec16)
    for rn, kw, want_, note_, what in (
            ('run42', {'b_gain': (0.0, 0.0)}, '**NOT RESOLVED**', 'free cadence did not change the schedule', 'B = C fps in both pairs -> NOT RESOLVED although every criterion passes'),
            ('run43', {'b_gain': (2.0, 0.0), 'b_sd3': 3.3}, '**NOT RESOLVED**', 'step sd kill, latency pass',
             'B +2 / +0 % (< +2.5 % in both) and step sd B 3.3 vs C 3.0 -> no KILL, NOT RESOLVED (the kill is printed)'),
            ('run44', {'b_gain': (4.0, 0.0)}, '**PASS (+ PILOT CHECK)**', 'C1/B1 +4.0 %, C2/B2 +0.0 %', 'B +4 % in one pair -> exercised, the PASS stands'),
            ('run45', {'b_gain': (8.0, 8.0), 'b_sd3': 3.3}, '**KILL**', '-> exercised', 'B +8 % and step sd B >= C in both pairs -> KILL stands')):
        rig = os.path.join(root, rn, 'rig')
        four(rig, **kw)
        p, md = readout(root, rn, [])
        check(want_ in row(md, 'a2slots') and note_ in section(md, 'a2slots'), f'A2 a2c engagement: {what}', section(md, 'a2slots'))

    def scout(rig_, two=20, three=25, cad=True):
        d = arm_dir(rig_, 'a2scout', 'a2_scout', visibRange='medium', visibRangeFrom='pilot profile', keepDcsFront=False); t0 = T + 9000
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 60 * k, f'win {k + 1} a2 scout') for k in range(3)] + [(t0 + 210, 'end')]
        ev = [perf(t0 + 30 + 2 * k, 45.0) for k in range(90)] + [se(t0 + 30 + 2 * k, 24000 + (10 if k % 2 else -10)) for k in range(90)]
        recs = [(1.0, 'adaptive_switch', 41, 0, 0, 0)] + ([(k + 0.65, 'adaptive_throughput', 6, (two << 16) | (three << 32), 0, 0) for k in range(30, 210)] if cad else [])
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
    for rn, kw, want_, what in (('run29', {}, '**GO (fly a2slots)**', '2X 0.44 / 3X 0.56 -> GO'),
                                ('run30', {'two': 1, 'three': 44}, '**STOP (pinned at 3X', '3X 0.98 of the seconds -> STOP (pinned at 3X: re-pick the scene)'),
                                ('run31', {'two': 44, 'three': 1}, '**STOP (pinned at 2X', '2X 0.98 -> STOP (pinned at 2X)'),
                                ('run32', {'cad': False}, '**NO DATA**', 'no cadence record -> NO DATA')):
        rig = os.path.join(root, rn, 'rig')
        scout(rig, **kw)
        p, md = readout(root, rn, [])
        check(want_ in row(md, 'a2scout'), f'A2 scout (3 min of C): {what} (old reader: no a2scout row)', section(md, 'a2scout'))
    # scout2 (fable 2026-12-09, CHANGED AFTER SEEING DATA 1228 / 1717): a pinned arm C is judged by the free-cadence planner model
    # (tools\fgpace\step0.py grid g3, central and --p90). The stub next to judder_stub.py answers from step0_stub.json.
    write(root, 'step0.py', STEP0_STUB)
    mix, cap = {'2': 55, '3': 45}, {'2': 9, '3': 91}
    for rn, cfg, want_, note_, what in (
            ('run33', {'central': [20.0, mix], 'p90': [12.0, {'2': 40, '3': 60}]}, '**GO (model scout, unvalidated: step0 free-cadence model, never checked against a flight)**',
             'second cadence 0.31 of the time', 'pinned at 3X, model +20 % / +12 % with 2X and 3X mixed (p90 2X: 40 % of frames = 31 % of the time) -> GO (model scout, unvalidated)'),
            # a2c (2026-12-10): rev14 read run39 STOP (second cadence 0.10 < 0.15); the amended floor is 0.05 of the time
            ('run39', {'central': [11.5, {'1': 18, '2': 79}], 'p90': [7.6, {'1': 18, '2': 79}]}, '**GO (model scout, unvalidated', 'second cadence 0.10 of the time, need >= 0.05',
             'a2c: 1X 19 % of the frames = 10 % of the time, gain +11.5 / +7.6 % -> GO (rev14 said STOP at 0.15)'),
            ('run40', {'central': [15.41, {'1': 1833, '2': 5074, '3': 46}], 'p90': [10.84, {'1': 1321, '2': 5583, '3': 49}]}, '**GO (model scout, unvalidated',
             'scout2 as amended a2c', 'a2c: the 20261210-1003 step0 outputs (2X base, +15.4 / +10.8 %, 1X 0.15 / 0.10 of the time) -> GO'),
            ('run41', {'central': [4.0, {'1': 8, '2': 92}], 'p90': [3.0, {'1': 6, '2': 94}]}, '**STOP (pinned at 3X', 'at a cap',
             'a2c: 2X base, gain +4 / +3 % (< +5 %) -> STOP (the gain clause binds)'),
            ('run34', {'central': [20.0, mix], 'p90': [12.0, {'2': 2, '3': 98}]}, '**STOP (pinned at 3X', 'second cadence 0.01 of the time, need >= 0.05',
             'a2c: the pessimistic model at one cadence (2X 0.01 of the time) although it states +12 % -> STOP (a gain the mix does not explain)'),
            ('run35', {'central': [2.0, mix], 'p90': [1.0, mix]}, '**STOP (pinned at 3X', 'at a cap', 'pinned at 3X, model gain +2 % / +1 % (< +5 %) -> STOP'),
            ('run36', {'central': [20.0, mix]}, '**STOP (pinned at 3X', 'free-cadence model not run (p90)', 'pinned at 3X, the --p90 model run fails -> STOP, reason printed'),
            ('run37', None, '**STOP (pinned at 3X', 'free-cadence model not run (central)', 'pinned at 3X, no model output -> STOP as before, reason printed')):
        cf = os.path.join(root, 'step0_stub.json')
        if os.path.exists(cf):
            os.remove(cf)
        if cfg is not None:
            write(root, 'step0_stub.json', json.dumps(cfg))
        rig = os.path.join(root, rn, 'rig')
        scout(rig, two=1, three=44)
        p, md = readout(root, rn, [])
        check(want_ in row(md, 'a2scout') and note_ in section(md, 'a2scout'), f'A2 scout2: {what}', section(md, 'a2scout'))
        check(('post-hoc rule: scout2' in section(md, 'a2scout')) == want_.startswith('**GO'),
              f'A2 scout2 rev14: the item names "post-hoc rule: scout2" only when the model decided ({rn})', section(md, 'a2scout'))
    rig = os.path.join(root, 'run38', 'rig')
    scout(rig)
    p, md = readout(root, 'run38', [])
    check('**GO (fly a2slots)**' in row(md, 'a2scout') and 'free-cadence model' not in section(md, 'a2scout') and 'post-hoc rule' not in section(md, 'a2scout'),
          'A2 scout2: a measured 2X / 3X mix is GO without the model (rule unchanged)', section(md, 'a2scout'))
    os.remove(os.path.join(root, 'step0.py'))
    if os.path.exists(os.path.join(root, 'step0_stub.json')):
        os.remove(os.path.join(root, 'step0_stub.json'))
    # gen-block3 / run-block3: the scout flies first, a2slots carries the captures
    pl = json.load(open(os.path.join(HERE, 'plan3.json'), encoding='utf-8-sig'))
    names = [it['name'] for it in pl['blocks']['block3']['items']]
    s3 = json.load(open(os.path.join(HERE, 'block3', 'a2slots.json'), encoding='utf-8-sig'))
    ncap = [sum(1 for x in a['schedule'] if x['do'] == 'capture' and x.get('tag', '').startswith('a2_')) for a in s3['arms']]
    check(names[:2] == ['a2scout', 'a2slots'] and ncap == [3, 3, 3, 3],
          'gen-block3: a2scout before a2slots in plan3; 3 a2 captures in every a2slots start', f'{names} {ncap}')
    rb3 = open(os.path.join(HERE, 'run-block3.ps1'), encoding='utf-8').read()
    check("Invoke-Block3 'a2scout'" in rb3 and "\\*\\*GO\\b" in rb3 and "$expect['a2scout']" in open(os.path.join(HERE, 'run-block1.ps1'), encoding='utf-8').read(),
          'run-block3: flies the scout alone first and gates a2slots on its GO row; run-block1 checks the scout scenario')
# ---- r9c: --early (the rig watchdog's in-flight check), one OK and one ABORT case per item
import glob  # noqa: E402
sys.path.insert(0, HERE)
import early_testlib as et  # noqa: E402
import readout_block3 as r3e  # noqa: E402


def early3(what, item, arm_name, builder, folder, now_s, want_code, contains, prep=None):
    tmp = tempfile.mkdtemp(prefix='rb3e_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    builder(rig)
    d = os.path.join(rig, folder)
    if prep:
        prep(d)
    e = et.snap(d, DAY + dt.timedelta(seconds=now_s))
    code, out = et.early_run(r3e.main, e, item, '--arm-name', arm_name)
    check(code == want_code and contains in out, f'early {item} {arm_name}: {what} -> exit {want_code} (got {code}: {out[:300]})')


def _drop_ofxr(d):
    for p in glob.glob(os.path.join(d, 'ofxr-bridge-flight-*.log')):
        os.remove(p)


def _shot_times(t):
    def f(d):
        for k in range(1, 4):
            at = (DAY + dt.timedelta(seconds=t + 60 * k - 5)).timestamp(); os.utime(os.path.join(d, f'hud{k}.png'), (at, at))
        with open(os.path.join(d, 'DcsQvCull.log'), 'a', encoding='utf-8') as fh:     # the fixture has no perf lines; a flight has
            fh.write(''.join(f'{ts(t + 30 + 2 * i)} {perf(t + 30 + 2 * i)[1]}' + chr(10) for i in range(90)))
    return f


A2B1 = T + 4000 + 700
early3('B start: 40 + 42 configured, cadence seconds in 3 closed windows', 'a2slots', 'a2_b1', lambda r: a2(r), f'a2slots_a2_b1_{ST}_off', A2B1 + 30 + 150 + 10, 0, 'cadence seconds')
early3('C start read as B (42 absent)', 'a2slots', 'a2_b1', lambda r: a2(r), f'a2slots_a2_c1_{ST}_off', T + 4000 + 1400 + 190, 3, 'keys not confirmed')
early3('no OFXR flight log', 'a2slots', 'a2_b1', lambda r: a2(r), f'a2slots_a2_b1_{ST}_off', A2B1 + 190, 3, 'no OFXR flight log records', prep=_drop_ofxr)
FD = T + 17000
early3('mask on, frames > 0, hud1 / hud2 captures complete', 'fardepth', 'fardepth', lambda r: fardepth(r), f'fardepth_fardepth_{ST}_off', FD + 190, 0, 'EARLY OK', prep=_shot_times(FD))
early3('hud2 shot 75 s old, no capture', 'fardepth', 'fardepth', lambda r: fardepth(r, caps=1), f'fardepth_fardepth_{ST}_off', FD + 190, 3, 'hud2: window shot', prep=_shot_times(FD))
TR = T + 19000
early3('the trim fired at FLY +180 s', 'trim2', 'trim2_on', lambda r: trim2(r), f'trim2_trim2_on_{ST}_off', TR + 240, 0, 'trim fired at FLY +180 s')
early3('no trim line by FLY +240 s', 'trim2', 'trim2_on', lambda r: trim2(r, at=400), f'trim2_trim2_on_{ST}_off', TR + 240, 3, 'TrimAfterFlySec not applied')
early3('control start without trim lines', 'trim2', 'trim2_ctl', lambda r: trim2(r), f'trim2_trim2_ctl_{ST}_off', T + 18000 + 240, 0, 'EARLY OK')

def _as_scout(drop_cadence=False):
    def f(d):
        p = os.path.join(d, 'marks.tsv'); s = open(p, encoding='utf-8').read().replace(' a2 c\n', ' a2 scout\n'); open(p, 'w', encoding='utf-8').write(s)
        if drop_cadence:
            for q in glob.glob(os.path.join(d, 'ofxr-bridge-flight-*.log')):
                ls = [l for l in open(q, encoding='utf-8').read().splitlines() if 'adaptive_throughput' not in l]
                open(q, 'w', encoding='utf-8').write(chr(10).join(ls) + chr(10))
    return f


early3('scout (C keys): cadence seconds in 3 closed windows', 'a2scout', 'a2_scout', lambda r: a2(r), f'a2slots_a2_c1_{ST}_off', T + 4000 + 1400 + 190, 0, 'cadence seconds', prep=_as_scout())
early3('scout without adaptive_throughput records', 'a2scout', 'a2_scout', lambda r: a2(r), f'a2slots_a2_c1_{ST}_off', T + 4000 + 1400 + 190, 3, 'no cadence second', prep=_as_scout(True))

# ---- fdpair (fable 2026-12-09 night; rev14 2026-12-10: veto only, a real reference, compared up to the camera lists' divergence)
_D0 = dt.datetime(2026, 12, 9, 17, 0, 0)


def fd_start(root, name, cov, mask, mission='census_germany_low.miz', cams=(0, 15), samples=30, scenario='fardepth', ini_mask='auto', labels=None):
    """cov: {offset s of the Quad Views line since the first mark: pct}; cams: camera (orbit) marks' offsets (labels: their
    texts after "orbit seq N"); ini_mask: [Perception] FarDepthOverlayMask in engine-ini-flown.ini ('auto' = 1 / 0 by mask,
    '' = key absent, None = no file); scenario: run.json scenario."""
    d = os.path.join(root, name); os.makedirs(d)
    lab = labels or ['F2', 'F1', 'F1 again', 'F1 again', 'F1 again'][:len(cams)]
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{(_D0 + dt.timedelta(seconds=o)).isoformat()}\t0\torbit seq {i + 1} {lab[i]}\n' for i, o in enumerate(cams)))
    write(d, 'run.json', json.dumps({'run': name, 'scenario': scenario, 'arm': name}))
    im = ('1' if mask else '0') if ini_mask == 'auto' else ini_mask
    if im is not None:
        write(d, 'engine-ini-flown.ini', '[Perception]\n' + (f'FarDepthOverlayMask={im}\n' if im != '' else 'FarDepth=1\n'))
    write(d, 'dcs.log', f'2026-12-09 16:00:00.000 INFO    Dispatcher (Main): loadMission E:/missions/{mission}\n')
    write(d, 'DcsQvCull.log', '17:00:00.000 far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes\n' if mask else '17:00:00.000 far depth: on\n')
    write(d, 'qv_Quad-Views-Foveated.log', ''.join(
        f'{(_D0 + dt.timedelta(seconds=o)):%Y-%m-%d %H:%M:%S}: DCSVR Far depth: 1300 frames, 1300 warped; overlay coverage 1300 frames, {pc:.2f}% of the focus view drawn by overlays ({samples} samples, 0 above 40%)\n'
        for o, pc in sorted(cov.items())))
    return d


with tempfile.TemporaryDirectory() as fdroot:
    flown_m = {5: 0.67, 35: 0.65, 65: 0.91, 95: 0.92, 125: 0.93}
    m = fd_start(fdroot, 'm', flown_m, True)
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'p2', {5: 0.69, 35: 0.58, 66: 0.91, 95: 0.90, 125: 0.95}, False))
    check(st is None and 'all within 0.05 points' in n[-1] and 'never makes a GO' in n[-1] and 'camera command in the window' in n[0],
          'fdpair rev14: three steady windows within 0.05 points -> no verdict (a note: agreement), never a GO; the F2 -> F1 windows are not compared', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'p1', {5: 0.69, 35: 0.58, 65: 0.91, 95: 0.03, 125: 0.00}, False))
    check(st is None and '1 window(s) compared' in n[-1], 'fdpair: one steady window (the reference left the cockpit) -> no veto', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pb', {65: 0.91, 95: 0.60, 125: 0.93}, False))
    check(st and st.startswith('NO-GO') and '+95 s: +0.32 points' in n[-1], 'fdpair: a steady window 0.32 points apart -> NO-GO (veto)', f'{st} {n}')
    st, n = r3e.fd_pair(fd_start(fdroot, 'm0', {65: 0.91, 95: 0.01, 125: 0.93}, True), fd_start(fdroot, 'pc', {65: 0.91, 95: 0.92, 125: 0.93}, False))
    check(st and st.startswith('NO-GO') and 'HUD in the pair but not in the mask' in n[-1], 'fdpair: HUD in the pair\'s window, none in the mask\'s -> NO-GO (veto)', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pm', {65: 0.91, 95: 0.84, 125: 0.93}, False))
    check(st is None and 'no veto' in n[-1] and 'all within' not in n[-1], 'fdpair: one window 0.08 apart (between 0.05 and 0.15) -> no veto, no agreement said', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'px', flown_m, True, ini_mask='0'))
    check(st is None and 'has the mask on' in n[0], 'fdpair: a reference whose log shows the mask on is refused', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pn', flown_m, False, mission='census_f4_germany_f2.miz'))
    check(st is None and 'missions differ' in n[0], 'fdpair: another mission is not compared', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'ps', {65: 0.91, 95: 0.92, 125: 0.93}, False, samples=4))
    check(st is None and '30 / 4 samples' in n[0], 'fdpair: windows with too few samples are not compared', f'{st} {n}')
    # rev14: the reference must be a mask-off start of the SAME plan
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pa', {65: 0.91, 95: 0.60, 125: 0.93}, False, scenario='a2scout'))
    check(st is None and 'not a start of the same plan' in n[0] and "'a2scout'" in n[0],
          'fdpair rev14: an a2scout start (the 1708 vs 1228 reference) is not a reference, even where it would veto', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pi', {65: 0.91, 95: 0.60, 125: 0.93}, False, ini_mask=''))
    check(st is None and 'FarDepthOverlayMask=(absent)' in n[0], 'fdpair rev14: a reference whose flown ini does not state FarDepthOverlayMask=0 is refused', f'{st} {n}')
    st, n = r3e.fd_pair(m, fd_start(fdroot, 'pj', {65: 0.91, 95: 0.60, 125: 0.93}, False, ini_mask=None))
    check(st is None and 'no engine-ini-flown.ini' in n[0], 'fdpair rev14: a reference without its flown ini is refused', f'{st} {n}')
    # rev14: windows only up to the first point where the camera-mark lists differ (label + offset within 2 s)
    mc = fd_start(fdroot, 'mc', {65: 0.91, 95: 0.92, 125: 0.93, 155: 0.93}, True, cams=(0, 15, 100))
    st, n = r3e.fd_pair(mc, fd_start(fdroot, 'pd', {65: 0.91, 95: 0.92, 125: 0.40, 155: 0.20}, False, cams=(0, 15, 110)))
    check(st is None and 'camera marks diverge at +100.0 s' in n[0] and '2 later window(s) not compared' in n[0] and '+125 s' not in n[0].split('; not compared')[0],
          'fdpair rev14: the third camera mark 10 s apart -> the windows from +100 s on are not compared (the +125 / +155 s differences cannot veto)', f'{st} {n}')
    st, n = r3e.fd_pair(mc, fd_start(fdroot, 'pe', {65: 0.91, 95: 0.92, 125: 0.93, 155: 0.40}, False, cams=(0, 15, 101)))
    check(st and st.startswith('NO-GO') and 'camera marks identical' in n[0], 'fdpair rev14: camera marks within 2 s and the same labels -> compared past the third mark: the +155 s window 0.53 points apart vetoes', f'{st} {n}')
    st, n = r3e.fd_pair(mc, fd_start(fdroot, 'pf', {65: 0.91, 95: 0.92, 125: 0.40}, False, cams=(0, 15, 100), labels=['F2', 'F1', 'F10']))
    check(st is None and 'camera marks diverge at +100.0 s' in n[0] and '"orbit seq 3 F10"' in n[0], 'fdpair rev14: the same offset with another label diverges too', f'{st} {n}')
    st, n = r3e.fd_pair(mc, fd_start(fdroot, 'pg', {65: 0.91, 95: 0.92, 125: 0.40}, False, cams=(0, 15)))
    check(st is None and 'only in the mask start' in n[0], 'fdpair rev14: a camera mark only one start has is a divergence', f'{st} {n}')
    check('per eye: not available' in n[0], 'fdpair rev14: per eye is said to be not available (one coverage value for both focus views)', n[0])

# ---- rev14 (pre-registered): a2slots prints the scout model's predicted gain next to B's measured gain, flags > 50 % relative
class _FakeCtx:
    def __init__(self, scout):
        self.scout = scout
        self.a = type('A', (), {'scout_run': ''})()

    def newest(self, scen, arm):
        return [self.scout] if (scen, arm) == ('a2scout', 'a2_scout') and self.scout else []


_saved = (r3e.a2_scout_model, r3e.scout_windows)
try:
    r3e.scout_windows = lambda arm: ([], [])
    r3e.a2_scout_model = lambda c, it, arm, clean, tags=None: (True, [], {'central': 20.0, 'p90': 12.0})
    _got = lambda fc1, fb1, fc2, fb2: {'a2_c1': {'fps': fc1}, 'a2_b1': {'fps': fb1}, 'a2_c2': {'fps': fc2}, 'a2_b2': {'fps': fb2}}
    n = r3e.a2_model_check(_FakeCtx('X:/rig/a2scout_a2_scout_1209-1719_off'), _got(30.0, 36.0, 30.0, 35.4))     # +20 %, +18 %
    check(len(n) == 1 and 'predicts real frames +20.0 % (central; p90 +12.0 %)' in n[0] and 'C1/B1 +20.0 %' in n[0] and 'agrees within 50% relative' in n[0] and 'mean +19.0 %' in n[0],
          'rev14 model check: B +19 % against the model +20 % -> agrees (report line)', str(n))
    n = r3e.a2_model_check(_FakeCtx('X:/rig/a2scout_a2_scout_1209-1719_off'), _got(30.0, 32.4, 30.0, 32.4))     # +8 %
    check('MODEL DISAGREES' in n[0] and '|+8.0 - +20.0| = 12.0 points > 50% of the prediction, 10.0' in n[0],
          'rev14 model check: B +8 % against the model +20 % (12 points > 10) -> MODEL DISAGREES', str(n))
    n = r3e.a2_model_check(_FakeCtx(None), _got(30.0, 36.0, 30.0, 35.4))
    check('no a2scout start found' in n[0] and 'B measured real-frame gain C1/B1 +20.0 %' in n[0], 'rev14 model check: no scout start -> said, B\'s gain still printed', str(n))
    r3e.a2_scout_model = lambda c, it, arm, clean, tags=None: (False, ['free-cadence model not run: tools/fgpace/step0.py not found'], {})
    n = r3e.a2_model_check(_FakeCtx('X:/rig/a2scout_a2_scout_1209-1719_off'), _got(30.0, 36.0, 30.0, 35.4))
    check('the model did not run on the scout start' in n[0] and 'step0.py not found' in n[0], 'rev14 model check: the model not run -> said', str(n))
finally:
    r3e.a2_scout_model, r3e.scout_windows = _saved
check(r3e.time_shares({2: 55, 3: 45}) == {2: 110 / 245, 3: 135 / 245}, 'rev14 time_shares: N x frames over the sum', str(r3e.time_shares({2: 55, 3: 45})))

# ---- rev15 (2026-12-10)
import contextlib, io, shutil  # noqa: E402
import readout_block2 as r2e  # noqa: E402


def _main3(root, run, extra=()):
    """readout_block3.main in-process (so a test can patch one of its functions) -> (row text, md)."""
    out = os.path.join(root, run, 'readout-block3.md')
    with contextlib.redirect_stdout(io.StringIO()):
        r3e.main(['--run', os.path.join(root, run), '--repo', REPO, '--plan', os.path.join(root, 'plan3.json'), '--out', out,
                  '--dcs-logs', os.path.join(root, run, 'dcslogs'), '--judder', os.path.join(root, 'judder_stub.py')] + list(extra))
    return open(out, encoding='utf-8').read()


def _utf16(d, rel, text):
    """The rig's engine ini copies are UTF-16 LE with a BOM (20261209-* runs: every engine-ini-flown.ini / -end.ini)."""
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as fh:
        fh.write(b'\xff\xfe' + text.replace('\n', '\r\n').encode('utf-16-le'))
    return p


# item 1: flown_mask reads a UTF-16 LE engine-ini-flown.ini (was UTF-8 only: every real reference read "(absent)")
with tempfile.TemporaryDirectory() as r15:
    m16 = fd_start(r15, 'm16', {65: 0.91, 95: 0.92, 125: 0.93}, True, ini_mask=None)
    _utf16(m16, 'engine-ini-flown.ini', '[General]\nPerceptionOnly=0\n[Perception]\nDepthGrid=0\nFarDepthOverlayMask=1\n')
    p16 = fd_start(r15, 'p16', {65: 0.91, 95: 0.60, 125: 0.93}, False, ini_mask=None)
    _utf16(p16, 'engine-ini-flown.ini', '[Perception]\nFarDepthOverlayMask=0 ; the reference\n')
    check(r3e.flown_mask(m16) == '1' and r3e.flown_mask(p16) == '0',
          'rev15 #1: flown_mask reads a UTF-16 LE flown ini (BOM) -> 1 / 0 (UTF-8-only read: "" = absent)', f'{r3e.flown_mask(m16)!r} {r3e.flown_mask(p16)!r}')
    st, n = r3e.fd_pair(m16, p16)
    check(st and st.startswith('NO-GO') and 'not a reference' not in ' '.join(n),
          'rev15 #1: a UTF-16 reference with FarDepthOverlayMask=0 is accepted (vetoes here), not refused as "(absent)"', f'{st} {n}')
    p16b = fd_start(r15, 'p16b', {65: 0.91, 95: 0.60, 125: 0.93}, False, ini_mask=None)
    _utf16(p16b, 'engine-ini-flown.ini', '[Perception]\nFarDepth=1\n')
    st, n = r3e.fd_pair(m16, p16b)
    check(st is None and 'FarDepthOverlayMask=(absent)' in n[0], 'rev15 #1: a UTF-16 flown ini without the key still reads (absent)', f'{st} {n}')
_A1708 = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1708\rig\fardepth_fardepth_1209-1710_off'
if os.path.isdir(_A1708):
    check(r3e.flown_mask(_A1708) == '1', 'rev15 #1: the 1708 mask start\'s own flown ini (UTF-16) reads FarDepthOverlayMask=1', repr(r3e.flown_mask(_A1708)))
else:       # rev16 (review 14 #10): a missing real-data folder is said, not a silent pass
    print(f'SKIP rev15 #1: the 1708 mask start\'s own flown ini (real data folder missing: {_A1708})')
# rev16 #11: a repeated FarDepthOverlayMask key reads its FIRST value (as before rev15; ini_values keeps the last), UTF-16 and UTF-8
with tempfile.TemporaryDirectory() as r16:
    _utf16(os.path.join(r16, 'u16'), 'engine-ini-flown.ini', '[Perception]\nFarDepthOverlayMask=1\nFarDepthOverlayMask=0\n')
    write(os.path.join(r16, 'u8'), 'engine-ini-flown.ini', '[perception]\nfardepthoverlaymask = 0 ; first\nFarDepthOverlayMask=1\n')
    check(r3e.flown_mask(os.path.join(r16, 'u16')) == '1' and r3e.flown_mask(os.path.join(r16, 'u8')) == '0',
          'rev16 #11: flown_mask reads the first value of a repeated key (UTF-16 and UTF-8, section / key case-insensitive)',
          f'{r3e.flown_mask(os.path.join(r16, "u16"))!r} {r3e.flown_mask(os.path.join(r16, "u8"))!r}')

# item 4: block5's DLSS 5 latch rule for a1live (block 1 off at T15 + 30, 40 s blocks: block k at T15 + 30 + 40 (k - 1))
_NRL = ("[T1] DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 result=0xBAD00005 "
        "deviceRemovedReason=0x00000000; the game's DLSS image is used without DLSS 5")
_NRLOST = ("[T1] DLSS-NR stopped for this session after 1 consecutive failed evaluations view=2477491448272 result=0xBAD00005 "
           "deviceRemovedReason=0x887A0005; the game's DLSS image is used without DLSS 5")
T15 = T + 15000
WDE_A1 = 'watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16'
with tempfile.TemporaryDirectory() as r15:
    plan(os.path.join(r15, 'plan3.json')); write(r15, 'judder_stub.py', JUDDER_STUB)
    for rn, at, line, want_, needles, what in (
            ('l12', T15 + 30 + 40 * 11 + 10, _NRL, 'PASS (+ PILOT CHECK', ['in block 12 a1live off', 'only the 11 block(s) fully before it are judged'],
             'a latch inside block 12: the 11 blocks before it give enough pairs -> judged on them (PASS), the latch named'),
            ('l4', T15 + 150, _NRL, '**NOT RESOLVED**', ['in block 4 a1live off', 'NOT RESOLVED, the DLSS 5 latch cut the start'],
             'the latch at block 4\'s mark (3 blocks before it: under 2 clean pairs) -> NOT RESOLVED naming the latch (rev13 test run14b: PASS on all 12)'),
            ('lost', T15 + 30 + 40 * 11 + 10, _NRLOST, '**KILL**', ['device lost: 0x887A0005', 'a KILL whatever the blocks before it show'],
             'a device-lost latch inside block 12 -> KILL'),
            ('after', T15 + 30 + 40 * 12 + 30, _NRLOST, 'PASS (+ PILOT CHECK', [],
             'a device-lost latch after the last block (exit) -> not inside the blocks: the verdict stands')):
        a1live(os.path.join(r15, rn, 'rig'), ck_add=[f'{ts(at)} {line}'])
        md = _main3(r15, rn)
        check(want_ in row(md, 'a1live') and all(x in section(md, 'a1live') for x in needles), f'rev15 #4 a1live: {what}', row(md, 'a1live') + '\n' + section(md, 'a1live'))
    # a1worker: the latch inside a start's windows (win k a1 on at t0 + 30 + 40 k)
    TB = T + 8000
    for rn, line, want_, needles, what in (
            ('w_lost', _NRLOST, '**KILL**', ['a1_on3: DLSS 5 (DLSS-NR) latch inside the blocks', 'device lost: 0x887A0005'],
             'a device-lost latch inside a1_on3\'s window 2 -> KILL'),
            ('w_cut', _NRL, '**NOT RESOLVED**', ['a1_on3: DLSS 5 (DLSS-NR) latch inside the blocks', 'only the 0 block(s) fully before it are judged',
                                                 '(window 1, the warm-up, not counted)', 'left out (cut by the DLSS 5 latch',
                                                 'NOT RESOLVED, the DLSS 5 latch cut the start(s)'],
             'a latch inside a1_on3\'s window 2 (only window 1 before it, dropped as warm-up: no ON start left) -> NOT RESOLVED naming the latch '
             '(rev16 #7: 0 windows kept, not 1; "cut by the DLSS 5 latch", not "outside cause")')):
        rig = os.path.join(r15, rn, 'rig')
        a1_arms(rig, ['a1_on3', 'a1_off3'], t_base=TB)
        p = os.path.join(rig, f'a1worker_a1_on3_{ST}_off', 'cheeky', 'CheekyFoveatedDLSS.log')
        with open(p, 'a', encoding='utf-8') as fh:
            fh.write(f'{ts(TB + 30 + 40 + 10)} {line}\n')
        md = _main3(r15, rn)
        check(want_ in row(md, 'a1worker') and all(x in section(md, 'a1worker') for x in needles), f'rev15 #4 a1worker: {what}',
              row(md, 'a1worker') + '\n' + section(md, 'a1worker'))
        if rn == 'w_cut':
            check('a1_on3' not in section(md, 'a1worker').split('left out (outside cause)')[1].split('\n')[0] if 'left out (outside cause)' in section(md, 'a1worker') else True,
                  'rev16 #7: the latch-cut start is not listed as "left out (outside cause)"', section(md, 'a1worker'))
    # rev16 #5: a device-lost latch in an OFF start (the worker off: DLSS 5 failed without the lever) -> a note, not a KILL
    rig = os.path.join(r15, 'w_offlost', 'rig')
    a1_arms(rig, ['a1_on3', 'a1_off3'], t_base=TB)
    with open(os.path.join(rig, f'a1worker_a1_off3_{ST}_off', 'cheeky', 'CheekyFoveatedDLSS.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'{ts(TB + 1000 + 30 + 40 * 3 + 10)} {_NRLOST}\n')
    md = _main3(r15, 'w_offlost')
    check('KILL' not in row(md, 'a1worker') and 'a1_off3: device-lost DLSS 5 (DLSS-NR) latch inside the windows' in section(md, 'a1worker')
          and 'note only, not a KILL of the lever (an OFF start' in section(md, 'a1worker'),
          'rev16 #5: a1worker, a device-lost latch in the OFF start a1_off3 -> a note, not a KILL', row(md, 'a1worker') + '\n' + section(md, 'a1worker'))
    # ... and in an ON start of another build than the compared one (block 3's own starts are compared; block 2's on2 is not)
    rig = os.path.join(r15, 'w_build', 'rig')
    a1_arms(rig, ['a1_on3', 'a1_off3'], t_base=TB)
    b2r = os.path.join(r15, 'w_build_b2'); b2rig = os.path.join(b2r, 'rig')
    a1_arms(b2rig, ['a1_on2'], t_base=TB + 5000)
    for d_, h in ((os.path.join(rig, f'a1worker_a1_on3_{ST}_off'), 'aaaa'), (os.path.join(rig, f'a1worker_a1_off3_{ST}_off'), 'aaaa'),
                  (os.path.join(b2rig, f'a1worker_a1_on2_{ST}_off'), 'bbbb')):
        j = json.load(open(os.path.join(d_, 'run.json'), encoding='utf-8')); j['ofxrFlownSha256'] = h; write(d_, 'run.json', j)
    with open(os.path.join(b2rig, f'a1worker_a1_on2_{ST}_off', 'cheeky', 'CheekyFoveatedDLSS.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'{ts(TB + 5000 + 30 + 40 * 3 + 10)} {_NRLOST}\n')
    md = _main3(r15, 'w_build', ['--block2-run', b2r])
    sec_ = section(md, 'a1worker')
    if 'b2:a1_on2' in sec_ and 'builds:' in sec_:
        check('KILL' not in row(md, 'a1worker') and 'a start of another build: not pooled' in sec_,
              'rev16 #5: a1worker, a device-lost latch in an ON start of another build (not pooled) -> a note, not a KILL', row(md, 'a1worker') + '\n' + sec_)
    else:
        print('SKIP rev16 #5 build case: the fixture\'s build stamp did not separate the starts (rb.build_id reads another field)')
    # rev16 #1/#2/#4: a1live cut by the watchdog inside block 6 (its marks end at "block 6 a1live on"; early-now and the watchdog's
    # "at" 20 s into it; the rig's FAILED line 1 s later): a device-lost latch 10 s into block 6 (the open block: block_windows
    # dropped it) -> KILL, kept through the watchdog's abort (the latch before early-now)
    B6 = T15 + 30 + 40 * 5
    WDE = 'watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16'

    def _a1cut(rn, latch_at, cut=True, error=WDE, wd_at=None, failed=None, now=None):
        rig = os.path.join(r15, rn, 'rig')
        a1live(rig, ck_add=[f'{ts(latch_at)} {_NRLOST}'] if latch_at else ())
        d = os.path.join(rig, f'a1live_a1live_{ST}_off')
        if cut:
            rows = open(os.path.join(d, 'marks.tsv'), encoding='utf-8').read().splitlines()
            write(d, 'marks.tsv', '\n'.join([rows[0]] + [x for x in rows[1:] if dt.datetime.fromisoformat(x.split('\t')[0]) <= DAY + dt.timedelta(seconds=B6)]) + '\n')
        if now is not None:
            write(d, os.path.join('early', 'marks.tsv'), f'time\tqpc\tlabel\n{iso(now)}\t0\tearly-now\n')
        j = json.load(open(os.path.join(d, 'run.json'), encoding='utf-8')); j['error'] = error
        if wd_at is not None:
            j['watchdog'] = {'at': iso(wd_at), 'exit': 3, 'out': 'EARLY ABORT: ' + error.split(': ', 1)[-1]}
        write(d, 'run.json', j)
        if failed is not None:
            with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
                fh.write(f'{(DAY + dt.timedelta(seconds=failed)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} FAILED: {error}\n')
        return _main3(r15, rn)

    md = _a1cut('c_lost', B6 + 10, wd_at=B6 + 20.2, failed=B6 + 21, now=B6 + 20)
    check('**KILL**' in row(md, 'a1live') and 'in block 6 a1live on' in section(md, 'a1live') and 'device lost: 0x887A0005' in section(md, 'a1live')
          and 'the KILL stands (rev15' in section(md, 'a1live') and 'early-now' in section(md, 'a1live'),
          'rev16 #1/#2: a1live cut inside block 6, a device-lost latch in that open block before the abort -> KILL, kept through the watchdog error',
          row(md, 'a1live') + '\n' + section(md, 'a1live'))
    md = _a1cut('c_none', None, wd_at=B6 + 20.2, failed=B6 + 21, now=B6 + 20)
    check('INVALID (watchdog' in row(md, 'a1live') and 'the KILL stands' not in section(md, 'a1live'),
          'rev16 control: the same cut start without a latch -> INVALID (watchdog)', row(md, 'a1live') + '\n' + section(md, 'a1live'))
    md = _a1cut('c_shut', B6 + 40, wd_at=B6 + 20.2, failed=B6 + 21, now=B6 + 20)
    check('INVALID (watchdog' in row(md, 'a1live') and 'device lost' not in row(md, 'a1live'),
          'rev16: a device-lost latch in the shutdown after the abort (past the open block\'s stop) -> not inside the blocks: INVALID (watchdog)',
          row(md, 'a1live') + '\n' + section(md, 'a1live'))
    # the full start, the latch in block 12 + 10 s, the watchdog's abort at block 12 + 5 s (before the latch) -> not kept
    B12 = T15 + 30 + 40 * 11
    md = _a1cut('c_after', B12 + 10, cut=False, wd_at=B12 + 5)
    check('INVALID (watchdog' in row(md, 'a1live') and 'not before the rig\'s error' in section(md, 'a1live'),
          'rev16 #4: a1live, the device-lost latch AFTER the watchdog\'s abort time -> not kept: INVALID (watchdog), the latch named',
          row(md, 'a1live') + '\n' + section(md, 'a1live'))
    md = _a1cut('c_before', B12 + 10, cut=False, wd_at=B12 + 15)
    check('**KILL**' in row(md, 'a1live') and 'came before it' in section(md, 'a1live'),
          'rev16 #4: a1live, the device-lost latch, then an unrelated watchdog abort -> KILL stands', row(md, 'a1live') + '\n' + section(md, 'a1live'))
    md = _a1cut('c_vram', B12 + 10, cut=False, error='VRAM gate: 900 MB free under 1500 MB')
    check('**NO DATA (VRAM)**' in row(md, 'a1live') and "not read over the rig's VRAM error" in section(md, 'a1live') and '0x887A0005' in section(md, 'a1live'),
          'rev16 #4: a1live, device-lost latch + VRAM gate error -> NO DATA (VRAM), the latch named', row(md, 'a1live') + '\n' + section(md, 'a1live'))
    # rev19 #1: a1worker ON start with the device-lost latch AND the worker's own "device removed" stop (the worker KILL returns
    # first), then a rig error (watchdog abort) after the latch -> KILL kept through the error (rev18: c.nr_lost was set only
    # after the worker-KILL return: INVALID (watchdog)); the same with the rig error BEFORE the latch -> not kept
    _STOPDR = ('[T5] DCS transport worker stopped for this session: private D3D12 device removed (0x887A0005); DLSS evaluation '
               'is back on the render thread')
    for rn, wd_at, want_, what in (('w_stop_after', TB + 300, '**KILL**', 'rig error after the latch -> KILL kept'),
                                   ('w_stop_before', TB + 60, 'INVALID (watchdog', 'rig error before the latch -> not kept: INVALID (watchdog)')):
        rig = os.path.join(r15, rn, 'rig')
        a1_arms(rig, ['a1_on3', 'a1_off3'], t_base=TB)
        d_ = os.path.join(rig, f'a1worker_a1_on3_{ST}_off')
        with open(os.path.join(d_, 'cheeky', 'CheekyFoveatedDLSS.log'), 'a', encoding='utf-8') as fh:
            fh.write(f'{ts(TB + 30 + 40 + 10)} {_NRLOST}\n{ts(TB + 30 + 40 + 11)} {_STOPDR}\n')
        j = json.load(open(os.path.join(d_, 'run.json'), encoding='utf-8'))
        j.update(error=WDE_A1, watchdog={'at': iso(wd_at), 'exit': 3, 'out': 'EARLY ABORT: x'}); write(d_, 'run.json', j)
        md = _main3(r15, rn)
        sec_ = section(md, 'a1worker')
        ok_ = want_ in row(md, 'a1worker') and '- kill: a1_on3: ' in sec_ and 'DCS transport worker stopped for this session: private D3D12 device removed' in sec_
        ok_ = ok_ and (('the KILL stands' in sec_ and 'device lost: 0x887A0005' in sec_) if want_ == '**KILL**' else "not before the rig's error" in sec_)
        check(ok_, f'rev19 #1 a1worker (block 3): device-lost latch + the worker\'s "device removed" stop, {what}', row(md, 'a1worker') + '\n' + sec_)
    rig = os.path.join(r15, 'w_none', 'rig')
    a1_arms(rig, ['a1_on3', 'a1_off3'], t_base=TB)
    md = _main3(r15, 'w_none')
    check('DLSS 5 (DLSS-NR) latch' not in section(md, 'a1worker'), 'rev15 #4 a1worker: no latch line -> no latch note (rule unchanged)', section(md, 'a1worker'))

    # item 5: a2_model_check failing is a note; the a2slots verdict is the same as without it
    rig = os.path.join(r15, 'm5', 'rig')
    a2(rig)
    for d_ in os.listdir(rig):
        if d_.startswith('a2slots_a2_a'):
            shutil.rmtree(os.path.join(rig, d_))
    ok_md = _main3(r15, 'm5')
    _sv = r3e.a2_model_check
    try:
        def _boom(c, got):
            raise RuntimeError('scout log unreadable')
        r3e.a2_model_check = _boom
        bad_md = _main3(r15, 'm5')
    finally:
        r3e.a2_model_check = _sv
    check(row(bad_md, 'a2slots') == row(ok_md, 'a2slots') and 'ERROR' not in row(bad_md, 'a2slots')
          and 'not run, it failed (RuntimeError: scout log unreadable)' in section(bad_md, 'a2slots'),
          'rev15 #5: a2_model_check raising -> a note, the a2slots verdict unchanged (was: the whole item ERROR)', row(ok_md, 'a2slots') + '\n' + section(bad_md, 'a2slots'))

    # item 6: the post-hoc header only while the rule's verdict is the final one (an aborted scout start)
    _svs = r3e.r_a2scout
    try:
        def _fake(c, it):
            c.posthoc = 'scout2'
            return r3e.A2_SCOUT_MODEL_GO, ['(test) the model said GO'], c.newest('a2scout', 'a2_scout')
        r3e.r_a2scout = _fake
        for rn, err in (('h_ok', None), ('h_abort', 'watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16')):
            d_ = arm_dir(os.path.join(r15, rn, 'rig'), 'a2scout', 'a2_scout', **({'error': err} if err else {}))
            md = _main3(r15, rn)
            if err:
                check('post-hoc rule: scout2' not in section(md, 'a2scout') and 'post-hoc rule scout2 gave GO' in section(md, 'a2scout')
                      and '**GO' not in row(md, 'a2scout'),
                      'rev15 #6: the rig aborted the scout start (final verdict not the rule\'s GO) -> no "post-hoc rule" header, a note instead', section(md, 'a2scout'))
            else:
                check('post-hoc rule: scout2' in section(md, 'a2scout') and r3e.A2_SCOUT_MODEL_GO in row(md, 'a2scout'),
                      'rev15 #6: the scout2 GO stands -> "post-hoc rule: scout2" header kept', section(md, 'a2scout'))
    finally:
        r3e.r_a2scout = _svs

# item 9: scout_arm with --substitute never returns the substitute arm
class _SubCtx(_FakeCtx):
    def __init__(self, sub, scout_run=''):
        super().__init__(None)
        self.a = type('A', (), {'scout_run': scout_run, 'substitute': sub})()

    def newest(self, scen, arm):
        return [self.a.substitute]


check(r3e.scout_arm(_SubCtx('X:/rig/a1live_a1live_1209-1530_off')) is None, 'rev15 #9: scout_arm in a --substitute dry run -> None (not the substitute arm)')
with tempfile.TemporaryDirectory() as r15:
    os.makedirs(os.path.join(r15, 'rig', 'a2scout_a2_scout_1209-1719_off'))
    got_ = r3e.scout_arm(_SubCtx('X:/rig/a1live_a1live_1209-1530_off', r15))
    check(got_ and got_.endswith('a2scout_a2_scout_1209-1719_off'), 'rev15 #9: --substitute with --scout-run -> the scout of --scout-run', str(got_))

# item 3: the scout round reaches readout_block3.py --scout-run in the block 3 flow (run-block3 -> run-block1 -> readout-block1)
_rb3s = open(os.path.join(HERE, 'run-block3.ps1'), encoding='utf-8').read()
_rb1s = open(os.path.join(HERE, 'run-block1.ps1'), encoding='utf-8').read()
_ro1s = open(os.path.join(HERE, 'readout-block1.ps1'), encoding='utf-8').read()
check("$a += @('-ScoutRun', $Scout)" in _rb3s and "Invoke-Block3 ($list -join ',') $(if ($round) { $round.FullName } else { $ScoutRun })" in _rb3s
      and "[string]$ScoutRun)" in _rb1s and "$ra += @('-ScoutRun', $ScoutRun)" in _rb1s
      and "[string]$ScoutRun)" in _ro1s and "$a += @('--scout-run', $ScoutRun)" in _ro1s,
      'rev15 #3: run-block3 passes the scout\'s round (-ScoutRun) to run-block1, which passes it to readout-block1, which passes --scout-run')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
