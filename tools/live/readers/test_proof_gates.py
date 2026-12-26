"""Negative cases of the live readers (test audit 2026-12-14): a missing log, the feature off and each reader's own defect must
never read PASS / GO / CLEAN. Synthetic starts in the real line formats; no flight, no DCS.
  py -3 -I test_proof_gates.py"""
import contextlib, datetime as dt, io, json, os, re, subprocess, sys, tempfile

os.environ['DCSC_DCS_VERSION'] = '2.9.33.31054'  # the fixtures are of 2.9.33 (readout_verify2933 wants 2.9.34 by default since 2026-12-17)
os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb, readout_block2 as rb2, readout_block3 as b3, readout_block4 as b4   # noqa: E401,E402
import readout_verify2933 as v33, readout_verify_r12 as vr, readout_rcsmoke as rc, readout_soak as soak   # noqa: E401,E402
import readout_rcextra as rx, readout_q41gain as q41, readout_stockall as sa, readout_stall as stl   # noqa: E401,E402
import readout_vbpinpack as vp, readout_fastrej as fr, readout_w11notes as w11, readout_vbgate as vg   # noqa: E401,E402
import readout_smallex as sx, test_readout_verify2933 as tv   # noqa: E401,E402

DAY, T0 = dt.datetime(2026, 12, 14), 14 * 3600
GOOD = re.compile(r'^(\w+ )?(PASS|GO|CLEAN|EXACT|OK)\b|^SMOKE .*\bWORKS\b')
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    passes, fails = passes + bool(ok), fails + (not ok)
    print(('PASS ' if ok else 'FAIL ') + what + ('' if ok else '\n' + str(detail)[-1500:]))


def ts(s):
    return (DAY + dt.timedelta(seconds=s)).strftime('%H:%M:%S.%f')[:12]


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def write(d, rel, data):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(data if isinstance(data, str) else json.dumps(data))


def log(d, rel, ev):
    write(d, rel, ''.join(f'{ts(s)} {x}\n' for s, x in sorted(ev, key=lambda z: z[0])))


def perf(a, b, ft=lambda s: 20.0, step=2):
    out, s = [], a
    while s <= b:
        f = ft(s)
        out += [(s, f'perf: fps={1000 / f:.1f} ft p50/p95={f:.1f}/{f + 3:.1f} ms render-thread busy=97% gpu util=82% (dcs 76%) '
                    f'verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2) engine=on governor=0 views=4'),
                (s + 0.5, f'small exact2: 2.0 s block=0 frames={int(2000 / f)} rt_us/f={f * 900:.1f}')]
        s += step
    return out


def start(name, marks, qv, run=None, mission='heavy_germany_f4.miz', fly=True, clean=True, rj=None, files=None):
    run = run or tempfile.mkdtemp(prefix='gates-')
    d = os.path.join(run, 'rig', name); os.makedirs(d)
    write(d, 'run.json', {'run': name, 'started': iso(T0 - 200), 'fly': iso(T0 - 30), **(rj or {})})
    if marks:
        write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in marks))
    if qv:
        log(d, 'DcsQvCull.log', qv)
    write(d, 'dcs.log', f'2026-12-14 13:57:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
          + ('2026-12-14 13:59:30.000 INFO    DcsQvCull (Main): rig autostart: flying (model time 1.2 s)\n' if fly else ''))
    for rel, data in (files or {}).items():
        write(d, rel, data)
    if clean:
        last = max([s for s, _ in marks] or [T0])
        with open(os.path.join(run, 'rig', 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{DAY + dt.timedelta(seconds=last + 27):%Y-%m-%d %H:%M:%S} {name} DCS closed normally', file=fh)
    return run, d


def verdict(mod, run, item, *extra):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        mod.main(['--run', run, '--dcs-logs', os.path.join(run, 'none'), *extra])
    with open(os.path.join(run, f'readout-{item}.json'), encoding='utf-8') as fh:
        j = json.load(fh)
    return j['verdict'], j


def failing(j, row, what):
    check(not GOOD.match(j['verdict']) and row in j['failing'], f'{what} -> {j["verdict"]}, {row}', json.dumps(j)[:1400])


# ------------------------------------------------------------------ every reader in use: nothing to read is never a pass
ARMS = {'readout_rcsmoke.py': 'rcsmoke_rcs', 'readout_soak.py': 'soak_soak', 'readout_verify2933.py': 'verify2933_verify',
        'readout_verify_r12.py': 'verifyr12_verify', 'readout_stockall.py': 'stockall_sa', 'readout_vbpinpack.py': 'vbpinpack_vp1',
        'readout_q41gain.py': 'q41gain_q41', 'readout_fastrej.py': 'fastrej_fr', 'readout_smallex.py': 'smallex_sx', 'readout_plean.py': 'plean_pl', 'readout_vbgate.py': 'vbgate_vg_cpu',
        'readout_fdmask.py': 'fdmask_fdm', 'readout_govfg.py': 'govfg_gov', 'readout_sfiltgpu.py': 'sfiltgpu_sgx', 'readout_w11notes.py': 'w11notes_w11v',
        'readout_srvtrim.py': 'srvtrim_st', 'readout_i34mon.py': 'i34mon_a', 'readout_reopen.py': 'reopen_a', 'readout_rtfi.py': 'rtfi_a',
        'readout_gpumap.py': 'gpumap_a', 'readout_a2engage.py': 'a2engage_a2e_b', 'readout_i34mod.py': 'i34mod_ni1',
        'readout_ctxlock_round.py': 'ctxlock_a', 'readout_pboost.py': 'pboost_a', 'readout_keysmoke.py': 'keysmoke_ks'}
for f, arm in ARMS.items():
    check(os.path.isfile(os.path.join(HERE, f)), f'{f} is here')   # a reader that is gone gives no pass either
    for what, setup in (('empty round', None), ('arm folder without any log', arm)):
        run = tempfile.mkdtemp(prefix='gates-'); os.makedirs(os.path.join(run, 'rig'))
        if setup:
            write(os.path.join(run, 'rig', f'{arm}_1214-1400_off'), 'run.json', {'started': iso(T0)})
        p = subprocess.run([sys.executable, '-I', os.path.join(HERE, f), '--run', run], capture_output=True, text=True, timeout=120)
        vs = [json.load(open(os.path.join(run, n), encoding='utf-8')).get('verdict') for n in os.listdir(run) if n.endswith('.json')]
        said = [m.group(1) for m in re.finditer(r'VERDICT \S+ (.+)', p.stdout)]
        check(not any(GOOD.match(str(v) or '') for v in vs + said), f'{f}: {what}: no pass ({(vs + said)[:1] or "exit " + str(p.returncode)})', p.stdout + p.stderr)


# ------------------------------------------------------------------ rcsmoke and soak: three legs
def worker(a, b, n=90):
    return [(s, f'DCS transport worker: {n} focus evaluations off the render thread in the last 1.0 s, longest 900 us; since start: failures 0')
            for s in range(a, b, 1 if b - a < 900 else 5)]


def legs(name, mk, leg_at, leg_len, cut=None, evals=90, vram=None, crash='', legs_n=2, perf_to=None, **kw):
    """cut: the engine's and Cheeky's logs of the last leg stop there (seconds into the leg)."""
    qv, ck = [], []
    for i, s in enumerate(leg_at):
        e = s + (leg_len if cut is None or i < len(leg_at) - 1 else cut)
        qv += perf(s, e); ck += worker(s, e, evals)
        if vram:
            qv += [(x + 0.3, f' vram: DCS uses {vram(i + 1, x - s):.0f} of 31419 MB local budget') for x in range(s, e, 10)]
    run, d = start(name, mk, qv, rj={'legs': [{'leg': k + 2, 'fly': iso(0), 'awake': True} for k in range(legs_n)]}, **kw)
    log(d, 'cheeky/CheekyFoveatedDLSS.log', ck)
    if crash:
        log(d, 'cheeky/CheekyFoveatedDLSS_crash.log', [(leg_at[0] + 20, crash)])
    return run


RC_AT = [T0, T0 + 250, T0 + 500]
RC_MK = [(T0, 'leg 1'), (T0 + 200, 'leg 1 restart to 2'), (T0 + 250, 'leg 2 FLY'), (T0 + 450, 'leg 2 restart to 3'), (T0 + 500, 'leg 3 FLY'), (T0 + 700, 'end')]
RC = 'rcsmoke_rcs_1214-1400_off'
check(verdict(rc, legs(RC, RC_MK, RC_AT, 200), 'rcsmoke')[0] == 'SMOKE PASS', 'rcsmoke: the good start passes', verdict(rc, legs(RC, RC_MK, RC_AT, 200), 'rcsmoke'))
failing(verdict(rc, legs(RC, RC_MK, RC_AT, 200, cut=60), 'rcsmoke')[1], 'perf', 'rcsmoke: leg 3 stops after 60 s')
failing(verdict(rc, legs(RC, RC_MK[:-1], RC_AT, 200), 'rcsmoke')[1], 'legs', 'rcsmoke: no end mark')
failing(verdict(rc, legs(RC, RC_MK[:4], RC_AT[:2], 200), 'rcsmoke')[1], 'legs', 'rcsmoke: two marked legs')
failing(verdict(rc, legs(RC, RC_MK, RC_AT, 200, evals=0), 'rcsmoke')[1], 'worker', 'rcsmoke: worker off')
failing(verdict(rc, legs(RC, RC_MK, RC_AT, 200, crash='EXCEPTION 0xC0000005'), 'rcsmoke')[1], 'no_fault', 'rcsmoke: Cheeky crash log')
failing(verdict(rc, legs(RC, RC_MK, RC_AT, 200, clean=False), 'rcsmoke')[1], 'exit', 'rcsmoke: exit not shown')

SK, SK_AT = 'soak_soak_1214-1400_off', [T0, T0 + 1000, T0 + 2000]
SK_MK = [(T0, 'leg 1')]
for i, s in enumerate(SK_AT, 1):
    SK_MK += ([(s, f'leg {i} FLY')] if i > 1 else []) + [(s + 20, f'F1 leg {i} 0'), (s + 300, f'F2 leg {i} 1'), (s + 330, f'F1 leg {i} 1'), (s + 600, f'F2 leg {i} 2'),
                                                         (s + 630, f'F1 leg {i} 2'), (s + 900, f'F2 leg {i} 3')]
    SK_MK += [(s + 930, f'leg {i} restart to {i + 1}')] if i < 3 else [(s + 930, 'end')]


def drift(rate=0.0, over=0.0, start_mb=14000):
    """MB: the mission-start fall, +1 GB while F2, rate MB/min in the leg, over MB/min across the soak."""
    return lambda leg, s: start_mb + max(0, 1500 - 10 * s) + (1000 if s % 300 < 30 and s >= 300 else 0) + rate * s / 60 + over * ((leg - 1) * 1000 + s) / 60


def proc(run, rate=0.0):
    write(run, 'soak-proc.tsv', 'time\thandles\tprivate_mb\n' + ''.join(f'{iso(T0 + s)}\t{5000 + rate * s / 60:.0f}\t30000\n' for s in range(0, 2960, 30)))
    return run


def sk(handles=0.0, **kw):
    return verdict(soak, proc(legs(SK, SK_MK, SK_AT, 930, **kw), handles), 'soak')


v, j = sk(vram=drift())
check(v == 'SOAK PASS', 'soak: flat VRAM passes over the mission-start fall and the F2 view', json.dumps(j)[:1500])
failing(sk(vram=drift(rate=30))[1], 'vram_flat', 'soak: 30 MB/min leak inside the legs')
failing(sk(vram=drift(over=30))[1], 'vram_flat', 'soak: 30 MB/min leak that outlives the restart')
check(soak.slope([(DAY + dt.timedelta(seconds=s), drift(rate=30)(1, s)) for s in range(180, 480, 10)]) < 20, 'soak: the old slope does not see that leak after the F2 view')
failing(sk(vram=drift(), handles=40)[1], 'handles_flat', 'soak: 40 handles/min')
failing(sk()[1], 'vram_flat', 'soak: no vram lines')
failing(sk(vram=drift(), cut=400)[1], 'perf', 'soak: leg 3 stops at 400 s')
failing(sk(vram=drift(), evals=0)[1], 'worker', 'soak: worker off')


def tex(wipe_at=(), full=0, fault=0, live=3000):
    """The two recorders' 10 s lines over the three legs (ADDITION 2026-12-16)."""
    out = []
    for x in range(T0 + 10, T0 + 2930, 10):
        w = sum(x >= T0 + a for a in wipe_at)
        out += [(x + 0.1, f'  shadow recorder 10 s texture table: 34 entries live, 0.0 built/frame, 0.1 rebuilt/frame, 9 maintenances deferred (lock busy), 0 table full; render-target mip replays 1.93/frame; built as: usable 28, class 0, 0x678 0, mip-set 0, swap due 0, fault 0'),
                (x + 0.1, f'  gbuffer recorder 10 s texture table: {live} entries live, 1 built/frame, 1 rebuilt/frame, {x - T0} evicted, {w} wipes, {full} table full, 5 maintenances deferred (lock busy); built as: usable 1023, class 0, 0x678 0, mip-set 0, swap due 0, fault {fault}')]
    return out


def sk_tex(lines, **kw):
    run = proc(legs(SK, SK_MK, SK_AT, 930, vram=drift(), **kw))
    p = os.path.join(run, 'rig', SK, 'DcsQvCull.log')
    with open(p, encoding='utf-8') as fh:
        old = fh.read().splitlines()
    d = os.path.dirname(p); log(d, 'extra.log', lines)
    with open(os.path.join(d, 'extra.log'), encoding='utf-8') as fh:
        old += fh.read().splitlines()
    os.remove(os.path.join(d, 'extra.log'))
    write(d, 'DcsQvCull.log', '\n'.join(sorted(old)) + '\n')
    v, j = verdict(soak, run, 'soak')
    with open(os.path.join(run, 'readout-soak.md'), encoding='utf-8') as fh:
        return v, j['rows']['texture tables'], fh.read()


check(j['rows']['texture tables'][0] == 'NO DATA', 'soak: no table lines -> NO DATA, the verdict as before', j['rows']['texture tables'])
v, r, md = sk_tex(tex())
check(v == 'SOAK PASS' and r[0] == 'REPORT' and r[1].count('most live 3000 G-buffer / 34 shadow of 8192') == 3 and r[1].count('wipes 0, in mid-leg 0, table full 0, faults 0') == 3 and 'No frame time of this flight proves a gain' in md, 'soak: the tables are reported per leg', (v, r))
v, r, md = sk_tex(tex(wipe_at=(1010, 1500), full=2, fault=1, live=6100))
check(v == 'SOAK PASS' and 'leg 2: most live 6100' in r[1] and 'wipes 2, in mid-leg 1 (' in r[1] and r[1].count('in mid-leg 0') == 2 and 'faults 100' in r[1], 'soak: a wipe in mid-leg is named, the one at the restart apart, nothing is judged', (v, r))
v, j = verdict(soak, legs(SK, SK_MK, SK_AT, 930, vram=drift()), 'soak')
check(v.startswith('NOT RESOLVED'), 'soak: no proc file -> NOT RESOLVED', v)

# ------------------------------------------------------------------ rcextra
HUD = [(T0 + 1, 'symbology: record render point hooked'), (T0 + 290, 'symbology: 900 commits, views present 4 (window 5, overflow 0), alpha valid 1 / not 0, cost GPU 0.1')]
NGT = [(T0 + 1, 'dlss repair: parts running: low light'), (T0 + 290, 'dlss repair: applied 900, skipped 0, injected 900')]
MK = [(T0, 'hud a'), (T0 + 300, 'end')]
INI = {'live/ofxr/ofxr_bridge.ini': '[ofxr]\nhud_symbology=1\n'}


def extra(item, arm, qv, **kw):
    run, d = start(f'{item}_{arm}_1214-1400_off', MK, qv, **kw)
    if item == 'nightrc' and not kw.get('files'):
        log(d, 'cheeky/CheekyFoveatedDLSS.log', worker(T0, T0 + 300))
    return verdict(rx, run, item, '--item', item)[1]


full = perf(T0 - 10, T0 + 305)
for item, arm, ev, kw in (('sharphud', 'shud', HUD, {'files': INI}), ('nightrc', 'night', NGT, {})):
    j = extra(item, arm, full + ev, **kw)
    check(j['verdict'] == 'SMOKE PASS', f'{item}: the good start passes', json.dumps(j)[:1400])
    failing(extra(item, arm, perf(T0 - 10, T0 + 100) + ev, **kw), 'perf', f'{item}: the log stops after 50 perf lines')
    failing(extra(item, arm, full, **kw), 'views' if item == 'sharphud' else 'repair_ran', f'{item}: feature off')
    failing(extra(item, arm, full + ev, clean=False, **kw), 'exit', f'{item}: exit not shown')
failing(extra('nightrc', 'night', full + NGT, files={'cheeky/CheekyFoveatedDLSS.log': ''}), 'worker', 'nightrc: no worker line')

# ------------------------------------------------------------------ verify_r12 (the verify2933 start plus the r12 rows)
R12 = [(-95, 'resolve: Scene.dll 0x6b127b3f: 40 verified (3 moved), 0 refused'), (-94, vr.SCENE_OK),
       (-93, vr.OVL_HOOK + ' (4 sites found by content: replay 1)')]
R12_FILES = {'engine-ini-flown.ini': '[D3D]\nBillboardVbSpread=256\nBillboardPrefilterCache=1\n', 'profile.json': {'neuralRendering': True},
             'live/ofxr/ofxr_bridge.ini': '[ofxr]\nsharp_composition=0\nfree_cadence=0\n',
             'cheeky/CheekyFoveatedDLSS.log': '14:00:10.000 DCS transport worker: 90 focus evaluations off the render thread\n'}


def r12(qv=None, drop=(), files=None, cpu=None, meta=None, sound='on(by=content)'):
    run = tempfile.mkdtemp(prefix='gates-')
    q = [x for x in tv.QV + R12 + (qv or []) if not any(s in x[1] for s in drop)]
    c = cpu or [tv.CPU[0].replace('sound=1', f'sound={sound}')] + tv.CPU[1:]
    for a in ('verify', 'vsound'):
        d = tv.make(run, qv=q, cpu=c, meta=meta, name=f'verifyr12_{a}_1210-1400_off')
        for rel, data in {**R12_FILES, **(files or {})}.items():
            write(d, rel, data)
        if a == 'vsound':
            write(d, 'profile.json', {'binauralAudio': False, 'engineCpuOptSoundCull': True})
    return verdict(vr, run, 'verifyr12')


def r12_fails(what, arm, row, **kw):
    v, j = r12(**kw)
    check(v == 'FAIL' and row in j['arms'][arm]['failing'], f'verify_r12: {what} -> {row}', json.dumps({k: x['failing'] for k, x in j['arms'].items()}))


v, j = r12()
check(v == 'PASS', 'verify_r12: the good start passes', json.dumps({k: x['failing'] for k, x in j['arms'].items()}))
r12_fails('no resolver summary', 'verify', 'resolve_sum', drop=('resolve: ',))
r12_fails('a lever refused', 'verify', 'resolve_levers', qv=[(-92, 'resolve: cascade cache off: render')])
r12_fails('scene layout not verified', 'verify', 'scene_layout', drop=('CollectionInfo',))
r12_fails('prefilter off in the flown ini', 'verify', 'prefilter_ini', files={'engine-ini-flown.ini': '[D3D]\nBillboardVbSpread=256\nBillboardPrefilterCache=0\n'})
r12_fails('worker without evaluations', 'verify', 'transport', files={'cheeky/CheekyFoveatedDLSS.log': '14:00:10.000 DCS transport worker: 0 focus evaluations off the render thread\n'})
r12_fails('old sound cull', 'vsound', 'cpu_sound', sound='1')
r12_fails('CPU Opt log of an older start', 'verify', 'cpu_init', meta={'writtenThisStart': False})
r12_fails('CPU Opt log without a start stamp', 'verify', 'cpu_init', meta={'lastWrite': iso(T0)})


# ------------------------------------------------------------------ q41gain
def q41run(d=-0.2, packed=True, **kw):
    mk, qv = [], []
    for k in range(1, 17):
        w, s = q41.PATTERN[(k - 1) % 4], T0 + 20 * k
        mk.append((s, f'block {k} {w}'))
        p = 50.0 if w == 'on' and packed else 0.0
        for i in range(4):
            g = 3.0 + (d if w == 'on' else 0) + 0.01 * ((k * 7 + i) % 5)
            qv.append((s + 4 * i + 2, f'vb spread: 4.0 s block={k} x timing=1 | gpu frames=100 a gbuffer_ms={g:.3f} flat_ms=1.000 flat_billboard_ms=0.1 (3.0 draws/f) '
                                      f'packed=9 ({p:.1f}/f) | pack K=2 packed=9 ({p:.1f}/f)'))
    mk.append((T0 + 340, 'end'))
    return start('q41gain_q41_1214-1400_off', mk, qv + perf(T0, T0 + 341), **kw)


for what, kw, want in (('the good start', {}, 'GO'), ('never flew', {'fly': False}, 'NOT RESOLVED'), ('exit not shown', {'clean': False}, 'NOT RESOLVED'),
                       ('a crash', {'rj': {'error': 'DCS crashed (DCS.exe gone)'}}, 'NOT RESOLVED'), ('packing never on', {'packed': False}, 'INVALID')):
    run, d = q41run(**kw)
    out = q41.judge(d, run, os.path.join(run, 'none'))
    check(out['verdict'] == want, f'q41gain: {what} -> {want}', {k: x for k, x in out.items() if k != 'blocks'})


# ------------------------------------------------------------------ stockall and vbpinpack: the ABBA frame
def abba(marks_of, ft, **kw):
    return start(qv=perf(T0 - 30, marks_of[-1][0] + 1, ft) + kw.pop('ev', []), marks=marks_of, **kw)


ORDER = ['off', 'on', 'on', 'off'] * 4
B_MK = [(T0 - 30, 'settle'), (T0 + 20, 'aa 1'), (T0 + 75, 'aa 2')] + [(T0 + 130 + 60 * i, f'block {i + 1} {w}') for i, w in enumerate(ORDER)] + [(T0 + 1090, 'end')]


def word(s):
    i = int((s - T0 - 130) // 60)
    return ORDER[i] if 0 <= i < 16 else 'off'


def stock(switch=True, **kw):
    ev, prev = [(T0 - 40, 'hotkey: engine optimizations OFF')], 'off'
    for s, l in B_MK:
        w = l.split()[-1]
        if l.startswith('block') and w != prev and switch:
            ev.append((s + 0.2, f'hotkey: engine optimizations {w.upper()}')); prev = w
    return verdict(sa, abba(B_MK, lambda s: 20.0 - (4 if word(s) == 'on' else 0) + 0.01 * (s % 5), name='stockall_sa_1214-1400_off', ev=ev, **kw)[0], 'stockall')


v, j = stock()
check(v == 'REPORT', 'stockall: the good start reports', j)
check(stock(clean=False)[0].startswith('INVALID (exit'), 'stockall: exit not shown -> INVALID', stock(clean=False))
check(stock(rj={'error': 'DCS crashed (DCS.exe gone)'})[0].startswith('INVALID (exit'), 'stockall: a crash -> INVALID')
check(stock(switch=False)[0].startswith('INVALID'), 'stockall: the kill switch never moved -> INVALID')

PIN = 'vb pin: load total: 40 billboard-size VBs (4 MB), {} pinned to a fast address, {} fallback'


def pin(order, bad=None, engaged=True):
    """5 starts of 4 legs; bad: the start whose exit is a crash."""
    run = tempfile.mkdtemp(prefix='gates-')
    for n in range(1, 6):
        mk, ev = [(T0 - 60, 'settle')], []
        for i, w in enumerate(order):
            s = T0 + 120 * i
            mk += ([(s - 40, f'leg {i + 1} FLY')] if i else []) + [(s, f'block {i + 1} {w}'), (s + 70, f'load {i + 1}')]
            ev.append((s - 35, PIN.format(40 if w == 'on' and engaged else 0, 0)))
        mk.append((T0 + 440, 'end'))
        ft = lambda s: 20.0 - (0.5 if order[min(3, max(0, int((s - T0 + 40) // 120)))] == 'on' else 0) + 0.01 * ((s + n) % 5)
        abba(mk, ft, name=f'vbpinpack_vp{n}_1214-140{n}_off', ev=ev, run=run, clean=n != bad, rj={'error': 'DCS crashed (DCS.exe gone)'} if n == bad else None)
    return verdict(vp, run, 'vbpinpack')


UP, DOWN = ['off', 'on', 'on', 'off'], ['on', 'off', 'off', 'on']
v, j = pin(UP)
check(v == 'GO', 'vbpinpack: five clean starts GO', j)
check(pin(DOWN, bad=3)[0].startswith('KILL'), 'vbpinpack: a crash with the pin engaged at exit -> KILL', pin(DOWN, bad=3))
check(pin(UP, bad=3)[0].startswith('NOT RESOLVED'), 'vbpinpack: a crash with the pin off -> NOT RESOLVED', pin(UP, bad=3))
check(pin(UP, engaged=False)[0].startswith('INVALID'), 'vbpinpack: nothing pinned -> INVALID')


# ------------------------------------------------------------------ stall: a start counts as clean only when the logs could show one
def stall_row(to, pimax=True):
    run, d = start('cand_D_std01_1214-1400_off', [], perf(T0, to), rj={'arm': 'D_std01', 'pid': 4242, 'briefing': iso(T0), 'fly': iso(T0 + 5), 'closeStarted': iso(T0 + 300)})
    stl.PIMAX = os.path.join(run, 'pimax'); stl.LIVE = run
    if pimax:
        write(stl.PIMAX, 'pvr_srv_log_1.txt', '[26-12-14 13:59:00.000][1][info][PSRV] pid[4242] connected\n')
    return stl.start_row(os.path.join(d, 'run.json'))


r = stall_row(T0 + 299)
check(not r['stall'] and not r['invalid'], 'stall: perf lines to the close -> a clean start', r)
check(stall_row(T0 - 1)['invalid'], 'stall: no perf line after the briefing -> invalid, not clean')
check(stall_row(T0 + 100, pimax=False)['invalid'], 'stall: silent and no Pimax log -> invalid, not clean')
check(not stall_row(T0 + 100)['invalid'], 'stall: silent, the Pimax log read -> counted')

# ------------------------------------------------------------------ fastrej / smallex: one kind never drawn is not read
T = lambda s: DAY + dt.timedelta(seconds=s)
FB = [(k, w, T(T0 + 60 * k), T(T0 + 60 * k + 50), T(T0 + 60 * k)) for k, w in enumerate(('off', 'on'))]
vbs = lambda on, off: [(T(T0 + 60 * k + 20), f'vb spread: 5.0 s block=0 | frames=100 | spread={a} x pack K=2 packed={b}') for k, (a, b) in enumerate((off, on))]
check(fr.exactness(vbs((900, 500), (900, 500)), FB)[0] is True, 'fastrej: same spread and packed draws: no visible loss')
check(fr.exactness(vbs((900, 0), (900, 0)), FB)[0] is None, 'fastrej: 0 packed in both arms -> not read')
check(fr.exactness(vbs((900, 400), (900, 500)), FB)[0] is False, 'fastrej: packed draws lost -> loss')
check(fr.verdict_of('GO', None).startswith('INVALID') and 'visible' in fr.verdict_of('GO', False), 'fastrej: a GO needs the counts')


# ------------------------------------------------------------------ vbgate: the FG start
def fgrun(end=T0 + 300, mk_end=True, pinned=True, fg=True, unpin=False, **kw):
    ev = [(T0 - 20, 'trees by limit: cost set pinned (every billboard VB pinned at creation)')] if pinned else []
    ev += [(T0 + 150, 'trees by limit: cost set unpinned (stock = DCS\'s own billboard VB)')] if unpin else []
    run, d = start('vbgate_vg_fg_1214-1400_off', [(T0, 'settle'), (T0 + 60, 'gate 1'), (T0 + 180, 'gate 2')] + ([(T0 + 300, 'end')] if mk_end else []),
                   perf(T0 - 30, end) + ev, **kw)
    if fg:
        t0 = T0 - 100
        a = 60 | (30 << 16)
        write(d, f'ofxr-bridge-flight-{DAY + dt.timedelta(seconds=t0):%Y%m%d-%H%M%S}-pid1.log', ''.join(
            f'seq={i} ms={(s - t0) * 1000.0:.3f} tid=7 phase=I op=adaptive_throughput result=6 dur_us=0 a={a} b=0 c=0\n' for i, s in enumerate(range(T0 - 90, T0 + 300))))
    return vg.fg_check(d, [], run, os.path.join(run, 'none'))


check(fgrun() == 'STAYS OFF', 'vbgate fg: the good start stays off', fgrun())
for what, kw in (('log stops after 60 s', {'end': T0 + 60}), ('no end mark', {'mk_end': False}), ('not pinned', {'pinned': False}), ('unpinned in flight', {'unpin': True}),
                 ('no frame generation', {'fg': False}), ('exit not shown', {'clean': False}), ('never flew', {'fly': False})):
    check(fgrun(**kw).startswith('NO PROOF'), f'vbgate fg: {what} -> NO PROOF', fgrun(**kw))

# ------------------------------------------------------------------ shared pieces
run, d = start('x_a_1214-1400_off', [(T0, 'end')], perf(T0, T0 + 10))
check(v33.unproven(d, run, None, 'heavy_germany_f4.miz') == '', 'unproven: a flown, cleanly closed start is proven')
check('want' in v33.unproven(d, run, None, 'other.miz'), 'unproven: another mission')
os.remove(os.path.join(d, 'run.json'))
check(v33.exit_row(d, run, None)[0][0] == 'FAIL', 'exit_row: a start without run.json is not a clean exit')
black = {k: dict(size=(8, 8), g0=[[0] * b4.GRID for _ in range(b4.GRID)], g1=None, src='x') for k in (1, 2)}
try:
    iv = b4.image_verdict(black, {k: dict(x) for k, x in black.items()})[0]
except Exception as e:
    iv = f'{type(e).__name__}: {e}'
check(iv == 'NO DATA', 'image_verdict: black in both arms -> NO DATA', iv)

# a start the rig never made (20261214-1802: stopped at the idle gate) is NOT FLOWN; once DCS started, a FAIL stays a FAIL
for f, item, arm, extra_args in (('r12f', 'defprofile', 'def', ['--item', 'defprofile']), ('rcsmoke', 'rcsmoke', 'rcs', []), ('soak', 'soak', 'soak', []), ('verify2933', 'verify2933', 'verify', []),
                                 ('verify_r12', 'verifyr12', 'verify', []), ('rcextra', 'sharphud', 'shud', ['--item', 'sharphud'])):
    for line, want in (('idle gate ({} DCS start): waiting (user idle 100 s)', 'NOT FLOWN'), ('{} DCS started pid 1, environment x', 'FAIL')):
        run = tempfile.mkdtemp(prefix='gates-'); name = f'{item}_{arm}_1214-1400_off'
        os.makedirs(os.path.join(run, 'rig', name))
        write(os.path.join(run, 'rig'), 'steps.log', '2026-12-14 14:00:00 ' + line.format(name) + '\n')
        p = subprocess.run([sys.executable, '-I', os.path.join(HERE, f'readout_{f}.py'), '--run', run, *extra_args], capture_output=True, text=True, timeout=120)
        m = re.search(rf'VERDICT {item}: (.+)', p.stdout)
        check(bool(m) and want in m.group(1), f'{item}: "{line[:30]}" -> {want}', p.stdout + p.stderr)

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
