"""Synthetic test of readout_block2.py's verdicts (no flight needed): fake arm folders in the payload's / OFXR's / Cheeky's
real line formats (vb_pin.h hook / load / bypass lines, empty_skip_live.h + empty_skip_watch.h, vb_spread.h SummaryLine +
FlatTail, small_exact2, config_load.inc "config: ini reloaded", OFXR adaptive_switch 40/41/42 + submission_timing +
adaptive_throughput, dcs_transport_worker.inc). ab_verdict.py of --repo runs for real; judder.py is a stub (its model
needs a real flight log).
  py -3 -I test_readout_block2.py [--repo <checkout with tools\\abtest\\ab_verdict.py>]"""
import datetime as dt, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[sys.argv.index('--repo') + 1] if '--repo' in sys.argv else r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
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


NR_LATCH_L = ('DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
              'deviceRemovedReason=0x00000000; the game\'s DLSS image is used without DLSS 5')    # rev13: dlss_nr.cpp's format
STOP_L = 'DCS transport worker stopped for this session: private D3D12 device removed (0x887A0005); DLSS evaluation is back on the render thread'


def a1(rig, gain=1.0, gaveup=False, engaged=True, odd=None, fg=None, extra_on=()):
    """odd: an arm flown at another FG cadence (submissions per app frame 1.36 instead of 1.50) whose render thread
    looks 2 ms faster for that reason alone (block 2's a1_on1); then every other arm has no gain. extra_on (rev13): Cheeky
    lines written in the ON starts at t0 + 200."""
    allck = []
    for i, (n, on) in enumerate((('a1_off1', False), ('a1_on1', True), ('a1_on2', True), ('a1_off2', False))):
        d = arm_dir(rig, 'a1worker', n); t0 = T + 8000 + 1000 * i; w = 'on' if on else 'off'
        write(d, 'run.json', {'run': os.path.basename(d), 'started': iso(t0 - 35)})    # rev1 #10: the Cheeky cut starts at "started"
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
        if on:
            ck += [f'{ts(t0 + 200)} [T3] {x}' for x in extra_on]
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
    check('DCS not in front' in sec and 'a1_on1' in sec, 'A1: a start flown with another process in front: every window rejected (DCS not in front, method audit 2026-12-09)', sec)
    sec = section(md, 'emptyskip2')
    check('**INVALID**' in row(md, 'emptyskip2') and 'not judged' in sec and 'covered=0' in sec,
          'EmptySkip2: inert lever (0 skips, covered=0) with a slower render thread -> INVALID, not KILL (I1)', sec)
    sec = section(md, 'a2slots')
    check('**NO DATA**' in row(md, 'a2slots') and 'user active at' in sec, 'A2: the user active in every window (steps.log) -> all dirty, NO DATA (I2)', sec)
    # ---- rev13: Cheeky's DLSS 5 latch ("DLSS-NR stopped for this session") is not a worker failure; the worker's own stop line is
    rig = os.path.join(root, 'run6', 'rig')
    a1(rig, extra_on=[NR_LATCH_L, 'DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures'])
    p, md = readout(root, 'run6', ['--block1-run', b1])
    check('**NOT RESOLVED**' in row(md, 'a1worker') and 'KILL' not in row(md, 'a1worker') and '- kill:' not in section(md, 'a1worker'),
          'rev13: a1worker, the DLSS 5 latch line in both ON starts -> not a worker KILL (was KILL: "stopped for this session" anywhere)', section(md, 'a1worker'))
    rig = os.path.join(root, 'run7', 'rig')
    a1(rig, extra_on=[STOP_L])
    p, md = readout(root, 'run7', ['--block1-run', b1])
    check('**KILL**' in row(md, 'a1worker') and '- kill: ' in section(md, 'a1worker') and 'DCS transport worker stopped for this session' in section(md, 'a1worker'),
          'rev13: a1worker, the worker\'s own "stopped for this session" line -> KILL', section(md, 'a1worker'))
# ---- review rev1 #10 / #12: THE shared Cheeky cut (rb2.cheeky_cut)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import readout_block2 as rb2_  # noqa: E402
with tempfile.TemporaryDirectory() as _t:
    _a = os.path.join(_t, 'a1live_a1fg_1209-1530_off')
    def _ck(started, lines):
        write(_a, 'run.json', json.dumps({'run': 'x', **({'started': started} if started else {})}))
        write(_a, 'marks.tsv', 'time\tqpc\tlabel\n2026-12-09T15:55:30\t1\tF2\n2026-12-09T16:03:13\t2\tend\n')
        write(_a, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'), '\n'.join(lines) + '\n')
        return rb2_.cheeky_cut(_a)
    # as 20261209-1528 a1fg: the copied log holds a1v's start (15:31-15:52), then a1fg's (started 15:53:06): init 15:53:10, armed
    # 15:53:29, a second init burst 15:54:50 from other threads, the flight's lines
    real = ['15:31:03.122 [T1] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit',
            '15:51:30.000 [T2] DCS transport worker: deferred done waiter gave up after 100 ms',
            '15:52:29.788 [T2] HOOKDBG DLL UNLOAD seq=267 name=steam_api64.dll',
            '15:53:10.148 [T5] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit',
            '15:53:29.854 [T6] [3] NGX D3D11/D3D12 interception armed.',
            '15:54:50.243 [T7] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit',
            '15:56:00.000 [T6] DCS transport worker: 95 focus evaluations off the render thread in 1.00 s',
            '  (an unstamped continuation line)',
            '16:20:00.000 [T6] HOOKDBG DLL UNLOAD late, after the last mark + 180 s']
    got, prob = _ck('2026-12-09T15:53:06.202', real)
    ls = [l for _, l in got]
    check(prob is None and not any('waiter gave up' in l for l in ls) and not any('15:31' in l or '15:52' in l for l in ls),
          'rev1 #10: a1v\'s lines (15:31-15:52, incl. its "waiter gave up" at 15:51:30) are not in a1fg\'s cut (old 240 s lead kept 15:51:30)', '\n'.join(ls))
    check(any('interception armed' in l for l in ls) and ls[0].startswith('15:53:10.148'),
          'rev1 #10: the cut starts at this process\'s FIRST "Standalone initializing" after started (15:53:10), the armed line (15:53:29) kept', '\n'.join(ls))
    check('  (an unstamped continuation line)' in ls and not any('16:20' in l for l in ls),
          'rev1 #10: an unstamped line follows its stamped line; lines past the last mark + 180 s are cut', '\n'.join(ls))
    check(rb2_.cheeky_lines(_a) == ls, 'rev1 #10: cheeky_lines = the lines of cheeky_cut')
    got, prob = _ck(None, real)
    check(got == [] and prob and 'no "started"' in prob and rb2_.cheeky_problem(_a) == prob,
          'rev1 #11: no run.json started -> no lines and a problem (never a read of mixed starts)')
    # rev1 #12: a log appended across days: yesterday's 15:55-15:58 (same time of day) before today's start
    yday = ['15:55:00.000 [T1] DCS transport worker: deferred done waiter gave up after 100 ms (yesterday)', '15:58:00.000 [T1] yesterday end']
    got, prob = _ck('2026-12-09T15:53:06', yday + real[3:])
    check(not any('yesterday' in l for _, l in got) and any('interception armed' in l for _, l in got),
          'rev1 #12: yesterday\'s 15:55-15:58 lines (inside today\'s flight by time of day) are dropped: the last unbroken run only')
# ---- rev15 (2026-12-10) item 1: the flown Cheeky ini is read BOM-aware (exitrule.ini_text): a UTF-16 LE copy (as the rig's
# engine ini copies are) gave no DcsTransportWorker key with the UTF-8-only read
with tempfile.TemporaryDirectory() as _r15:
    for enc, bom in (('utf-16-le', b'\xff\xfe'), ('utf-8', b'')):
        _d = os.path.join(_r15, enc); os.makedirs(_d)
        with open(os.path.join(_d, 'cheeky-ini-flown.ini'), 'wb') as fh:
            fh.write(bom + '[CheekyFoveatedDLSS]\r\nDcsTransportWorker=1\r\n'.encode(enc))
        _x = rb2_.a1_arm(_d, 'on')
        check(_x['key'] == '1', f'rev15 #1: a1_arm reads DcsTransportWorker=1 from a {enc} cheeky-ini-flown.ini', str(_x['key']))
# ---- rev16 (review 14 #10): a1_arm's latch read is meaningful only on a start whose Cheeky lines can be cut (run.json
# "started", marks, a stamped Cheeky log): no latch -> nr None; a latch inside window 2 -> read, nr_kept 0 (window 1 = warm-up)
_NRLOST_L = ('DLSS-NR stopped for this session after 1 consecutive failed evaluations view=1 result=0xBAD00005 '
             'deviceRemovedReason=0x887A0005; the game\'s DLSS image is used without DLSS 5')
with tempfile.TemporaryDirectory() as _r16:
    def _a1start(name, ck_extra=(), cut_after=None):
        d = os.path.join(_r16, name); t0 = T + 8000
        write(d, 'run.json', {'run': name, 'started': iso(t0 - 35)})
        m = [(t0 + 5, 'F2'), (t0 + 20, 'F1')] + [(t0 + 30 + 40 * k, f'win {k + 1} a1 on') for k in range(5)] + [(t0 + 230, 'end')]
        if cut_after is not None:      # a start cut inside a window (the watchdog): its marks end at that window's mark
            m = [x for x in m if x[0] <= cut_after]
        mk(d, m)
        qv(d, [se(t0 + 30 + 2 * k, 9000) for k in range(100)] + [perf(t0 + 30 + 2 * k) for k in range(100)])
        write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=1\n')
        ck = [(t0 - 30, '[T1] Cheeky 0.5.3 Standalone initializing'), (t0 - 29, '[T1] DCS transport worker engaged: focus DLSS')] + list(ck_extra)
        write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'), ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ck)))
        return d, t0
    d0, t0 = _a1start('none')
    _x = rb2_.a1_arm(d0, 'on')
    check(rb2_.cheeky_problem(d0) is None and _x['nr'] is None and _x['nr_kept'] == 4 and _x['ck'] > 0,
          'rev16 #10: a1_arm on a start with run.json "started" and Cheeky lines, no latch -> nr None, 4 of 5 windows kept (window 1 not counted)', str(_x.get('nr_kept')))
    d1, t1 = _a1start('lost', [(T + 8000 + 30 + 40 + 10, '[T1] ' + _NRLOST_L)])
    _x = rb2_.a1_arm(d1, 'on')
    check(_x['nr'] is not None and _x['nr']['device_lost'] and _x['nr']['where'] == 'win 2 a1 on' and _x['nr_kept'] == 0 and _x['arm'] == d1,
          'rev16 #10 / #7: a device-lost latch inside window 2 -> read (nr), nr_kept 0 (window 1, the warm-up, not counted; was 1)', str(_x.get('nr')) + ' ' + str(_x.get('nr_kept')))
    # rev16 #1: the window a cut start ended in (its mark the arm's last mark) is read up to the rig's FAILED line
    d2, t2 = _a1start('cut', [(T + 8000 + 30 + 40 * 2 + 12, '[T1] ' + _NRLOST_L)], cut_after=T + 8000 + 30 + 40 * 2)
    with open(os.path.join(_r16, 'steps.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'{(DAY + dt.timedelta(seconds=T + 8000 + 30 + 40 * 2 + 20)):%Y-%m-%d %H:%M:%S} cut FAILED: watchdog ABORT (INVALID): x\n')
    _x = rb2_.a1_arm(d2, 'on')
    sp_, stop_, src_ = rb2_.arm_block_spans(d2, r'^win \d+ a1 (?P<w>on)$')
    check(_x['nr'] is not None and _x['nr']['where'] == 'win 3 a1 on' and stop_ is not None and 'FAILED' in src_,
          'rev16 #1: a latch inside the window a cut start ended in (open, ends at the rig\'s FAILED line) is read (block_windows dropped it)', str(_x.get('nr')) + f' {stop_} {src_}')
    # rev16 #9 / rev17 #6: Cheeky's CheekyFoveatedDLSS-Loader.log is UTF-16 LE with a BOM, CRLF, and (all 52 real copies of
    # 2026-12-09) ONE unstamped line; a decode test only: lines_bom gives that line (no NUL padding), cheeky_cut decodes the file
    # and drops it (no stamp before it: a line before the file's first stamp is dropped), nothing NUL-padded reaches the cut
    _ldr = os.path.join(d0, 'cheeky', 'CheekyFoveatedDLSS-Loader.log')
    with open(_ldr, 'wb') as fh:
        fh.write(b'\xff\xfe' + 'Cheeky: dxgi2.dll absent; forwarding to System32 DXGI (Win32=0)\r\n'.encode('utf-16-le'))
    _ls = [l for _, l in rb2_.cheeky_cut(d0)[0]]
    check(rb2_.rb.lines_bom(_ldr) == ['Cheeky: dxgi2.dll absent; forwarding to System32 DXGI (Win32=0)']
          and not any('\x00' in l or 'dxgi2' in l for l in _ls) and any('transport worker engaged' in l for l in _ls),
          'rev16 #9 / rev17 #6: the real UTF-16 LE Loader log (one unstamped line) decodes BOM-aware; cheeky_cut drops the unstamped '
          'line, the Standalone lines stay', repr(rb2_.rb.lines_bom(_ldr)) + ' ' + repr(_ls[-3:]))
    check(rb2_.rb.decode_bom(b'\xef\xbb\xbfa=1') == 'a=1' and rb2_.rb.decode_bom(b'\xff\xfe' + 'a=1'.encode('utf-16-le')) == 'a=1',
          'rev16 #9: rb.decode_bom drops a UTF-8 BOM and decodes UTF-16 LE (the one shared helper; exitrule.ini_text uses it)')

# ---- rev17 (2026-12-10, the user's decisions on review 16)
# #1: the 4 real watchdog aborts of 2026-12-09 (their real geometry: the last mark, early-now, watchdog "at", the rig's FAILED
# line with whole seconds, run.json error): open_block_stop / arm_error_time take early-now, never the FAILED second (it lay
# before the mark in 3 of 4); a device-lost latch inside the open block before early-now -> the KILL is kept
REAL_ABORTS = [   # (arm, previous marks, last mark, early-now, watchdog at, FAILED second, block rx, error)
    ('lrp_lrp_1209-1200_off', [('12:04:46.6775539', 'block 1 off'), ('12:05:32.4443857', 'block 2 on')], ('12:06:18.0115167', 'block 3 on'),
     '12:06:18.2643678', '12:06:18.7335979', '12:06:18', r'^block \d+ (?P<w>on|off)$',
     'watchdog ABORT (INVALID): the A/A windows differ (-0.022 / -0.491 ms, limits 0.5 / 0.3): the start drifted, the final read is INVALID'),
    ('fsr_fsr_075_1209-1432_off', [('14:36:31.3522079', 'win 1 fsr 075'), ('14:37:02.5930921', 'win 2 fsr 075')], ('14:37:33.9262117', 'win 3 fsr 075'),
     '14:37:34.0774422', '14:37:34.2714397', '14:37:34', r'^win \d+ fsr \S+$', 'watchdog ABORT (INVALID): Cheeky created no feature: Foveated SR did not run'),
    ('fsr_fsr_020_1209-1514_off', [('15:25:55.8279190', 'win 1 fsr 020'), ('15:26:27.0265550', 'win 2 fsr 020')], ('15:26:58.3370739', 'win 3 fsr 020'),
     '15:26:58.4542347', '15:26:58.6275003', '15:26:58', r'^win \d+ fsr \S+$', 'watchdog ABORT (INVALID): no Cheeky line of this start: Foveated SR not shown to run'),
    ('stereonr_snr_new_1209-1508_off', [('15:12:14.0479650', 'win 1 snr new'), ('15:12:45.2272908', 'win 2 snr new')], ('15:13:16.5076355', 'win 3 snr new'),
     '15:13:16.6537530', '15:13:16.8984157', '15:13:16', r'^win \d+ snr \S+$', 'watchdog ABORT (INVALID): no Cheeky FEATURE_VRAM / VRAM_STAGE line: the positive control cannot be read'),
]
D9 = dt.datetime(2026, 12, 9)


def _t9(hms):
    return dt.datetime.combine(D9.date(), dt.time.fromisoformat(hms[:15]))


def _z9(hms):
    """rev19 #4: the stamp with this machine's own UTC offset (.astimezone().isoformat(); was a fixed UTC+1 offset, wrong
    in another zone or in summer time)."""
    return _t9(hms).astimezone().isoformat()


def _abort_arm(rig, name, prev, last, now, at, failed, err, early=True, wd_at=True, latch_dt=None):
    d = os.path.join(rig, name)
    st = _t9(prev[0][0]) - dt.timedelta(seconds=240)
    rj = {'run': name, 'started': st.isoformat(), 'error': err}
    if wd_at:
        rj['watchdog'] = {'at': _z9(at), 'exit': 3, 'out': 'EARLY ABORT: ' + err.split(': ', 1)[1]}
    write(d, 'run.json', rj)
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{_z9(h)}\t{k}\t{lab}\n' for k, (h, lab) in enumerate(prev + [last])))
    if early:
        write(d, os.path.join('early', 'marks.tsv'), f'time\tqpc\tlabel\n{_z9(last[0])}\t1\t{last[1]}\n{_z9(now)}\t2\tearly-now\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'2026-12-09 {failed} {name} FAILED: {err}\n')
    ck = [(st + dt.timedelta(seconds=5), '[T1] Cheeky 0.5.3 Standalone initializing')]
    if latch_dt is not None:
        ck.append((_t9(last[0]) + dt.timedelta(seconds=latch_dt), '[T1] ' + _NRLOST_L))
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'),
          ''.join(f'{t:%H:%M:%S}.{t.microsecond // 1000:03d} {x}\n' for t, x in ck))
    return d


with tempfile.TemporaryDirectory() as _r17:
    for name, prev, last, now, at, failed, rx, err in REAL_ABORTS:
        rig = os.path.join(_r17, 'full', name, 'rig')
        d = _abort_arm(rig, name, prev, last, now, at, failed, err, latch_dt=0.1)
        tm, tn = _t9(last[0]), _t9(now)
        stop, src = rb2_.open_block_stop(d, None, rx)
        te, tsrc = rb2_.arm_error_time(d)
        check(stop == tn and 'early-now' in src and te == tn and 'early-now' in tsrc and dt.datetime.strptime(f'2026-12-09 {failed}', '%Y-%m-%d %H:%M:%S') <= tm + dt.timedelta(seconds=1),
              f'rev17 #1 {name}: the open block and the error time end at early-now ({now}), not the FAILED second ({failed})', f'{stop} {src} | {te} {tsrc}')
        nr = rb2_.nr_latch_in(rb2_.ck_timed(d), rb2_.arm_block_spans(d, rx)[0])
        keep, kn = rb2_.nr_keep_through([(d, err)], [(d, nr)]) if nr else (None, [])
        check(nr is not None and nr['device_lost'] and nr['where'] == last[1] and keep is True and 'early-now' in kn[0] and 'the KILL stands' in kn[0],
              f'rev17 #1 {name}: a device-lost latch 0.1 s after the last mark (inside the open block, before early-now) -> read and the KILL kept',
              f'{nr} {keep} {kn}')
        # rev18 #3: a device-lost latch BETWEEN early-now and the watchdog "at", built directly (the open block ends at early-now,
        # so nr_latch_in would not read it; rev17's check accepted "not read" and could not fail) -> judged against early-now: not kept
        ta = _t9(at)
        nr2 = dict(t=tn + (ta - tn) / 2, where=last[1], codes=['0x887A0005'], text='latch mid', line='latch mid', device_lost=True)
        k2 = rb2_.nr_keep_through([(d, err)], [(d, nr2)])
        check(tn < nr2['t'] < ta and k2[0] is False and len(k2[1]) == 1 and 'latch mid' in k2[1][0] and 'not before the rig\'s error' in k2[1][0]
              and 'early-now' in k2[1][0] and rb2_._hms(tn) in k2[1][0],
              f'rev18 #3 {name}: a latch between early-now ({now}) and the watchdog "at" ({at}) -> not kept, judged against early-now', f'{nr2} {k2}')
        # no sub-second source (no early\marks.tsv, no watchdog "at"): the FAILED line as the END of its second
        rig3 = os.path.join(_r17, 'failedonly', name, 'rig')
        d3 = _abort_arm(rig3, name, prev, last, now, at, failed, err, early=False, wd_at=False, latch_dt=0.1)
        fe = dt.datetime.strptime(f'2026-12-09 {failed}', '%Y-%m-%d %H:%M:%S') + dt.timedelta(seconds=0.999)
        s3, ss3 = rb2_.open_block_stop(d3, None, rx)
        t3, ts3 = rb2_.arm_error_time(d3)
        nr3 = rb2_.nr_latch_in(rb2_.ck_timed(d3), rb2_.arm_block_spans(d3, rx)[0])
        k3 = rb2_.nr_keep_through([(d3, err)], [(d3, nr3)]) if nr3 else (None, [])
        check(s3 == fe and 'FAILED' in ss3 and t3 == fe and 'FAILED' in ts3 and k3[0] is True,
              f'rev17 #1 {name}: only the FAILED line ({failed}) -> stop and error time {failed}.999 (end of its second), the latch at mark + 0.1 s kept',
              f'{s3} {ss3} | {t3} {ts3} | {k3}')

    # #2: each latch judged on its own arm. A latched AFTER A's error (watchdog "at"), B latched with no error on B -> KILL kept,
    # the note names B's latch; the VRAM veto stays global
    rig = os.path.join(_r17, 'two', 'rig')
    TA = dt.datetime(2026, 12, 9, 15, 26, 0)
    dA = os.path.join(rig, 'a1worker_a1_on3_1209-1500_off'); dB = os.path.join(rig, 'a1worker_a1_on1_1209-1400_off')
    write(dA, 'run.json', {'run': 'A', 'error': 'watchdog ABORT (INVALID): x', 'watchdog': {'at': (TA + dt.timedelta(seconds=10)).isoformat(), 'exit': 3}})
    write(dB, 'run.json', {'run': 'B'})
    nrA = dict(t=TA + dt.timedelta(seconds=20), where='win 3 a1 on', codes=['0x887A0005'], text='latch A', line='latch A', device_lost=True)
    nrB = dict(t=TA + dt.timedelta(seconds=30), where='win 2 a1 on', codes=['0x887A0005'], text='latch B', line='latch B', device_lost=True)
    eA = [(dA, 'watchdog ABORT (INVALID): x')]
    k, n = rb2_.nr_keep_through(eA, [(dA, nrA), (dB, nrB)])
    check(k is True and len(n) == 1 and 'latch B' in n[0] and os.path.basename(dB) in n[0] and 'latch A' not in n[0] and 'has no rig / watchdog error' in n[0],
          'rev17 #2: A latched after A\'s error + B latched with no error on B -> KILL kept, the note names B\'s latch', str(n))
    k, n = rb2_.nr_keep_through(eA, [(dA, nrA)])
    check(k is False and 'latch A' in n[0] and 'not before the rig\'s error' in n[0] and '15:26:10.000' in n[0],
          'rev17 #2: A alone, latched after A\'s error -> not kept, the note names A\'s latch and A\'s error time', str(n))
    nrA0 = dict(nrA, t=TA + dt.timedelta(seconds=5))
    k, n = rb2_.nr_keep_through(eA, [(dA, nrA0), (dB, nrB)])
    check(k is True and 'latch A' in n[0] and 'came before it' in n[0],
          'rev17 #2: A latched before A\'s error -> kept, judged on A (the earliest latch)', str(n))
    k, n = rb2_.nr_keep_through(eA + [(dB, 'DCS vram guard closed (the flight did not end with DCS running)')], [(dA, nrA0), (dB, nrB)])
    check(k is False and "not read over the rig's VRAM error" in n[0] and os.path.basename(dB) in n[0],
          'rev17 #2: a VRAM guard error of any arm vetoes the KILL (NO DATA (VRAM)), the latch named', str(n))

    # #3: steps_lines: the arm-local steps.log first; else the rig's steps.log; else the run folder's runner-*.txt
    run_ = os.path.join(_r17, 'runner'); rig = os.path.join(run_, 'rig'); dR = os.path.join(rig, 'x_y_1209-1000_off'); os.makedirs(dR)
    write(run_, 'runner-1.txt', f'2026-12-09 10:05:07 x_y_1209-1000_off FAILED: watchdog ABORT (INVALID): r\n')
    check(rb2_.rig_failed_times(dR) == [dt.datetime(2026, 12, 9, 10, 5, 7, 999000)],
          'rev17 #3: no steps.log (arm or rig) -> the run folder\'s runner-*.txt (exitrule.steps_lines), FAILED at the end of its second',
          str(rb2_.rig_failed_times(dR)))
    write(rig, 'steps.log', f'2026-12-09 10:05:09 x_y_1209-1000_off FAILED: rig\n')
    check(rb2_.rig_failed_times(dR) == [dt.datetime(2026, 12, 9, 10, 5, 9, 999000)], 'rev17 #3: the rig\'s steps.log before runner-*.txt')
    write(dR, 'steps.log', f'2026-12-09 10:05:11 x_y_1209-1000_off FAILED: arm\n')
    check(rb2_.rig_failed_times(dR) == [dt.datetime(2026, 12, 9, 10, 5, 11, 999000)], 'rev17 #3: the arm-local steps.log first')

    # #4: run.json "crash" is the rig's bare file NAME in <SavedGamesDcs>\Logs: resolved in the DCS Logs folder (dcs_logs)
    logs = os.path.join(_r17, 'Logs'); os.makedirs(logs)
    dC = os.path.join(_r17, 'crash', 'rig', 'c_c_1209-1100_off')
    write(dC, 'run.json', {'run': 'c', 'started': '2026-12-09T11:00:00', 'error': 'DCS crashed during the flight (dcs.20261209-111502.crash)',
                           'crash': 'dcs.20261209-111502.crash'})
    with open(os.path.join(os.path.dirname(dC), 'steps.log'), 'w', encoding='utf-8') as fh:
        fh.write('2026-12-09 11:15:09 c_c_1209-1100_off FAILED: DCS crashed during the flight (dcs.20261209-111502.crash)\n')
    tc, sc = rb2_.arm_error_time(dC, logs)
    check(tc == dt.datetime(2026, 12, 9, 11, 15, 9, 999000) and 'FAILED' in sc,
          'rev17 #4: run.json "crash" whose file is not in the DCS Logs folder -> not a source (FAILED end of second)', f'{tc} {sc}')
    cp = os.path.join(logs, 'dcs.20261209-111502.crash'); write(logs, 'dcs.20261209-111502.crash', 'x')
    ct = dt.datetime(2026, 12, 9, 11, 15, 2, 345000); os.utime(cp, (ct.timestamp(), ct.timestamp()))
    tc, sc = rb2_.arm_error_time(dC, logs)
    check(tc == ct and 'dcs.20261209-111502.crash' in sc and rb2_.rig_crash_file(dC, logs) == cp,
          'rev17 #4: run.json "crash" (bare name) resolved in the DCS Logs folder -> its mtime (sub-second) is the error time, the FAILED line unused',
          f'{tc} {sc}')
    old = dt.datetime(2026, 12, 9, 10, 0, 0); os.utime(cp, (old.timestamp(), old.timestamp()))
    check(rb2_.rig_crash_file(dC, logs) is None, 'rev17 #4: a crash file of that name older than run.json "started" -> not this start\'s')

# ---- rev18 (2026-12-10, the user's decisions on review 17)
# #1: arm_error_time's close candidate is run.json closeStarted (sub-second); the "closing DCS" note (whole seconds) only when
# closeStarted is missing, then as the END of its second. #2: open_block_stop takes early-now / watchdog "at" only of an abort
# (watchdog exit 3)
D18 = dt.datetime(2026, 12, 9, 15, 0, 0)
RX18 = r'^block \d+ (?P<w>on|off)$'


def _arm18(rig, name, rj, marks, steps, latch=None, early=None):
    d = os.path.join(rig, name)
    write(d, 'run.json', dict({'run': name, 'started': D18.isoformat()}, **rj))
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{(D18 + dt.timedelta(seconds=s)).isoformat()}\t{k}\t{lab}\n' for k, (s, lab) in enumerate(marks)))
    if early is not None:
        write(d, os.path.join('early', 'marks.tsv'), f'time\tqpc\tlabel\n{(D18 + dt.timedelta(seconds=early)).isoformat()}\t9\tearly-now\n')
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        fh.write(''.join(f'{(D18 + dt.timedelta(seconds=s)):%Y-%m-%d %H:%M:%S} {name} {txt}\n' for s, txt in steps))
    ck = [(D18 + dt.timedelta(seconds=5), '[T1] Cheeky 0.5.3 Standalone initializing')]
    if latch is not None:
        ck.append((D18 + dt.timedelta(seconds=latch), '[T1] ' + _NRLOST_L))
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'), ''.join(f'{t:%H:%M:%S}.{t.microsecond // 1000:03d} {x}\n' for t, x in ck))
    return d


_M18 = [(40, 'block 1 on'), (70, 'block 2 off'), (100, 'block 3 on'), (140, 'end')]
_E18 = 'capture verdict failed'
with tempfile.TemporaryDirectory() as _r18:
    # #1 closeStarted: the close note at 15:02:10 (whole second), closeStarted 15:02:10.7, the latch at 15:02:10.3 -> error time
    # 10.700 (closeStarted), the latch before it: KILL kept (rev17: the note at 10.000 -> not kept)
    d = _arm18(os.path.join(_r18, 'cs', 'rig'), 'cs_x_1209-1500_off', {'error': _E18, 'closeStarted': (D18 + dt.timedelta(seconds=130.7)).astimezone().isoformat()},
               _M18, [(130.3, 'closing DCS (rig close starts)'), (170, 'FAILED: ' + _E18)], latch=130.3)
    te, src = rb2_.arm_error_time(d)
    nr = rb2_.nr_latch_in(rb2_.ck_timed(d), rb2_.arm_block_spans(d, RX18)[0])
    k = rb2_.nr_keep_through([(d, _E18)], [(d, nr)]) if nr else (None, [])
    check(te == D18 + dt.timedelta(seconds=130.7) and src == 'run.json closeStarted' and nr is not None and nr['t'] == D18 + dt.timedelta(seconds=130.3)
          and k[0] is True and 'came before it' in k[1][0] and '15:02:10.700' in k[1][0] and 'run.json closeStarted' in k[1][0],
          'rev18 #1: latch 0.3 s into the close note\'s second, closeStarted 0.7 s into it -> error time 15:02:10.700 (closeStarted), KILL kept',
          f'{te} {src} | {nr} | {k}')
    # no closeStarted: the note (read through steps_lines(arm)) as the END of its second: 10.999 -> the latch at 10.3 kept
    d = _arm18(os.path.join(_r18, 'note', 'rig'), 'nt_x_1209-1500_off', {'error': _E18}, _M18,
               [(130.3, 'closing DCS (rig close starts)'), (170, 'FAILED: ' + _E18)], latch=130.3)
    te, src = rb2_.arm_error_time(d)
    nr = rb2_.nr_latch_in(rb2_.ck_timed(d), rb2_.arm_block_spans(d, RX18)[0])
    k = rb2_.nr_keep_through([(d, _E18)], [(d, nr)]) if nr else (None, [])
    check(te == D18 + dt.timedelta(seconds=130.999) and 'closing DCS' in src and 'end of its second' in src and k[0] is True and '15:02:10.999' in k[1][0],
          'rev18 #1: no closeStarted -> the "closing DCS" note at the end of its second (15:02:10.999), the latch at 10.3 kept', f'{te} {src} | {k}')
    # ... and a latch in the next second (11.2) is after it: not kept
    nr_ = dict(nr, t=D18 + dt.timedelta(seconds=131.2))
    k = rb2_.nr_keep_through([(d, _E18)], [(d, nr_)])
    check(k[0] is False and 'not before the rig\'s error' in k[1][0] and '15:02:10.999' in k[1][0],
          'rev18 #1: no closeStarted, the latch at 15:02:11.2 (after the note\'s second) -> not kept', str(k))
    # an arm-local steps.log is read for the close note too (steps_lines(arm), as FAILED): the arm's own note wins over the rig's
    write(d, 'steps.log', f'{(D18 + dt.timedelta(seconds=128)):%Y-%m-%d %H:%M:%S} nt_x_1209-1500_off closing DCS (rig close starts)\n')
    te, src = rb2_.arm_error_time(d)
    check(te == D18 + dt.timedelta(seconds=128.999) and 'closing DCS' in src,
          'rev18 #6: the close note is read through steps_lines(arm): the arm-local steps.log first (15:02:08.999)', f'{te} {src}')

    # #2: a watchdog that did NOT abort (exit 0, "at" and early-now 0.2 s after the last mark), the device-lost latch 15 s
    # after the mark, the rig's FAILED line 25 s after it -> the open block ends at the FAILED second's end, the latch is read and
    # the KILL kept (rev17: the open block ended at early-now, the latch was never read)
    d = _arm18(os.path.join(_r18, 'wd0', 'rig'), 'w0_x_1209-1500_off',
               {'error': 'DCS frozen: no frame for 10 s', 'watchdog': {'at': (D18 + dt.timedelta(seconds=100.2)).astimezone().isoformat(), 'exit': 0}},
               _M18[:3], [(125, 'FAILED: DCS frozen: no frame for 10 s')], latch=115, early=100.2)
    stop, ssrc = rb2_.open_block_stop(d, None, RX18)
    te, src = rb2_.arm_error_time(d)
    nr = rb2_.nr_latch_in(rb2_.ck_timed(d), rb2_.arm_block_spans(d, RX18)[0])
    k = rb2_.nr_keep_through([(d, 'DCS frozen: no frame for 10 s')], [(d, nr)]) if nr else (None, [])
    check(stop == D18 + dt.timedelta(seconds=125.999) and 'FAILED' in ssrc and te == stop and 'FAILED' in src
          and nr is not None and nr['where'] == 'block 3 on' and k[0] is True and '15:02:05.999' in k[1][0],
          'rev18 #2: watchdog exit 0 at mark + 0.2 s, latch at + 15 s, FAILED at + 25 s -> the block ends at 15:02:05.999 (FAILED), latch read, KILL kept',
          f'{stop} {ssrc} | {te} {src} | {nr} | {k}')
    # the same with exit 3 (an abort): the block ends at early-now (mark + 0.2 s) as before
    d = _arm18(os.path.join(_r18, 'wd3', 'rig'), 'w3_x_1209-1500_off',
               {'error': 'watchdog ABORT (INVALID): x', 'watchdog': {'at': (D18 + dt.timedelta(seconds=100.4)).astimezone().isoformat(), 'exit': 3}},
               _M18[:3], [(125, 'FAILED: watchdog ABORT (INVALID): x')], latch=115, early=100.2)
    stop, ssrc = rb2_.open_block_stop(d, None, RX18)
    check(stop == D18 + dt.timedelta(seconds=100.2) and 'early-now' in ssrc, 'rev18 #2: watchdog exit 3 -> the open block ends at early-now (15:01:40.200)', f'{stop} {ssrc}')

# ---- rev19 (2026-12-10, the user's decisions)
# #2: the rig's run.json failedAt (sub-second, rev11 of the rig) is taken where the FAILED line was; the FAILED line (+0.999 s)
# only for old runs without failedAt. Both ways: failedAt 0.3 s into the FAILED line's second
with tempfile.TemporaryDirectory() as _r19:
    _E19 = 'DCS frozen: no frame for 10 s'
    for nm_, fa in (('fa', D18 + dt.timedelta(seconds=125.3)), ('nofa', None)):
        rj_ = {'error': _E19}
        if fa is not None:
            rj_['failedAt'] = fa.astimezone().isoformat()
        d = _arm18(os.path.join(_r19, nm_, 'rig'), f'{nm_}_x_1209-1500_off', rj_, _M18[:3], [(125, 'FAILED: ' + _E19)], latch=125.5)
        stop, ssrc = rb2_.open_block_stop(d, None, RX18)
        te, src = rb2_.arm_error_time(d)
        nr = rb2_.nr_latch_in(rb2_.ck_timed(d), rb2_.arm_block_spans(d, RX18)[0])
        if fa is not None:
            # the open block ends at failedAt (05.300): the latch at 05.5 is past it (not inside the blocks); judged directly too
            nrd = dict(t=D18 + dt.timedelta(seconds=125.2), where='block 3 on', codes=['0x887A0005'], text='latch d', line='latch d', device_lost=True)
            k = rb2_.nr_keep_through([(d, _E19)], [(d, nrd)])
            k2 = rb2_.nr_keep_through([(d, _E19)], [(d, dict(nrd, t=D18 + dt.timedelta(seconds=125.5)))])
            check(stop == fa and ssrc == 'run.json failedAt' and te == fa and src == 'run.json failedAt' and nr is None
                  and k[0] is True and '15:02:05.300' in k[1][0] and k2[0] is False and 'run.json failedAt' in k2[1][0],
                  'rev19 #2: run.json failedAt (15:02:05.300) -> the open block and the error time end there, not at the FAILED second\'s end; '
                  'a latch at 05.2 kept, at 05.5 not', f'{stop} {ssrc} | {te} {src} | {nr} | {k} | {k2}')
        else:
            fe = D18 + dt.timedelta(seconds=125.999)
            k = rb2_.nr_keep_through([(d, _E19)], [(d, nr)]) if nr else (None, [])
            check(stop == fe and 'FAILED' in ssrc and te == fe and 'FAILED' in src and nr is not None and k[0] is True,
                  'rev19 #2: no failedAt (an old run) -> the FAILED line at the end of its second (15:02:05.999), the latch at 05.5 kept',
                  f'{stop} {ssrc} | {te} {src} | {nr} | {k}')
    # an unreadable failedAt falls back to the FAILED line
    d = _arm18(os.path.join(_r19, 'bad', 'rig'), 'bad_x_1209-1500_off', {'error': _E19, 'failedAt': 'not a time'}, _M18[:3], [(125, 'FAILED: ' + _E19)])
    check(rb2_.rig_failed_at(d) == [(D18 + dt.timedelta(seconds=125.999), rb2_.FAILED_LINE_SRC)], 'rev19 #2: an unreadable failedAt -> the FAILED line',
          str(rb2_.rig_failed_at(d)))
    # the rig's cleanup closeStarted (rev11: also an aborted arm's) is the close candidate as before
    d = _arm18(os.path.join(_r19, 'cs', 'rig'), 'cs_x_1209-1500_off', {'error': _E19, 'closeStarted': (D18 + dt.timedelta(seconds=126.4)).astimezone().isoformat()},
               _M18, [])
    check(rb2_.rig_close_start(d) == [(D18 + dt.timedelta(seconds=126.4), 'run.json closeStarted')] and rb2_.arm_error_time(d)[0] == D18 + dt.timedelta(seconds=126.4),
          'rev19 #2: closeStarted (the cleanup\'s) is the error time of an arm with no other source', str(rb2_.arm_error_time(d)))

    # #5: early-now is an error time only of an abort (watchdog exit 3): a watchdog-tagged error with exit 0 -> early-now not taken
    _EW = 'watchdog ABORT (INVALID): x'
    d = _arm18(os.path.join(_r19, 'w0', 'rig'), 'w0_x_1209-1500_off', {'error': _EW, 'watchdog': {'at': (D18 + dt.timedelta(seconds=100.4)).astimezone().isoformat(), 'exit': 0}},
               _M18[:3], [(125, 'FAILED: ' + _EW)], early=100.2)
    te, src = rb2_.arm_error_time(d)
    check(te == D18 + dt.timedelta(seconds=125.999) and 'FAILED' in src,
          'rev19 #5: watchdog exit 0 + early-now + a watchdog-tagged error -> early-now not taken (the FAILED line, end of its second)', f'{te} {src}')
    d = _arm18(os.path.join(_r19, 'w3', 'rig'), 'w3_x_1209-1500_off', {'error': _EW, 'watchdog': {'at': (D18 + dt.timedelta(seconds=100.4)).astimezone().isoformat(), 'exit': 3}},
               _M18[:3], [(125, 'FAILED: ' + _EW)], early=100.2)
    te, src = rb2_.arm_error_time(d)
    check(te == D18 + dt.timedelta(seconds=100.2) and 'early-now' in src, 'rev19 #5: watchdog exit 3 -> early-now (15:01:40.200)', f'{te} {src}')

    # #3: cheeky_cut ends at max(last mark + CK_TAIL_S, open_block_stop): an open last block whose stop (failedAt) lies 300 s
    # after its mark keeps a line 250 s after the mark (was cut at mark + 180 s); a line past the stop is cut; a closed start
    # (last mark "end") keeps only the 180 s tail
    for nm_, marks_, want in (('open', _M18[:3], True), ('closed', _M18, False)):
        d = _arm18(os.path.join(_r19, 'ck' + nm_, 'rig'), f'ck{nm_}_x_1209-1500_off', {'error': _E19, 'failedAt': (D18 + dt.timedelta(seconds=400)).astimezone().isoformat()},
                   marks_, [(400, 'FAILED: ' + _E19)])
        last_ = marks_[-1][0]
        with open(os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log'), 'a', encoding='utf-8') as fh:
            for s_, tag in ((last_ + 170, 'tail170'), (100 + 250, 'late250'), (420, 'past')):
                t_ = D18 + dt.timedelta(seconds=s_); fh.write(f'{t_:%H:%M:%S}.{t_.microsecond // 1000:03d} [T1] {tag}\n')
        ls = ' '.join(l for _, l in rb2_.cheeky_cut(d)[0])
        ok_ = ('late250' in ls) == want and 'past' not in ls and 'tail170' in ls
        check(ok_, f'rev19 #3: cheeky_cut, {nm_} last block (failedAt {400 - last_} s after the last mark) -> the line 250 s after block 3 '
                   f'{"kept" if want else "cut (closed start: mark + 180 s)"}, the line past the stop cut', ls)

# #1: block 2's a1worker (readout_block3.r_a1): an ON start with the device-lost latch and the worker's own "device removed"
# stop, the rig's error after the latch (failedAt) -> KILL kept; before the latch -> NO DATA (aborted), not a KILL
_NRL19 = ('DLSS-NR stopped for this session after 1 consecutive failed evaluations view=1 result=0xBAD00005 '
          'deviceRemovedReason=0x887A0005; the game\'s DLSS image is used without DLSS 5')
with tempfile.TemporaryDirectory() as root:
    plan(os.path.join(root, 'plan2.json')); write(root, 'judder_stub.py', JUDDER_STUB)
    b1 = os.path.join(root, 'block1round'); write(b1, os.path.join('readout', 'live1_aa-launchvar.txt'), G11)
    t1 = T + 9000      # a1_on1's t0 (a1(): index 1)
    for rn, fa_s, want_, what in (('k_after', t1 + 300, '**KILL**', 'the rig error (failedAt) after the latch -> KILL kept'),
                                  ('k_before', t1 + 60, 'NO DATA', 'the rig error (failedAt) before the latch -> not kept')):
        rig = os.path.join(root, rn, 'rig')
        a1(rig)
        d_ = os.path.join(rig, f'a1worker_a1_on1_{ST}_off')
        with open(os.path.join(d_, 'cheeky', 'CheekyFoveatedDLSS.log'), 'a', encoding='utf-8') as fh:
            fh.write(f'{ts(t1 + 80)} [T1] {_NRL19}\n{ts(t1 + 81)} [T5] {STOP_L}\n')
        j = json.load(open(os.path.join(d_, 'run.json'), encoding='utf-8'))
        j.update(error='capture verdict failed', failedAt=(DAY + dt.timedelta(seconds=fa_s)).astimezone().isoformat()); write(d_, 'run.json', j)
        p, md = readout(root, rn, ['--block1-run', b1])
        sec_ = section(md, 'a1worker')
        ok_ = want_ in row(md, 'a1worker') and '- kill: b2:a1_on1: ' in sec_ and 'DCS transport worker stopped for this session: private D3D12 device removed' in sec_ and 'run.json failedAt' in sec_
        ok_ = ok_ and (('the KILL stands' in sec_ and 'device lost: 0x887A0005' in sec_) if want_ == '**KILL**'
                       else ('KILL' not in row(md, 'a1worker') and "not before the rig's error" in sec_))
        check(ok_, f'rev19 #1 a1worker (block 2): device-lost latch + the worker\'s "device removed" stop, {what}', row(md, 'a1worker') + '\n' + sec_ + p.stderr[-1500:])

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
