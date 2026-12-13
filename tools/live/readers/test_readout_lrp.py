"""Synthetic test of readout_lrp.py's verdicts (no flight needed): a fake lrp start in the real line formats (engine perf /
small exact2 / "lr periphery: ..." lines, marks "aa k" / "block k off|on" / "wblock k off|on" / "post s", foreground.tsv,
dcs.log, crash file). Fabrication helpers copied from test_readout_block5.py (not imported).
  py -3 -I test_readout_lrp.py"""
import contextlib, datetime as dt, io, json, os, random, sys, tempfile

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exit1: no machine-wide CrashDumps / WER reads in the synthetic tests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_lrp as rl  # noqa: E402

DAY = dt.datetime(2026, 12, 8)
ST = '1208-1300'
T0 = 13 * 3600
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


def write(d, rel, data):
    p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
    if isinstance(data, bytes):
        with open(p, 'wb') as fh:
            fh.write(data)
    else:
        with open(p, 'w', encoding='utf-8') as fh:
            fh.write(data if isinstance(data, str) else json.dumps(data))
    return p


def arm_dir(rig, scen, arm, t_start=T0 - 100, **rj):
    d = os.path.join(rig, f'{scen}_{arm}_{ST}_off'); os.makedirs(d, exist_ok=True)
    j = {'run': os.path.basename(d), 'started': iso(t_start)}; j.update(rj)
    write(d, 'run.json', j)
    return d


def qv(d, events):
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {txt}\n' for s, txt in sorted(events, key=lambda x: x[0])))


def mk(d, pairs):
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in sorted(pairs)))


def fgtsv(d, t0, t1, proc, dcs=False, step=2, off=()):
    rows = []
    for t in range(int(t0), int(t1), step):
        o = any(a <= t <= b for a, b in off)
        pr, fd = (proc, False) if (o or not dcs) else ('DCS', True)
        rows.append(f'{iso(t)}\t{pr}\tx\t{fd}\t{pr}\tFalse\n')
    write(d, 'foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n' + ''.join(rows))


# ------------------------------------------------------------------------------------------------ the lrp start
PAT = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
T_AA = T0 + 20
BS = 45


def schedule(n=16, nw=8, posts=True):
    """[(label, start, key value)]: aa 1, aa 2, block k w (on = 2), wblock k w (on = 1), post 0, post 2, end."""
    out = [('aa 1', T_AA, 0), ('aa 2', T_AA + BS, 0)]
    t = T_AA + 2 * BS
    for k in range(1, n + 1):
        w = PAT[(k - 1) % 8]; out.append((f'block {k} {w}', t, 2 if w == 'on' else 0)); t += BS
    for k in range(1, nw + 1):
        w = PAT[(k - 1) % 8]; out.append((f'wblock {k} {w}', t, 1 if w == 'on' else 0)); t += BS
    if posts:
        out.append(('post 0', t, 0)); t += 42
        out.append(('post 2', t, 2)); t += 42
    out.append(('end', t, 0))
    return out


def build(rig, ft=(20.0, 18.5), wft=(20.0, 19.2), rt=(19.0, 17.5), wrt=(19.0, 18.3), sd=0.12, aa_shift=0.0, seed=3, n=16, nw=8, aa_rt_shift=0.0,
          engaged_line=True, notbuild=False, a_growth_block=None, patches=True, kernel='ok', crash=False, exit_ok=True,
          block_ft=None, gov_blocks=(), noteng_block=None, mission='heavy_germany_f4.miz', p95_off=-4.0, cockpit_mode1=False,
          arm='lrp', dcs=88, verdict='', busy=60, cad3=None, posts=True, writes=False, exit_key=None, rj=None):
    # cap1: arm 'lrp' (verdict, FG off, heavy) or 'lrpfg' (FG report, ramp); verdict = the perf line's verdict tail (capped / CPU);
    # cad3 = (A 3X share, B 3X share) -> a synthetic OFXR flight log with adaptive_throughput result=6 seconds
    rng = random.Random(seed)
    d = arm_dir(rig, 'lrp', arm, **(rj or {}))
    sch = schedule(n, nw, posts)
    mk(d, [(t, lab) for lab, t, _ in sch])
    ev = []
    if notbuild:
        ev.append((T0 + 1, 'three views: not in this build ([Views] ThreeViews / LrPeriphery ignored)'))
    X = C = K = P = 0
    prev = 0
    for i, (lab, t, v) in enumerate(sch):
        if lab == 'end':
            break
        end = sch[i + 1][1]
        seg = lab.split()[0]
        w = 'on' if v else 'off'
        if lab.startswith('aa'):
            ftv, rtv, shift = ft[0], rt[0], (aa_shift if lab == 'aa 2' else 0.0)
        elif seg == 'wblock':
            ftv, rtv, shift = (wft[1] if w == 'on' else wft[0]), (wrt[1] if w == 'on' else wrt[0]), 0.0
        else:
            ftv, rtv, shift = (ft[1] if w == 'on' else ft[0]), (rt[1] if w == 'on' else rt[0]), 0.0
        if block_ft and seg == 'block' and int(lab.split()[1]) in block_ft:
            ftv = block_ft[int(lab.split()[1])]
        # the key switch, logged as the engine does
        if v != prev:
            if v and not prev:
                if engaged_line:
                    ev.append((t + 1, f'lr periphery: ENGAGED mode {v} (one-pass ceiling: right periphery culled to its outer strip)'))
            elif v and prev:
                ev.append((t + 1, f'lr periphery: mode {v} (changed)'))
            else:
                ev.append((t + 1, 'lr periphery: off ([Views] LrPeriphery=0)'))
        if noteng_block and lab == f'block {noteng_block} on':
            ev.append((t + 2, 'lr periphery: not engaged (fixation depth pass hooks not installed)'))
        prev = v
        off_f, off_r = rng.gauss(0, sd), rng.gauss(0, sd)
        tt = t + 2
        while tt <= end - 0.5:
            f = ftv + shift + off_f
            bn = int(lab.split()[1]) if seg == 'block' else 0
            gov = 2 if bn in gov_blocks and abs(tt - t - 10) < 1 else 0
            ev.append((tt, f'perf: fps={1000.0 / f:.2f} ft p50/p95=20.0/{f + p95_off:.1f} ms views=4 render-thread busy={busy}% gpu util={dcs}% (dcs {dcs}%){verdict} governor={gov}'))
            ev.append((tt, f'small exact2: 2.0 s frames=100 rt_us/f={(rtv + off_r + (aa_rt_shift if lab == 'aa 2' else 0.0)) * 1000.0:.1f}'))
            tt += 2
        # status lines every 10 s while the key is non-zero (and an A block carrying growth when asked)
        grow_a = a_growth_block is not None and lab == f'block {a_growth_block} off'
        if v or grow_a:
            mode = v or 2
            tt = t + 3
            while tt <= end - 0.5:
                X += 500; K += 40
                if mode == 2 or cockpit_mode1:
                    C += 60
                if patches:
                    P += 25
                ev.append((tt, f'lr periphery: mode {mode} ENGAGED; strip volumes {X}, refused 3, cockpit kept {K} culled {C}; terrain chain patches {P} (not matched 1, kernel {kernel})'))
                tt += 10
    qv(d, ev)
    if cad3:
        # OFXR flight log (local t0 = the file stamp, DAY 00:00:00): one adaptive_throughput result=6 record per second, 30 app
        # frames split between 2X and 3X by the block's state
        rows, seq = [], 1
        for i, (lab, t, v) in enumerate(sch[:-1]):
            sh3 = cad3[1] if v else cad3[0]
            for sec in range(int(t) + 1, int(sch[i + 1][1])):
                n3 = int(round(30 * sh3)); n2 = 30 - n3
                rows.append(f'seq={seq} ms={sec * 1000.0:.3f} tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={n2 << 16 | n3 << 32} b=0 c=0')
                seq += 1
        write(d, os.path.join('live', 'ofxr', f'ofxr-bridge-flight-{DAY:%Y%m%d}-000000-pid1.log'), '\n'.join(rows) + '\n')
    last = sch[-1][1] + 120
    fgtsv(d, T0, last, 'DCS', dcs=True)
    log = f'2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
    log += '2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n' if exit_ok else '2026-12-08 14:00:00.000 INFO    EDCORE (Main): running\n'
    write(d, 'dcs.log', log)
    if crash:
        write(d, 'dcs.20261208-133000.crash', 'crash\n')
    os.makedirs(os.path.join(d, 'tap', 'cap01_lrp_post_0'), exist_ok=True); os.makedirs(os.path.join(d, 'tap', 'cap02_lrp_post_2'), exist_ok=True)
    write(d, 'lrp_post_0.png', b'x'); write(d, 'lrp_post_2.png', b'x')
    os.makedirs(os.path.join(d, 'etw-wpr-0'), exist_ok=True); os.makedirs(os.path.join(d, 'etw-wpr-2'), exist_ok=True)
    if writes:     # exit1: the rig's key writes (live-writes.tsv), 0.1 s before each mark whose value changes; exit_key = the value left at "end"
        rows, prev = [], None
        for i, (lab, t, v) in enumerate(sch):
            if lab == 'end' and exit_key is not None:
                v = int(exit_key)
            if v != prev:
                rows.append(f'{iso(t - 0.1)}\tC:\\x\\DcsQvCull.ini\t[Views] LrPeriphery={v}\n')
                prev = v
        write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(rows))
    return d


def close_notes(rig, close_s=27, how='DCS closed normally', skip=()):
    """rev1: the rig's close note per arm folder (exitrule needs "closed normally" for a clean exit), close_s after its last mark."""
    for a in sorted(os.listdir(rig)):
        d = os.path.join(rig, a)
        if not os.path.isdir(d) or a in skip:
            continue
        m = rl.rb.marks(d)
        if m:
            with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
                fh.write(f'{m[-1][0] + dt.timedelta(seconds=close_s):%Y-%m-%d %H:%M:%S} {a} {how}\n')


def run(builder, close=True):
    tmp = tempfile.mkdtemp(prefix='rlrp_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    logs = os.path.join(tmp, 'no-dcs-logs'); os.makedirs(logs)
    if builder:
        builder(rig)
    if close:
        close_notes(rig)
    out = os.path.join(tmp, 'readout-lrp.md')
    with contextlib.redirect_stdout(io.StringIO()):
        rl.main(['--run', tmp, '--out', out, '--plan', os.path.join(HERE, 'planLRP.json'), '--dcs-logs', logs])
    md = open(out, encoding='utf-8').read()
    v = {}
    for l in md.splitlines():
        if l.startswith('| ') and '**' in l:
            q = [x.strip() for x in l.strip('|').split('|')]
            v[q[0]] = q[2].strip('*')
    return v, md


def want(builder, verdict, what, item='lrp', extra=None, close=True):
    v, md = run(builder, close)
    ok = v.get(item, '') .startswith(verdict) and (extra is None or extra in md)
    check(ok, f'{what}: {item} -> {verdict} (got {v.get(item)})', md)
    return v, md


# ---- the verdict segment
v, md = want(lambda r: build(r), 'GO-TO-BUILD', 'gain 1.5 ms, engaged, clean', extra='criterion:')
check('GPU headroom' in md and 'would not bind' in md, 'GO: the GPU headroom line is printed (p95 + 0.8 below the interval)', md)
check('etw-wpr-0' in md and 'lrp_post_2.png' in md and 'cap02_lrp_post_2' in md, 'the WPR captures and the post pictures are named', md)
check(v.get('lrp-world', '').startswith('REPORT') and 'world-only share' in md, 'wblock segment: REPORT with the world-only share', md)
share_line = next((l for l in md.splitlines() if 'world-only share' in l), '')
sh = int(share_line.split('share: ')[1].split(' %')[0]) if 'share: ' in share_line else -1
check(40 <= sh <= 67, 'world-only share about half (-0.8 of -1.5 ms, block noise): 40..67 %', share_line)
want(lambda r: build(r, ft=(20.0, 18.5), dcs=99), 'GO-TO-BUILD', 'GPU would bind after the pairing is said (DCS GPU busy 99 % x 18.5 + 0.8 >= 18.5; GO stays: report)', extra='WOULD BIND')
want(lambda r: build(r, ft=(20.0, 19.7)), 'NO-GO', 'gain 0.3 ms: two-sided interval above -1.0')
want(lambda r: build(r, ft=(20.0, 18.9)), 'NOT RESOLVED', 'gain 1.1 ms: under the 1.25 ceiling margin, interval reaches below -1.0')
want(lambda r: build(r, aa_shift=0.9), 'INVALID', 'A/A windows differ by 0.9 ms: drift')
want(lambda r: build(r, engaged_line=False), 'INVALID', 'no ENGAGED mode 2 line', extra='no "lr periphery: ENGAGED mode 2" line')
v, md = want(lambda r: build(r, notbuild=True), 'INVALID', 'payload without the research build', extra='not the research build')
check(v.get('lrp-world', '').startswith('INVALID'), 'not in this build: the world-only row is INVALID too', md)
want(lambda r: build(r, a_growth_block=4), 'INVALID', 'strip counter grows inside an A block', extra='block 4 off: strip volumes')
want(lambda r: build(r, patches=False), 'INVALID', 'terrain chain patches never grow', extra='terrain chain patches did not grow')
want(lambda r: build(r, kernel='FAILED'), 'INVALID', 'kernel FAILED in the status lines', extra='kernel FAILED')
want(lambda r: build(r, noteng_block=5), 'INVALID', '"not engaged (" during a B block', extra='not engaged (fixation depth')
want(lambda r: build(r, crash=True), 'KILL', 'crash file in the arm folder')
# exit1 (2026-12-09, rule changed after the 20261209-1307 data): an open dcs.log alone is no longer a KILL
want(lambda r: build(r, exit_ok=False), 'GO-TO-BUILD', 'dcs.log not closed, no controls, no evidence: reported only', extra='dcs.log not closed (baseline')
want(lambda r: build(r, n=8), 'NO DATA', 'only 8 blocks (4 pairs): under MIN_PAIRS 6')
want(None, 'NO DATA', 'no arm folder')
want(lambda r: build(r, mission='census_germany_low.miz'), 'NO DATA', 'wrong mission flown')
# pair / quad sign disagreement: block 4 dirty (governor) drops quad 1 and pair (4,3); pair (1,2) at +3 ms keeps the pair mean > 0
want(lambda r: build(r, ft=(20.0, 19.7), sd=0.02, block_ft={2: 23.0}, gov_blocks=(4,)), 'NOT RESOLVED', 'pair and quad contrasts disagree in sign', extra='disagree in sign')
# ---- the world-only segment
v, md = run(lambda r: build(r, cockpit_mode1=True))
check(v.get('lrp-world', '').startswith('INVALID') and 'cockpit culled grew' in md and v.get('lrp', '').startswith('GO-TO-BUILD'),
      'mode 1 with the cockpit culled growing: world-only row INVALID, the mode-2 verdict unaffected', md)
v, md = run(lambda r: build(r, nw=0))
check(v.get('lrp-world', '').startswith('NO DATA') and v.get('lrp', '').startswith('GO-TO-BUILD'), 'no wblock marks: world-only NO DATA, the verdict stands', md)
# ---- constants as stated
check(abs(rl.LRP_GO_MEAN + 1.25) < 1e-9 and abs(rl.LRP_GO_UP + 0.75) < 1e-9 and abs(rl.LRP_NOGO_LO2 + 1.0) < 1e-9 and rl.MIN_PAIRS == 6,
      'thresholds: GO mean -1.25, GO bound -0.75, NO-GO lo2 -1.0, MIN_PAIRS 6')

# ---- r9c: --early (the rig watchdog's in-flight check)
import early_testlib as et  # noqa: E402


def early_lrp(what, want_code, contains, fly=True, **kw):
    tmp = tempfile.mkdtemp(prefix='lrpe_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    d = build(rig, **kw)
    e = et.snap(d, DAY + dt.timedelta(seconds=T_AA + 2 * BS + 4 * BS + 30), fly=fly)    # A/A + the first ABBA closed
    code, out = et.early_run(rl.main, e, 'lrp')
    check(code == want_code and contains in out, f'early lrp: {what} -> exit {want_code} (got {code}: {out[:300]})')


early_lrp('A/A within limits, mode 2 engaged in both B blocks', 0, 'engaged in every B')
early_lrp('no terrain chain patch growth', 3, 'terrain chain patches did not grow', patches=False)
early_lrp('no "ENGAGED mode 2" line', 3, 'no "lr periphery: ENGAGED mode 2" line', engaged_line=False)
early_lrp('not the research payload', 3, 'not the research build', notbuild=True)
early_lrp('A/A drifted 1 ms', 3, 'the A/A frame interval differs', aa_shift=1.0)
early_lrp('FLY not reached', 3, 'FLY not reached', fly=False)


# ---- audit1 (2026-12-09, AUDIT F5): engagement judged over [start, rb.state_end]; the next block's key is written just
# before its mark, so a status line after that write belongs to the next block; a wrong state inside the window still fails
_D = dt.datetime(2026, 12, 9)
def _st(t, x, c=0, eng=True, mode=2):
    return dict(t=_D + dt.timedelta(seconds=t), mode=mode, eng=eng, X=x, Y=0, K=0, C=c, P=0, M=0, kernel='ok')
_win = lambda w: [(w, _D + dt.timedelta(seconds=100), _D + dt.timedelta(seconds=140), _D + dt.timedelta(seconds=94))]
_wr = [_D + dt.timedelta(seconds=139.71)]
p, _, _ = rl.engagement([], [_st(110, 0), _st(130, 0), _st(139.95, 500, 40)], _win('off'), 2, 'block', _wr)
check(not p, 'audit1 lrp: A block, strip growth logged 50 ms before the next mark (after the next key write) -> OK', str(p))
p, _, _ = rl.engagement([], [_st(110, 0), _st(130, 0), _st(139.95, 500, 40)], _win('off'), 2, 'block')
check(not p, 'audit1 lrp: same without live-writes.tsv (2 s end tolerance) -> OK', str(p))
p, _, _ = rl.engagement([], [_st(110, 0), _st(125, 500, 40), _st(135, 900, 80)], _win('off'), 2, 'block', _wr)
check(any('did not switch off' in x for x in p), 'audit1 lrp: A block with strip growth inside the window -> problem (INVALID)', str(p))
p, _, _ = rl.engagement([], [_st(110, 100, 10), _st(120, 300, 30), _st(130, 600, 60), _st(139.9, 600, 60, eng=False, mode=0)], _win('on'), 2, 'block', _wr)
check(not p, 'audit1 lrp: B block whose next block switched off 0.1 s before the mark -> OK', str(p))
p, _, _ = rl.engagement([], [_st(110, 100, 10), _st(120, 300, 30), _st(130, 600, 60, eng=False, mode=0)], _win('on'), 2, 'block', _wr)
check(any('not mode 2 ENGAGED' in x for x in p), 'audit1 lrp: B block off inside the window -> problem (INVALID)', str(p))


# ---- aa1 (2026-12-09): the 1159 abort: rt A/A -0.491, frame interval A/A -0.022 -> no abort, no INVALID
early_lrp('aa1: rt A/A drift -0.49, frame interval inside', 0, 'secondary noisy, not judged', aa_rt_shift=-0.49)
want(lambda r: build(r, aa_rt_shift=-0.49), 'GO-TO-BUILD', 'aa1: rt A/A drift -0.49 only -> judged on the frame interval')

# ---- cap1 (2026-12-09): the 1159 start flew capped at 30 fps = 90/3 -> the frame interval cannot move
CAPPED = ' verdict=capped 30.0 fps = 90/3 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)'
CPUV = ' verdict=capped 45.0 fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)'
v, md = want(lambda r: build(r, verdict=CAPPED), 'INVALID', 'cap1: verdict arm capped in the A/A (pilot FG regime) -> INVALID', extra='capped: frame interval cannot move')
want(lambda r: build(r, verdict=CPUV, busy=97), 'GO-TO-BUILD', 'cap1: "capped 45 = 90/2" with the render thread 97 % busy (submit 1038: CPU-bound near 45) is not a cap', extra='0 % of')
want(lambda r: build(r, verdict=' verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)'), 'GO-TO-BUILD', 'cap1: uncapped verdict lines -> judged', extra='cap check: 0 %')
v, md = run(lambda r: build(r))
check('DCS GPU busy per frame' in md and 'ft p95 (application frame time)' in md, 'cap1: GPU headroom from DCS GPU busy ms, ft p95 named as the application frame time', md)


def early_cap(what, want_code, contains, arm_name='lrp', **kw):
    tmp = tempfile.mkdtemp(prefix='lrpc_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    d = build(rig, **kw)
    e = et.snap(d, DAY + dt.timedelta(seconds=T_AA + 2 * BS + 4 * BS + 30))
    code, out = et.early_run(rl.main, e, 'lrp', '--arm-name', arm_name)
    check(code == want_code and contains in out, f'early cap1: {what} -> exit {want_code} (got {code}: {out[:300]})')


early_cap('verdict arm capped in the A/A', 3, 'capped: frame interval cannot move', verdict=CAPPED)
early_cap('verdict arm uncapped', 0, 'cap check: 0 %', verdict=' verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)')
early_cap('FG report arm capped by design: no abort', 0, 'capped by design, no abort', arm_name='lrpfg', arm='lrpfg', n=8, nw=0, posts=False, verdict=CAPPED)
early_cap('FG report arm, lever inert: still aborts', 3, 'terrain chain patches did not grow', arm_name='lrpfg', arm='lrpfg', n=8, nw=0, posts=False, verdict=CAPPED, patches=False)
# the capped A/A must ABORT within the first minutes: right after the A/A closes (before any block)
tmp = tempfile.mkdtemp(prefix='lrpc_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
d = build(rig, verdict=CAPPED)
e = et.snap(d, DAY + dt.timedelta(seconds=T_AA + 2 * BS + 10))
code, out = et.early_run(rl.main, e, 'lrp', '--arm-name', 'lrp')
check(code == 3 and 'capped' in out, f'early cap1: capped verdict arm aborts as soon as the A/A closed (FLY + ~2 min) (got {code}: {out[:200]})')


# ---- cap1: the FG report arm (lrpfg): headroom REPORT
def both(r, **kw):
    build(r)
    build(r, arm='lrpfg', mission='census_f4_germany_f2.miz', n=8, nw=0, posts=False, verdict=CAPPED, ft=(33.3, 33.3), rt=(22.0, 20.5), cad3=(1.0, 0.6), **kw)


v, md = run(both)
check(v.get('lrp', '').startswith('GO-TO-BUILD') and v.get('lrp-fg', '') == 'REPORT', f'cap1: both arms: verdict from lrp, lrp-fg REPORT (got {v})', md)
check('render-thread cycles incl. barrier spin (ms/frame)' in md and 'DCS GPU busy per app frame' in md and 'judges nothing' in md,
      'cap1: lrp-fg headroom table (rt cycles, DCS GPU busy, frame interval judges nothing)', md)
check('3X share B - A -40 points' in md, 'cap1: lrp-fg adaptive cadence share (3X 100 % -> 60 %: -40 points)', md)
check('capped by design' not in md and '100 % of' in md, 'cap1: lrp-fg prints its cap share (expected capped)', md)
v, md = run(lambda r: build(r, arm='lrpfg', mission='census_f4_germany_f2.miz', n=8, nw=0, posts=False, verdict=CAPPED, patches=False))
check(v.get('lrp-fg', '').startswith('INVALID') and v.get('lrp', '').startswith('NO DATA'), f'cap1: lrp-fg inert -> INVALID, no verdict arm -> NO DATA (got {v})', md)
v, md = run(lambda r: build(r, arm='lrpfg', mission='heavy_germany_f4.miz', n=8, nw=0, posts=False, verdict=CAPPED))
check(v.get('lrp-fg', '') == 'NO DATA', f'cap1: lrp-fg on the wrong mission -> NO DATA (got {v})', md)
import capcheck as cc  # noqa: E402
check(cc.CAP_SHARE_MAX == 0.5 and cc.CAP_RT_BUSY_MAX == 90 and cc.CAP_WHY == 'capped: frame interval cannot move', 'cap1: capcheck constants 50 % / 90 % busy / wording')


# ---- exit1 (2026-12-09): the exit rule against same-mission / same-regime control arms (stamp-named runs under one root)
FGOFF = {'ofxrInstalledSha256': 'none (frame generation off)'}


def control(root, stamp, name, closed=True, killed=False, mission='heavy_germany_f4.miz', rj=None, ini='0', start=T0 - 7200, how='DCS closed normally'):
    """ini: the [Views] LrPeriphery of the control's engine-ini-end.ini ('absent': the ini without the key; None: no ini at all;
    rev1: a control without rig writes needs an ini to show its lever state)."""
    d = os.path.join(root, stamp, 'rig', f'{name}_{name}_{stamp[4:8]}-{stamp[9:13]}_off'); os.makedirs(d, exist_ok=True)
    j = {'run': os.path.basename(d), 'started': iso(start)}; j.update(FGOFF); j.update(rj or {})
    write(d, 'run.json', j)
    if ini is not None:
        write(d, 'engine-ini-end.ini', '[General]\nBeeps=0\n' + ('' if ini == 'absent' else f'[Views]\nLrPeriphery={ini}\n'))
    write(d, 'dcs.log', f'2026-12-08 11:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
          + ('=== Log closed.\n' if closed else '2026-12-08 11:20:00.000 INFO    VISUALIZER (1): render thread has stopped\n'))
    write(d, 'marks.tsv', f'time\tqpc\tlabel\n{iso(start + 1200)}\t1\tend\n')
    sp = os.path.join(root, stamp, 'rig', 'steps.log')
    with open(sp, 'a', encoding='utf-8') as fh:
        fh.write(f'{(DAY + dt.timedelta(seconds=start + 1230)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} '
                 + ('DCS did not close in 90 s: killed\n' if killed else how + '\n'))
    return d


def run_root(subject, controls=(), steps_close=27, wer=None):
    """A runs root with the subject run 20261208-1300 and control runs; -> (verdicts, md)."""
    root = tempfile.mkdtemp(prefix='rlrp_root_'); run_ = os.path.join(root, '20261208-1300'); rig = os.path.join(run_, 'rig'); os.makedirs(rig)
    logs = os.path.join(root, 'no-dcs-logs'); os.makedirs(logs)
    d = subject(rig)
    end = rl.rb.marks(d)[-1][0]
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        fh.write(f'{end + dt.timedelta(seconds=steps_close):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} DCS closed normally\n')
    for c_ in controls:
        c_(root)
    out = os.path.join(run_, 'readout-lrp.md')
    old = rl.er.wer_events
    if wer is not None:
        rl.er.wer_events = lambda t0, t1, pid=None, **k: list(wer)      # rev4 (review 3 item 7): the real signature
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            rl.main(['--run', run_, '--out', out, '--plan', os.path.join(HERE, 'planLRP.json'), '--dcs-logs', logs])
    finally:
        rl.er.wer_events = old
    md = open(out, encoding='utf-8').read()
    v = {}
    for l in md.splitlines():
        if l.startswith('| ') and '**' in l:
            q = [x.strip() for x in l.strip('|').split('|')]
            v[q[0]] = q[2].strip('*')
    return v, md


def want_root(subject, controls, verdict, what, extra=None, **kw):
    v, md = run_root(subject, controls, **kw)
    ok = v.get('lrp', '').startswith(verdict) and (extra is None or extra in md)
    check(ok, f'exit1 {what}: lrp -> {verdict} (got {v.get("lrp")})', md)


two_closed = (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb'))
one_open = (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb', closed=False))
want_root(lambda r: build(r, crash=True, writes=True, rj=FGOFF), two_closed, 'KILL', 'crash file in the arm folder (evidence)', extra='crash file(s)')
want_root(lambda r: build(r, writes=True, rj=FGOFF), two_closed, 'KILL', 'WER event for DCS.exe in the exit window (evidence, log closed)',
          extra='WER / Application Error', wer=['Application Error 1000 at 2026-12-08T12:30:00Z'])
want_root(lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF), two_closed, 'KILL',
          'open log + lever engaged at exit + 2 same-mission controls closed', extra='control arms closed it')
want_root(lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF), one_open, 'GO-TO-BUILD',
          'open log + lever engaged + 1 of 2 controls open too: report only', extra='1 of 2 control arms also open')
want_root(lambda r: build(r, exit_ok=False, writes=True, rj=FGOFF), two_closed, 'GO-TO-BUILD',
          'open log + lever OFF at exit + controls closed: report only', extra='the lever was off at exit')
want_root(lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF),
          (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb', mission='census_f4_germany_f2.miz')),
          'GO-TO-BUILD', 'open log + engaged, only 1 control on the same mission (the other flew the ramp): report only', extra='only 1 control arm(s)')
want_root(lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF),
          (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb', rj={'ofxrInstalledSha256': 'afdb18'})),
          'GO-TO-BUILD', 'open log + engaged, the second control flew FG on (other regime): report only', extra='only 1 control arm(s)')
want_root(lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF),
          two_closed + (lambda r: control(r, '20261207-1200', 'ctlk', closed=False, killed=True),),
          'KILL', 'a control killed by the rig is not counted as open', extra='1 with exit evidence of their own not counted')
want_root(lambda r: build(r, writes=True, rj=FGOFF), (), 'KILL', 'exit hang: 75 s from "end" to the rig\'s close note', extra='exit hang', steps_close=75)
want_root(lambda r: build(r, writes=True, rj=FGOFF), (), 'GO-TO-BUILD', 'closed log, normal 27 s close, no evidence: clean')


# ---- rev1 (review 1, 2026-12-09 evening): exitrule hang basis, unresolved exits, WER, exit code, lever from ini, baseline window
er = rl.er
_n_er = [0]


def er_arm(start=T0 - 300, end=T0, close=27, how='DCS closed normally', rj=None, steps=(), closed=True, run_stamp='20261208-1300', root=None):
    """One arm for the exitrule unit tests -> (arm, rig). steps = [(seconds after "end", note text)] before the close note."""
    _n_er[0] += 1
    root = root or tempfile.mkdtemp(prefix='rlrp_er_')
    rig = os.path.join(root, run_stamp, 'rig'); os.makedirs(rig, exist_ok=True)
    d = os.path.join(rig, f'u{_n_er[0]}_u_1208-1300_off'); os.makedirs(d)
    j = {'run': os.path.basename(d)}; j.update(FGOFF)
    if start is not None:
        j['started'] = iso(start)
    j.update(rj or {})
    write(d, 'run.json', j)
    write(d, 'marks.tsv', f'time\tqpc\tlabel\n{iso(end)}\t1\tend\n')
    write(d, 'dcs.log', '2026-12-08 11:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n'
          + ('=== Log closed.\n' if closed else '2026-12-08 12:00:00.000 INFO    VISUALIZER (1): render thread has stopped\n'))
    name = os.path.basename(d)
    ls = [(0, 'mark: end')] + list(steps) + ([(close, how)] if close is not None else [])
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        for s, txt in ls:
            fh.write(f'{DAY + dt.timedelta(seconds=end + s):%Y-%m-%d %H:%M:%S} {name} {txt}\n')
    return d, rig


def er_judge(d, rig, wer=None):
    old = er.wer_events
    if wer is not None:
        er.wer_events = wer
    try:
        return er.judge(d, rig, None, run=os.path.dirname(rig), off={'Views.LrPeriphery': '0'})
    finally:
        er.wer_events = old


# hang basis (item 3)
d, rg = er_arm(close=103, steps=[(0.5, 'FLY+86.5 s: watchdog {"do":"watchdog"}'), (79, 'watchdog (issue34): exit 0 EARLY OK'), (79, 'perf lines: ')])
x = er.arm_exit(d, rg, None)
check(not x['evidence'] and x['exit_s'] is not None and 20 <= x['exit_s'] <= 30 and 'last rig note' in x['exit_basis'],
      f'rev1 hang: the 1849 shape (watchdog 79 s after "end", closed normally 103 s after "end") -> no hang, {x["exit_s"]} s from the last rig note', str(x))
check(er_judge(d, rg)['verdict'] == 'clean', 'rev1 hang: the 1849 shape judges clean (old rule: "exit hang 103 s" -> KILL)')
d, rg = er_arm(close=103, rj={'closeStarted': iso(T0 + 80)})
x = er.arm_exit(d, rg, None)
check(not x['evidence'] and round(x['exit_s']) == 23 and 'closeStarted' in x['exit_basis'], f'rev1 hang: measured from run.json closeStarted (23 s), not the last mark (103 s): {x["exit_s"]}', str(x))
d, rg = er_arm(close=103, rj={'closeStarted': iso(T0 + 20)})
check(any('exit hang: 83 s' in e for e in er.arm_exit(d, rg, None)['evidence']), 'rev1 hang: 83 s from closeStarted to the close note -> exit hang evidence')
d, rg = er_arm(close=120, steps=[(50, 'closing DCS (rig close starts)')])
check(any('exit hang: 70 s' in e and 'closing DCS' in e for e in er.arm_exit(d, rg, None)['evidence']), 'rev1 hang: no closeStarted, the "closing DCS (rig close starts)" note is the basis (70 s -> hang)')
d, rg = er_arm(close=110, steps=[(5, 'perf lines: '), (85, 'closing DCS (rig close starts)')])
check(not er.arm_exit(d, rg, None)['evidence'], 'rev1 hang: close note 25 s after the "closing DCS" note -> no hang (the note itself is not "the last rig note")')
d, rg = er_arm(close=75)
check(any('exit hang: 75 s' in e for e in er.arm_exit(d, rg, None)['evidence']), 'rev1 hang: no other note: still from the last mark (75 s -> hang)')
# unresolved (items 2, 5)
d, rg = er_arm(close=None)
j = er_judge(d, rg)
check(j['verdict'] == 'unresolved' and 'no rig close note' in ' '.join(j['notes']), 'rev1: no close note, log closed, no evidence -> unresolved (was clean)', str(j['notes']))
d, rg = er_arm(close=None, closed=False)
check(er_judge(d, rg)['verdict'] == 'unresolved', 'rev1: no close note, log open, no evidence -> unresolved (was report)')
d, rg = er_arm(how='DCS closed in the cleanup')
check(er_judge(d, rg)['verdict'] == 'unresolved', 'rev1: a cleanup close -> unresolved')
d, rg = er_arm(how='DCS was not running at stop')
j = er_judge(d, rg)
check(j['verdict'] == 'unresolved' and 'not running' in ' '.join(j['unresolved']), 'rev1: "not running at stop" without a crash file -> unresolved', str(j['unresolved']))


def _wer_fail(t0, t1, pid=None):
    raise er.WerUnreadable('wevtutil exit 5: access denied')


d, rg = er_arm()
j = er_judge(d, rg, wer=_wer_fail)
check(j['verdict'] == 'unresolved' and any('WER not readable' in u for u in j['unresolved']), 'rev1: WER query failed -> "WER not readable", unresolved (was silently clean)', str(j))
d, rg = er_arm(close=None)
j = er_judge(d, rg, wer=lambda t0, t1, pid=None, **k: ['Application Error 1000 at 2026-12-08 12:00:00 local'])
check(j['verdict'] == 'kill', 'rev1: evidence still wins over a missing close note (KILL)')
_env, _cd = os.environ.get('DCSC_EXIT_SYSTEM'), er.CRASHDUMPS
os.environ['DCSC_EXIT_SYSTEM'] = '1'; er.CRASHDUMPS = tempfile.mkdtemp(prefix='rlrp_cd_')
try:
    d, rg = er_arm(start=None)
    j = er_judge(d, rg, wer=lambda t0, t1, pid=None, **k: [])
    check(j['verdict'] == 'unresolved' and any('no "started"' in u for u in j['unresolved']), 'rev1: run.json without "started" (system sources on) -> unresolved', str(j['unresolved']))
    calls = []

    class _P:
        def __init__(self, rc, out):
            self.returncode, self.stdout, self.stderr = rc, out, ''
    _old_run = er.subprocess.run
    ev_txt = ('Event[0]\n  Source: Application Error\n  Date: 2026-12-08T12:00:01.000\n  Event ID: 1000\n  Description:\nFaulting application name: Other.exe\n'
              'Event[1]\n  Source: Application Error\n  Date: 2026-12-08T12:00:00.000\n  Event ID: 1000\n  Description:\nFaulting application name: DCS.exe\n')
    er.subprocess.run = lambda args, **k: (calls.append(args), _P(0, ev_txt))[1]
    got = er.wer_events(DAY, DAY + dt.timedelta(hours=1))
    check('/rd:true' in calls[-1] and not any(str(a).startswith('/c:') for a in calls[-1]), 'rev1 WER: /rd:true and no count limit (was /c:50, the oldest 50 of any app)', str(calls[-1]))
    check(len(got) == 1 and '1000' in got[0], 'rev1 WER: filtered on DCS.exe (the other application\'s event dropped)', str(got))
    er.subprocess.run = lambda args, **k: _P(5, '')
    try:
        er.wer_events(DAY, DAY + dt.timedelta(hours=1)); ok = False
    except er.WerUnreadable:
        ok = True
    check(ok, 'rev1 WER: a nonzero wevtutil exit raises WerUnreadable (never "no event")')
    er.subprocess.run = _old_run
finally:
    if _env is None:
        os.environ.pop('DCSC_EXIT_SYSTEM', None)
    else:
        os.environ['DCSC_EXIT_SYSTEM'] = _env
    er.CRASHDUMPS = _cd
    os.environ['DCSC_EXIT_SYSTEM'] = '0'
# exit code (item 4)
d, rg = er_arm(rj={'exitKilled': False, 'exitCode': 3221225477})
j = er_judge(d, rg)
check(j['verdict'] == 'kill' and any('exit code 3221225477' in k for k in j['kill']), 'rev1: nonzero exitCode, not killed -> evidence (KILL)', str(j['kill']))
d, rg = er_arm(rj={'exitKilled': False, 'exitCode': 0})
check(er_judge(d, rg)['verdict'] == 'clean', 'rev1: exitCode 0 -> clean')
d, rg = er_arm(close=92, how='DCS did not close in 90 s: killed', rj={'exitKilled': True, 'exitCode': 1})
j = er_judge(d, rg)
check(j['verdict'] == 'kill' and not any('exit code' in k for k in j['kill']), 'rev1: killed with exit code 1 -> the kill only (the code is the kill\'s)', str(j['kill']))
# lever at exit from the ini when the key was never written (item 6)
for ini_txt, want_lev, what in (('[Views]\nLrPeriphery=2\n', 'engaged', 'end ini 2'), ('[Views]\nLrPeriphery=0\n', 'off', 'end ini 0'),
                                ('[General]\nBeeps=0\n', 'off', 'end ini without the key (default off)'), (None, 'no writes', 'no ini at all (unknown)')):
    d, rg = er_arm()
    if ini_txt is not None:
        write(d, 'engine-ini-end.ini', ini_txt)
    lev = er.lever_at_exit(d, rl.LRP_LEVER)
    check(lev[0] == want_lev, f'rev1 lever: no rig writes, {what} -> {want_lev} (got {lev})')
d, rg = er_arm(); write(d, 'engine-ini-flown.ini', '[Views]\nLrPeriphery=2\n')
check(er.lever_at_exit(d, {'Views.LrPeriphery': '0'})[0] == 'engaged', 'rev1 lever: no writes, no end ini, flown ini 2 -> engaged')
d, rg = er_arm(); write(d, 'engine-ini-end.ini', '[Views]\nLrPeriphery=0\n'); write(d, 'engine-ini-flown.ini', '[Views]\nLrPeriphery=2\n')
check(er.lever_at_exit(d, {'Views.LrPeriphery': '0'})[0] == 'off', 'rev1 lever: the end ini wins over the flown ini')
# baseline (items 6, 9)
eng_open = lambda r: build(r, exit_ok=False, writes=True, exit_key=2, rj=FGOFF)
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla', ini=None), lambda r: control(r, '20261207-1100', 'ctlb', ini=None)), 'GO-TO-BUILD',
          'baseline: two closed controls without writes or ini (lever unknown) are not controls -> report only (was KILL)', extra='2 with the lever state unknown')
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla', ini='absent'), lambda r: control(r, '20261207-1100', 'ctlb', ini='absent')), 'KILL',
          'baseline: controls with an ini without the key (default off) count')
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb', ini='2')), 'GO-TO-BUILD',
          'baseline: a control whose end ini has the lever 2 is engaged, not a control', extra='1 with a lever engaged at exit not counted')
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261208-1400', 'ctlb', start=T0 + 3600)), 'GO-TO-BUILD',
          'baseline: a control that started after this arm is outside the window (was + 1 day)', extra='only 1 control arm(s)')
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261208-1300', 'own', start=T0 - 3000)), 'GO-TO-BUILD',
          'baseline: an arm of the judged run itself is not its control', extra='only 1 control arm(s)')
want_root(eng_open, (lambda r: control(r, '20261207-1000', 'ctla'), lambda r: control(r, '20261207-1100', 'ctlb', how='DCS closed in the cleanup')), 'GO-TO-BUILD',
          'baseline: a control closed in the cleanup is not a clean control', extra='no normal close note not counted')
# the lrp verdict (item 2): GO-TO-BUILD timing with the clean exit not shown
want(lambda r: build(r), 'NOT RESOLVED', 'rev1: GO-TO-BUILD timing but no rig close note -> NOT RESOLVED', extra='the clean exit is not shown', close=False)


# ---- exit1: --exit-check (the lrpexit scenario: x2a, x0, x2b; rules written before the flight)
def xc_build(rig, name, t0, closed=True, key_exit=None, crash=False, engaged=True, killed=False, off_line=True, mission='heavy_germany_f4.miz',
             error=None, cockpit=True, close_note=True, end_mark=True):
    rj = dict(FGOFF)
    if error:
        rj['error'] = error
    d = arm_dir(rig, 'lrpexit', name, t_start=t0 - 100, **rj)
    te, tend = t0 + 20, t0 + 70
    trel = t0 + 55 if name == 'x0' else None
    marks = [(t0, 'settle'), (te, 'engaged')] + ([(tend, 'end')] if end_mark else []) + ([(trel, 'released')] if trel else [])
    mk(d, marks)
    ev, X, C, P = [], 0, 0, 0
    if engaged:
        ev.append((te + 1, 'lr periphery: ENGAGED mode 2 (one-pass ceiling: right periphery culled to its outer strip)'))
        stop = trel if trel else tend + 20          # x2: status lines go on while DCS closes
        tt = te + 3
        while tt < stop:
            X += 500; C += 60 if cockpit else 0; P += 25
            ev.append((tt, f'lr periphery: mode 2 ENGAGED; strip volumes {X}, refused 3, cockpit kept {40 if cockpit else 0} culled {C}; terrain chain patches {P} (not matched 1, kernel ok)'))
            tt += 10
    if trel and off_line:
        ev.append((trel + 1, 'lr periphery: off ([Views] LrPeriphery=0)'))
    tt = t0 + 2
    while tt < tend:
        ev.append((tt, 'perf: fps=45.00 ft p50/p95=20.0/24.0 ms views=4 render-thread busy=60% gpu util=88% (dcs 88%) governor=0')); tt += 2
    qv(d, ev)
    fgtsv(d, t0 - 50, tend + 30, 'DCS', dcs=True)
    ke = key_exit if key_exit is not None else (0 if name == 'x0' else 2)
    w = [(t0 - 0.1, 0), (te - 0.1, 2)] + ([(trel - 0.1, 0)] if trel else [])
    if w[-1][1] != ke:
        w.append((tend - 0.1, ke))
    write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(f'{iso(t)}\tC:\\x\\DcsQvCull.ini\t[Views] LrPeriphery={v}\n' for t, v in w))
    log = f'2026-12-08 12:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
    log += '=== Log closed.\n' if closed else '2026-12-08 13:00:00.000 INFO    VISUALIZER (1): render thread has stopped\n'
    write(d, 'dcs.log', log)
    if crash:
        write(d, 'dcs.20261208-133000.crash', 'crash\n')
    if close_note:
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            fh.write(f'{(DAY + dt.timedelta(seconds=tend + 27)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} '
                     + ('DCS did not close in 90 s: killed\n' if killed else 'DCS closed normally\n'))
    return d


def xc_run(kw=None):
    """kw = {arm: build kwargs}; -> (verdict, md)."""
    kw = kw or {}
    root = tempfile.mkdtemp(prefix='rlrpx_'); run_ = os.path.join(root, '20261208-1300'); rig = os.path.join(run_, 'rig'); os.makedirs(rig)
    logs = os.path.join(root, 'no-dcs-logs'); os.makedirs(logs)
    for i, n in enumerate(('x2a', 'x0', 'x2b')):
        xc_build(rig, n, T0 + 400 * i, **kw.get(n, {}))
    out = os.path.join(run_, 'readout-lrpexit.md')
    with contextlib.redirect_stdout(io.StringIO()):
        rl.main(['--exit-check', '--run', run_, '--out', out, '--dcs-logs', logs])
    md = open(out, encoding='utf-8').read()
    row = next((l for l in md.splitlines() if l.startswith('| lrp-exit')), '')
    return (row.split('**')[1] if '**' in row else ''), md


def want_xc(kw, verdict, what, extra=None):
    v, md = xc_run(kw)
    check(v.startswith(verdict) and (extra is None or extra in md), f'exit check: {what} -> {verdict} (got {v})', md)


want_xc({}, 'PASS', 'all three logs closed, lever 2 at both engaged exits, 0 at the control')
want_xc({'x0': dict(closed=False)}, 'PASS', 'engaged arms closed, the control open: PASS, control reported', extra='the mission\'s own baseline')
want_xc({'x2a': dict(crash=True)}, 'KILL', 'crash file in an engaged arm', extra='exit evidence with the lever engaged')
want_xc({'x2b': dict(killed=True)}, 'KILL', 'the rig killed an engaged arm', extra='the rig killed DCS')
want_xc({'x2a': dict(closed=False), 'x2b': dict(closed=False)}, 'KILL', 'both engaged open, the control closed', extra='the open log follows the lever')
want_xc({'x2a': dict(closed=False), 'x2b': dict(closed=False), 'x0': dict(closed=False)}, 'NOT RESOLVED', 'all three open: the mission baseline', extra='the lever cannot be separated')
want_xc({'x2a': dict(closed=False)}, 'NOT RESOLVED', 'one engaged open, the other closed', extra='one engaged arm open')
want_xc({'x0': dict(crash=True)}, 'PASS', 'evidence in the control only, engaged exits clean: PASS with the control named', extra='the control had exit evidence of its own')
want_xc({'x0': dict(crash=True), 'x2a': dict(closed=False)}, 'NOT RESOLVED', 'one engaged open + evidence in the control', extra='exit evidence in the control only')
want_xc({'x2a': dict(key_exit=0)}, 'INVALID', 'x2a with the key back at 0 before the close', extra='the key was not 2 at exit')
want_xc({'x0': dict(key_exit=2)}, 'INVALID', 'the control with the key left at 2', extra='the control\'s key was not 0 at exit')
want_xc({'x2b': dict(engaged=False)}, 'INVALID', 'x2b never engaged', extra='the lever was not engaged')
want_xc({'x0': dict(off_line=False)}, 'INVALID', 'the control without an "lr periphery: off (" line', extra='no "lr periphery: off (" line after "released"')
want_xc({'x2a': dict(mission='census_f4_germany_f2.miz')}, 'INVALID', 'x2a on the ramp', extra='flew census_f4_germany_f2.miz')
# rev1 (review 1)
CRASH_ERR = 'DCS crashed during the flight (dcs.20261208-133000.crash)'
want_xc({'x2b': dict(crash=True, error=CRASH_ERR)}, 'KILL', 'rev1 item 1: x2b "DCS crashed during the flight" + crash file -> KILL (was NO DATA)', extra='read through to its exit evidence')
want_xc({'x2b': dict(crash=True, error=CRASH_ERR, end_mark=False)}, 'KILL', 'rev1 item 1: the crash also cut the "end" mark: still KILL, the arm problems printed',
        extra='arm problems printed, not an INVALID')
want_xc({'x2b': dict(crash=True, error='VRAM gate: 9000 MiB used; ' + CRASH_ERR)}, 'NO DATA', 'rev1 item 1: a VRAM gate error with the crash stays NO DATA (aborted)')
want_xc({'x0': dict(crash=True, error=CRASH_ERR)}, 'PASS', 'rev1 item 1: a crash in the control only, engaged exits clean -> PASS with the control printed', extra='the control had exit evidence of its own')
want_xc({'x2a': dict(close_note=False)}, 'NOT RESOLVED', 'rev1 item 2: x2a closed without the rig\'s close note -> NOT RESOLVED (was PASS)', extra='no rig close note')
want_xc({'x0': dict(close_note=False)}, 'PASS', 'rev1 item 2: the control without a close note does not undo a PASS of the engaged exits')
want_xc({'x2a': dict(closed=False), 'x2b': dict(closed=False), 'x0': dict(close_note=False)}, 'NOT RESOLVED',
        'rev1 item 2: both engaged open, the control closed without a close note -> NOT RESOLVED (was KILL)', extra='the control\'s clean exit is not shown')
v1, md1 = xc_run({'x2a': dict(cockpit=False), 'x2b': dict(cockpit=False)})
check(v1 == 'PASS' and rl.COCKPIT_OFF_NOTE in md1 and 'Scope: the strip-volume (world) half of mode 2 only' in md1,
      'rev1 item 7: engaged exits with "cockpit kept 0 culled 0" -> PASS said for the strip volumes only', md1)
v1, md1 = xc_run({})
check(v1 == 'PASS' and rl.COCKPIT_OFF_NOTE not in md1, 'rev1 item 7: cockpit culled growing at exit -> no scope note')
v, md = run(None)
_tmp = tempfile.mkdtemp(prefix='rlrpx0_'); os.makedirs(os.path.join(_tmp, 'rig'))
with contextlib.redirect_stdout(io.StringIO()):
    rl.main(['--exit-check', '--run', _tmp, '--out', os.path.join(_tmp, 'x.md')])
check('**NO DATA**' in open(os.path.join(_tmp, 'x.md'), encoding='utf-8').read(), 'exit check: no arm folders -> NO DATA')

# rev2: the two-sided interval uses rb2.t975 (exact to 30 df, then linear in 1/df), not the 1.96 / 2.042 fallback
for _n in (16, 31, 40):
    _b = rl.bounds([0.1 * ((-1) ** k) + 0.01 * k for k in range(_n)])
    _r = (_b['up2'] - _b['mean']) / (_b['sd'] / _n ** 0.5)
    check(abs(_r - rl.rb2.t975(_n - 1)) < 1e-9, f'rev2: lrp bounds, {_n} pairs: two-sided t = rb2.t975({_n - 1}) = {rl.rb2.t975(_n - 1):.4f} (got {_r:.4f})')

# ---- rev3 (review 2, 2026-12-09 night): exitrule window end, WER pid, cleanupKilled, no dcs.log, baseline KILL vs unresolved, lever spec
d, rg = er_arm(); write(d, 'engine-ini-end.ini', '[General]\nBeeps=0\n')
check(er.lever_at_exit(d, {'Views.LrPeriphery': '0'})[0] == 'no writes', 'rev3 #9: a plain off value, key absent, no default given -> unknown (rev1: off)')
check(er.lever_at_exit(d, rl.LRP_LEVER)[0] == 'off', 'rev3 #9: LRP_LEVER (absent = 0) -> off')


def _crash(folder, t_s, name='dcs.20261208-crash.crash'):
    os.makedirs(folder, exist_ok=True)
    p = os.path.join(folder, name); open(p, 'w').write('crash')
    ts_ = (DAY + dt.timedelta(seconds=t_s)).timestamp(); os.utime(p, (ts_, ts_))
    return p


def j_er(d, rg, logs):
    return er.judge(d, rg, logs, run=os.path.dirname(rg), off=rl.LRP_LEVER)


# item 1: the next arm of the same run starts 33 s after this arm's close note; its crash 100 s after "end" (inside the old window)
R = tempfile.mkdtemp(prefix='rlrp_r3_')
a, rg = er_arm(root=R)                                              # start T0-300, "end" T0, closed normally T0+27
b, _ = er_arm(start=T0 + 60, end=T0 + 400, root=R)                  # the next arm, same run
logs = tempfile.mkdtemp(prefix='rlrp_logs_'); _crash(logs, T0 + 100)
ja, jb = j_er(a, rg, logs), j_er(b, rg, logs)
check(ja['verdict'] == 'clean' and 'next DCS start' in ' '.join(ja['notes']),
      'rev3 #1: a crash file of the NEXT arm (same run) 100 s after "end", inside the old close + 180 s window -> not a KILL for this arm (window ends at the next start)', str(ja['notes']))
check(jb['verdict'] == 'kill' and any('crash file' in k for k in jb['kill']), 'rev3 #1: the same crash file is the next arm\'s KILL', str(jb['kill']))
# without a next arm the old window stands (the crash 100 s after "end" is this arm's)
R2 = tempfile.mkdtemp(prefix='rlrp_r3b_')
a2, rg2 = er_arm(root=R2); logs2 = tempfile.mkdtemp(prefix='rlrp_logs_'); _crash(logs2, T0 + 100)
check(j_er(a2, rg2, logs2)['verdict'] == 'kill', 'rev3 #1 control: no later arm -> the close + 180 s window stands (KILL)')
# a next arm in ANOTHER run under the same runs root ends the window too
R3 = tempfile.mkdtemp(prefix='rlrp_r3c_')
a3, rg3 = er_arm(root=R3, run_stamp='20261208-1300')
er_arm(start=T0 + 60, end=T0 + 400, root=R3, run_stamp='20261208-1301')
logs3 = tempfile.mkdtemp(prefix='rlrp_logs_'); _crash(logs3, T0 + 100)
check(j_er(a3, rg3, logs3)['verdict'] == 'clean', 'rev3 #1: the next DCS start in another run of the same runs root ends the window too')
# a crash before the next start is still this arm's
logs4 = tempfile.mkdtemp(prefix='rlrp_logs_'); _crash(logs4, T0 + 40)
check(j_er(a, rg, logs4)['verdict'] == 'kill', 'rev3 #1: a crash file before the next start (40 s after "end") is still a KILL')
# item 1: WER 1000 / 1002 filtered on run.json pid
_old_run, _env = er.subprocess.run, os.environ.get('DCSC_EXIT_SYSTEM')
_ev = ('Event[0]\n  Source: Application Error\n  Date: 2026-12-08T12:00:01.000\n  Event ID: 1000\n  Description:\nFaulting application name: DCS.exe, version: 2.9\n'
       'Faulting process id: 0x8190\n'
       'Event[1]\n  Source: Application Hang\n  Date: 2026-12-08T12:00:02.000\n  Event ID: 1002\n  Description:\nThe program DCS.exe version 2.9 stopped interacting\n'
       ' Process ID: 86ac\n'
       'Event[2]\n  Source: Windows Error Reporting\n  Date: 2026-12-08T12:00:03.000\n  Event ID: 1001\n  Description:\nP1: DCS.exe\n')
er.subprocess.run = lambda args, **k: type('P', (), {'returncode': 0, 'stdout': _ev, 'stderr': ''})()
os.environ['DCSC_EXIT_SYSTEM'] = '1'
try:
    w_all = er.wer_events(DAY, DAY + dt.timedelta(hours=1))
    w_8190 = er.wer_events(DAY, DAY + dt.timedelta(hours=1), 0x8190)
    w_86ac = er.wer_events(DAY, DAY + dt.timedelta(hours=1), 0x86ac)
    w_other = er.wer_events(DAY, DAY + dt.timedelta(hours=1), 1234)
finally:
    er.subprocess.run = _old_run
    os.environ['DCSC_EXIT_SYSTEM'] = _env if _env is not None else '0'
check(len(w_all) == 3, 'rev3 #1 WER: without a pid every DCS.exe event is kept', str(w_all))
check(len(w_8190) == 2 and any(' 1000 ' in x for x in w_8190) and not any(' 1002 ' in x for x in w_8190),
      'rev3 #1 WER: pid 0x8190 keeps its 1000 and the pid-less 1001, drops the 1002 of pid 0x86ac', str(w_8190))
check(len(w_86ac) == 2 and any(' 1002 ' in x for x in w_86ac), 'rev3 #1 WER: pid 0x86ac keeps its 1002 (Process ID hex)', str(w_86ac))
check(w_other == [], 'rev3 #1 WER: another pid drops both 1000 and 1002 (the next arm\'s DCS); rev4 #8: the pid-less 1001 goes too (another DCS in the window, none of this pid)', str(w_other))
seen = []
_old_w = er.wer_events
er.wer_events = lambda t0, t1, pid=None, **k: (seen.append(pid), [])[1]
os.environ['DCSC_EXIT_SYSTEM'] = '1'; _cd = er.CRASHDUMPS; er.CRASHDUMPS = tempfile.mkdtemp(prefix='rlrp_cd_')
try:
    d, rg = er_arm(rj={'pid': 34480}); er.judge(d, rg, None, run=os.path.dirname(rg), off=rl.LRP_LEVER)
finally:
    er.wer_events = _old_w; er.CRASHDUMPS = _cd; os.environ['DCSC_EXIT_SYSTEM'] = '0'
check(seen == [34480], 'rev3 #1 WER: judge passes run.json pid to the WER query', str(seen))
# item 8: cleanupKilled
d, rg = er_arm(how='DCS closed in the cleanup', rj={'cleanupKilled': True})
j = er_judge(d, rg)
check(j['verdict'] == 'kill' and any('cleanupKilled' in k for k in j['kill']), 'rev3 #8: run.json cleanupKilled -> evidence (KILL), not "unresolved cleanup close"', str(j['kill']))
d, rg = er_arm(rj={'cleanupKilled': False})
check(er_judge(d, rg)['verdict'] == 'clean', 'rev3 #8: cleanupKilled false -> clean')
# item 3: no dcs.log -> unresolved (was 'nolog')
d, rg = er_arm(); os.remove(os.path.join(d, 'dcs.log'))
j = er_judge(d, rg)
check(j['verdict'] == 'unresolved' and any('no dcs.log' in u for u in j['unresolved']), 'rev3 #3: no dcs.log -> unresolved with the reason (was "nolog")', str(j))
# item 5: the baseline KILL needs a proven exit
R5 = tempfile.mkdtemp(prefix='rlrp_r3e_')
for k, stamp in enumerate(('20261207-1000', '20261207-1100')):
    c_, _ = er_arm(start=T0 - 86400 + 3600 * k - 300, end=T0 - 86400 + 3600 * k, root=R5, run_stamp=stamp)
    write(c_, 'engine-ini-end.ini', '[Views]\nLrPeriphery=0\n')
d, rg = er_arm(root=R5, closed=False, close=None)
write(d, 'engine-ini-end.ini', '[Views]\nLrPeriphery=2\n')
j = er.judge(d, rg, None, run=os.path.dirname(rg), off=rl.LRP_LEVER)
check(j['verdict'] == 'unresolved' and not j['kill'] and 'a KILL by the baseline rule' in ' '.join(j['notes']),
      'rev3 #5: open log + lever engaged + 2 closed controls, but no rig close note -> unresolved (was KILL)', str(j['notes']))
d, rg = er_arm(root=R5, closed=False)
write(d, 'engine-ini-end.ini', '[Views]\nLrPeriphery=2\n')
j = er.judge(d, rg, None, run=os.path.dirname(rg), off=rl.LRP_LEVER)
check(j['verdict'] == 'kill', 'rev3 #5 control: the same with a normal close note -> baseline KILL', str(j['notes']))

# ---- rev4 (review 3, 2026-12-09 night)
# item 3: the v1 exit check reads the lever with LRP_LEVER (engine ini, absent = 0)
_specs = []
_old_lae = er.lever_at_exit
er.lever_at_exit = lambda arm, off=None: (_specs.append(off), _old_lae(arm, off))[1]
try:
    xc_run({})
finally:
    er.lever_at_exit = _old_lae
check(rl.LRP_LEVER in _specs and {'Views.LrPeriphery': '0'} not in _specs, 'rev4 #3: xc_arm passes LRP_LEVER to lever_at_exit (was the plain {"Views.LrPeriphery": "0"})', str(_specs))
# item 5: wevtutil /f:text "Date:" is local time with a misleading Z -> printed local, no Z
_t = ('Event[0]\n  Log Name: Application\n  Source: Application Error\n  Date: 2026-12-09T20:20:42.7310000Z\n  Event ID: 1000\n  Task: Application Crashing Events\n'
      '  Level: Error\n  Description:\nFaulting application name: DCS.exe, version: 2.9.32.30490, time stamp: 0x6745a1b2\nFaulting module name: Visualizer.dll\n'
      'Exception code: 0xc0000005\nFaulting process id: 0x86AC\nFaulting application path: D:\\DCS World\\bin-mt\\DCS.exe\n')
w = er.wer_filter(_t, 0x86ac)
check(w == ['Application Error 1000 at 2026-12-09 20:20:42 local'], 'rev4 #5: WER date printed as local time, the Z dropped', str(w))
check(er.local_date('2026-12-09T20:20:42.7310000Z') == '2026-12-09 20:20:42 local' and er.local_date('') == '?', 'rev4 #5: local_date')
# item 8: the queued report 1001 (no pid)
_1001 = ('Event[{i}]\n  Log Name: Application\n  Source: Windows Error Reporting\n  Date: 2026-12-09T20:21:10.1000000Z\n  Event ID: 1001\n  Task: N/A\n'
         '  Level: Information\n  Description:\nFault bucket 1234, type 4\nEvent Name: APPCRASH\nResponse: Not available\n\nProblem signature:\n'
         'P1: DCS.exe\nP2: 2.9.32.30490\nP4: Visualizer.dll\n')
_1000 = lambda i, pid: (f'Event[{i}]\n  Log Name: Application\n  Source: Application Error\n  Date: 2026-12-09T20:21:05.0000000Z\n  Event ID: 1000\n'
                        f'  Description:\nFaulting application name: DCS.exe, version: 2.9.32.30490\nFaulting process id: 0x{pid:x}\n')
_1002 = lambda i, pid: (f'Event[{i}]\n  Log Name: Application\n  Source: Application Hang\n  Date: 2026-12-09T20:21:00.0000000Z\n  Event ID: 1002\n'
                        f'  Description:\nThe program DCS.exe version 2.9.32.30490 stopped interacting with Windows and was closed.\n Process ID: {pid:x}\n')
_other1001 = _1001.replace('P1: DCS.exe', 'P1: explorer.exe')
w = er.wer_filter(_1001.format(i=0), 0x86ac)
check(w == [], 'rev5 #5: a lone DCS.exe 1001 with an arm pid, no 1000 / 1002 of that pid, no crash file -> NOT counted (rev4: counted)', str(w))
w = er.wer_filter(_1001.format(i=0), 0x86ac, crash=True)
check(len(w) == 1 and ' 1001 ' in w[0], 'rev5 #5: the same 1001 with a crash file in the window -> counted', str(w))
w = er.wer_filter(_1000(0, 0x1234) + _1001.format(i=1), 0x86ac)
check(w == [], 'rev4 #8: 1001 with only another pid\'s 1000 in the window (another DCS) -> not counted (and the 1000 dropped)', str(w))
w = er.wer_filter(_1000(0, 0x86ac) + _1002(1, 0x1234) + _1001.format(i=2), 0x86ac)
check(len(w) == 2 and any(' 1000 ' in x for x in w) and any(' 1001 ' in x for x in w), 'rev4 #8: 1001 with this pid\'s 1000 in the window -> counted (other pid\'s 1002 dropped)', str(w))
w = er.wer_filter(_1002(0, 0x1234) + _1001.format(i=1))
check(len(w) == 2, 'rev4 #8: without an arm pid every DCS.exe event counts (1001 included)', str(w))
w = er.wer_filter(_other1001.format(i=0), 0x86ac)
check(w == [], 'rev4 #8: a 1001 that does not name DCS.exe -> not counted', str(w))
check('WER 1001' in er.__doc__ and 'WER date' in er.__doc__ and 'cheeky-ini-end.ini' in er.__doc__, 'rev4: exitrule docstring documents REVIEW 3 (WER 1001, date, Cheeky end ini)')
# item 1: the shared split of the rig's errors
_errs = [('a', 'DCS crashed during the flight (D:\\DCS-logs\\dcs.20261209-153012.crash)'), ('b', 'DCS exited during the mission load'),
         ('c', 'DCS not running at stop (the flight did not end with DCS running); stopError: not running at stop'),
         ('d', 'VRAM gate: 900 MB free'), ('e', 'DCS crashed during the flight (x); awakeAbort: frozen; frozenWhy: no frames'),
         ('f', 'watchdog ABORT (INVALID): the A/A windows differ (DCS crashed during the flight?)'), ('g', 'DCS vram guard closed (the flight did not end with DCS running); stopError: vram guard closed')]
_b, _p = er.split_rig_errors(_errs)
check([a for a, _ in _p] == ['a', 'b', 'c'] and [a for a, _ in _b] == ['d', 'e', 'f', 'g'], 'rev4 #1: split_rig_errors passes crash / mission-load exit / not running only', f'{_p} {_b}')
# item 4: the Cheeky end ini first, else the flown one said "start state (no end copy)"
_d = tempfile.mkdtemp(prefix='rlrp_ck_')
write(_d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=1\n')
_l = er.lever_at_exit(_d, {'CheekyFoveatedDLSS.DcsTransportWorker': dict(off='0', on='1', ini='cheeky', absent='0')})
check(_l[0] == 'engaged' and 'start state (no end copy)' in _l[1], 'rev4 #4: only cheeky-ini-flown.ini -> read, said "start state (no end copy)"', str(_l))
write(_d, 'cheeky-ini-end.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=0\n')
_l = er.lever_at_exit(_d, {'CheekyFoveatedDLSS.DcsTransportWorker': dict(off='0', on='1', ini='cheeky', absent='0')})
check(_l[0] == 'off' and 'cheeky-ini-end.ini' in _l[1] and 'start state' not in _l[1], 'rev4 #4: cheeky-ini-end.ini present -> it wins, no start-state note', str(_l))

# ---- rev5 (exitrule REVIEW 4): the main lrp verdict splits the rig's errors like block5; a crash before the lever is NO DATA
ERR_C5 = 'DCS crashed during the flight (dcs.20261208-133000.crash)'
want(lambda r: build(r, crash=True, rj={'error': ERR_C5}), 'KILL', 'rev5 #2: main lrp, "DCS crashed during the flight" + crash file -> KILL read through (rev4: NO DATA (aborted))',
     extra='read through to its exit')
want(lambda r: build(r, crash=True, rj={'error': 'VRAM gate: 900 MB free; ' + ERR_C5}), 'NO DATA (VRAM)', 'rev5 #2 control: VRAM gate + crash -> NO DATA (VRAM)')
want(lambda r: build(r, crash=True, rj={'error': 'DCS frozen (no perf line for 30 s): arm aborted', 'awakeAbort': 'frozen'}), 'KILL',
     'rev5 #1: main lrp, frozen + crash file (hard evidence) -> KILL', extra='hard evidence: crash file')
want(lambda r: build(r, rj={'error': 'DCS frozen (no perf line for 30 s): arm aborted', 'awakeAbort': 'frozen', 'cleanupKilled': True}), 'NO DATA (aborted)',
     'rev5 #1: main lrp, frozen + cleanupKilled only -> NO DATA (aborted), no KILL', extra='no hard evidence')
want(lambda r: build(r, crash=True, mission='other.miz'), 'KILL', 'rev5 #2: main lrp on another mission + crash file -> KILL, mission note "not applied"',
     extra='not applied: the exit verdict is a KILL')


def lrp_load(r, flown):
    d = build(r, crash=True, rj={'error': 'DCS exited during the mission load'})
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n')
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n')
    write(d, 'engine-ini-flown.ini', flown)
    return d


want(lambda r: lrp_load(r, '[Views]\nLrPeriphery=0\n'), 'NO DATA (crashed before the lever was switched)',
     'rev5 #3: main lrp mission-load crash, LrPeriphery 0 at the start, no on-write -> NO DATA "crashed before the lever was switched" (rev4: NO DATA (aborted))',
     extra='DCS died during the mission load')
want(lambda r: lrp_load(r, '[Views]\nLrPeriphery=2\n'), 'KILL', 'rev5 #3: the same with LrPeriphery 2 at the start -> KILL', extra='already on at the start')
_b, _p = er.split_rig_errors([('x', 'DCS is gone during the restart'), ('y', 'DCS exited during the mission load; stopError: not running at stop'),
                              ('z', 'VR start failed (layers 0)'), ('w', 'xDCS crashed during the flight')])
check([a for a, _ in _p] == ['x', 'y'] and [a for a, _ in _b] == ['z', 'w'] and 'no hard evidence' in _b[0][1],
      'rev5 #1: split_rig_errors passes "DCS is gone ..." and the mission-load exit; VR start failed without evidence blocks; anchored', f'{_p} {_b}')
_b, _p = rl.exit_errors([])
check(rl.EXIT_ERR_RX is er.CRASH_ERR_RX and (_b, _p) == ([], []), 'rev5 #2: exit_errors is exitrule\'s split (one rule)')

# ---- rev6 / rev8: the before-lever fixture (the r5_sim arm, 20261209-1605 vbpin_p); the rev6 / rev7 timing tests are replaced by the
# rev8 rule tests below (exitrule REVIEW 7)
VB = {'D3D.BillboardPack': dict(off='272', on='0', ini='engine', absent='0')}       # readout_refly LEVERS vbpin_p
VB_WRITES = ['2026-12-09T16:08:57.1062727+01:00\tx\\DcsQvCull.ini\t[D3D] BillboardPack=272\n',
             '2026-12-09T16:11:08.4831144+01:00\tx\\DcsQvCull.ini\t[D3D] BillboardPack=0\n',
             '2026-12-09T16:12:30.4913952+01:00\tx\\DcsQvCull.ini\t[D3D] BillboardPack=272\n']
_LOCAL = lambda s: dt.datetime.fromisoformat(s).timestamp()        # an ISO stamp with offset -> epoch (a file mtime)
ERR_FLY = 'DCS crashed during the flight (dcs.20261209-161115.crash)'


def r5sim(crash_at=None, writes=True, error=ERR_FLY, flown='[D3D]\nBillboardVbSpread=256\nBillboardPack=272\n'):
    """The r5_sim arm: started 16:06:13+01:00, pid 2924, FG off, heavy mission, BillboardPack 272 (off) at the start (flown), the
    first on-write 16:11:08.483 (writes), a crash file (crash_at = its mtime, ISO; default 16:11:20), the rig error."""
    root = tempfile.mkdtemp(prefix='rlrp_r6_'); rig = os.path.join(root, '20261209-1605', 'rig'); os.makedirs(rig)
    d = os.path.join(rig, 'vbpin_vbpin_p_1209-1605_off'); os.makedirs(d)
    write(d, 'run.json', dict(FGOFF, run=os.path.basename(d), started='2026-12-09T16:06:13.2602121+01:00', pid=2924, exitKilled=False, exitCode=0, error=error))
    if flown is not None:
        write(d, 'engine-ini-flown.ini', flown)
    write(d, 'dcs.log', '2026-12-09 15:06:20.000 INFO    Dispatcher (Main): loadMission C:\\x\\heavy_germany_f4.miz\n'
          '2026-12-09 15:11:06.979 INFO    DcsQvCull (Main): rig ext: orbit: clock real 293.980 model 190.164 seq 2 mode off rows 9756\n')
    if writes:
        write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(VB_WRITES))
    write(d, 'DcsQvCull.log', '16:06:55.659 DcsQvCull loader started\n')
    p = write(d, 'dcs.20261209-161115.crash', 'crash')
    t = _LOCAL(crash_at or '2026-12-09T16:11:20+01:00'); os.utime(p, (t, t))
    return d, rig


def r6_before(d, rig, wer=None, off=VB):
    old, env, cd = er.wer_events, os.environ.get('DCSC_EXIT_SYSTEM'), er.CRASHDUMPS
    if wer is not None:
        er.wer_events = lambda t0, t1, pid=None, **k: list(wer)
        os.environ['DCSC_EXIT_SYSTEM'] = '1'; er.CRASHDUMPS = tempfile.mkdtemp(prefix='rlrp_cd6_')
    try:
        j = er.judge(d, rig, None, run=os.path.dirname(rig), off=off)
    finally:
        er.wer_events, er.CRASHDUMPS = old, cd
        os.environ['DCSC_EXIT_SYSTEM'] = env if env is not None else '0'
    return j


# rev6 #3: hard_evidence does not take an Application Hang (1002) for frozen / awake / VR errors (kept)
d, rg = er_arm(rj={'pid': 0x86ac, 'error': 'DCS frozen (no perf line for 30 s): arm aborted', 'awakeAbort': 'frozen', 'cleanupKilled': True})
for wtxt, want_h, what in ((['Application Hang 1002 at 2026-12-08 12:00:00 local'], False, 'a 1002 only'),
                           (['Application Hang 1002 at 2026-12-08 12:00:00 local', 'Windows Error Reporting 1001 at 2026-12-08 12:00:03 local'], False, '1002 + 1001'),
                           (['Application Error 1000 at 2026-12-08 12:00:00 local'], True, 'a 1000')):
    _old, _env, _cd = er.wer_events, os.environ.get('DCSC_EXIT_SYSTEM'), er.CRASHDUMPS
    er.wer_events = lambda t0, t1, pid=None, _w=wtxt, **k: list(_w)
    os.environ['DCSC_EXIT_SYSTEM'] = '1'; er.CRASHDUMPS = tempfile.mkdtemp(prefix='rlrp_cd6h_')
    try:
        h = er.hard_evidence(d)
        _b, _p = er.split_rig_errors([(d, 'DCS frozen (no perf line for 30 s): arm aborted; awakeAbort: frozen')])
    finally:
        er.wer_events, er.CRASHDUMPS = _old, _cd
        os.environ['DCSC_EXIT_SYSTEM'] = _env if _env is not None else '0'
    check(bool(h) == want_h and (bool(_p) == want_h), f'rev6 #3: frozen arm, WER {what} -> hard evidence {want_h} (rev5: any WER event)', f'{h} {_b} {_p}')
# rev7 (REVIEW 6 item 4): behaviour, not the docstring text: a VR start failure with only an Application Hang is blocked
d, rg = er_arm(rj={'pid': 0x86ac, 'error': 'VR start failed (no session)', 'cleanupKilled': True})
for wtxt, want_h, what in ((['Application Hang 1002 at 2026-12-08 12:00:00 local'], False, 'a 1002 of the pid'),
                           (['Application Error 1000 at 2026-12-08 12:00:00 local'], True, 'a 1000 of the pid')):
    _old, _env, _cd = er.wer_events, os.environ.get('DCSC_EXIT_SYSTEM'), er.CRASHDUMPS
    er.wer_events = lambda t0, t1, pid=None, _w=wtxt, **k: list(_w)
    os.environ['DCSC_EXIT_SYSTEM'] = '1'; er.CRASHDUMPS = tempfile.mkdtemp(prefix='rlrp_cd7h_')
    try:
        _b, _p = er.split_rig_errors([(d, 'VR start failed (no session)')])
    finally:
        er.wer_events, er.CRASHDUMPS = _old, _cd
        os.environ['DCSC_EXIT_SYSTEM'] = _env if _env is not None else '0'
    check(bool(_p) == want_h and bool(_b) != want_h, f'rev7 (rev6 #3 by behaviour): VR start failed, WER {what} -> passed {want_h}', f'{_b} {_p}')
check(er.wer_hard(['Application Hang 1002 at 2026-12-08 12:00:00 local']) == [] and
      er.wer_hard(['Application Hang 1002 at 2026-12-08 12:00:00 local', 'Windows Error Reporting 1001 at 2026-12-08 12:00:03 local']) == [] and
      len(er.wer_hard(['Application Error 1000 at 2026-12-08 12:00:00 local', 'Windows Error Reporting 1001 at 2026-12-08 12:00:03 local'])) == 2,
      'rev7 (rev6 #3 by behaviour): wer_hard drops a 1002 (and a 1001 beside it), keeps a 1000 and its 1001')
# item 6: the baseline note is found by its prefix (judge appends the before-lever note after it)
_j = dict(notes=['exit: ...', 'dcs.log not closed with the lever engaged at exit while all 2 ... -> KILL (exit1 rule)', 'before-lever check (exitrule rev8 rule): not before the lever: x'])
check(er.baseline_note(_j).startswith('dcs.log not closed with') and er.baseline_note(dict(notes=['a'])) == '', 'rev6 #6: baseline_note by prefix, not notes[-1]')
_oj = er.judge
er.judge = lambda *a, **k: dict(verdict='kill', kill=['x'], unresolved=[], notes=list(_j['notes']), x={}, lever=('engaged', ''), base=dict(closed=[], open=[]), before=(False, 'x'))
try:
    _v6, _md6 = xc_run({})
finally:
    er.judge = _oj
check('outside baseline (exitrule, x2a): dcs.log not closed with' in _md6 and 'outside baseline (exitrule, x2a): before-lever check' not in _md6,
      'rev6 #6: the exit check prints the baseline note, not the before-lever note (rev5: notes[-1])', _md6)

# ---- rev7 (exitrule REVIEW 6, 2026-12-09 night)
UTC = dt.timezone.utc
# item 1: proof-of-death wall times without an offset in the DST fall-back hour take the LATER instant
_amb = dt.datetime(2026, 10, 25, 2, 40)
_f0, _f1 = _amb.replace(fold=0).astimezone(UTC), _amb.replace(fold=1).astimezone(UTC)
if _f0 == _f1:
    check(True, 'rev7 #1: SKIPPED the DST checks: the local zone has no fall-back hour at 2026-10-25 02:40 (the machine runs CET/CEST)')
else:
    check(er.to_utc(_amb, late=True) == max(_f0, _f1) == dt.datetime(2026, 10, 25, 1, 40, tzinfo=UTC) and er.to_utc(_amb) == _f0,
          'rev7 #1: to_utc(late=True) of 02:40 on 2026-10-25 = 01:40 UTC (the second 02:40); the default stays fold 0', f'{_f0} {_f1}')
    check(er.wer_txt_facts('Application Error 1000 at 2026-10-25 02:40:00 local')[1] == dt.datetime(2026, 10, 25, 1, 40, tzinfo=UTC),
          'rev7 #1: a WER text date in the repeated hour is placed in the LATER hour (rev6: 00:40 UTC, before a 00:50 UTC write)')
# the RenderedXml query: SystemTime kept, pid filter, the text query as the fallback
_X = ("<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='Application Error'/><EventID>1000</EventID>"
      "<TimeCreated SystemTime='2026-12-08T10:39:54.4865839Z'/></System><EventData><Data Name='AppName'>DCS.exe</Data><Data Name='ProcessId'>0x8190</Data>"
      "</EventData><RenderingInfo Culture='en-US'><Message>Faulting application name: DCS.exe, version: 2.9&#13;&#10;Faulting process id: 0x8190</Message>"
      "</RenderingInfo></Event><Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='Application Hang'/>"
      "<EventID Qualifiers='0'>1002</EventID><TimeCreated SystemTime='2026-12-08T10:40:00.0000000Z'/></System><EventData><Data>DCS.exe</Data>"
      "<Data>86ac</Data></EventData><RenderingInfo Culture='en-US'><Message>The program DCS.exe stopped interacting&#13;&#10; Process ID: 86ac</Message>"
      "</RenderingInfo></Event><Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='.NET Runtime'/>"
      "<EventID>1000</EventID><TimeCreated SystemTime='2026-12-08T10:41:00.0000000Z'/></System><EventData><Data>other app</Data></EventData></Event>")
w = er.wer_filter(_X, 0x8190)
check(len(w) == 1 and ' 1000 at ' in w[0] and '[SystemTime 2026-12-08T10:39:54.4865839Z]' in w[0]
      and er.wer_txt_facts(w[0]) == ('1000', dt.datetime(2026, 12, 8, 10, 39, 54, 486583, tzinfo=UTC)),
      'rev7 #1: RenderedXml -> the 1000 of pid 0x8190 with its SystemTime (UTC, exact), the 1002 of pid 0x86ac and the other app dropped', str(w))
check(len(er.wer_filter(_X)) == 2 and any(' 1002 ' in x for x in er.wer_filter(_X, 0x86ac)), 'rev7 #1: RenderedXml without a pid keeps both DCS.exe events; pid 0x86ac keeps its 1002')
_calls, _env7, _run7 = [], os.environ.get('DCSC_EXIT_SYSTEM'), er.subprocess.run
_P7 = lambda rc, out: type('P', (), {'returncode': rc, 'stdout': out, 'stderr': ''})()
os.environ['DCSC_EXIT_SYSTEM'] = '1'
try:
    er.subprocess.run = lambda args, **k: (_calls.append(args), _P7(0, _X))[1]
    _w1 = er.wer_events(DAY, DAY + dt.timedelta(hours=1), 0x8190)
    _fmt1 = [a for a in _calls[-1] if str(a).startswith('/f:')]
    _txt = 'Event[0]\n  Source: Application Error\n  Date: 2026-12-08T11:39:54.486Z\n  Event ID: 1000\n  Description:\nFaulting application name: DCS.exe\nFaulting process id: 0x8190\n'
    _calls.clear()
    er.subprocess.run = lambda args, **k: (_calls.append(args), _P7(5, '') if '/f:RenderedXml' in args else _P7(0, _txt))[1]
    _w2 = er.wer_events(DAY, DAY + dt.timedelta(hours=1), 0x8190)
    _fmt2 = [a for c in _calls for a in c if str(a).startswith('/f:')]
    er.subprocess.run = lambda args, **k: _P7(5, '')
    try:
        er.wer_events(DAY, DAY + dt.timedelta(hours=1)); _ok7 = False
    except er.WerUnreadable:
        _ok7 = True
finally:
    er.subprocess.run = _run7
    os.environ['DCSC_EXIT_SYSTEM'] = _env7 if _env7 is not None else '0'
check(_fmt1 == ['/f:RenderedXml'] and len(_w1) == 1 and 'SystemTime' in _w1[0], 'rev7 #1: wer_events asks /f:RenderedXml first and keeps the SystemTime', f'{_fmt1} {_w1}')
check(_fmt2 == ['/f:RenderedXml', '/f:text'] and len(_w2) == 1 and _w2[0].endswith(' local'), 'rev7 #1: a failed RenderedXml query falls back to /f:text', f'{_fmt2} {_w2}')
check(_ok7, 'rev7 #1: both queries failing -> WerUnreadable (never "no event")')

# ---- rev8 (exitrule REVIEW 7, 2026-12-09 late night): the before-lever rule simplified to the mission-load case
LOAD = 'DCS exited during the mission load'
check(er.before_note('x').endswith('(exitrule rev8)'), 'rev8: before_note is labelled (exitrule rev8)', er.before_note('x'))
check(not any(hasattr(er, n) for n in ('death_proof', 'alive_after', 'write_taken', 'on_signs', 'start_lines', 'last_alive', 'first_on_write')),
      'rev8: the timing machinery is gone (death_proof, alive_after, write_taken, on_signs, start_lines, last_alive, first_on_write)')
_MID = '2026-12-09T16:07:30+01:00'                                   # a crash file BEFORE any write (the rev6 "proof" case)
for kw, tsv, want_before, why, what in (
        (dict(error=LOAD), None, True, 'DCS died during the mission load', 'mission-load crash, lever off at the start, no live-writes.tsv'),
        (dict(error=LOAD), '', True, 'DCS died during the mission load', 'the same, live-writes.tsv with the header only'),
        (dict(error=LOAD), '2026-12-09T16:06:20+01:00\tx\\live\\ofxr\\ofxr_bridge.ini\t[Bridge] Mode=1\n', True, 'DCS died during the mission load',
         'the same, live-writes.tsv with only an ofxr_bridge.ini line'),
        (dict(error=LOAD), VB_WRITES[0], False, 'may touch the lever', 'mission-load crash + a DcsQvCull.ini line setting the lever OFF (272)'),
        (dict(error=LOAD), '2026-12-09T16:06:20+01:00\tx\\engine\\DcsQvCull.ini\t(whole file from live-apply {"x":1})\n', False, 'may touch the lever',
         'mission-load crash + an unparsed "(whole file from live-apply ...)" line of DcsQvCull.ini'),
        (dict(error=LOAD), '2026-12-09T16:06:20+01:00\tx.ini\t[D3D] BillboardVbSpread=0\n', False, 'may touch the lever',
         'mission-load crash + a [D3D] line in another file name'),
        (dict(error=LOAD), 'garbage line without tabs\n', False, 'may touch the lever', 'mission-load crash + an unreadable live-writes.tsv line'),
        (dict(error=LOAD, flown='[D3D]\nBillboardVbSpread=256\n'), None, False, 'already on at the start',
         'mission-load crash, BillboardPack absent = module default 0 = ON at the start'),
        (dict(error=LOAD, flown=None), None, False, 'not shown off', 'mission-load crash, no engine-ini-flown.ini (start state unknown)'),
        (dict(error=ERR_FLY, crash_at=_MID), None, False, 'not a mission-load crash',
         'a crash AFTER FLY, lever off, no live-writes.tsv, crash file before any write (rev6/rev7: crashed before)'),
        (dict(error=ERR_FLY, crash_at=_MID), VB_WRITES[0], False, 'not a mission-load crash', 'a crash after FLY, only the off write (rev7: never on)'),
        (dict(error='DCS is gone during a wait'), None, False, 'not a mission-load crash', 'the rig\'s "DCS is gone during a wait"'),
        (dict(error=LOAD + '; extra'), None, False, 'not a mission-load crash', 'a run.json error that is not exactly the mission-load throw')):
    d, rg = r5sim(writes=False, **kw)
    if tsv is not None:
        write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + tsv)
    j = r6_before(d, rg)
    check(j['verdict'] == 'kill' and j['before'][0] == want_before and why in j['before'][1],
          f'rev8: {what} -> ' + ('crashed before (NO DATA)' if want_before else 'not before, KILL stands'), str(j['before']))
d, rg = r5sim(error=LOAD)                                            # the r5_sim writes with a mission-load error
check(not r6_before(d, rg)['before'][0], 'rev8: mission-load error but live-writes.tsv writes the lever -> KILL')
d, rg = r5sim(writes=False, error=LOAD); os.remove(os.path.join(d, 'dcs.log'))
j = r6_before(d, rg)
check(j['before'][0] and 'loadMission' not in j['before'][1], 'rev8: no dcs.log + the rig\'s mission-load error -> crashed before (the error decides)', str(j['before']))
d, rg = r5sim(writes=False, error=ERR_FLY); os.remove(os.path.join(d, 'dcs.log'))
check(not r6_before(d, rg)['before'][0], 'rev8: no dcs.log + a crash during the flight -> KILL')
d, rg = r5sim(writes=False, error=LOAD); write(d, 'dcs.log', '2026-12-09 15:06:20.000 INFO    EDCORE (Main): start\n')
j = r6_before(d, rg)
check(j['before'][0] and 'no "loadMission" line' in j['before'][1], 'rev8: the dcs.log mission line is a printed note only', str(j['before']))
# Cheeky lever: CheekyFoveatedDLSS.ini lines count, DcsQvCull.ini lines do not
CK = {'CheekyFoveatedDLSS.DcsTransportWorker': dict(off='0', on='1', ini='cheeky', absent='0')}
for tsv, want_before, what in (('', True, 'no line'), ('2026-12-09T16:06:20+01:00\tx\\DcsQvCull.ini\t[D3D] BillboardPack=272\n', True, 'a DcsQvCull.ini line only'),
                               ('2026-12-09T16:06:20+01:00\tC:\\x\\CheekyFoveatedDLSS.ini\t(whole file)\n', False, 'a CheekyFoveatedDLSS.ini line')):
    d, rg = r5sim(writes=False, error=LOAD)
    write(d, 'cheeky-ini-flown.ini', '[CheekyFoveatedDLSS]\nDcsTransportWorker=0\n')
    write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + tsv)
    check(r6_before(d, rg, off=CK)['before'][0] == want_before, f'rev8 Cheeky: mission-load crash, worker 0 at the start, {what} -> before {want_before}')

# WER provider filter (review 7 item 5): this machine logs 1000 / 1001 / 1002 from ".NET Runtime" and CodexSandboxService
_NS = "xmlns='http://schemas.microsoft.com/win/2004/08/events/event'"
_xev = lambda prov, eid, data, msg='', st="<TimeCreated SystemTime='2026-12-09T15:11:10.0000000Z'/>": (
    f"<Event {_NS}><System><Provider Name='{prov}'/><EventID>{eid}</EventID>{st}</System><EventData>{data}</EventData>"
    + (f"<RenderingInfo Culture='en-US'><Message>{msg}</Message></RenderingInfo>" if msg else '') + '</Event>')
_net = _xev('.NET Runtime', 1000, '<Data>Application: DCS.exe crashed (faulting process DCS.exe)</Data>', 'Application: DCS.exe&#13;&#10;Faulting process id: 0xb6c')
_cdx = _xev('CodexSandboxService.OpenAI.Codex', 1002, '<Data>DCS.exe</Data><Data>1</Data><Data>b6c</Data>', 'The program DCS.exe version 1 stopped')
_cdx1 = _xev('CodexSandboxService.OpenAI.Codex', 1001, '<Data>P1: DCS.exe</Data>', 'P1: DCS.exe')
_oth = _xev('Application Error', 1000, "<Data Name='AppName'>explorer.exe</Data><Data Name='ModulePath'>D:\\DCS World\\bin\\DCS.exe</Data><Data Name='ProcessId'>0xb6c</Data>",
            'Faulting application name: explorer.exe, version: 1&#13;&#10;Faulting module path: D:\\DCS World\\bin\\DCS.exe&#13;&#10;Faulting process id: 0xb6c')
_dcs = _xev('Application Error', 1000, "<Data Name='AppName'>DCS.exe</Data><Data Name='ProcessId'>0xb6c</Data>",
            'Faulting application name: DCS.exe, version: 2.9&#13;&#10;Faulting process id: 0xb6c')
for x, n, what in ((_net, 0, '.NET Runtime 1000 naming DCS.exe'), (_cdx, 0, 'CodexSandboxService 1002 naming DCS.exe'),
                   (_cdx1, 0, 'CodexSandboxService 1001 "P1: DCS.exe"'), (_oth, 0, 'Application Error 1000 of explorer.exe with DCS.exe only in a module path'),
                   (_net + _cdx + _oth + _dcs, 1, 'all four together: only the Application Error 1000 of DCS.exe')):
    check(len(er.wer_filter(x)) == n and len(er.wer_filter(x, 0xb6c)) == n, f'rev8 WER provider (XML): {what} -> {n} event(s)', str(er.wer_filter(x)))
_tx = lambda i, src, eid, desc: f'Event[{i}]\n  Log Name: Application\n  Source: {src}\n  Date: 2026-12-09T16:11:10.0000000Z\n  Event ID: {eid}\n  Description:\n{desc}\n'
_T_NET = _tx(0, '.NET Runtime', 1000, 'Application: DCS.exe\nFaulting application name: DCS.exe, version 1\nFaulting process id: 0xb6c')
_T_CDX = _tx(1, 'CodexSandboxService.OpenAI.Codex', 1002, 'The program DCS.exe version 1 stopped interacting\n Process ID: b6c')
_T_OTH = _tx(2, 'Application Error', 1000, 'Faulting application name: explorer.exe, version: 1\nFaulting module path: D:\\DCS World\\bin\\DCS.exe\nFaulting process id: 0xb6c')
_T_DCS = _tx(3, 'Application Error', 1000, 'Faulting application name: DCS.exe, version: 2.9\nFaulting process id: 0xb6c')
_T_WER = _tx(4, 'Windows Error Reporting', 1001, 'Fault bucket 1, type 4\nEvent Name: APPCRASH\nP1: DCS.exe\nP2: 2.9')
check(er.wer_filter(_T_NET + _T_CDX + _T_OTH) == [], 'rev8 WER provider (text): .NET Runtime 1000, Codex 1002, explorer.exe 1000 -> none',
      str(er.wer_filter(_T_NET + _T_CDX + _T_OTH)))
_w8 = er.wer_filter(_T_NET + _T_CDX + _T_OTH + _T_DCS + _T_WER, 0xb6c)
check(len(_w8) == 2 and _w8[0].startswith('Application Error 1000') and _w8[1].startswith('Windows Error Reporting 1001'),
      'rev8 WER provider (text): the DCS.exe Application Error 1000 of the pid and its WER 1001 kept', str(_w8))
# the XPath asks for each id from its provider; the window end is the later instant of an ambiguous wall time
_q8, _env8, _run8 = [], os.environ.get('DCSC_EXIT_SYSTEM'), er.subprocess.run
os.environ['DCSC_EXIT_SYSTEM'] = '1'
try:
    er.subprocess.run = lambda args, **k: (_q8.append(next(a for a in args if str(a).startswith('/q:'))), type('P', (), {'returncode': 0, 'stdout': '', 'stderr': ''})())[1]
    er.wer_events(dt.datetime(2026, 12, 9, 16, 0), dt.datetime(2026, 12, 9, 17, 0))
    _amb8 = dt.datetime(2026, 10, 25, 2, 40)
    er.wer_events(dt.datetime(2026, 10, 25, 1, 0), _amb8)
finally:
    er.subprocess.run = _run8
    os.environ['DCSC_EXIT_SYSTEM'] = _env8 if _env8 is not None else '0'
check(all(f"(Provider[@Name='{p}'] and EventID={i})" in _q8[0] for i, p in ((1000, 'Application Error'), (1001, 'Windows Error Reporting'), (1002, 'Application Hang'))),
      'rev8 WER: the XPath restricts 1000 / 1001 / 1002 to their providers', _q8[0] if _q8 else '')
_late = max(_amb8.replace(fold=0).astimezone(UTC), _amb8.replace(fold=1).astimezone(UTC)).strftime('%Y-%m-%dT%H:%M:%S')
check(len(_q8) == 2 and f"@SystemTime<='{_late}.000Z'" in _q8[1], 'rev8 WER: the window end t1 is to_utc(late=True) (the later 02:40 in the DST fall-back hour)', _q8[-1] if _q8 else '')
# missing SystemTime: the event is kept with its id; the 1002 pid from the 3rd unnamed Data
_nost = _xev('Application Error', 1000, "<Data Name='AppName'>DCS.exe</Data><Data Name='ProcessId'>0xb6c</Data>", st='')
_w8 = er.wer_filter(_nost, 0xb6c)
check(len(_w8) == 1 and ' 1000 at ? ' in _w8[0] and er.wer_txt_facts(_w8[0]) == ('1000', None) and er.wer_hard(_w8) == _w8,
      'rev8: an XML 1000 without SystemTime is kept with its id (wer_txt_facts, wer_hard still see the 1000)', str(_w8))
_hang = _xev('Application Hang', 1002, '<Data>DCS.exe</Data><Data>2.9.32</Data><Data>b6c</Data><Data>01db</Data><Data>4294967295</Data><Data>D:\\DCS\\bin\\DCS.exe</Data>')
check(len(er.wer_filter(_hang, 0xb6c)) == 1 and er.wer_filter(_hang, 0x1234) == [],
      'rev8: a 1002 with unnamed EventData and no message: pid from its 3rd value (0xb6c kept, 0x1234 dropped)', str(er.wer_filter(_hang, 0x1234)))


# ---- rev9 (review of exitrule rev8): text fallback unreadable / unreadable application kept; unnamed 1000 positions
def _raises(f):
    try:
        f(); return False
    except er.WerUnreadable:
        return True


check(_raises(lambda: er.wer_filter('wevtutil: something went sideways\nno events here\n')) and er.wer_filter('') == [] and er.wer_filter('  \n') == [],
      'rev9 #2: text output with content but no parsable event -> WerUnreadable; empty output -> no event')
check(_raises(lambda: er.wer_filter('Event[0]\n  Source: Application Error\n  Date: 2026-12-09T16:11:10Z\n  Description:\nx\n')),
      'rev9 #2: an "Event[n]" block without an Event ID line is not a parsed event -> WerUnreadable')
_T_UNR = _tx(5, 'Application Error', 1000, 'The description for Event ID 1000 from source Application Error cannot be found.\n')
_T_UNH = _tx(6, 'Application Hang', 1002, 'The description for Event ID 1002 cannot be found.\n')
_T_UNN = _tx(7, '.NET Runtime', 1000, 'The description cannot be found.\n')
_w9 = er.wer_filter(_T_UNR + _T_UNH + _T_UNN + _T_OTH)
check(len(_w9) == 2 and all('[application field not readable]' in x for x in _w9) and _w9[0].startswith('Application Error [application field not readable] 1000 at')
      and er.wer_txt_facts(_w9[0])[0] == '1000' and er.wer_txt_facts(_w9[0])[1] is not None and er.wer_hard(_w9) == [_w9[0]],
      'rev9 #2: text 1000 / 1002 of their own provider with no readable application field kept (1000 hard); .NET Runtime and explorer.exe dropped', str(_w9))
check(len(er.wer_filter(_T_UNR, 0xb6c)) == 1, 'rev9 #2: the unreadable 1000 has no readable pid either: kept with a pid given', str(er.wer_filter(_T_UNR, 0xb6c)))
_u1000 = lambda app, path: _xev('Application Error', 1000, ''.join(f'<Data>{v}</Data>' for v in
                                (app, '2.9', '0', 'ntdll.dll', '10', '0', 'c0000005', '0x1', 'b6c', '01db', path, 'ntdll.dll', 'id')))
check(len(er.wer_filter(_u1000('DCS.exe', 'x'))) == 1 and len(er.wer_filter(_u1000('x', 'D:\\DCS World\\bin\\DCS.exe'))) == 1
      and er.wer_filter(_u1000('explorer.exe', 'C:\\Windows\\explorer.exe')) == [],
      'rev9 #3: XML 1000 with unnamed EventData: AppName (0) or AppPath (10) DCS.exe kept; explorer.exe dropped')
_calls9 = []
_env9, _run9 = os.environ.get('DCSC_EXIT_SYSTEM'), er.subprocess.run
os.environ['DCSC_EXIT_SYSTEM'] = '1'
try:
    er.subprocess.run = lambda args, **k: (_calls9.append(args), _P7(5, '') if '/f:RenderedXml' in args else _P7(0, 'garbled output without events\n'))[1]
    _r9 = _raises(lambda: er.wer_events(DAY, DAY + dt.timedelta(hours=1)))
finally:
    er.subprocess.run = _run9
    os.environ['DCSC_EXIT_SYSTEM'] = _env9 if _env9 is not None else '0'
check(_r9 and len(_calls9) == 2, 'rev9 #2: XML query failed + text output without a parsable event -> wer_events raises WerUnreadable (was "no event")')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
