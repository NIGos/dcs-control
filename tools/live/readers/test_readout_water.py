"""Synthetic test of readout_water.py's verdicts (no flight needed): a fake water start in the real line formats (engine perf /
small exact2 / "water frustum:" / "water merge:" / "logic wait:" lines, marks "exact" / "aa k" / "block k off|on" / "img a1|b|a2",
foreground.tsv, dcs.log, PNG shots of the image triple). Fabrication helpers as test_readout_lrp.py (copied, not imported).
  py -3 -I test_readout_water.py"""
import contextlib, datetime as dt, io, json, os, random, struct, sys, tempfile, zlib

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exit1: no machine-wide CrashDumps / WER reads in the synthetic tests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_water as rw  # noqa: E402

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
    with open(p, 'wb' if isinstance(data, bytes) else 'w', **({} if isinstance(data, bytes) else {'encoding': 'utf-8'})) as fh:
        fh.write(data)
    return p


def png(w, h, f):
    """An RGB PNG (filter 0) with pixel (x, y) -> grey f(x, y)."""
    raw = b''.join(b'\x00' + bytes(v for x in range(w) for v in (f(x, y),) * 3) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')


PAT = ['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
BS = 45


def schedule(n=16):
    out = [('exact', T0, 3), ('aa 1', T0 + 30, 0), ('aa 2', T0 + 30 + BS, 0)]
    t = T0 + 30 + 2 * BS
    for k in range(1, n + 1):
        w = PAT[(k - 1) % 8]; out.append((f'block {k} {w}', t, 1 if w == 'on' else 0)); t += BS
    for n_, v in (('a1', 0), ('b', 1), ('a2', 0)):
        out.append((f'img {n_}', t, v)); t += 12
    out.append(('end', t, 0))
    return out


def build(rig, ft=(20.0, 19.4), sd=0.08, seed=5, n=16, inside=True, outside_obs=0, hook=0xcb6e0, notinst=False, a_merge_block=None,
          dead_b_block=None, aa_shift=0.0, img_b_delta=0, crash=False, exit_ok=True, instrument=True, mission='fgday_afgh_f14bu_cold.miz',
          jitter=0.0, aa_rt_shift=0.0, verdict='verdict=gpu', busy=60, close='DCS closed normally'):
    rng = random.Random(seed)
    d = os.path.join(rig, f'water_water_{ST}_off'); os.makedirs(d, exist_ok=True)
    write(d, 'run.json', json.dumps({'run': os.path.basename(d), 'started': iso(T0 - 100)}))
    sch = schedule(n)
    write(d, 'marks.tsv', 'time\tqpc\tlabel\n' + ''.join(f'{iso(t)}\t{int(t * 1e7)}\t{lab}\n' for lab, t, _ in sch))
    ev = []
    if notinst:
        ev.append((T0 - 50, 'water merge: not installed: Visualizer.dll PE stamp 0x1, not DCS 2.9.32.30490\'s; DCS\'s terrain samples run as usual'))
    else:
        ev.append((T0 - 50, f'water merge: hook in at Visualizer+0x{hook:x} (patched; DCS 2.9.32.30490 checked byte for byte)'))
    f = 0
    for i, (lab, t, v) in enumerate(sch):
        if lab == 'end':
            break
        end = sch[i + 1][1]
        if lab.startswith('aa'):
            ftv, shift = ft[0], (aa_shift if lab == 'aa 2' else 0.0)
        elif lab.startswith('block'):
            ftv, shift = (ft[1] if v == 1 else ft[0]), 0.0
        else:
            ftv, shift = ft[0], 0.0
        off_f = rng.gauss(0, sd)
        tt = t + 2
        while tt <= end - 0.5:
            fr = ftv + shift + off_f
            ev.append((tt, f'perf: fps={1000.0 / fr:.2f} ft p50/p95=20.0/{fr - 4:.1f} ms render-thread busy={busy}% gpu util=88% (dcs 88%) {verdict} governor=0 views=4 pairs=2'))
            ev.append((tt + 0.01, f'logic wait: frames=90 waited=10 (11%) ms mean/p50/p95/max=0.1/0/0.5/1.0 dcs calls=90 waits=10 total_ms=9.0 per_frame_ms={0.1 + 0.01 * v:.3f} mean_all_ms=0.9'))
            ev.append((tt, f'small exact2: 2.0 s frames=100 rt_us/f={(19.0 - 0.3 * (v == 1) + (aa_rt_shift if lab == 'aa 2' else 0.0)) * 1000.0:.1f}'))
            # window line: merged in mode 1, decided only in mode 3
            bn = int(lab.split()[1]) if lab.startswith('block') else 0
            merged = 0
            if v == 1 and not (dead_b_block and bn == dead_b_block):
                merged = 640
            if a_merge_block and bn == a_merge_block and v == 0:
                merged = 10
            mok = 640 if v in (1, 3) else 0
            outs = outside_obs if v == 3 else 0
            ev.append((tt + 0.02, f'water merge: mode={v} qpc=1..2 sec=2.0 parses=180 water=1920 dcs_merged=640 engaged={mok + outs} merge_ok={mok} merged={merged} '
                                  f'samples_saved={merged // 2} per_parse={merged / 2 / 180:.2f} kept: no_main=0 differ=0 outside={outs} decode=0 not_dry=0 no_view=0 fault=0 '
                                  f'clr_deg_min=0.004321 merged_drawn=0/0/0/0'))
            if instrument:
                for vv in range(4):
                    f += 1
                    j = jitter * rng.uniform(-1, 1)
                    ins = 1 if inside or vv != 2 else 0
                    ev.append((tt + 0.03, f'water frustum: f={f} qpc=3 v={vv} main=0 water=5 sh=0x1e share=1 inside={ins} clr_deg={0.004 if ins else -0.002:.6f} clr_m=1.2345 '
                                          f'side_deg={0.006 + j:.6f},{0.006 - j:.6f},0.005000,0.005000 near_eq=1 far=280000.0/50000.0 lod=1/1 lodflag=0/0'))
            tt += 2
    write(d, 'DcsQvCull.log', ''.join(f'{ts(s)} {txt}\n' for s, txt in sorted(ev, key=lambda x: x[0])))
    last = sch[-1][1] + 120
    write(d, 'foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n'
          + ''.join(f'{iso(t)}\tDCS\tx\tTrue\tDCS\tFalse\n' for t in range(T0 - 60, last, 2)))
    log = f'2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
    log += '2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n' if exit_ok else '2026-12-08 14:00:00.000 INFO    EDCORE (Main): running\n'
    write(d, 'dcs.log', log)
    if close:       # rev2: the rig's close note (exitrule rev1 needs "DCS closed normally" for a clean exit); None = no note
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{(DAY + dt.timedelta(seconds=sch[-1][1] + 27)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {close}', file=fh)
    if crash:
        write(d, 'dcs.20261208-133000.crash', 'crash\n')
    base = lambda x, y: (x * 7 + y * 3) % 200 + 20  # noqa: E731
    write(d, 'water_img_a1.png', png(96, 64, base))
    write(d, 'water_img_a2.png', png(96, 64, base))
    write(d, 'water_img_b.png', png(96, 64, lambda x, y: min(255, base(x, y) + (img_b_delta if x < 48 else 0))))
    return d


def run(builder):
    tmp = tempfile.mkdtemp(prefix='rwat_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    logs = os.path.join(tmp, 'no-dcs-logs'); os.makedirs(logs)
    if builder:
        builder(rig)
    out = os.path.join(tmp, 'readout-water.md')
    with contextlib.redirect_stdout(io.StringIO()):
        rw.main(['--run', tmp, '--out', out, '--plan', os.path.join(tmp, 'none.json'), '--dcs-logs', logs])
    md = open(out, encoding='utf-8').read()
    v = {}
    for l in md.splitlines():
        if l.startswith('| ') and '**' in l:
            q = [x.strip() for x in l.strip('|').split('|')]
            v[q[0]] = q[2].strip('*')
    return v, md


def want(builder, verdict, what, item='water', extra=None):
    v, md = run(builder)
    ok = v.get(item, '').startswith(verdict) and (extra is None or extra in md)
    check(ok, f'{what}: {item} -> {verdict} (got {v.get(item)})', md)
    return v, md


v, md = want(lambda r: build(r), 'GO', 'exact, engaged, gain 0.6 ms, image identical', extra='IMAGE: IDENTICAL')
check(v.get('water-exact') == 'EXACT' and 'protection-path changes 0' in md and 'samples saved per parse in B' in md and 'logic wait per frame' in md,
      'GO: exactness EXACT, protection 0, saved samples and logic wait reported', md)
want(lambda r: build(r, inside=False), 'NO-GO', 'an instrument line with the water frustum outside: NOT EXACT', extra='mode 1 cannot be exact')
want(lambda r: build(r, outside_obs=3), 'NO-GO', 'outside in the observe segment: NOT EXACT')
want(lambda r: build(r, instrument=False), 'INVALID', 'no instrument lines: INVALID, never NO-GO', extra='the instrument did not run')
want(lambda r: build(r, notinst=True), 'INVALID', 'hook not installed', extra='not installed')
want(lambda r: build(r, hook=0x199f00), 'INVALID', 'a hook RVA inside an excluded range', extra='not the reviewed one')
want(lambda r: build(r, a_merge_block=4), 'INVALID', 'merged inside an A block', extra='block 4 off')
want(lambda r: build(r, dead_b_block=5), 'INVALID', 'nothing merged in a B block', extra='block 5 on: nothing merged')
want(lambda r: build(r, aa_shift=0.9), 'INVALID', 'A/A drift')
want(lambda r: build(r, crash=True), 'KILL', 'crash file')
# exit1 (2026-12-09, rule changed after seeing data): an open dcs.log without evidence and without controls is reported only
want(lambda r: build(r, exit_ok=False), 'GO', 'dcs.log not closed, no evidence, no controls: reported only', extra='dcs.log not closed (baseline')
# rev2 (2026-12-09 evening): exitrule 'unresolved' (no "closed normally" note) caps a GO at NOT RESOLVED; other verdicts stay
want(lambda r: build(r, close=None), 'NOT RESOLVED', 'rev2: GO timing and image, no rig close note (exit unresolved)', extra='exit not proven clean (no rig close note')
want(lambda r: build(r, close='DCS closed in the cleanup'), 'NOT RESOLVED', 'rev2: a cleanup close (exit unresolved)', extra='the timing and image clear GO')
want(lambda r: build(r, close=None, exit_ok=False), 'NOT RESOLVED', 'rev2: open dcs.log and no close note (unresolved, not report)', extra='exit not proven clean')
want(lambda r: build(r, close=None, ft=(20.0, 20.6)), 'NO-GO', 'rev2: slower with the exit unresolved stays NO-GO')
want(lambda r: build(r, close=None, inside=False), 'NO-GO', 'rev2: NOT EXACT with the exit unresolved stays NO-GO')
want(lambda r: build(r, close='DCS did not close in 90 s: killed'), 'KILL', 'rev2 control: the rig killed DCS -> evidence, KILL')
v, md = want(lambda r: build(r), 'GO', 'rev2 control: "DCS closed normally" -> GO')
check('exit not proven clean' not in md, 'rev2 control: a clean exit prints no "not proven clean" note', md)
want(lambda r: build(r, img_b_delta=40), 'NO-GO', 'the merged picture differs (half the image +40 luma)', extra='IMAGE: DIFFERS')
want(lambda r: build(r, ft=(20.0, 20.6)), 'NO-GO', 'slower by 0.6 ms: two-sided interval above 0')
want(lambda r: build(r, ft=(20.0, 20.0), sd=0.3), 'NOT RESOLVED', 'no difference: the bound not below 0')
want(lambda r: build(r, n=8), 'NO DATA', 'only 8 blocks (4 pairs)')
want(None, 'NO DATA', 'no arm folder')
want(lambda r: build(r, mission='census_germany_low.miz'), 'NO DATA', 'wrong mission flown')
v, md = run(lambda r: build(r, jitter=0.001))
check(v.get('water', '').startswith('GO') and 'jitter' in md, 'a shift varying frame to frame is reported as jitter', md)
check(rw.GO_UP == 0.0 and rw.NOGO_LO2 == 0.0 and rw.MIN_PAIRS == 6 and rw.MERGE_RVA == 0xcb6e0, 'thresholds as written before the flight')

# ---- r9c: --early (the rig watchdog's in-flight check)
import tempfile as _tf  # noqa: E402
import early_testlib as et  # noqa: E402


def early_water(what, want_code, contains, fly=True, **kw):
    tmp = _tf.mkdtemp(prefix='wate_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    d = build(rig, **kw)
    e = et.snap(d, DAY + dt.timedelta(seconds=T0 + 30 + 2 * BS + 4 * BS + 30), fly=fly)    # exact + A/A + the first ABBA
    code, out = et.early_run(rw.main, e, 'water')
    check(code == want_code and contains in out, f'early water: {what} -> exit {want_code} (got {code}: {out[:300]})')


early_water('EXACT, reviewed hook, merged in B only', 0, 'merged in every B')
early_water('hook not installed', 3, 'exactness INVALID', notinst=True)
early_water('no instrument lines', 3, 'exactness INVALID', instrument=False)
early_water('a B block merged nothing', 3, 'block 2 on: nothing merged', dead_b_block=2)
early_water('hook at another RVA', 3, 'protection', hook=0xcb6f0)
early_water('NOT EXACT is the answer, not an abort', 0, 'exactness NOT EXACT', inside=False)


# ---- audit1 (2026-12-09, AUDIT F5): merged counted over [start, rb.state_end] (the next key is written before its mark)
_D = dt.datetime(2026, 12, 9)
_arm = _tf.mkdtemp(prefix='rwa1_')
def _ws(t, merged):
    return dict(t=_D + dt.timedelta(seconds=t), merged=merged, saved=0, parses=0, outside=0)
_s, _e, _m = _D + dt.timedelta(seconds=100), _D + dt.timedelta(seconds=140), _D + dt.timedelta(seconds=94)
_wr = [_D + dt.timedelta(seconds=139.71)]
x = rw.block_stats(_arm, [], [], [_ws(110, 0), _ws(130, 0), _ws(139.95, 50)], _s, _e, _m, _wr)
p, _ = rw.engagement(dict(blocks=[('off', x)]))
check(not p and x['merged'] == 0, 'audit1 water: A block, merges logged 50 ms before the next mark (after the next key write) -> OK', str(p))
x = rw.block_stats(_arm, [], [], [_ws(110, 0), _ws(125, 50), _ws(139.95, 50)], _s, _e, _m, _wr)
p, _ = rw.engagement(dict(blocks=[('off', x)]))
check(any('did not switch off' in q for q in p), 'audit1 water: A block with merges inside the window -> problem (INVALID)', str(p))


# ---- aa1 (2026-12-09): A/A validity on the frame interval only
early_water('aa1: rt A/A drift -0.49, frame interval inside', 0, 'secondary noisy, not judged', aa_rt_shift=-0.49)
early_water('aa1: frame interval A/A drift 0.9', 3, 'A/A frame interval differs', aa_shift=0.9)

# ---- cap1 (2026-12-09): the frame interval endpoint needs an uncapped start (FG off); a capped A/A is INVALID / ABORT
CAPPED = 'verdict=capped 30.0 fps = 90/3 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)'
want(lambda r: build(r, verdict=CAPPED), 'INVALID', 'cap1: A/A capped at 90/3 -> INVALID', extra='capped: frame interval cannot move')
want(lambda r: build(r, verdict='verdict=capped 45.0 fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)', busy=97), 'GO', 'cap1: "capped" with the render thread 97 % busy is CPU-bound, judged')
early_water('cap1: A/A capped -> ABORT', 3, 'capped: frame interval cannot move', verdict=CAPPED)
early_water('cap1: uncapped -> the cap check is reported', 0, 'cap check: 0 %')
s = open(os.path.join(HERE, 'water', 'water.json'), encoding='utf-8-sig').read()
check('"frameGen": "Off"' in s and '"neuralRendering": true' in s, 'cap1: gen-water.ps1 flies FG off with DLSS 5 on (uncapped)')

# ---- rev4 (review 3, 2026-12-09 night): crash / not-running rig errors pass to the exit verdict; mission override skipped on KILL
CRASH_PATH = 'D:\\DCS-logs\\dcs.20261209-153012.crash'
ERR_CRASH = f'DCS crashed during the flight ({CRASH_PATH})'


def set_rj(d, **kv):
    p = os.path.join(d, 'run.json'); j = json.load(open(p, encoding='utf-8')); j.update(kv); write(d, 'run.json', json.dumps(j))
    return d


want(lambda r: set_rj(build(r, crash=True), error=ERR_CRASH, crash=CRASH_PATH), 'KILL', 'rev4 #1: crash error + crash file, full flight -> KILL (was NO DATA (aborted))',
     extra='read through to its exit')
v, md = want(lambda r: set_rj(build(r, instrument=False), error=ERR_CRASH, crash=CRASH_PATH), 'KILL',
             'rev4 #1: crash error, the read-out stopped before the exit (exactness INVALID) -> KILL, the exit read in main', extra='the read-out alone said INVALID')


def w_load(r, flown='[Water]\nMergeWaterSample=0\n'):
    d = set_rj(build(r, crash=True), error='DCS exited during the mission load')
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n')
    if flown is not None:
        write(d, 'engine-ini-flown.ini', flown)     # the rig copies it before the DCS start
    return d


v, md = want(w_load, 'NO DATA (crashed before the lever was switched)', 'rev5 #3: "DCS exited during the mission load", no loadMission line, crash file, '
             'MergeWaterSample 0 at the start, no on-write -> NO DATA "crashed before the lever was switched" (rev4: KILL)',
             extra='not applied: crashed before the lever was switched')
check('DCS died during the mission load' in md and 'Water.MergeWaterSample=0 in engine-ini-flown.ini' in md and 'read through to its exit' in md,
      'rev5 #3: the before-lever evidence and the rig error are printed', md)
want(lambda r: w_load(r, '[Water]\n'), 'NO DATA (crashed before the lever was switched)', 'rev5 #3: key absent from the flown ini = module default 0 (off) -> NO DATA (crashed before)',
     extra='absent from engine-ini-flown.ini = module default 0')
want(lambda r: w_load(r, '[Water]\nMergeWaterSample=1\n'), 'KILL', 'rev5 #3: the same mission-load crash with MergeWaterSample 1 at the start -> KILL',
     extra='already on at the start')
want(lambda r: w_load(r, None), 'KILL', 'rev5 #3: the same without engine-ini-flown.ini (start state unknown) -> KILL kept', extra='not shown off')


def w_writes(r):
    d = set_rj(build(r, crash=True), error=ERR_CRASH, crash=CRASH_PATH)
    write(d, 'engine-ini-flown.ini', '[Water]\nMergeWaterSample=0\n')
    t = dt.datetime(2026, 12, 8, 12, 0)
    write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + f'{t.isoformat()}\tx.ini\t[Water] MergeWaterSample=1\n')
    return d


want(w_writes, 'KILL', 'rev5 #3 control / rev8: a crash during the flight (MergeWaterSample on-write before it) -> KILL, reason "not a mission-load crash"',
     extra='not before the lever: not a mission-load crash')
# rev6 #7: the read-out stopped before the exit and the crash came before the lever: the exit evidence is printed too
def w_load_x(r):
    """w_load with the read-out stopped before the exit (exactness INVALID): main reads the exit itself."""
    d = set_rj(build(r, crash=True, instrument=False), error='DCS exited during the mission load')
    write(d, 'dcs.log', '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n')
    write(d, 'engine-ini-flown.ini', '[Water]\nMergeWaterSample=0\n')
    return d


v, md = want(w_load_x, 'NO DATA (crashed before the lever was switched)',
             'rev6 #7: read-out stopped before the exit + mission-load crash, lever off at the start -> NO DATA (crashed before)', extra='exit evidence: crash file(s)')
check('before-lever check (exitrule rev8 rule)' in md and 'exit: dcs.log' in md, 'rev6 #7: the judge notes (exit facts, evidence, before-lever check) are printed with exit_before (rev5: dropped)', md)
# ---- rev5 #4: a read-out exception still collects the arm
_rit = rw.read_item


def _raise(c):
    raise KeyError('x')


rw.read_item = _raise
try:
    want(lambda r: set_rj(build(r, crash=True), error=ERR_CRASH, crash=CRASH_PATH), 'KILL', 'rev5 #4: read_item raises, crash error + crash file -> the arm is collected, KILL (was ERROR, no arm)',
         extra="KeyError: 'x'")
    want(lambda r: set_rj(build(r), error='VRAM gate: 900 MB free'), 'NO DATA (VRAM)', 'rev5 #4: read_item raises, VRAM gate -> NO DATA (VRAM) (was ERROR)', extra='aborted by the rig: VRAM gate')
finally:
    rw.read_item = _rit
want(lambda r: build(r, crash=True, mission='other.miz'), 'KILL', 'rev4 #1: another mission + crash file -> KILL, mission note printed (was NO DATA)',
     extra='not applied: the exit verdict is a KILL')
want(lambda r: build(r, mission='other.miz'), 'NO DATA', 'rev4 #1 control: another mission, clean exit -> NO DATA')
want(lambda r: set_rj(build(r, crash=True), error='VRAM gate: 900 MB free; ' + ERR_CRASH), 'NO DATA (VRAM)', 'rev4 #1 control: VRAM gate + crash -> NO DATA (VRAM)')
want(lambda r: set_rj(build(r, close='DCS was not running at stop'), error='DCS not running at stop (the flight did not end with DCS running)',
                      stopError='not running at stop'), 'NO DATA (aborted)', 'rev4 #1 control: not running at stop, no evidence -> NO DATA (aborted)')

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
