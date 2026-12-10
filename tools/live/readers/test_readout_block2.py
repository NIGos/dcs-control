"""Synthetic test of readout_block2.py's verdicts (no flight needed): fake arm folders in the payload's / OFXR's / Cheeky's
real line formats (vb_pin.h hook / load / bypass lines, empty_skip_live.h + empty_skip_watch.h, vb_spread.h SummaryLine +
FlatTail, small_exact2, config_load.inc "config: ini reloaded", OFXR adaptive_switch 40/41/42 + submission_timing +
adaptive_throughput, dcs_transport_worker.inc). ab_verdict.py of --repo runs for real; judder.py is a stub (its model
needs a real flight log).
  py -3 -I test_readout_block2.py [--repo <checkout with tools\\abtest\\ab_verdict.py>]"""
import datetime as dt, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[sys.argv.index('--repo') + 1] if '--repo' in sys.argv else r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\f7-integ'
DAY = dt.datetime(2026, 12, 8)
T = 21 * 3600
ST = '1208-2100'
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


def arm_dir(rig, scen, arm):
    d = os.path.join(rig, f'{scen}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', {'run': os.path.basename(d)})
    return d


def fgtsv(d, t0, t1, proc, dcs=False, step=2):
    """The rig's foreground sampler (process names only; no titles needed)."""
    write(d, 'foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n' + ''.join(
        f'{iso(t)}\t{proc}\tx\t{"True" if dcs else "False"}\t{proc}\tFalse\n' for t in range(int(t0), int(t1), step)))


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
    """recs: (sec since t0, op, result, a, b, c); file stamp = t0."""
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
    """Marks 'block k <group> <word>' every sec s from t0; a config line when the key's value changes; small exact2 every
    2 s (rt_of[word]); vb spread lines every 5 s (vb_of[word] = (gb per pass, cascade ms, flat per pass))."""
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


def plan(path):
    items = [('vbpin', ['vbpin_c', 'vbpin_b']), ('emptyskip2', ['emptyskip2']), ('a2slots', ['a2_a', 'a2_b', 'a2_c']),
             ('a1worker', ['a1_off1', 'a1_on1', 'a1_on2', 'a1_off2'])]
    with open(path, 'w', encoding='utf-8') as fh:
        json.dump({'blocks': {'block2': {'items': [{'name': n, 'arms': [{'name': a} for a in arms]} for n, arms in items]}}}, fh)


# ---------------------------------------------------------------------------------------------------- fixtures
def vbpin(rig, gain=0.5, gpu_d=0.01, mission_before=False, fallback=0):
    # S2: pin 1, b / cp
    d = arm_dir(rig, 'vbpin', 'vbpin_b'); t0 = T + 100
    hook = 'vb pin: CreateBuffer hook in (shared device table), mode 1 (720-byte IMMUTABLE VBs get a fast address)' + \
           ('; a mission began before it: the spread keeps its hook this session' if mission_before else '')
    ev = [(t0 + 1, hook),
          (t0 + 3, f'vb pin: load total: 5000 billboard-size VBs (720 B IMMUTABLE), {5000 - fallback} pinned to a fast address, {fallback} fallback '
                   f'(no fast address {fallback}, budget 0, probe failed 0, create failed 0); candidates 5000 created, 0 freed at once (0 still referenced), '
                   f'0 parked (slow; 0 parked alive, 0 B VRAM), 5000 handed to DCS, extra live 0 (0 B VRAM); probe 1.000 ms total, max 3.0 us per VB; '
                   f'spread hook out (every billboard VB pinned); in flight 0'),
          (t0 + 4, 'vb pin: spread per-draw hook out: every billboard VB is pinned (DCS\'s binding, fast address)')]
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    words = ['b', 'cp', 'cp', 'b', 'b', 'cp', 'cp', 'b']
    t = t0 + 30
    for i, w in enumerate(words):   # the bypass follows the packing at each switch
        if i and w != words[i - 1]:
            ev.append((t + 45 * i + 0.6, 'vb pin: spread per-draw hook ' + ('out: every billboard VB is pinned (DCS\'s binding, fast address)' if w == 'b' else 'back in: not every billboard VB is pinned')))
    t = blocks(t, words, 45, 'vbrt', 'D3D.BillboardPack', {'b': '0', 'cp': '272'}, ev, m, rt_of={'b': 9000 - 1000 * gain, 'cp': 9000}, jit=20)
    t = blocks(t, ['b', 'cp', 'cp', 'b', 'b', 'cp'], 30, 'vbgpu', 'D3D.BillboardPack', {'b': '0', 'cp': '272'}, ev, m,
               vb_of={'b': (1.0 + gpu_d, 1.2, 0.8 + gpu_d), 'cp': (1.0, 1.2, 0.8)}, start_block=9, vbkey=True)
    m.append((t, 'end')); qv(d, ev); mk(d, m)
    # S1: observe, c / a
    d = arm_dir(rig, 'vbpin', 'vbpin_c'); t0 = T
    ev = [(t0 + 1, 'vb pin: CreateBuffer hook in (shared device table), mode 2 (observe: stock addresses classified only)'),
          (t0 + 3, 'vb pin: load total (observe): 5000 billboard-size VBs (720 B IMMUTABLE), stock address fast 3000, slow 2000, probe failed 0; probe 1.000 ms total, max 3.0 us per VB; in flight 0')]
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    t = blocks(t0 + 30, ['c', 'a', 'a', 'c', 'c', 'a', 'a', 'c'], 45, 'vbrt', 'D3D.BillboardPack', {'c': '272', 'a': '0'}, ev, m, rt_of={'c': 9000, 'a': 9100}, jit=20)
    t = blocks(t, ['c', 'a', 'a', 'c', 'c', 'a'], 30, 'vbgpu', 'D3D.BillboardPack', {'c': '272', 'a': '0'}, ev, m,
               vb_of={'c': (1.0, 1.2, 0.8), 'a': (1.05, 1.2, 0.85)}, start_block=9, vbkey=True)
    m.append((t, 'end')); qv(d, ev); mk(d, m)


def es2(rig, gain=0.4, latch=False, available=True, gpu_d=0.01, skips=200, covered=1):
    d = arm_dir(rig, 'emptyskip2', 'emptyskip2'); t0 = T + 2000
    ev = []
    if not available:
        ev.append((t0 + 40, 'empty skip2: not available (InstanceManager2 does not match this DCS build)'))
    m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')]
    words = ['off', 'on', 'on', 'off', 'off', 'on', 'on', 'off', 'off', 'on', 'on', 'off']
    t = blocks(t0 + 30, words, 45, 'es2rt', 'RtMeasure.EmptySkip2', {'off': '0', 'on': '1'}, ev, m, rt_of={'off': 9000, 'on': 9000 - 1000 * gain}, jit=20)
    if available:
        ev += [(t0 + 75.5, 'empty skip2: on (cascades c0-c2, region 0.5 m / 1 deg, every skipped draw read back)'),
               (t0 + 75.6, 'empty skip2: vt[8] +0x100..+0x200, vt[6] +0x300..+0x400 (MetaMaterial_Instancer2 vtable +0x14f4f8)')]
        for i, w in enumerate(words):
            if w == 'on':
                for j in range(9):
                    s = t0 + 30 + 45 * i + 5 * (j + 1) + 0.2
                    ev.append((s, f'empty skip2: callers vf8=100 vf6=10 other=0; skipped={skips} (outside vt[8] 0) noArgsBuffer=0 noBucket=0 noRoom=0 r33=0; '
                                  'draws paired=200 offMismatch=0 bufConflict=0; read-back seeds=5 learnt=5 judged=200 lost=0 copies=200 bytes=4000; '
                                  'locations=50 (conflicts 0) managers=3'))
                    ev.append((s, f'empty skip2 watch: live=1 covered={covered} epoch=3 gaps=0 (last: none) repairs=0 rearms=0 refused=0 writes=10 unmapCaptures=0 foreignEcl=0 checks=5 writableInputs=0'))
                    ev.append((s, 'empty skip: asked=1000 skipped=200 unknownKey=0 learnConflicts=0 verified=10 latched=0 c0 armed=1 skip=1 keep=0 c1 armed=1 skip=1 keep=0 c2 armed=1 skip=1 keep=0'))
    if latch:
        ev.append((t0 + 200, 'empty skip2: latched off (read-back: a skipped draw had instances; cascade c1 bucket 7; record +16 of 0000000012345678: count 3 word7 7)'))
    t = blocks(t, ['off', 'on', 'on', 'off', 'off', 'on', 'on', 'off'], 30, 'es2gpu', 'RtMeasure.EmptySkip2', {'off': '0', 'on': '1'}, ev, m,
               vb_of={'off': (1.0, 1.20, 0.8), 'on': (1.0, 1.20 + gpu_d, 0.8)}, start_block=13, vbkey=True)
    m += [(t, 'shots'), (t + 30, 'reload es2 on'), (t + 70, 'leg 2 FLY (es2 on)'), (t + 85, 'leg2 es2 on'), (t + 135, 'end')]
    if available:
        ev.append((t + 90.2, 'empty skip2: callers vf8=100 vf6=10 other=0; skipped=150 (outside vt[8] 0) noArgsBuffer=0 noBucket=0 noRoom=0 r33=0; '
                             'draws paired=150 offMismatch=0 bufConflict=0; read-back seeds=5 learnt=5 judged=150 lost=0 copies=150 bytes=3000; locations=50 (conflicts 0) managers=3'))
    qv(d, ev); mk(d, m)
    for n in ('pilot_es2_on.png', 'pilot_es2_off.png'):
        write(d, n, '')


def a2(rig, b_sd3=2.5, b_fps=46.0, b_rep=2, slots_rec=True, vram_b=False, user=False):
    for w, t0, fps, rep, conf in (('a', T + 4000, 45.0, 2, (40, 41)), ('b', T + 5000, b_fps, b_rep, (40, 41, 42) if slots_rec else (40, 41)),
                                  ('c', T + 6000, 42.0, 3, (41,))):
        d = arm_dir(rig, 'a2slots', f'a2_{w}')
        if w == 'b' and vram_b:
            write(d, 'run.json', {'run': os.path.basename(d), 'error': 'VRAM gate: 9500 MB held before the start'})
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 50 * k, f'win {k + 1} a2 {w}') for k in range(6)] + [(t0 + 330, 'end')]
        ev = [perf(t0 + 30 + 2 * k, fps) for k in range(150)]
        recs = [(1.0, 'adaptive_switch', r, 0, 0, 0) for r in conf]
        for k in range(30, 330):
            recs.append((k + 0.5, 'submission_timing', 1, 45 | (45 << 16) | (rep if k % 60 == 0 else 0) << 48, (1 if k % 60 == 0 else 0), 0))
            recs.append((k + 0.6, 'adaptive_switch', 41, 1, 45, 3000))
            if w == 'b':
                recs.append((k + 0.7, 'adaptive_switch', 41, 2, 45 | (45 << 16), 2600))
                recs.append((k + 0.8, 'adaptive_switch', 41, 3, 90, int(b_sd3 * 1000)))
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
        if user:
            steps_user(rig, os.path.basename(d), [t0 + 40 + 50 * k for k in range(6)])


def a1(rig, gain=1.0, gaveup=False, engaged=True, odd=None, fg=None):
    """odd: an arm flown at another FG cadence (submissions per app frame 1.36 instead of 1.50) whose render thread
    looks 2 ms faster for that reason alone (block 2's a1_on1); then every other arm has no gain."""
    allck = []
    for i, (n, on) in enumerate((('a1_off1', False), ('a1_on1', True), ('a1_on2', True), ('a1_off2', False))):
        d = arm_dir(rig, 'a1worker', n); t0 = T + 8000 + 1000 * i; w = 'on' if on else 'off'
        if odd:
            gain = 2.0 if n == odd else 0.0
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 40 * k, f'win {k + 1} a1 {w}') for k in range(5)] + [(t0 + 230, f'reload a1 {w}'),
             (t0 + 290, f'leg 2 FLY (a1 {w})')] + [(t0 + 300 + 40 * k, f'win {k + 6} a1 {w}') for k in range(2)] + [(t0 + 380, 'end')]
        rt = 9000 - (1000 * gain if on else 0)
        ev = [se(t0 + 30 + 2 * k, rt + (15 if k % 2 else -15)) for k in range(176)] + [perf(t0 + 30 + 2 * k) for k in range(176)]
        recs = [(k + 0.5, 'adaptive_throughput', 1, 20000, 20000 + (50 if on else 0), 0) for k in range(30, 380)]
        if odd:
            napp = 22 if n == odd else 20
            recs += [(k + j / napp, 'app_begin_frame', 0, 0, 0, 0) for k in range(30, 380) for j in range(napp)]
            recs += [(k + j / 30, 'presenter_submission', 0, 0, 0, 0) for k in range(30, 380) for j in range(30)]
            recs.sort(key=lambda r: r[0])
        ofxr(d, t0, recs); qv(d, ev); mk(d, m)
        write(d, 'cheeky-ini-flown.ini', f'[CheekyFoveatedDLSS]\nDcsTransportWorker={1 if on else 0}\n')
        if fg:
            fgtsv(d, t0, t0 + 380, fg.get(n, 'msedge'))
        ck = [f'{ts(t0 - 30)} [T1] Cheeky start']
        if on and engaged:
            ck += [f'{ts(t0 - 29)} [T1] DCS transport worker engaged: focus DLSS (transport parameters, NGX SR/DLSS 5 evaluation, ...)',
                   f'{ts(t0 + 60)} [T2] DCS transport worker: 2700 focus evaluations off the render thread in 30.00 s (inline 0, first 1)']
        if on and gaveup:
            ck += [f'{ts(t0 + 180)} [T3] DCS transport worker: a deferred done waiter gave up after 5 s: DCS\'s ready value never came (123)']
        allck += ck  # as live: one Cheeky log for the whole round, copied into every arm (earlier starts' lines included)
        write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS.log'), '\n'.join(allck) + '\n')


JUDDER_STUB = """import json, sys
json.dump({'table': {'today': {'step_sd': 3.0}}}, open(sys.argv[1], 'w'))
print('stub: today step_sd 3.00')
"""
G11 = """$ py -3 -I tools/bench/launchvar.py ...
(exit 0)

== launch-to-launch variance, metric rt (ms), settle 6 s
  launch                                       windows      mean    sd in
  live1_aa_live1_aa_1_1207-2100_off                  6     9.000    0.080
  live1_aa_live1_aa_2_1207-2200_off                  6     9.050    0.080
  instr_instr_1207-2300_off                          6     9.020    0.080
  launch means: 9.000, 9.050, 9.020 (range 0.050 ms)
  within-launch sd 0.0800 ms (per 6+ s window), between-launch sd 0.0500 ms, ICC 0.28
  MDE of a launch-vs-launch A/B (n launches per arm):  n=2: 0.300  n=3: 0.240
"""


def readout(root, name, extra=()):
    out = os.path.join(root, name, 'readout-block2.md')
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'readout_block2.py'), '--run', os.path.join(root, name), '--repo', REPO,
                        '--plan', os.path.join(root, 'plan2.json'), '--out', out, '--judder', os.path.join(root, 'judder_stub.py')] + list(extra),
                       capture_output=True, text=True)
    return p, (open(out, encoding='utf-8').read() if os.path.exists(out) else '')


def row(md, item):
    return next((l for l in md.splitlines() if l.startswith(f'| {item} |')), '')


def section(md, item):
    s = md.find(f'### {item}:')
    return md[s:md.find('###', s + 4)] if s >= 0 else ''


with tempfile.TemporaryDirectory() as root:
    plan(os.path.join(root, 'plan2.json'))
    write(root, 'judder_stub.py', JUDDER_STUB)
    b1 = os.path.join(root, 'block1round'); write(b1, os.path.join('readout', 'live1_aa-launchvar.txt'), G11)
    # ---- run 1: pass paths
    rig = os.path.join(root, 'run1', 'rig')
    vbpin(rig); es2(rig); a2(rig); a1(rig)
    p, md = readout(root, 'run1', ['--block1-run', b1])
    check(p.returncode == 0 and md, 'run1 read-out written', p.stdout + p.stderr)
    check('**PASS**' in row(md, 'vbpin'), 'VB pin: B - CP -0.5 ms (GO), GPU +0.01 ms per pass, preconditions met -> PASS', section(md, 'vbpin'))
    check('observe load(s): 5000 VBs, stock fast 3000' in section(md, 'vbpin'), 'VB pin: S1 observe-mode load reported', section(md, 'vbpin'))
    check('cross-launch check B(S2) - C(S1)' in section(md, 'vbpin') and 'G11 lab estimate' in section(md, 'vbpin') and 'df 2' in section(md, 'vbpin')
          and 'not an MDE for FG starts' in section(md, 'vbpin'), 'VB pin: cross-launch check with the G11 estimate, its df stated (M6)', section(md, 'vbpin'))
    check('| pair (cp/b block)' in section(md, 'vbpin') and 'same FG cadence' in section(md, 'vbpin'), 'VB pin: per-pair cadence table (M1)', section(md, 'vbpin'))
    check('PASS (+ PILOT CHECK: shots)' in row(md, 'emptyskip2'), 'EmptySkip2: -0.4 ms GO, 0 latches, cascade +0.01 ms -> PASS + PILOT CHECK', section(md, 'emptyskip2'))
    sec = section(md, 'emptyskip2')
    check('skips/frame' in sec and 'copies/frame' in sec and 'gaps=0' in sec and 'after the mission restart' in sec and '150 skips' in sec,
          'EmptySkip2: skips/frame, copies/frame, watch gaps, restart reported', sec)
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'superseded by readout_block3 rules' in section(md, 'a2slots'),
          'A2 (block 2, one start per arm): superseded, NOT RESOLVED whatever the ratios (M5)', section(md, 'a2slots'))
    check('measured real-frame judder sd (41 a=1, clean windows)' in section(md, 'a2slots') and 'not judged' in section(md, 'a2slots'),
          'A2: step sd on the measured 41 a=1 in both arms; the judder.py model is a report (I4)', section(md, 'a2slots'))
    check('**NOT RESOLVED**' in row(md, 'a1worker') and 'read with readout_block3 rules' in section(md, 'a1worker') and 'starts per arm' in section(md, 'a1worker'),
          'A1 (block 2): routed through block 3\'s pooled rule: -1.0 ms with the 1 ms sd floor, 2+2 starts -> NOT RESOLVED (M5)', section(md, 'a1worker'))
    check('DLSS 5 toggle' in section(md, 'a1worker') and 'not scripted' in section(md, 'a1worker'), 'A1: the unscripted DLSS 5 toggle is stated', section(md, 'a1worker'))
    # ---- run 2: kill paths
    rig = os.path.join(root, 'run2', 'rig')
    vbpin(rig, gain=-0.3); es2(rig, latch=True); a2(rig, b_sd3=3.2); a1(rig, gaveup=True)
    p, md = readout(root, 'run2', ['--block1-run', b1])
    check('**KILL**' in row(md, 'vbpin'), 'VB pin: B slower than CP -> KILL', section(md, 'vbpin'))
    check('**KILL**' in row(md, 'emptyskip2') and 'latch' in section(md, 'emptyskip2'), 'EmptySkip2: a latch line -> KILL', section(md, 'emptyskip2'))
    check('**NOT RESOLVED**' in row(md, 'a2slots') and 'superseded' in section(md, 'a2slots'), 'A2 (block 2): no KILL from one start per arm (superseded)', section(md, 'a2slots'))
    check('**KILL**' in row(md, 'a1worker') and 'gave up' in section(md, 'a1worker'), 'A1: deferred done waiter gave up -> KILL', section(md, 'a1worker'))
    # ---- run 3: NO DATA / NOT RESOLVED paths
    rig = os.path.join(root, 'run3', 'rig')
    vbpin(rig, mission_before=True); es2(rig, available=False); a2(rig, vram_b=True); a1(rig, engaged=False)
    p, md = readout(root, 'run3', ['--block1-run', b1])
    check('**NO DATA**' in row(md, 'vbpin') and 'mission began' in section(md, 'vbpin'), 'VB pin: hook after a mission -> NO DATA', section(md, 'vbpin'))
    check('**NO DATA**' in row(md, 'emptyskip2') and 'not available' in section(md, 'emptyskip2'), 'EmptySkip2: not available -> NO DATA', section(md, 'emptyskip2'))
    check('**NO DATA (VRAM)**' in row(md, 'a2slots'), 'A2: B refused by the VRAM gate -> NO DATA (VRAM)', section(md, 'a2slots'))
    check('**NO DATA**' in row(md, 'a1worker') and 'engaged' in section(md, 'a1worker'), 'A1: no engaged line in an ON start -> NO DATA', section(md, 'a1worker'))
    # ---- run 4: more NO DATA / NOT RESOLVED
    rig = os.path.join(root, 'run4', 'rig')
    vbpin(rig, fallback=12); es2(rig, gain=0.1); a2(rig, slots_rec=False); a1(rig)
    p, md = readout(root, 'run4', ['--block1-run', os.path.join(root, 'nowhere')])
    check('**NO DATA**' in row(md, 'vbpin') and 'fallback' in section(md, 'vbpin'), 'VB pin: fallbacks > 0 -> NO DATA (precondition)', section(md, 'vbpin'))
    check('**KILL**' in row(md, 'emptyskip2') and 'surely below' in section(md, 'emptyskip2'), 'EmptySkip2: gain 0.1 ms with a tight CI -> KILL (gain < 0.2)', section(md, 'emptyskip2'))
    check('**NO DATA**' in row(md, 'a2slots') and 'keys not confirmed' in section(md, 'a2slots'), 'A2: no record 42 a=0 in B -> NO DATA (key)', section(md, 'a2slots'))
    check('**NOT RESOLVED**' in row(md, 'a1worker') and 'foreground unknown (no foreground.tsv)' in section(md, 'a1worker') and 'left out' not in section(md, 'a1worker'),
          'A1: no foreground.tsv -> "foreground unknown" said, no start left out', section(md, 'a1worker'))
    # ---- run 5: block 2's a1worker case: the only "gain" is an ON start at another FG cadence
    rig = os.path.join(root, 'run5', 'rig')
    a1(rig, odd='a1_on1', fg={'a1_on1': 'DCRealistic'})
    es2(rig, gain=-2.4, skips=0, covered=0)
    a2(rig, user=True)
    p, md = readout(root, 'run5', ['--block1-run', b1])
    sec = section(md, 'a1worker')
    lo = sec.split('left out (outside cause)')[1] if 'left out (outside cause)' in sec else ''
    check('PASS' not in row(md, 'a1worker') and 'a1_on1' in lo and 'DCRealistic' in lo.split('\n')[0],
          'A1: block 2\'s a1_on1 left out for its foreground (DCRealistic), not its cadence; its fake -2 ms gives no PASS', sec)
    check('outcome, FG cadence' in sec and 'ON - OFF' in sec.split('outcome, FG cadence')[1].split('\n')[0],
          'A1: every start\'s FG cadence and the ON - OFF cadence shift reported as an outcome', sec)
    check('left out, for information: b2:a1_on1' in sec, 'A1: the left-out start\'s own ON - OFF on its own line (M10)', sec)
    sec = section(md, 'emptyskip2')
    check('**INVALID**' in row(md, 'emptyskip2') and 'not judged' in sec and 'covered=0' in sec,
          'EmptySkip2: inert lever (0 skips, covered=0) with a slower render thread -> INVALID, not KILL (I1)', sec)
    sec = section(md, 'a2slots')
    check('**NO DATA**' in row(md, 'a2slots') and 'user active at' in sec, 'A2: the user active in every window (steps.log) -> all dirty, NO DATA (I2)', sec)
print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
