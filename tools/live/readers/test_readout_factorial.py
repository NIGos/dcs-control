"""Synthetic test of readout_factorial.py (no flight): fake start folders in the real line formats (engine DcsQvCull.log with
"small exact2" / "perf:" / "config: ini reloaded" lines, Cheeky's "live reload: applied" lines, the rig's marks.tsv and
steps.log), a factorial plan as gen-factorial.ps1 writes it. Known effects must come back inside their CI, a missing reload
line makes the start INVALID, dirty windows are left out, drift is absorbed, a lever 0.2 ms slower fails non-inferiority.
fact2 (2026-12-09): engagement lines in the payload's / Cheeky's formats (inert lever -> INERT not KILL, PARTIAL, LEAK, early
abort on an inert lever); gates per metric (primary valid + secondary noisy -> VALID with the secondary labelled).
  py -3 -I test_readout_factorial.py"""
import datetime as dt, json, os, random, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_factorial as rf  # noqa: E402

DAY = dt.datetime(2026, 12, 9)
T0 = 13 * 3600
fails = passes = 0
NAMES = ['vbpin', 'emptyskip2', 'prefilter', 'a1live']
LEVERS = [dict(name='vbpin', kind='engine', section='D3D', key='BillboardPack', off='272', on='0', confirm='engine'),
          dict(name='emptyskip2', kind='engine', section='RtMeasure', key='EmptySkip2', off='0', on='1', confirm='engine'),
          dict(name='prefilter', kind='engine', section='D3D', key='BillboardPrefilterCache', off='0', on='1', confirm='engine'),
          dict(name='a1live', kind='cheeky', section='', key='DcsTransportWorker', off='0', on='1', confirm='cheeky')]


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


def table_cells(reps=3, k=4):
    gray = []
    for i in range(2 ** k):
        g = i ^ (i >> 1)
        gray.append(''.join(str((g >> j) & 1) for j in range(k)))
    cells, n = [], 0
    for r in range(1, reps + 1):
        for b in (gray if r % 2 else gray[::-1]):
            n += 1
            cells.append(dict(k=n, rep=r, bits=b))
    return cells


def make_plan(reps=3, levers=LEVERS, cell_sec=40, settle=8, aa=45):
    return dict(version=1, levers=levers, reps=reps, cellSec=cell_sec, settleSec=settle, aaSec=aa, cells=table_cells(reps, len(levers)))


def make_start(root, plan, eff_rt, eff_ft, base_rt=12.0, base_ft=22.0, seed=1, noise=0.4, drift=0.0, aa_shift=(0.0, 0.0),
               skip_reload=(), user_cells=(), bad_cells=(), inter=None, ft_follows=True, ft_noise=0.5, name='factorial_x_1213',
               aa_shift_ft=None, inert=(), leak=(), prefilter_needs_spread=False):
    """Write one start. eff_rt / eff_ft: per lever effect on the render-thread work / frame interval (ms). Per-line noise
    `noise` ms (a 32 s cell holds 16 lines: cell sd ~ noise / 4). skip_reload: [(cell k, lever name)] reload lines left out.
    user_cells: cells where steps.log notes the user active. bad_cells: cells whose values are +5 ms (outside cause).
    fact2: aa_shift_ft: the A/A shift of the frame interval alone (default: aa_shift for both metrics). Engagement lines in
    the real formats (vb pin / vb spread / prefilter / empty skip / Cheeky transport worker): inert = lever names whose on
    cells log the machinery idle (vbpin: hook stays in; emptyskip2: skipped 0 armed 0; prefilter: cache stays direct-mapped;
    a1live: no worker line); leak = lever names active in their off cells too; prefilter_needs_spread: the prefilter lines
    exist only while the spread hook runs (vbpin off), as on the real payload."""
    rnd = random.Random(seed)
    ix = {l['name']: i for i, l in enumerate(plan['levers'])}

    def act(nm, x):   # is lever nm acting in a cell with bits x
        if nm not in ix:
            return False
        on = x[ix[nm]] == 1
        return (on and nm not in inert) or (not on and nm in leak)

    def eng_lines(t0, length, x):
        armed = 0
        for i in range(int(length // 5)):
            tt = t0 + 5.0 * (i + 1) + 0.02
            vbp = act('vbpin', x)
            if not vbp:
                qv.append((tt, 'vb spread: 5.0 s block=0 stride=256 passes=0x5 timing=0 | frames=213 | draws seen=14433 (67.8/f) spread=1698 stock=0 '
                               'near-miss=0 | source VBs=15 | pack K=16 packed=12735 (59.8/f, 88.2 % of seen) stock: vs=0'))
            if not vbp or not prefilter_needs_spread:
                four = act('prefilter', x)
                qv.append((tt + 0.001, 'vb spread prefilter: block=0 on | prefiltered=905722 (3805.6/f) of which by size 396402 (1665.6/f, cache on) | DrawPre cpu not measured us/f=0.0 (calls 0)'))
                qv.append((tt + 0.002, 'vb spread prefilter passed on: block=0 | no note 0.0/f, size not cached 0.0/f, billboard shape and size '
                                       + ('123.5/f (size cache 4-way)' if four else '0.0/f (size cache direct-mapped; reasons not counted with BillboardPrefilterCache=0)')))
            if 'emptyskip2' in ix and (x[ix['emptyskip2']] == 1 or 'emptyskip2' in leak):
                es = act('emptyskip2', x)
                armed += 7 if es else 0
                qv.append((tt + 0.003, f'empty skip2: callers vf8=733430 vf6=0 other=727109; skipped={40 if es else 0} (outside vt[8] 0) noArgsBuffer=0 noBucket=0 noRoom=0 r33=0; draws paired=720760'))
                qv.append((tt + 0.004, 'empty skip2 watch: live=1 gaveUp=0 covered=1 epoch=1968 gaps=' + ('0' if es else '1967') + ' (last: a toggle point ran while an entry was lost) repairs=257'))
                qv.append((tt + 0.005, 'empty skip: not armed: c0: no proof=122 inputs not fresh=3 c1: no proof=125 c2: no proof=125; args offset = manager offset x1 0 x4 0 x32 0 other 0'))
                qv.append((tt + 0.006, f'empty skip: asked={90 if es else 0} skipped={40 if es else 0} unknownKey=0 learnConflicts=0 verified=0 latched=0 '
                                       f'c0 armed={armed} skip=0 keep=0 c1 armed=0 skip=0 keep=0 c2 armed=0 skip=0 keep=0'))
        if act('a1live', x):
            for i in range(int(length // 2)):
                tt = t0 + 2.0 * (i + 1) + 0.5
                ck.append((DAY + dt.timedelta(seconds=tt), f'{ts(tt)} [T12728] DCS transport worker: 95 focus evaluations off the render thread in 1.00 s '
                                                            '(inline 0, first frames of new features or textures inline 0, render thread waited for the worker 0 times)'))
    d = os.path.join(root, name); os.makedirs(d, exist_ok=True)
    W, A, S = plan['cellSec'], plan['aaSec'], plan['settleSec']
    marks, qv, ck = [], [], []
    t = T0 + 30.0
    ncell = len(plan['cells'])
    lev = plan['levers']

    def window(t0, length, rt, ft):
        for i in range(int(length // 2)):
            tt = t0 + 2.0 * (i + 1)
            qv.append((tt, f'small exact2: 2.00 s blocks=1 frames=90 rt_us/f={(rt + rnd.gauss(0, noise)) * 1000:.1f}'))
            f = ft + rnd.gauss(0, ft_noise)
            qv.append((tt + 0.01, f'perf: fps={1000.0 / f:.2f} ft p50/p95=22.0/25.0 ms render-thread busy=60% gpu util=90% (dcs 88%) governor=0'))
    sft = aa_shift if aa_shift_ft is None else aa_shift_ft
    for w in (1, 2):
        marks.append((t, f'aa {w}'))
        window(t, A, base_rt + aa_shift[w - 1], base_ft + sft[w - 1])
        t += A
    prev = '0' * len(lev)
    starts = {}
    for c in plan['cells']:
        bits = c['bits']
        x = [int(b) for b in bits]
        rt = base_rt + sum(e * xi for e, xi in zip(eff_rt, x)) + drift * (c['k'] - ncell / 2) / ncell
        ft = base_ft + sum(e * xi for e, xi in zip(eff_ft, x)) + drift * (c['k'] - ncell / 2) / ncell
        if inter:
            for (i, j), g in inter.items():
                rt += g * x[i] * x[j]; ft += g * x[i] * x[j]
        if c['k'] in bad_cells:
            rt += 5.0; ft += 5.0
        marks.append((t, f'cell {c["k"]} r{c["rep"]} {bits}'))
        starts[c['k']] = t
        for j in range(len(lev)):
            if bits[j] != prev[j] and lev[j]['name'] == 'vbpin':   # the payload's hook state line follows the key
                vin = (bits[j] == '1' and 'vbpin' not in inert) or (bits[j] == '0' and 'vbpin' in leak)
                qv.append((t + 1.6, 'vb pin: spread per-draw hook ' + ('out: every billboard VB is pinned (DCS\'s binding, fast address)' if vin
                                                                       else 'back in: not every billboard VB is pinned')))
            if bits[j] != prev[j] and lev[j]['name'] == 'prefilter':
                four = (bits[j] == '1' and 'prefilter' not in inert) or (bits[j] == '0' and 'prefilter' in leak)
                qv.append((t + 1.7, 'vb spread prefilter: size cache ' + ('4-way, 4096 slots ([D3D] BillboardPrefilterCache=1)' if four
                                                                          else 'direct-mapped, 512 slots ([D3D] BillboardPrefilterCache=0)')))
            if bits[j] != prev[j] and (c['k'], lev[j]['name']) not in skip_reload:
                tgt = lev[j]['on'] if bits[j] == '1' else lev[j]['off']
                if lev[j]['kind'] == 'cheeky':
                    ck.append((DAY + dt.timedelta(seconds=t + 1.5), f'{ts(t + 1.5)} DCS Control live reload: applied {lev[j]["key"]}={tgt}; next start: none'))
                else:
                    qv.append((t + 1.5, f'config: ini reloaded at {ts(t + 1.5)[:8]}, keys changed: {lev[j]["section"]}.{lev[j]["key"]} {lev[j]["off"] if tgt == lev[j]["on"] else lev[j]["on"]}->{tgt} (1 keys, 1 engine)'))
        window(t, W, rt, ft)
        eng_lines(t, W, x)
        prev = bits
        t += W
    marks.append((t, 'end'))
    with open(os.path.join(d, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(marks)))
    with open(os.path.join(d, 'DcsQvCull.log'), 'w', encoding='utf-8') as fh:
        fh.write(''.join(f'{ts(s)} {txt}\n' for s, txt in sorted(qv, key=lambda q: q[0])))
    with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as fh:
        json.dump({'run': name, 'started': iso(T0 - 100)}, fh)     # rev1 #10: the Cheeky cut needs the DCS start
    with open(os.path.join(d, 'steps.log'), 'w', encoding='utf-8') as fh:
        for k in user_cells:
            fh.write(f'{(DAY + dt.timedelta(seconds=starts[k] + 15)):%Y-%m-%d %H:%M:%S} {name} note: the user was active 5 s ago (the arm goes on)\n')
    return d, ck


def run(plan, eff_rt, eff_ft, rules='plan', **kw):
    root = tempfile.mkdtemp(prefix='factest_')
    try:
        d, ck = make_start(root, plan, eff_rt, eff_ft, **kw)
        return rf.analyze(d, plan, ck=ck, rules=rules)
    finally:
        shutil.rmtree(root, ignore_errors=True)


def inside(st, true):
    return st['lo'] <= true <= st['hi']


# ---------------------------------------------------------------------------------------------------------- unit
check(abs(rf.tq(30) - 2.042) < 1e-9 and abs(rf.tq(40) - 2.0215) < 0.002 and abs(rf.tq(1000) - 1.9623) < 0.003 and abs(rf.tq(39, False) - 1.685) < 0.003,
      't quantiles (table to 30 df, 1/df beyond: 40 df 2.021, 39 df one-sided 1.685)')
X = [[1, x] for x in range(6)]
b, v, rss, df = rf.fit_ls(X, [3 + 2 * x for x in range(6)])
check(abs(b[0] - 3) < 1e-9 and abs(b[1] - 2) < 1e-9 and rss < 1e-12 and df == 4, 'least squares recovers an exact line')
try:
    rf.fit_ls([[1, 1], [2, 2], [3, 3], [4, 4]], [1, 2, 3, 4]); sing = False
except rf.Singular:
    sing = True
check(sing, 'a rank-deficient design raises Singular')
cells = table_cells(2)
check(len({c['bits'] for c in cells}) == 16 and cells[16]['bits'] == cells[15]['bits'] and cells[31]['bits'] == cells[0]['bits'] and
      all(sum(a != b for a, b in zip(cells[i]['bits'], cells[i + 1]['bits'])) <= 1 for i in range(31)),
      'test design: 16 distinct cells, one key per step, second replicate mirrored')

# ---------------------------------------------------------------------------------------------------------- recovery
plan = make_plan(3)
TRUE_RT = [-0.30, -0.10, 0.0, 0.0]
TRUE_FT = [-0.30, -0.10, 0.0, 0.0]
res = run(plan, TRUE_RT, TRUE_FT, seed=11)
check(res['status'] == 'VALID' and res['clean'] == 48, 'clean synthetic start is VALID with 48 clean cells', rf.render(res))
rt = res['fits']['rt']
check(all(inside(rt['lever'][n], e) for n, e in zip(NAMES, TRUE_RT)), 'known render-thread effects recovered inside their 95 % CI',
      str({n: rt['lever'][n] for n in NAMES}))
check(0.015 < rt['lever']['vbpin']['se'] < 0.07, 'standard error per lever near the method\'s 0.034 ms (cell sd ~0.1)', str(rt['lever']['vbpin']['se']))
check(inside(rt['cum'], sum(TRUE_RT)), 'cumulative (all on - all off) = sum of the effects, inside its CI', str(rt['cum']))
check(all(inside(rt['loo'][n], sum(TRUE_RT) - e) for n, e in zip(NAMES, TRUE_RT)), 'leave-one-out = cumulative minus that lever, inside its CI')
ft = res['fits']['ft']
check(all(inside(ft['lever'][n], e) for n, e in zip(NAMES, TRUE_FT)), 'frame-interval effects recovered too (second endpoint)')
check(res['cum']['verdict'] == 'GO' and res['levers']['vbpin']['verdict'] == 'PASS', 'cumulative GO and the faster lever PASS',
      str(res['cum']) + str(res['levers']))
check(res['levers']['prefilter']['verdict'] == 'PASS' and res['levers']['a1live']['verdict'] == 'PASS',
      'neutral levers (0 ms) pass non-inferiority at +0.15', str(res['levers']))
check(res['direct']['n_on'] == 3 and res['direct']['n_off'] == 3 and abs(res['direct']['rt'] - sum(TRUE_RT)) < 0.25,
      'the direct all-on / all-off contrast is reported from the 3 + 3 cells', str(res['direct']))
txt = rf.render(res)
check('cumulative (all on - all off)' in txt and 'all on except vbpin' in txt and 'Two-way interactions' in txt, 'report has cumulative, leave-one-out, interactions')

# ---------------------------------------------------------------------------------------------------------- non-inferiority
res = run(plan, [0.0, 0.0, 0.0, 0.20], [0.0, 0.0, 0.0, 0.20], seed=12)
check(res['levers']['a1live']['verdict'] == 'KILL' and res['levers']['vbpin']['verdict'] == 'PASS',
      'a lever 0.2 ms slower fails non-inferiority (KILL), the neutral ones pass', str(res['levers']) + str(res['fits']['rt']['lever']['a1live']))
res = run(plan, [0.0, 0.0, 0.0, 0.10], [0.0, 0.0, 0.0, 0.10], seed=13, noise=1.2, rules='r1')
check(res['levers']['a1live']['verdict'] in ('NOT RESOLVED', 'PASS', 'KILL') and res['status'] == 'INVALID'
      and any('sd' in x for x in res['invalid']), 'rules r1: noisy render-thread cycles (cell sd above 0.25 ms) make the start INVALID', str(res['invalid']))
# fact2 (2026-12-09): gates per metric; the secondary gates only label the secondary table
res = run(plan, [0.0, 0.0, 0.0, 0.10], [0.0, 0.0, 0.0, 0.10], seed=13, noise=1.2)
txt = rf.render(res)
check(res['status'] == 'VALID' and not res['invalid'] and any('cell sd' in x for x in res['noisy'])
      and 'NOISY, NOT JUDGED' in txt and 'noisy, not judged' in txt and 'secondary:' not in ' '.join(v['why'] for v in res['levers'].values())
      and res['flags'] == [] and res['cum']['verdict'] != rf.CYCLES_ONLY,
      'rules r2: primary valid, secondary noisy (cycles cell sd > 0.25): VALID, the cycles table labelled "noisy, not judged", no secondary line / flags / CYCLES ONLY',
      str(res['invalid']) + str(res['noisy']) + txt[:1500])
res = run(plan, [-0.4, -0.2, 0.0, 0.0], [0.0, 0.0, 0.0, 0.0], seed=40, ft_noise=0.3, noise=1.6)
check(res['status'] == 'VALID' and res['noisy'] and res['cum']['verdict'] in ('NOT RESOLVED', 'GO', 'NO-GO'),
      'rules r2: with the secondary noisy the cumulative is never RENDER-THREAD CYCLES ONLY', str(res['cum']))
g = rf.gates_of({'gates': {'rules': 'r2', 'primary': {'aaDriftMaxMs': 0.4}, 'secondary': {'role': 'validity'}}})
check(g['primary']['aaDriftMaxMs'] == 0.4 and g['secondary']['role'] == 'validity' and g['secondary']['cellSdMaxMs'] == 0.25
      and rf.gates_of({})['rules'] == 'r2' and rf.gates_of({'gates': {}}, 'r1')['secondary']['role'] == 'validity',
      'gates: the plan\'s "gates" override r2 per key; no gates -> r2; --rules r1 forces the first-read gates')
pj = json.load(open(os.path.join(HERE, 'factorial', 'factorial.json'), encoding='utf-8-sig'))
pg = rf.gates_of(rf.load_plan(os.path.join(HERE, 'factorial', 'factorial.json')))
check('gates' in pj['factorial'] and pg['primary']['role'] == 'validity' and pg['secondary']['role'] == 'label' and pg['rules'] == 'r2',
      'factorial\\factorial.json carries the explicit gates (primary validity, secondary label)')
res = run(plan, [0.0, 0.0, 0.0, 0.14], [0.0, 0.0, 0.0, 0.14], seed=14, noise=0.7)
st = res['fits']['rt']['lever']['a1live']; sf = res['fits']['ft']['lever']['a1live']
check(res['status'] == 'VALID' and (res['levers']['a1live']['verdict'] == 'PASS') == (sf['hi_os'] < 0.15 and sf['lo_os'] <= 0),
      'PASS means exactly: the frame interval\'s (primary) one-sided upper bound under +0.15, its lower bound not above 0', str(sf) + str(res['levers']['a1live']))
# audit 2026-12-09: rt_us/f is QueryThreadCycleTime (includes the barrier spin): the frame interval decides, cycles are secondary
res = run(plan, [0.0, 0.0, 0.0, 0.30], [0.0, 0.0, 0.0, 0.0], seed=26)
check(res['status'] == 'VALID' and res['levers']['a1live']['verdict'] == 'PASS' and 'secondary' in res['levers']['a1live']['why']
      and 'not judged' in res['levers']['a1live']['why'],
      'render-thread cycles +0.3 ms (e.g. more barrier spin) with the frame interval unchanged: PASS on the interval, the cycles reported as secondary (old reader: KILL)',
      str(res['levers']['a1live']))
res = run(plan, [0.0, 0.0, 0.0, 0.0], [-0.25, -0.25, 0.0, 0.0], seed=27)
check(res['status'] == 'VALID' and res['cum']['verdict'] == 'GO' and res['levers']['vbpin']['verdict'] == 'PASS' and 'faster' in res['levers']['vbpin']['why'],
      'frame interval -0.5 ms with the cycles flat (the freed time became spin elsewhere or the cycle counter missed it): cumulative GO on the primary (old reader: NOT RESOLVED)',
      str(res['cum']) + str(res['levers']['vbpin']))
txt = rf.render(res)
import readout_block5 as r5  # noqa: E402
check('PRIMARY' in txt and 'incl. barrier spin' in txt and 'QueryThreadCycleTime' in txt and txt.find('## frame interval') < txt.find('## render-thread cycles')
      and 'including its spin in the logic / render barrier' in rf.__doc__ and "OWN work" not in rf.__doc__,
      'report and docstring: the frame interval first and PRIMARY, rt_us/f named render-thread cycles incl. barrier spin (QueryThreadCycleTime), never "own work"', txt[:1500])
check(rf.CYCLES_ONLY == r5.CYCLES_ONLY and rf.NOT_A_WIN == r5.NOT_A_WIN and 'own work' not in r5.__doc__.split('Bound:')[0].replace('Not "own work"', ''),
      'factorial and block 5 share one wording (CYCLES_ONLY / NOT_A_WIN); block 5\'s docstring no longer calls rt_us/f own work')

# ---------------------------------------------------------------------------------------------------------- INVALID rules
res = run(plan, TRUE_RT, TRUE_FT, seed=15, skip_reload=[(3, 'emptyskip2')])
check(res['status'] == 'INVALID' and any('switch not confirmed' in x and 'emptyskip2' in x for x in res['invalid']),
      'a missing engine reload line -> INVALID', str(res['invalid']))
res = run(plan, TRUE_RT, TRUE_FT, seed=15, skip_reload=[(2, 'vbpin')])
check(res['status'] == 'INVALID' and any('cell 2 vbpin' in x for x in res['invalid']), 'cell 2 vbpin unconfirmed is named in the reasons', str(res['invalid']))
cheeky_cell = next(c['k'] for c in plan['cells'] if c['k'] > 1 and c['bits'][3] != plan['cells'][c['k'] - 2]['bits'][3])
res = run(plan, TRUE_RT, TRUE_FT, seed=15, skip_reload=[(cheeky_cell, 'a1live')])
check(res['status'] == 'INVALID' and any('a1live' in x for x in res['invalid']), 'a missing Cheeky "live reload: applied" line -> INVALID', str(res['invalid']))
res = run(plan, TRUE_RT, TRUE_FT, seed=16, aa_shift=(0.0, 0.5), rules='r1')
check(res['status'] == 'INVALID' and any('A/A drift' in x for x in res['invalid']), 'rules r1: A/A drift of 0.5 ms in the cycles (limit 0.30) -> INVALID', str(res['invalid']))
res = run(plan, TRUE_RT, TRUE_FT, seed=16, aa_shift=(0.0, 0.5), aa_shift_ft=(0.0, 0.0))
check(res['status'] == 'VALID' and any('A/A drift' in x for x in res['noisy']) and not res['invalid'],
      'rules r2: A/A drift 0.5 ms in the cycles only (frame interval flat) -> VALID, secondary noisy', str(res['invalid']) + str(res['noisy']))
res = run(plan, TRUE_RT, TRUE_FT, seed=16, aa_shift=(0.0, 0.0), aa_shift_ft=(0.0, 0.8))
check(res['status'] == 'INVALID' and any('A/A drift' in x and 'frame interval' in x for x in res['invalid']),
      'rules r2: A/A drift 0.8 ms in the frame interval (primary limit 0.50) -> INVALID', str(res['invalid']))
res = run(plan, TRUE_RT, TRUE_FT, seed=16, aa_shift=(0.0, 0.15))
check(res['status'] == 'VALID', 'A/A drift of 0.15 ms is inside the limit', str(res['invalid']))
res = run(plan, TRUE_RT, TRUE_FT, seed=17, user_cells=list(range(1, 17)))
check(res['status'] == 'INVALID' and any('too few clean cells' in x for x in res['invalid']), 'a third of the cells dirty (under 75 % clean) -> INVALID', str(res['invalid']))
small = make_plan(3, cell_sec=40)
res = run(small, TRUE_RT, TRUE_FT, seed=18, bad_cells=[], user_cells=[])
short = dict(small); short['cellSec'] = 14   # 14 - 8 s settle = 6 s: 3 lines, about 270 frames
res_short = run(short, TRUE_RT, TRUE_FT, seed=18)
check(res_short['status'] == 'INVALID' and any('too few' in x for x in res_short['invalid']), 'cells with too few samples are dropped -> INVALID', str(res_short['invalid'])[:600])

# ---------------------------------------------------------------------------------------------------------- dirty windows, drift
res = run(plan, TRUE_RT, TRUE_FT, seed=19, user_cells=[4, 9, 25], bad_cells=[4, 9, 25])
dropped = sorted(c['k'] for c in res['cells'] if c['why'])
check(res['status'] == 'VALID' and dropped == [4, 5, 9, 10, 25, 26] and all('user active' in ' '.join(c['why']) for c in res['cells'] if c['why']),
      'cells with user input (and the next one: the 30 s lead of the user rule) are dropped as dirty and named; the +5 ms they hold does not leak', str(dropped) + str(res['invalid']))
check(all(inside(res['fits']['rt']['lever'][n], e) for n, e in zip(NAMES, TRUE_RT)), 'effects still recovered with 3 dirty cells left out')
res = run(plan, TRUE_RT, TRUE_FT, seed=20, bad_cells=[4, 9, 25])
check(not all(inside(res['fits']['rt']['lever'][n], e) for n, e in zip(NAMES, TRUE_RT)) or res['fits']['rt']['s'] > 0.25 or res['status'] == 'INVALID',
      'control: the same +5 ms cells NOT flagged dirty would corrupt the fit (the dirty rule matters)')
res = run(plan, TRUE_RT, TRUE_FT, seed=21, drift=1.5)
rt = res['fits']['rt']
check(res['status'] == 'VALID' and all(inside(rt['lever'][n], e) for n, e in zip(NAMES, TRUE_RT)) and abs(rt['trend'] - 1.5) < 0.2,
      'a 1.5 ms linear drift over the start is absorbed (effects recovered, trend estimated at %.2f)' % rt['trend'], str(rt['trend']))
res2 = run(make_plan(4), TRUE_RT, TRUE_FT, seed=22, drift=1.5)
check(all(inside(res2['fits']['rt']['lever'][n], e) for n, e in zip(NAMES, TRUE_RT)), 'even replicates (mirrored pairs): effects recovered under drift')

# ---------------------------------------------------------------------------------------------------------- two endpoints
runs = [run(plan, [-0.4, -0.2, 0.0, 0.0], [0.0, 0.0, 0.0, 0.0], seed=s, ft_noise=0.3) for s in range(40, 46)]
cv = [r['cum']['verdict'] for r in runs]
check(all((r['cum']['verdict'] == 'GO') == (r['fits']['ft']['cum']['hi_os'] < 0) for r in runs) and cv.count('RENDER-THREAD CYCLES ONLY') >= 4,
      'render-thread cycles drop, frame interval unchanged (6 seeds): GO only when the interval itself is shown lower (a 5 % chance per start), otherwise RENDER-THREAD CYCLES ONLY', str(cv))
lv = [r['levers']['vbpin']['why'] for r in runs]
check(all(('faster' in r['levers']['vbpin']['why']) == (r['fits']['ft']['lever']['vbpin']['hi_os'] < 0) for r in runs) and sum('does not follow' in w for w in lv) >= 4,
      'the lever says "cycles lower, the frame interval does not follow ... not a win", never "faster"', str(lv))
res = runs[0]
check(len(res['flags']) > 0 and rf.NOT_A_WIN in rf.render(res), 'cells with the cycles down and the interval unchanged are flagged in the report (block 5 wording)')
res = run(plan, [0.0, 0.0, 0.0, 0.0], [0.0, 0.0, 0.0, 0.30], seed=24)
check(res['levers']['a1live']['verdict'] == 'KILL', 'frame interval 0.3 ms slower with unchanged work: KILL (interval endpoint decides)', str(res['levers']['a1live']))

# ---------------------------------------------------------------------------------------------------------- interactions
res = run(plan, [-0.2, -0.2, 0.0, 0.0], [-0.2, -0.2, 0.0, 0.0], seed=25, inter={(0, 1): 0.30}, noise=0.2)
it = res['fits']['rt']['inter']['vbpin x emptyskip2']
check(it['lo'] > 0 and abs(it['est'] - 0.30) < 0.1, 'a planted two-lever interaction (+0.30) is detected in the full design', str(it))
check('vbpin x emptyskip2' in rf.render(res), 'the report names the interacting pair')

# ---------------------------------------------------------------------------------------------------------- engagement (fact2)
res = run(plan, TRUE_RT, TRUE_FT, seed=11)
check(all(res['engagement'][n]['status'] == 'ENGAGED' and res['engagement'][n]['on_eng'] == 24 for n in NAMES),
      'engaged levers: every lever ENGAGED in 24 of 24 on-cells, verdicts as before', str({n: res['engagement'][n]['status'] for n in NAMES}))
res = run(plan, [0.0, 2.0, 0.0, 0.0], [0.0, 2.26, 0.0, 0.0], seed=50, inert=('emptyskip2',))
lv = res['levers']['emptyskip2']; e = res['engagement']['emptyskip2']
check(res['status'] == 'VALID' and lv['verdict'] == 'INERT' and e['on_eng'] == 0 and e['on'] == 24 and 'machinery' in lv['why']
      and 'never KILL' in lv['why'] and 'skipped 0' in ' '.join(e['evidence']) and res['cum']['verdict'] == 'NOT JUDGED'
      and res['levers']['vbpin']['verdict'] == 'PASS' and 'INERT (machinery cost)' in rf.render(res),
      'inert lever (emptyskip2 on, skipped 0 / armed 0, +2.26 ms): INERT (machinery cost), not KILL; cumulative NOT JUDGED; the others judged',
      str(lv) + str(e))
check(res.get('cum_engaged') and res['cum_engaged']['levers'] == ['vbpin', 'prefilter', 'a1live'] and abs(res['cum_engaged']['ft']['est']) < 0.5,
      'the cumulative of the engaged levers only is printed as information', str(res.get('cum_engaged')))
res = run(plan, [0.0] * 4, [0.0, 0.0, -0.2, 0.0], seed=51, prefilter_needs_spread=True)
e = res['engagement']['prefilter']
check(e['status'] == 'PARTIAL' and e['on_eng'] == 12 and e['pattern'] == 'engaged only with vbpin off' and res['levers']['prefilter']['verdict'] == 'PARTIAL'
      and 'Information only' in res['levers']['prefilter']['why'],
      'prefilter with no lines while vbpin is on (hook out): PARTIAL, engaged in 12 of 24, "engaged only with vbpin off", simple effect as information',
      str(e) + str(res['levers']['prefilter']))
res = run(plan, [0.0] * 4, [0.0] * 4, seed=52, leak=('a1live',))
check(res['engagement']['a1live']['status'] == 'LEAK' and res['levers']['a1live']['verdict'] == 'LEAK' and res['engagement']['a1live']['leak'] > 0,
      'a lever active in its off-cells (worker lines with the key at 0): LEAK, not judged', str(res['engagement']['a1live']))
res = run(plan, [0.0] * 4, [0.0] * 4, seed=53, inert=('vbpin', 'a1live'))
check(res['levers']['vbpin']['verdict'] == 'INERT' and res['levers']['a1live']['verdict'] == 'INERT'
      and 'hook in' in ' '.join(res['engagement']['vbpin']['evidence']) and 'no "DCS transport worker:" line' in ' '.join(res['engagement']['a1live']['evidence']),
      'vbpin with the spread hook left in and a1live with no worker line are INERT with their evidence', str(res['engagement']['vbpin']) + str(res['engagement']['a1live']))
nop = make_plan(3, levers=[dict(l, key=l['key'] + 'X') if l['name'] == 'prefilter' else l for l in LEVERS])
res = run(nop, TRUE_RT, TRUE_FT, seed=11)
check(res['engagement']['prefilter']['status'] == 'NO PROOF' and res['levers']['prefilter']['verdict'] == 'PASS'
      and 'not proven' in res['levers']['prefilter']['why'], 'a key with no proof rule: judged as before, "engagement not proven" said', str(res['levers']['prefilter']))
check(abs(rf.ENG_END_MARGIN_S - 2.0) < 1e-9, 'the proof window ends 2 s before the next mark (the next key is written ~0.3 s before it)')

# ---------------------------------------------------------------------------------------------------------- generator -> reader
pw = shutil.which('pwsh')
if pw:
    out = tempfile.mkdtemp(prefix='facgen_')
    try:
        r = subprocess.run([pw, '-NoProfile', '-File', os.path.join(HERE, 'gen-factorial.ps1'), '-OutDir', out], capture_output=True, text=True)
        gp = os.path.join(out, 'factorial.json')
        check(r.returncode == 0 and os.path.exists(gp), 'gen-factorial.ps1 writes factorial.json', r.stdout + r.stderr)
        if os.path.exists(gp):
            sc = json.load(open(gp, encoding='utf-8-sig'))
            gplan = rf.load_plan(gp)
            labels = [s['label'] for s in sc['arms'][0]['schedule'] if s['do'] == 'mark']
            want = ['aa 1', 'aa 2'] + [f'cell {c["k"]} r{c["rep"]} {c["bits"]}' for c in gplan['cells']] + ['end']
            check(labels == want and len(gplan['cells']) == 48, 'generated marks = aa 1, aa 2, 48 cell marks, end (the labels the reader parses)')
            check([l['name'] for l in gplan['levers']] == NAMES and all(sum(c['bits'][j] == '1' for c in gplan['cells']) == 24 for j in range(4)),
                  'default levers vbpin / emptyskip2 / prefilter / a1live, each on in half of the 48 cells')
            sch = sc['arms'][0]['schedule']
            sw = [s for s in sch if s['do'] in ('engineini', 'cheekyini')]
            check(len(sw) == sum(1 for i, c in enumerate(gplan['cells']) if c['bits'] != (gplan['cells'][i - 1]['bits'] if i else '0000')),
                  'one switch step per cell change (Gray order: one key at a time)')
            res = run(gplan, TRUE_RT, TRUE_FT, seed=31)
            check(res['status'] == 'VALID' and res['clean'] == 48, 'a synthetic start from the generated plan reads VALID', str(res['invalid']))
            wait = sum(int(s['seconds']) for s in sch if s['do'] == 'wait')
            check(wait == 25 + 90 + 48 * 40, 'flight waits add to 25 s lead + 90 s A/A + 48 x 40 s')
        r2 = subprocess.run([pw, '-NoProfile', '-File', os.path.join(HERE, 'gen-factorial.ps1'), '-OutDir', out, '-Name', 'ph', '-LeversFile',
                             os.path.join(out, 'levers.json')], capture_output=True, text=True)
        lv = json.load(open(os.path.join(out, 'levers.json'), encoding='utf-8-sig'))
        for l in lv['levers']:
            if l['name'] == 'submitthread':   # r9c: its key is real now (SubmitThreadPause); mark it a placeholder to test the refusal
                l['enabled'] = True; l['placeholder'] = True
        json.dump(lv, open(os.path.join(out, 'lev2.json'), 'w'))
        r3 = subprocess.run([pw, '-NoProfile', '-File', os.path.join(HERE, 'gen-factorial.ps1'), '-OutDir', out, '-Name', 'ph2', '-LeversFile',
                             os.path.join(out, 'lev2.json')], capture_output=True, text=True)
        check(r2.returncode == 0 and r3.returncode != 0 and 'placeholder' in (r3.stdout + r3.stderr), 'an enabled placeholder lever (submitthread marked placeholder) is refused by the generator', r3.stdout + r3.stderr)
    finally:
        shutil.rmtree(out, ignore_errors=True)
else:
    print('SKIP generator tests (no pwsh)')

# ---- r9c: --early (the rig watchdog's in-flight check)
import early_testlib as et  # noqa: E402


def early_fac(what, want_code, contains, ck_file=True, **kw):
    root = tempfile.mkdtemp(prefix='face_')
    try:
        plan = make_plan()
        pp = os.path.join(root, 'plan.json')
        with open(pp, 'w', encoding='utf-8') as fh:
            json.dump({'factorial': plan}, fh)
        d, ck = make_start(root, plan, [0.0] * 4, [0.0] * 4, **kw)
        if ck_file:
            os.makedirs(os.path.join(d, 'cheeky'), exist_ok=True)
            with open(os.path.join(d, 'cheeky', 'CheekyFoveatedDLSS-Standalone.log'), 'w', encoding='utf-8') as fh:
                fh.write(f'{ts(T0 - 60)} CheekyFoveatedDLSS engaged\n' + ''.join(l + '\n' for _, l in ck))
        now = DAY + dt.timedelta(seconds=T0 + 30 + 2 * plan['aaSec'] + 6 * plan['cellSec'] + 20)   # A/A + 6 cells + 20 s
        e = et.snap(d, now)
        code, out = et.early_run(rf.main, e, 'factorial', '--plan', pp)
        check(code == want_code and contains in out, f'early factorial: {what} -> exit {want_code} (got {code}: {out[:300]})')
    finally:
        shutil.rmtree(root, ignore_errors=True)


early_fac('every switch of the first 7 cells confirmed (engine + Cheeky)', 0, 'every lever switch confirmed')
early_fac('the vbpin switch of cell 2 has no ini reloaded line', 3, 'cell 2 vbpin', skip_reload=[(2, 'vbpin')])
early_fac('no Cheeky log (DLSS 5 off: a1live inert)', 3, 'Cheeky is not loaded', ck_file=False)
early_fac('emptyskip2 on but never engaged (skipped 0, armed 0) in its checked on-cells (fact2)', 3, 'emptyskip2 INERT', inert=('emptyskip2',))
early_fac('vbpin engaged in its checked on-cells (fact2)', 0, 'vbpin engaged in')
early_fac('vbpin active in an off-cell (fact2)', 3, 'vbpin LEAK', leak=('vbpin',))

# ---- rev13: CK_STOP_RX is the shared worker-failure pattern (cheeky_lines.py; readout_refly a1live reads its KILL with it)
_d0 = dt.datetime(2026, 12, 9, 13, 0, 0)
_NR = ('DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
       'deviceRemovedReason=0x887A0005; the game\'s DLSS image is used without DLSS 5')
_WK = 'DCS transport worker stopped for this session: private D3D12 device removed (0x887A0005); DLSS evaluation is back on the render thread'
_EV = 'DCS transport worker: 92 focus evaluations off the render thread in 1.00 s (inline 0, first frames 0)'
_ckn = [(_d0, f'13:00:00.000 [T1] {_EV}'), (_d0 + dt.timedelta(seconds=1), f'13:00:01.000 [T1] {_NR}'),
        (_d0 + dt.timedelta(seconds=2), '13:00:02.000 [T1] DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures')]
_ok, _txt = rf.eng_a1live([], _ckn, _d0 - dt.timedelta(seconds=5), _d0 + dt.timedelta(seconds=10))
check(rf.CK_STOP_RX.search(_NR) is None and _ok and 'but:' not in _txt and 'DLSS-NR' not in _txt,
      'rev13: the DLSS 5 latch ("DLSS-NR stopped for this session", even with a device-lost code) is not a worker stop in the factorial / refly a1live', _txt)
_ckw = _ckn[:1] + [(_d0 + dt.timedelta(seconds=1), f'13:00:01.000 [T1] {_WK}')]
_ok, _txt = rf.eng_a1live([], _ckw, _d0 - dt.timedelta(seconds=5), _d0 + dt.timedelta(seconds=10))
check(all(rf.CK_STOP_RX.search(x) for x in (_WK, "DCS transport worker: a deferred done waiter gave up after 60 s: DCS's ready value never came (1)",
                                             'DCS transport worker not used: stopped after a failure on the worker; DLSS evaluation on the render thread'))
      and 'but: ' in _txt and 'DCS transport worker stopped for this session' in _txt,
      'rev13: the worker\'s own failure lines match CK_STOP_RX (named in the a1live engagement text)', _txt)

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
