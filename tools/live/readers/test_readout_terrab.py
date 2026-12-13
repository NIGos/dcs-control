"""Synthetic test of readout_terrab.py (no flight): six fake terrab starts with the lines r10/integ's CPU Opt writes, then one
case per verdict branch of the pre-registered rule, the usability checks and --check-source.
  py -3 -I test_readout_terrab.py"""
import contextlib, io, json, os, shutil, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exitrule: no machine-wide CrashDumps / WER reads in the synthetic tests
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_terrab as rt  # noqa: E402

fails = passes = 0
STATUS = {1: 'flat_hash@0x15870(ins=0x105f0,by=content)', 2: 'measure_orig@0x15870(ins=0x105f0,by=content)'}


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + str(detail)[-2500:] if detail else ''))


def hms(s):
    return f'{s // 3600:02d}:{s % 3600 // 60:02d}:{s % 60:02d}.000'


def write(p, text):
    with open(p, 'w', encoding='utf-8') as fh:
        fh.write(text)


def cpu_log(mode, us_per_call, calls=15000, env=True, deferred=False, terr_mode=None, miss=0, hits=0, init_mode=None):
    tm = mode if terr_mode is None else terr_mode
    im = mode if init_mode is None else init_mode
    init = (f'event=init version=0.7.5 sound=disabled mode=cull60 max_hz=60 cull_div=16 safe_margin_m=2000 log_interval_s=30 '
            f'pacer=mwaitx@0xbac30(cycles=200000) terrain={"deferred" if deferred else STATUS[mode]} terrain_mode={im}{"(env)" if env else ""} '
            f'route=fast_route@0xa1600(by=content) zlib=iat@edCore')
    ls = ['event=init version=0.7.4 terrain=flat_hash@0x15870(ins=0x105f0,by=content) route=x zlib=y',     # an older start: not read
          'event=interval mode=cull60 dt_s=30.0 terr_calls=999999 terr_core=50.00% terr_hits=0 terr_rebuilds=0/0',
          init]
    if deferred:
        ls.append('event=terrain_init ' + STATUS[mode])
    for k, n in enumerate((0, calls, calls // 5)):
        us = n * us_per_call
        tail = '' if tm == 0 else f' terr_mode={tm} terr_us={us:.0f}'
        if tm == 2:     # the measure fields: the busy interval (k == 1) carries the growth, the shadow scans and the miss
            g, sc, sh, ms = (3, 950, 7, miss) if k == 1 else (0, 0, 0, 0)
            tail += f' terr_set_grow={g} terr_grow_calls={g} terr_shadow_calls={sc} terr_shadow={sh} terr_shadow_miss={ms} terr_shadow_fail=0'
        ls.append(f'event=interval mode=cull60 dt_s=30.4 exec=0 skip=0 terr_calls={n} terr_core={us / 304000:.2f}% terr_hits={hits if n else 0} '
                  f'terr_rebuilds={n}/{n}{tail} route_calls=10 route_core=0.00%')
    return '\n'.join(ls) + '\n'


def make_arm(run, arm, mode, us, minute, ft=34.5, fps=30.0, fly=True, rig_error=None, **kw):
    d = os.path.join(run, 'rig', f'terrab_{arm}_1210-11{minute:02d}_off')
    os.makedirs(d)
    base = 11 * 3600 + minute * 60
    write(os.path.join(d, 'DcsCpuOpt.log'), cpu_log(mode, us, **kw))
    write(os.path.join(d, 'DcsCpuOpt.copy.json'), json.dumps({'writtenThisStart': True}))
    j = {'run': os.path.basename(d), 'started': f'2026-12-10T{hms(base - 120)[:8]}'}
    if fly:
        j['fly'] = f'2026-12-10T{hms(base)[:8]}'
        j['flyConfirmed'] = True
    if rig_error:
        j['error'] = rig_error
    write(os.path.join(d, 'run.json'), json.dumps(j))
    write(os.path.join(d, 'marks.tsv'), 'time\tqpc\tlabel\n' + f'2026-12-10T{hms(base + 40)[:8]}\t1\tproof start\n')
    perf = []
    for s in range(-10, 130):
        bad = 55 <= s <= 80 and s == 60        # one hitch line in the window: the worst
        perf.append(f'{hms(base + s)} perf: fps={(fps if bad else 30.0):.1f} ft p50/p95=33.3/{(ft if bad else 34.0):.1f} ms render-thread busy=70% gpu util=84%')
    write(os.path.join(d, 'DcsQvCull.log'), '\n'.join(perf) + '\n')
    return d


def build(us2=(300, 310, 305), us1=(250, 262, 255), per_arm=None):
    run = tempfile.mkdtemp(prefix='terrab-test-')
    per_arm = per_arm or {}
    k = 0
    for i, (a2, a1) in enumerate(rt.PAIRS):
        for arm, mode, us in ((a2, 2, us2[i]), (a1, 1, us1[i])):
            make_arm(run, arm, mode, us, k * 8, **per_arm.get(arm, {}))
            k += 1
    return run


def verdict(run):
    starts = {n: rt.read_start(run, n, with_exit=False) for n, _ in rt.ARMS}
    return rt.decide(starts) + (starts,)


def case(name, want, run, contains=''):
    try:
        v, why, pairs, stats, starts = verdict(run)
        check(v == want and contains in why, f'{name}: {want}' + (f' ({contains})' if contains else ''), f'got {v}: {why}\n{json.dumps(starts, default=str)[:1500]}')
        return v, why, pairs, stats, starts
    finally:
        shutil.rmtree(run, ignore_errors=True)


# ---- GO: mode 1 faster in every pair, frames equal
v, why, pairs, stats, starts = case('faster in all 3 pairs, frames equal', 'GO', build())
check(abs(pairs[0]['us2'] - 300) < 1e-6 and abs(pairs[0]['us1'] - 250) < 1e-6, 'us/call = sum(terr_us) / sum(terr_calls) of this start only', pairs[0])
check(starts['t2a']['cpu']['terr_shadow'] == 7 and starts['t2a']['cpu']['terr_set_grow'] == 3, 'mode-2 shadow counters summed', starts['t2a']['cpu'])
check(starts['t1a']['frames']['n'] >= 25 and starts['t1a']['frames']['worst_ft'] == 34.5, 'frame window FLY+55..+80 read', starts['t1a']['frames'])
check(stats['upper'] < 0 and stats['lower'] < stats['upper'], 'bounds ordered', stats)

# ---- KILL: mode 1 slower in every pair
case('slower in all 3 pairs', 'KILL', build(us1=(350, 360, 352)), 'mode 1 slower')
# ---- straddle
case('mixed pairs', 'NOT RESOLVED', build(us1=(250, 350, 300)), 'straddle')
# ---- correctness kill wins over a GO timing
case('terr_shadow_miss > 0', 'KILL', build(per_arm={'t2b': {'miss': 2}}), 'correctness')
# ---- frames worse with mode 1
case('faster but worst frame time +5 ms', 'NOT RESOLVED', build(per_arm={a: {'ft': 39.5} for a in ('t1a', 't1b', 't1c')}), 'frames worse')
case('faster but worst fps -3', 'NOT RESOLVED', build(per_arm={a: {'fps': 27.0} for a in ('t1a', 't1b', 't1c')}), 'frames worse')
case('frames within tolerance (+1.5 ms)', 'GO', build(per_arm={a: {'ft': 36.0} for a in ('t1a', 't1b', 't1c')}))
case('no FLY time: no frame numbers', 'NOT RESOLVED', build(per_arm={'t1c': {'fly': False}}), 'no frame numbers')
# ---- usability: each problem drops its pair
case('mode-2 arm flew mode 1 (env missing)', 'NOT RESOLVED', build(per_arm={'t2a': {'env': False, 'init_mode': 1}}), '2 of 3 pairs')
case('interval lines of another mode', 'NOT RESOLVED', build(per_arm={'t1b': {'terr_mode': 2}}), '2 of 3 pairs')
case('old DLL (no terr_mode)', 'NOT RESOLVED', build(per_arm={'t1c': {'terr_mode': 0}}), '2 of 3 pairs')
case('no calls', 'NOT RESOLVED', build(per_arm={'t2c': {'calls': 0}}), '2 of 3 pairs')
case('rig error', 'NOT RESOLVED', build(per_arm={'t1a': {'rig_error': 'DCS frozen'}}), '2 of 3 pairs')
case('deferred terrain status accepted', 'GO', build(per_arm={a: {'deferred': True} for a, _ in rt.ARMS}))
# the shadow miss of an UNUSABLE start does not decide (its mode is not proven)
case('miss in an unusable start', 'NOT RESOLVED', build(per_arm={'t2a': {'miss': 1, 'env': False}}), '2 of 3 pairs')

# ---- a missing arm folder, and main() writing its files
run = build()
shutil.rmtree(os.path.join(run, 'rig', [d for d in os.listdir(os.path.join(run, 'rig')) if d.startswith('terrab_t1c_')][0]))
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    rc = rt.main(['--run', run])
j = json.load(open(os.path.join(run, 'readout-terrab.json'), encoding='utf-8'))
md = open(os.path.join(run, 'readout-terrab.md'), encoding='utf-8').read()
check(rc == 0 and j['verdict'] == 'NOT RESOLVED' and 'no arm folder terrab_t1c_*' in md and '**Verdict: NOT RESOLVED**' in md, 'main: missing start, files written', buf.getvalue() + md)
check(all(l.count('|') >= 7 for l in md.splitlines() if l.startswith('| t')), 'table rows intact', md)
shutil.rmtree(run, ignore_errors=True)

# ---- the source literals
repo = rt.REPO_DEFAULT
if os.path.isdir(repo):
    res = rt.check_source(repo)
    check(all(ok for _, _, ok in res), f'--check-source: {sum(ok for _, _, ok in res)} of {len(res)} literals in {repo}', [x for x in res if not x[2]])
else:
    print(f'SKIP --check-source: no checkout at {repo}')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
