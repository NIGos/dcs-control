"""Synthetic test of readout_block5.py's verdicts (no flight needed): fake in-start ABBA arms in the real line formats (engine
perf / small exact2 / d3d submit lines, marks "aa k" / "block k off|on", foreground.tsv, tap captures, dcs.log). Pass / fail /
invalid of every item (submit, k2trees, cum_*, g13b, mtlock) and of the generic rules (A/A drift, dirty pairs, DCS not in front,
drop skew, bound, images, exit). Helpers copied from test_readout_block4.py.
  py -3 -I test_readout_block5.py"""
import datetime as dt, json, os, random, struct, subprocess, sys, tempfile, zlib

os.environ['DCSC_EXIT_SYSTEM'] = '0'      # exit1: no machine-wide CrashDumps / WER reads in the synthetic tests

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block5 as r5  # noqa: E402
import readout_block4 as r4  # noqa: E402

# cumv2 (2026-12-10): plan5.json now holds the cum v2 set (bpack, prefilter, worker). The tests written before v2 keep their
# meaning on PLAN_V1 (plan5.json with the cum items' keys = the set before v2, r5.CUM_LEGACY_KEYS: run()'s default); the v2 tests
# and the in-flight (--early) cases read the real plan5.json (PLAN_V2, the plan that flies).
PLAN_V2 = os.path.join(HERE, 'plan5.json')
_P1 = json.load(open(PLAN_V2, encoding='utf-8-sig'))
for _it in _P1['blocks']['block5']['items']:
    if _it['name'] in ('cum_ramp', 'cum_move'):
        _it['keys'] = list(r5.CUM_LEGACY_KEYS)
PLAN_V1 = os.path.join(tempfile.mkdtemp(prefix='rb5_p1_'), 'plan5.json')
with open(PLAN_V1, 'w', encoding='utf-8') as _fh:
    json.dump(_P1, _fh)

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


def cheeky(d, events):
    write(d, os.path.join('cheeky', 'CheekyFoveatedDLSS-Standalone.log'), ''.join(f'{ts(s)} [T1] {txt}\n' for s, txt in sorted(events, key=lambda x: x[0])))


def ini(d, **kv):
    write(d, 'cheeky-ini-flown.ini', '[Settings]\n' + ''.join(f'{k}={v}\n' for k, v in kv.items()))


def dcslog(d, mission, maxfps=None, mission_line=True):
    write(d, 'dcs.log', (f'2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n' if mission_line else '2026-12-08 13:00:00.000 INFO    EDCORE (Main): start\n')
          + (f"2026-12-08 13:00:01.000 INFO    EDCORE (Main): \t['maxFPS'] = {maxfps};\n" if maxfps else ''))


def perf(s, fps=50.0, p95=25.0, views=2):
    return (s, f'perf: fps={fps:.1f} ft p50/p95=20.0/{p95:.1f} ms views={views} render-thread busy=60% gpu util=90% (dcs 88%) governor=0')


def vram_line(s, mb):
    return (s, f' vram: DCS uses {mb} of 15000 MB local budget (60%), non-local 400 MB')


def steps_user(rig, arm, secs):
    with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
        for u in secs:   # the user's input at u; the runner's note 5 s later
            fh.write(f'{(DAY + dt.timedelta(seconds=u + 5)):%Y-%m-%d %H:%M:%S} {os.path.basename(arm)} note: the user was active 5 s ago (the arm goes on)\n')


# ------------------------------------------------------------------------------------------------ images
def pattern(rng, w=64, h=64, black=None, add=0, noise=1.0, shift=0):
    b = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            xs = x + shift
            v = 40 + (xs * 2 + y) % 160 + (60 if 20 <= xs < 40 and 20 <= y < 40 else 0) + add + rng.gauss(0, noise)
            if black and black[0] <= x < black[1] and black[2] <= y < black[3]:
                v = 0
            v = max(0, min(255, int(v)))
            i = (y * w + x) * 4; b[i] = b[i + 1] = b[i + 2] = v; b[i + 3] = 255
    return bytes(b)


def capture(d, tag, k, frames, w=64, h=64, n=1):
    """A rig capture of len(frames) submissions (left and right eye the same file)."""
    f = os.path.join('tap', f'cap{n:02d}_{tag}_{k}')
    lines = [json.dumps({'header': 1})]
    for i, rgba in enumerate(frames):
        write(d, os.path.join(f, f's{i}.raw'), rgba)
        lines.append(json.dumps({'layers': [{'type': 'projection', 'views': [{'file': f's{i}.raw', 'w': w, 'h': h}, {'file': f's{i}.raw', 'w': w, 'h': h}]}]}))
    write(d, os.path.join(f, 'capture.jsonl'), '\n'.join(lines) + '\n')


def png(rgba, w=64, h=64):
    raw = b''.join(b'\x01' + bytes((rgba[(y * w + x) * 4 + c] - (rgba[(y * w + x - 1) * 4 + c] if x else 0)) & 255
                                   for x in range(w) for c in range(4)) for y in range(h))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')


def imgs(seed, drift=0, **kw):
    """{k: [frame 0, frame 1]}: frame 1 = the same scene, new noise; image k shifted by drift * k px (a moving scene)."""
    rng = random.Random(seed)
    return {k: [pattern(rng, shift=drift * k, **kw), pattern(rng, shift=drift * k, **kw)] for k in (1, 2, 3)}


# ------------------------------------------------------------------------------------------------ fixtures
# rev11: Cheeky's transport-worker lines verbatim from the a1v start (runs\20261209-1528\rig\a1live_a1v_1209-1530_off\cheeky)
CK_ENGAGED_L = ('DCS transport worker engaged: focus DLSS (transport parameters, NGX SR/DLSS 5 evaluation, ExecuteCommandLists) runs on '
                'thread 38768; the render thread keeps the D3D11 fence signal, wait and composite')
CK_NOTUSED_L = 'DCS transport worker not used: key off; DLSS evaluation on the render thread'


def ck_eval(n, frames):
    return (f'DCS transport worker: {n} focus evaluations off the render thread in 1.00 s (inline 0, first frames of new features or '
            f'textures inline 0, render thread waited for the worker 0 times, 0 us in all, longest 0 us; since start: failures 0, frames {frames})')


# rev12 (review 11): the worker's failure lines in Cheeky's own formats (native/cheeky/source/src/dcs_transport_worker.inc dcs_worker_latch /
# dcs_worker_log_deferred_done, dcs_transport_worker.hpp dcs_worker_route_name latched_off) and Cheeky's DLSS 5 latch
# (external/cheeky/src/dlss_nr.cpp): NOT the worker
CK_STOP_L = 'DCS transport worker stopped for this session: private D3D12 device removed (0x887A0005); DLSS evaluation is back on the render thread'
CK_GAVEUP_L = "DCS transport worker: a deferred done waiter gave up after 60 s: DCS's ready value never came (1)"
CK_LATCHED_L = 'DCS transport worker not used: stopped after a failure on the worker; DLSS evaluation on the render thread'
# rev13: the latch line in dlss_nr.cpp's own format (f9-integ external/cheeky/src/dlss_nr.cpp trace_event)
CK_NRLATCH_L = ('DLSS-NR stopped for this session after 30 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
                'deviceRemovedReason=0x00000000; the game\'s DLSS image is used without DLSS 5')
CK_NRLOST_L = ('DLSS-NR stopped for this session after 1 consecutive failed evaluations view=2477491448272 result=0xBAD00005 '
               'deviceRemovedReason=0x887A0005; the game\'s DLSS image is used without DLSS 5')     # device removed: the latch closes at once


def ck_catchup(n, secs, frames):
    """The catch-up line the worker writes with its "engaged" line when it is switched on again (a1v 15:38:04.476: the evaluations
    since its last 1 s line, over the whole key-off gap)."""
    return (f'DCS transport worker: {n} focus evaluations off the render thread in {secs:.2f} s (inline 0, first frames of new features or '
            f'textures inline 0, render thread waited for the worker 0 times, 0 us in all, longest 0 us; since start: failures 0, frames {frames})')


def ck_real_lines(marks):
    """rev12: the worker's lines at the a1v start's real offsets from the marks (runs\\20261209-1528 a1live_a1v): key write
    mark - 0.12 s (off) / - 0.11 s (on); OFF: "applied DcsTransportWorker=0" at mark - 0.067 / - 0.057 / + 0.008 (several
    threads), "not used: key off" at mark - 0.047 (BEFORE the A mark), the last 1 s line ~0.86 s before the mark; ON:
    "applied =1" at mark + 0.33 .. + 0.52, "engaged" and, on a re-engage, the catch-up line "N focus evaluations ... in
    41.83 s" at mark + 0.455, then one line per second. -> (Cheeky lines, [(write time, value)])."""
    ck = [(T_AA - 60, 'Cheeky 1.0 Standalone initializing'), (T_AA - 50, 'CheekyFoveatedDLSS engaged')]
    writes, spans, cur, on_since, first, frames = [], [], 'off', None, True, 0
    for lab, t in marks:
        if not lab.startswith('block'):
            continue
        w = lab.split()[2]
        if w == cur:
            continue
        cur = w
        if w == 'on':
            writes.append((t - 0.11, 1))
            for dd in (0.328, 0.353, 0.360, 0.443, 0.516):
                ck.append((t + dd, 'DCS Control live reload: applied DcsTransportWorker=1; next start: none'))
            ck.append((t + 0.455, CK_ENGAGED_L))
            if not first:
                frames += 76; ck.append((t + 0.455, ck_catchup(76, 41.83, frames)))
            first, on_since = False, t + 0.455
        else:
            writes.append((t - 0.118, 0))
            for dd in (-0.067, -0.057, 0.008):
                ck.append((t + dd, 'DCS Control live reload: applied DcsTransportWorker=0; next start: none'))
            ck.append((t - 0.047, CK_NOTUSED_L))
            spans.append((on_since, t - 0.86)); on_since = None
    if on_since is not None:
        spans.append((on_since, marks[-1][1]))
    for a, b in spans:
        tt = a + 1.0
        while tt <= b:
            frames += 92; ck.append((tt, ck_eval(92, frames))); tt += 1.0
    return ck, writes


PAT =['off', 'on', 'on', 'off', 'on', 'off', 'off', 'on']
T_AA = T0 + 20


def schedule(item, n, block_sec, pat=None):
    """[(label, start)] of the marks: aa 1, aa 2, block k w, end."""
    pat = pat or [PAT[i % len(PAT)] for i in range(n)]
    marks = [('aa 1', T_AA), ('aa 2', T_AA + 45)]
    t = T_AA + 90
    for k, w in enumerate(pat, 1):
        marks.append((f'block {k} {w}', t)); t += block_sec
    marks.append(('end', t + 80))
    return marks, pat


def build(rig, item, n=16, block_sec=40, ft=(20.0, 20.0), rt=(19.0, 19.0), sd=0.12, aa_shift=0.0, pat=None, fgt=None, extra=None, seed=3,
          lines=(), exit_ok=True, images=None, mission='x.miz', user=(), gpu=88, fps_b_factor=None, aa_rt_shift=0.0, verdict='', busy=60, gpu_b=None,
          ofxr=False, no_aa_rt=False, close='DCS closed normally', cum_ck='all', ck_drop=None, ck_add=(), cum_vb='all', cum_esk=True, cum_sw=True, aa_on=False, verdict_b=None):
    """rev10 (review 9) cum_ck, cum_* items only: the set's engagement the final read now checks. 'all' (default): SWITCH lines
    (switch_lines, unless `lines` has some) and a Cheeky log with "DCS Control live reload: applied DcsTransportWorker=<v>" 0.5 s
    after each state-changing block mark; 'none': Cheeky log without a reload line; 'nolog': no Cheeky log; 'skip_off': the
    reloads to 0 missing (the worker stays on in the A blocks); 'old': the reloads only from an earlier DCS start (before
    run.json "started": cut by rb2.cheeky_cut); None: neither (the caller writes its own). ofxr: an OFXR flight log with the FG cadence (review rev1 #17: the cum guards need it): an app frame every 100 ms with 2
    presenter submissions, and one adaptive cadence second (result=6, 1X 9 / 2X 36 frames) per second. no_aa_rt: no
    "small exact2" line in the A/A windows (review rev1 #19). close (rev2): the rig's close note 27 s after the last mark (exitrule
    rev1 needs "DCS closed normally" for a clean exit); None = no note (exitrule 'unresolved').
    rev11 (review 10): with cum_ck 'all' / 'skip_off' the Cheeky log also carries the worker's own lines in the a1v formats
    (20261209-1528 a1live_a1v): "engaged" 0.3 s after an applied on, "not used: key off" 0.02 s after an applied off, one
    "N focus evaluations off the render thread" line per second while it runs. ck_drop(t, txt) -> True drops a Cheeky line;
    ck_add: extra (t, txt) Cheeky lines. rev12: cum_ck 'real' = the worker lines at the a1v start's real offsets from the
    marks (ck_real_lines: "not used: key off" just BEFORE the A mark, the catch-up evaluation line with "engaged" after a
    re-engage) and the rig's live-writes.tsv of the key.
    cumv2 (2026-12-10): cum_* items also get the engine levers' evidence lines (cum_lever_lines, the 20261210-0810 formats with
    BillboardVbSpreadLogSec 5): cum_vb 'all' | 'nopack' (B windows pack nothing) | 'nopf' (the prefilter size cache never 4-way,
    no prefilter window lines) | 'packleak' (A block 4 packs draws) | None (no engine lever lines); cum_esk: "empty skip2" lines
    with skipped > 0 in the B blocks; cum_sw False: no SubmitThreadPause SWITCH lines are added (the cum v2 set holds
    SubmitThread=0).
    cumheavy (2026-12-10): aa_on: the A/A runs with the set ON (the engine lever lines show the set acting in the A/A, the
    switch to A at block 1); verdict_b: the perf verdict text of the B blocks (default: verdict)."""
    images = images if images is not None else None
    rng = random.Random(seed)
    d = arm_dir(rig, item, item)
    marks, pat = schedule(item, n, block_sec, pat)
    mk(d, [(t, lab) for lab, t in marks])
    ev = []
    for i, (lab, t) in enumerate(marks):
        if lab == 'end':
            continue
        if lab.startswith('aa'):
            w = 'off'; shift = aa_shift if lab == 'aa 2' else 0.0
        else:
            w = lab.split()[2]; shift = 0.0
        ftv = ft[1] if w == 'on' and not lab.startswith('aa') else ft[0]
        rtv = rt[1] if w == 'on' and not lab.startswith('aa') else rt[0]
        off_f, off_r = rng.gauss(0, sd), rng.gauss(0, sd)
        end = marks[i + 1][1] if i + 1 < len(marks) else t + 40
        tt = t + 2
        while tt <= end - 0.5:
            f = ftv + shift + off_f
            g_ = gpu_b if (gpu_b is not None and w == 'on' and not lab.startswith('aa')) else gpu
            vd = verdict_b if (verdict_b is not None and w == 'on' and not lab.startswith('aa')) else verdict
            ev.append((tt, f'perf: fps={1000.0 / f:.2f} ft p50/p95=20.0/{f + 6:.1f} ms views=2 render-thread busy={busy}% gpu util={g_}% (dcs {g_}%){vd} governor=0'))
            r = (rtv + off_r + (aa_rt_shift if lab == 'aa 2' else 0.0)) * 1000.0
            if not (no_aa_rt and lab.startswith('aa')):
                ev.append((tt, f'small exact2: 2.0 s frames=100 rt_us/f={r:.1f}'))
            tt += 2
    for t, txt in lines:
        ev.append((t, txt))
    if item.startswith('cum_'):
        ev += cum_lever_lines(n, block_sec, pat, cum_vb, cum_esk, aa_on)
    if item.startswith('cum_') and cum_ck is not None:
        if cum_sw and not any('d3d submit: SWITCH' in txt for _, txt in lines):
            ev += switch_lines(n, block_sec, pat)
        if cum_ck == 'real':        # rev12: the a1v start's real timings (ck_real_lines) + the rig's live-writes.tsv
            ck, wr = ck_real_lines(marks)
            cheeky(d, [x for x in ck if not (ck_drop and ck_drop(*x))] + list(ck_add))
            write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(f'{iso(t)}\tC:\\x\\CheekyFoveatedDLSS\\CheekyFoveatedDLSS.ini\t[CheekyFoveatedDLSS] DcsTransportWorker={v}\n' for t, v in wr))
        elif cum_ck != 'nolog':
            ck, cur = [(T_AA - 60, 'Cheeky 1.0 Standalone initializing'), (T_AA - 50, 'CheekyFoveatedDLSS engaged')], 'off'
            old = []
            runs, on_since = [], None      # rev11: the worker's running spans, from the applied lines written
            for lab, t in marks:
                if not lab.startswith('block'):
                    continue
                w = lab.split()[2]
                if w != cur:
                    cur = w
                    line = f'DCS Control live reload: applied DcsTransportWorker={1 if w == "on" else 0}; next start: none'
                    if cum_ck == 'all' or (cum_ck == 'skip_off' and w == 'on'):
                        ck.append((t + 0.5, line))
                        if w == 'on' and on_since is None:
                            ck.append((t + 0.8, CK_ENGAGED_L)); on_since = t + 0.8
                        elif w == 'off' and on_since is not None:
                            ck.append((t + 0.52, CK_NOTUSED_L)); runs.append((on_since, t + 0.5)); on_since = None
                    elif cum_ck == 'old':
                        old.append((T0 - 3000 + len(old) * 40, line))
            if on_since is not None:
                runs.append((on_since, marks[-1][1]))
            frames = 0
            for a, b in runs:
                tt = a + 1.0
                while tt <= b:
                    frames += 91; ck.append((tt, ck_eval(91, frames))); tt += 1.0
            if cum_ck == 'old':      # an earlier start's lines first in the same file (Cheeky appends across starts)
                ck = [(T0 - 3100, 'Cheeky 1.0 Standalone initializing')] + old + ck
            ck = [x for x in ck if not (ck_drop and ck_drop(*x))] + list(ck_add)
            cheeky(d, ck)
    qv(d, ev)
    last = marks[-1][1] + 120
    fgtsv(d, T0, last, 'DCS', dcs=True, off=(fgt or []))
    log = f'2026-12-08 13:00:00.000 INFO    Dispatcher (Main): loadMission C:\\x\\{mission}\n'
    if exit_ok:
        log += '2026-12-08 14:00:00.000 INFO    EDCORE (Main): === Log closed.\n'
    else:
        log += '2026-12-08 14:00:00.000 INFO    EDCORE (Main): running\n'
    write(d, 'dcs.log', log)
    if close:
        with open(os.path.join(rig, 'steps.log'), 'a', encoding='utf-8') as fh:
            print(f'{(DAY + dt.timedelta(seconds=marks[-1][1] + 27)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {close}', file=fh)
    if ofxr:
        t0 = int(T_AA - 10); recs = []
        for k in range(int((marks[-1][1] - t0) * 10)):
            s = t0 + k * 0.1
            recs += [(s, 'app_begin_frame', 0), (s + 0.02, 'presenter_submission', 0), (s + 0.06, 'presenter_submission', 0)]
            if k % 10 == 5:
                recs.append((s, 'adaptive_throughput', 9 | (36 << 16)))
        write(d, f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=t0)):%Y%m%d-%H%M%S}-pid1.log',
              ''.join(f'seq={i + 1} ms={(s - t0) * 1000:.1f} tid=1 phase=I op={op} result={6 if op == "adaptive_throughput" else 0} dur_us=0 a={a} b=0 c=0\n'
                      for i, (s, op, a) in enumerate(recs)))
    if user:
        steps_user(rig, d, user)
    if images is not None:
        rng2 = random.Random(9)
        a0 = pattern(rng2); a1 = pattern(rng2); b0 = pattern(rng2, add=images); b1 = pattern(rng2, add=images)
        capture(d, 'img', 'off', [a0, a1]); capture(d, 'img', 'on', [b0, b1])
    return d


def fgtsv(d, t0, t1, proc, dcs=False, step=2, off=()):
    rows = []
    for t in range(int(t0), int(t1), step):
        o = any(a <= t <= b for a, b in off)
        pr, fd = (proc, False) if (o or not dcs) else ('DCS', True)
        rows.append(f'{iso(t)}\t{pr}\tx\t{fd}\t{pr}\tFalse\n')
    write(d, 'foreground.tsv', 'time\tforeground\tforegroundTitle\tdcsForeground\tdcsCentre\tdcsIconic\n' + ''.join(rows))


def run(builders, plan=None):
    tmp = tempfile.mkdtemp(prefix='rb5_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    for b in builders:
        b(rig)
    out = os.path.join(tmp, 'readout-block5.md')
    logs = os.path.join(tmp, 'no-dcs-logs'); os.makedirs(logs)     # rev4 (review 3 item 7): never the real Saved Games logs
    import io, contextlib
    with contextlib.redirect_stdout(io.StringIO()):
        r5.main(['--run', tmp, '--out', out, '--plan', plan or PLAN_V1, '--dcs-logs', logs])
    md = open(out, encoding='utf-8').read()
    v = {}
    for l in md.splitlines():
        if l.startswith('| ') and '**' in l:
            q = [x.strip() for x in l.strip('|').split('|')]
            v[q[0]] = q[2].strip('*')
    return v, md


def section(md, item):
    a = md.find(f'### {item}:')
    return md[a:md.find('\n### ', a + 4)] if a >= 0 else ''


def want(v, md, item, verdict, what):
    check(v.get(item, '').startswith(verdict) and v.get(item) is not None, f'{what}: {item} -> {verdict} (got {v.get(item)})', section(md, item))


ENG = [(T_AA + 5, 'd3d submit: ENGAGED on the render thread (tid 1): DCS\'s context calls are replayed by the submit worker (tid 2)')]
KIL = ENG + [(T_AA + 300, 'd3d submit: KILLED: a test reason; every call goes straight to d3d11 for the rest of the session')]
NOI = [(T_AA + 5, 'd3d submit: not installed: d3d11 not found; DCS runs as without it')]


def switch_lines(n=24, block_sec=40, pat=None, flip=False):
    """SubmitThreadPause SWITCH lines as the render thread writes them (r9c): PAUSED at the settle, then one per state change
    (0.4 s after the block's key step). flip: the window in the opposite state (a key read the wrong way round)."""
    marks, pat = schedule('submit', n, block_sec, pat)
    out, cur, seq = [(T_AA - 4, 'd3d submit: SWITCH seq=1 state=PAUSED qpc=1 qpc_hz=10000000 frame=10 (the render thread, at an xrEndFrame return)')], 'off', 1
    for lab, t in marks:
        if not lab.startswith('block'):
            continue
        w = lab.split()[2]
        if w != cur:
            seq += 1; cur = w
            st = ('PAUSED' if w == 'on' else 'ENGAGED') if flip else ('ENGAGED' if w == 'on' else 'PAUSED')
            out.append((t + 0.4, f'd3d submit: SWITCH seq={seq} state={st} qpc={int(t * 1e7)} qpc_hz=10000000 frame={int(t * 50)} (the render thread, at an xrEndFrame return)'))
    return out


SWL = switch_lines()

# cumv2 (2026-12-10): the engine levers' lines verbatim from runs\20261210-0810 cum_move (DcsQvCull.log), every 5 s
# (BillboardVbSpreadLogSec 5, the cum v2 scenario)
PIN_OUT_L = "vb pin: spread per-draw hook out: every billboard VB is pinned (DCS's binding, fast address)"
PIN_IN_L = 'vb pin: spread per-draw hook back in: not every billboard VB is pinned'
PF_4WAY_L = 'vb spread prefilter: size cache 4-way, 4096 slots ([D3D] BillboardPrefilterCache=1)'
PF_DM_L = 'vb spread prefilter: size cache direct-mapped, 512 slots ([D3D] BillboardPrefilterCache=0)'


def vb_win_line(packed):
    return (f'vb spread: 5.0 s block=0 stride=256 passes=0x5 timing=0 | frames=230 | draws seen=12000 (52.2/f) spread=12000 stock=0 near-miss=0 | '
            f'source VBs=13 (non-immutable 0) copies=13 recopies=0 failures=0 capped=0 | verify ok=13 fail=0 pending=0 | pass table live=48 recycled=27 full=0 | '
            f'pack K=16 packed={packed} ({packed / 230:.1f}/f, {100.0 * packed / 12000:.1f} % of seen) stock: vs=0 mesh=0 state=0 not-built=0 probes=0')


def pf_lines(four=True):
    c = '4-way' if four else 'direct-mapped'
    return [f'vb spread prefilter: block=0 on | prefiltered=560000 (2435.0/f) of which by size {210000 if four else 0} ({913.0 if four else 0.0}/f, cache on) | DrawPre cpu not measured us/f=0.0 (calls 0)',
            f'vb spread prefilter passed on: block=0 | no note 0.0/f, size not cached 0.0/f, billboard shape and size 0.0/f (size cache {c})']


def cum_lever_lines(n=16, block_sec=40, pat=None, mode='all', esk=True, aa_on=False):
    """The pin / pack / prefilter (and EmptySkip2) lines of a cum start: the hook "out" and the size cache direct-mapped from
    before the A/A; at each switch the hook / size-cache state line 0.4 s after the mark; inside every B block a window line every
    5 s (packed > 0, prefilter hits) from mark + 7 s; none in the A blocks (the hook is out). mode as build's cum_vb."""
    if not mode:
        return []
    marks, pat = schedule('cum', n, block_sec, pat)
    out, cur = [(T_AA - 4, PIN_OUT_L), (T_AA - 4, PF_DM_L)], 'off'
    if aa_on:      # cumheavy: the set ON for the A/A (aa_on 'nopf': the prefilter not acting in the A/A)
        out, cur = [(T_AA - 4, PIN_IN_L)] + ([] if aa_on == 'nopf' else [(T_AA - 4, PF_4WAY_L)]), 'on'
        q = 7
        while q <= 90 - 3:
            out.append((T_AA + q, vb_win_line(41000)))
            if aa_on != 'nopf':
                out += [(T_AA + q, x) for x in pf_lines()]
            q += 5
    for k, (lab, t) in enumerate([m for m in marks if m[0].startswith('block')], 1):
        w = lab.split()[2]
        if w != cur:
            cur = w
            out.append((t + 0.4, PIN_IN_L if w == 'on' else PIN_OUT_L))
            if mode != 'nopf':
                out.append((t + 0.4, PF_4WAY_L if w == 'on' else PF_DM_L))
        if w == 'on' or (mode == 'packleak' and k == 4):
            q = 7
            while q <= block_sec - 3:
                out.append((t + q, vb_win_line(0 if mode == 'nopack' else 41000)))
                if w == 'on' and mode != 'nopf':
                    out += [(t + q, x) for x in pf_lines()]
                if w == 'on' and esk:
                    out.append((t + q, 'empty skip2: callers 3 (c0 1, c1 1, c2 1); skipped=640'))
                q += 5
    return out
PROBE = [(T_AA + 130, 'd3d submit: mtlock probe: 40 probes in 10.0 s (window closed, d3d11\'s protection on): enter+leave pair, cold median 38.5 ns (p90 of probe medians 60.0, slowest single pair 900.0), hot (1024 back to back) median 21.0 ns; timer overhead 9.0 ns removed; per protected call the lock costs about one pair')]
ENGS = ENG + SWL + PROBE
KIL = KIL[:1] + SWL + KIL[1:]


def vb_lines(n=20, block_sec=40, pat=None, on_ok=True, off_leak=(), packed=True):
    """vb_spread.h window lines (BillboardVbSpreadLogSec 10) in the k2trees ON blocks; off_leak: A block numbers with one too."""
    marks, pat = schedule('k2trees', n, block_sec, pat)
    out = []
    for k, (lab, t) in enumerate([m for m in marks if m[0].startswith('block')], 1):
        w = lab.split()[2]
        if (w == 'on' and on_ok) or k in off_leak:
            for q in range(1, int(block_sec // 10) + 1):
                out.append((t + 10 * q - 0.5, f'vb spread: 10.0 s block=0 stride=256 passes=0x5 timing=0 | frames=500 | draws seen=9000 (18.0/f) spread=8800 stock=200 near-miss=0 | source VBs=40 (non-immutable 0) copies=40 recopies=0 failures=0 capped=0 | verify ok=40 fail=0 pending=0 | gpu frames=0 dropped=0 disjoint=0 gbuffer_ms=0.0000 (0.00 passes/f) billboard_ms=0.0000 (0.0 draws/f) cascade_ms=0.0000 (0.00 passes/f) | passes armed=1000 refused=0, arms lost=0 | indirect=0 (0.0/f) rearm points full=0 partial=0 rearms=0 held=0 | pack K=16 packed={7000 if packed else 0} (14.0/f, 77.8 % of seen) stock: vs=0 mesh=0 state=0 not-built=0 probes=0 | pass table live=1 recycled=0 full=0'))
    return out

# ---- submit
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)])
want(v, md, 'submit', 'GO', 'gain 1.2 ms, render bound, engaged, same images')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=KIL, images=0)])
want(v, md, 'submit', 'NO-GO', 'KILLED line')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=NOI, images=0)])
want(v, md, 'submit', 'INVALID', 'not installed: the lever was inert')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=60)])
want(v, md, 'submit', 'NO-GO', 'image difference (+60 luma)')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 19.97), rt=(19.0, 18.9), lines=ENGS, images=0)])
want(v, md, 'submit', 'NO-GO', 'no gain: two-sided interval above -0.2')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 19.4), rt=(19.0, 18.2), sd=0.45, lines=ENGS, images=0)])
want(v, md, 'submit', 'NOT RESOLVED', 'gain -0.6 with sd 0.45: bound not below 0 or mean short')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(12.0, 10.0), lines=ENGS, images=0)])
check(v.get('submit') == 'GO' and 'CYCLES' in section(md, 'submit') and 'not a bound test' in section(md, 'submit'), 'rt_us/f is thread cycles (includes the barrier spin): printed as not a bound test; the interval gain decides', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 19.9), rt=(19.0, 18.9), lines=ENGS, images=0, gpu=96)])
check(v.get('submit', '').startswith('NO-GO') and 'GPU' in section(md, 'submit'), 'GPU-bound (96 %) and no interval gain: NO-GO with the GPU use printed', section(md, 'submit'))
# exit1 (2026-12-09, rule changed after seeing data): an open dcs.log alone is reported (no controls here); a crash file is a bad exit
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, exit_ok=False)])
want(v, md, 'submit', 'GO', 'dcs.log not closed, no evidence, no controls: reported only')
check('dcs.log not closed (baseline' in section(md, 'submit'), 'exit1: the open log is reported with its baseline', section(md, 'submit'))
v, md = run([lambda r: write(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0), 'dcs.20261208-133000.crash', 'crash\n')])
want(v, md, 'submit', 'NO-GO', 'bad exit (a crash file in the arm folder)')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, aa_shift=1.2)])
want(v, md, 'submit', 'INVALID', 'A/A windows differ by 1.2 ms: drift')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENG, images=0)])
check(v.get('submit', '').startswith('INVALID') and 'never acted' in section(md, 'submit'), 'submit: ENGAGED at start but no SWITCH line (the pause key did not act) -> INVALID', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENG + switch_lines(flip=True), images=0)])
check(v.get('submit', '').startswith('INVALID') and 'not in the block' in section(md, 'submit'), 'submit: SWITCH states the wrong way round (key sense inverted) -> INVALID', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)])
check(v.get('submit') == 'GO' and 'cold median 38.5 ns' in section(md, 'submit'), 'submit: the MtLockBench probe line is reported (L1, measure only)', section(md, 'submit'))
# DCS not in front for the whole second half: pairs dropped -> NO DATA
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, fgt=[(T_AA + 200, T_AA + 2000)])])
check(v.get('submit', '').startswith('NO DATA') and 'DCS not in front' in section(md, 'submit'), 'DCS not in front in most windows -> pairs dropped, NO DATA', section(md, 'submit'))
# the user active in several blocks
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, user=[T_AA + 100 + 40 * k for k in range(0, 22)])])
check(v.get('submit', '').startswith('NO DATA') and 'user active' in section(md, 'submit'), 'the user active in nearly every block -> NO DATA', section(md, 'submit'))
# skewed drops: the on blocks carry hitches/governor
def skew(r):
    d = build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)
    # a governor stage inside 3 "on" blocks only
    marks = {lab: t for lab, t in schedule('submit', 24, 40)[0]}
    extra = ''.join(f'{ts(marks[f"block {k} on"] + 10)} perf: fps=50.0 ft p50/p95=20.0/26.0 ms views=2 render-thread busy=60% gpu util=88% (dcs 88%) governor=2\n' for k in (2, 3, 5))
    with open(os.path.join(d, 'DcsQvCull.log'), 'a', encoding='utf-8') as fh:
        fh.write(extra)
    # rev1 #12: a real log is written in time order (rb.timed keeps the last unbroken run): put the extra lines in place
    p = os.path.join(d, 'DcsQvCull.log')
    ls = sorted(open(p, encoding='utf-8').read().splitlines(), key=lambda l: l[:12])
    write(d, 'DcsQvCull.log', '\n'.join(ls) + '\n')
v, md = run([skew])
check(v.get('submit', '').startswith('NOT RESOLVED') and 'differ by' in section(md, 'submit'), 'governor drops only in the B state -> NOT RESOLVED (lever causes them)', section(md, 'submit'))

# ---- k2trees (20 blocks): r9c, spread + pack hot-switched, cpu.md L3 (render-thread cost of the hook)
K2 = dict(mission='census_f4_germany_f2.miz')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2)])
want(v, md, 'k2trees', 'GO (TreesByLimit default on)', 'hook costs +0.8 ms render thread, engaged')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 20.0), rt=(19.0, 19.0), lines=vb_lines(), **K2)])
want(v, md, 'k2trees', 'NO-GO (close N4)', 'no render-thread cost')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 20.0), rt=(19.0, 19.35), sd=0.12, lines=vb_lines(), **K2)])
want(v, md, 'k2trees', 'NOT RESOLVED', '+0.35 ms: between the limits')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), **K2)])
check(v.get('k2trees', '').startswith('INVALID') and 'inert' in section(md, 'k2trees'), 'k2trees without "vb spread:" lines (the old TreesByLimit=2 observe arm) -> INVALID, the lever was inert', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(packed=False), **K2)])
check(v.get('k2trees', '').startswith('INVALID'), 'k2trees: spread on but nothing packed -> INVALID (spread + pack is the lever)', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(off_leak=(1, 4)), **K2)])
check(v.get('k2trees', '').startswith('INVALID') and 'A blocks [1, 4]' in section(md, 'k2trees'), 'k2trees: the spread on in A blocks 1 and 4 -> INVALID (not switched)', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines() + [(T_AA + 400, 'vb spread: OFF for this session (a fault in the module\'s draw hook)')], **K2)])
want(v, md, 'k2trees', 'INVALID', 'a spread fault line')
v, md = run([lambda r: build(r, 'k2trees', n=10, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(n=10), **K2)])
check(v.get('k2trees', '').startswith('NO DATA'), 'k2trees with 5 pairs (under the 8-pair gate) -> NO DATA', section(md, 'k2trees'))

# ---- cumulative
CUM = dict(lines=ENG, mission='census_f4_germany_f2.miz', ofxr=True)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM)])
want(v, md, 'cum_ramp', 'GO', 'set faster on both endpoints')


# ---- r10 (2026-12-10): the "d3d submit: handoffs:" counters (cac9e778), REPORT only: never a verdict change
def handoff_line(drains, wakes=None):
    """The line as d3d11_submit_wire.h LogHandoffs writes it (format string verbatim, r10/integ c1ab305e)."""
    wakes = drains / 3 if wakes is None else wakes
    return (f'd3d submit: handoffs: drains {drains:.1f}/frame, worker wakes {wakes:.1f}/frame; read back most: g2 3.1, g0 1.2 /frame; input binds made '
            f'unknown: outputs unknown 0.5, tainted 0.2, overlap 0.0 /frame; Map kinds drained: WRITE_DISCARD 41.0, READ 2.0 /frame')


def handoff_lines(item, drains_on, n=24, block_sec=40, a_lines=False):
    """One line 15 s and 30 s into every B block (the window open); a_lines: one in each A block too."""
    marks, _ = schedule(item, n, block_sec)
    out = []
    for lab, t in marks:
        if lab.startswith('block') and (lab.endswith(' on') or a_lines):
            out += [(t + 15, handoff_line(drains_on)), (t + 30, handoff_line(drains_on + 4))]
    return out


_m = r5.HANDOFF_RX.search('12:00:00.000 ' + handoff_line(137.25, 45.5))
check(bool(_m) and _m.group(1) in ('137.2', '137.3'), 'HANDOFF_RX reads drains / wakes / groups / Map kinds of the r10 format', str(_m and _m.groups()))
check(_m and _m.group(2) == '45.5' and _m.group(3) == 'g2 3.1, g0 1.2' and _m.group(7) == 'WRITE_DISCARD 41.0, READ 2.0' and _m.group(4) == '0.5',
      'HANDOFF_RX groups', str(_m and _m.groups()))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS + handoff_lines('submit', 140.0), images=0)])
want(v, md, 'submit', 'GO', 'r10 handoffs 140-144/frame: GO unchanged (REPORT only)')
check('REPORT; not a criterion' in section(md, 'submit') and 'NOT met (142.0/frame, B-block mean)' in section(md, 'submit')
      and 'Map kinds drained WRITE_DISCARD' in section(md, 'submit') and 'block 2 on: drains 142.0/frame' in section(md, 'submit'),
      'r10 handoffs: drains per B block, the ~100 target NOT met printed as a REPORT', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS + handoff_lines('submit', 60.0, a_lines=True), images=0)])
want(v, md, 'submit', 'GO', 'r10 handoffs 60/frame (and lines in A blocks): GO unchanged')
check('target "drains under about 100 per frame" (RUNNER_PLAN r10 item 2, REPORT): met (62.0/frame' in section(md, 'submit') and 'inside A (paused) windows' in section(md, 'submit'),
      'r10 handoffs: target met printed; lines inside A windows counted', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)])
check(v.get('submit') == 'GO' and 'no "d3d submit: handoffs:" line' in section(md, 'submit'), 'r9 build (no handoffs line): said, GO unchanged', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 19.97), rt=(19.0, 18.9), lines=ENGS + handoff_lines('submit', 40.0), images=0)])
want(v, md, 'submit', 'NO-GO', 'r10 handoffs under target do not rescue a NO-GO (REPORT only)')
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, lines=ENG + handoff_lines('cum_ramp', 120.0, n=16, block_sec=40)))])
want(v, md, 'cum_ramp', 'GO', 'cum_ramp with r10 handoffs: GO unchanged')
check('NOT met (122.0/frame, B-block mean)' in section(md, 'cum_ramp'), 'cum_ramp: the handoffs REPORT is printed', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 20.6), rt=(19.0, 19.6), **CUM)])
want(v, md, 'cum_ramp', 'KILL', 'set slower')
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 20.0), rt=(19.0, 18.2), **CUM)])
want(v, md, 'cum_ramp', 'RENDER-THREAD CYCLES ONLY', 'render-thread cycles lower, interval unchanged (not a win)')
check(r5.NOT_A_WIN in section(md, 'cum_ramp'), 'cum: the cycles-only verdict carries the shared NOT_A_WIN wording (same as the factorial)', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.9), rt=(19.0, 18.9), sd=0.3, **CUM)])
want(v, md, 'cum_ramp', 'NOT RESOLVED', 'tiny gain, wide noise')
v, md = run([lambda r: build(r, 'cum_move', ft=(20.0, 19.0), rt=(19.0, 17.8), lines=ENG, mission='census_f4_germany_f2.miz')])
want(v, md, 'cum_move', 'NO DATA', 'the moving item flew the wrong mission (ramp, not low)')

# ---- g13b: 2X 3X 3X 2X
def g13(r, live=True):
    d = build(r, 'g13b', n=4, block_sec=90, ft=(20.0, 21.0), rt=(19.0, 19.5), pat=['off', 'on', 'on', 'off'], mission='census_f4_germany_f2.miz')
    # present events for the cadence: the reader reads OFXR flight logs; none here -> the switch cannot be confirmed
v, md = run([g13])
check(v.get('g13b', '').startswith('NO DATA') and 'cadence' in section(md, 'g13b'), 'g13b without a cadence record: the live switch is not confirmed -> NO DATA', section(md, 'g13b'))


def g13_ofxr(r, rt=(19.0, 19.5), subs=(2, 3), rt_pair2=None):
    """g13b with an OFXR flight log: one app frame every 50 ms, subs[0] presenter submissions per app frame in the 2X blocks
    and subs[1] in the 3X blocks (the live switch seen in the cadence). rt_pair2: the render thread of blocks 3 / 4 instead."""
    d = build(r, 'g13b', n=4, block_sec=90, ft=(20.0, 21.0), rt=rt, pat=['off', 'on', 'on', 'off'], mission='census_f4_germany_f2.miz')
    marks, _ = schedule('g13b', 4, 90, ['off', 'on', 'on', 'off'])
    t0 = int(T_AA - 10)
    recs = []
    for i, (lab, t) in enumerate(marks):
        if not lab.startswith('block'):
            continue
        n = subs[1] if lab.endswith(' on') else subs[0]
        end = marks[i + 1][1]
        s = t
        while s < end - 0.05:
            recs.append((s, 'app_begin_frame'))
            recs += [(s + 0.01 * (j + 1), 'presenter_submission') for j in range(n)]
            s += 0.05
    write(d, f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=t0)):%Y%m%d-%H%M%S}-pid1.log',
          ''.join(f'seq={k + 1} ms={(s - t0) * 1000:.1f} tid=1 phase=I op={op} result=0 dur_us=0 a=0 b=0 c=0\n' for k, (s, op) in enumerate(recs)))
    if rt_pair2 is not None:   # blocks 3 (on) and 4 (off) with another render-thread step: rewrite their small exact2 lines
        p = os.path.join(d, 'DcsQvCull.log')
        b3, b4 = [t for lab, t in marks if lab.startswith('block 3') or lab.startswith('block 4')]
        out = []
        for l in open(p, encoding='utf-8').read().splitlines():
            if 'rt_us/f=' in l:
                hh, mm, ss = l.split(' ')[0].split(':'); s = int(hh) * 3600 + int(mm) * 60 + float(ss)
                if s >= b3:
                    v = rt_pair2[1] if s < b4 else rt_pair2[0]
                    l = l.split('rt_us/f=')[0] + f'rt_us/f={v * 1000:.1f}'
            out.append(l)
        write(d, 'DcsQvCull.log', '\n'.join(out) + '\n')
    return d


# ---- g13b PASS path (fable strategy audit 2026-12-09: was untested; the fixture had no OFXR flight log)
v, md = run([g13_ofxr])
sec = section(md, 'g13b')
check(v.get('g13b', '') == 'REPORT (the two pairs agree)' and 'the live switch confirmed' in sec and '3X - 2X render thread per pair: +0.' in sec and ', +0.' in sec.split('3X - 2X render thread per pair:')[1].split('ms')[0],
      'g13b with the OFXR cadence (2.00 -> 3.00 subs per app frame): switch confirmed, 3X - 2X render thread +0.5 ms in both pairs -> REPORT (the pairs agree) (old fixture: NO DATA)', sec)
v, md = run([lambda r: g13_ofxr(r, rt_pair2=(19.5, 19.0))])
check(v.get('g13b', '') == 'REPORT (the pairs disagree: no number)', 'g13b: pair 1 +0.5, pair 2 -0.5 ms -> REPORT (the pairs disagree: no number)', section(md, 'g13b'))
v, md = run([lambda r: g13_ofxr(r, subs=(2, 2))])
check(v.get('g13b', '').startswith('NO DATA') and 'NOT confirmed' in section(md, 'g13b'), 'g13b: cadence 2.00 in every block (the switch did not apply) -> NO DATA, switch not confirmed', section(md, 'g13b'))

# ---- report items
v, md = run([lambda r: build(r, 'srvspan', n=16, ft=(20.0, 20.0), rt=(19.0, 19.0))])
want(v, md, 'srvspan', 'REPORT', 'srvspan report')
check('wpr-readout.ps1' in section(md, 'srvspan') and 'FOLLOW' not in md and "render waits for logic" in section(md, 'srvspan'), 'every item names the WPR read-out and the dev follow-up for the logic wait timer', section(md, 'srvspan'))
check('### mtlock' not in md, 'mtlock is no longer a block 5 item (r9c: L1 from MtLockBench inside submit)', md[:2000])

# ---- missing arm
v, md = run([lambda r: None])
check(v.get('submit', '').startswith('NO DATA'), 'no arm folder -> NO DATA', md)

# ---- A/A pool (VERDICTS.md G11 re-measured with DCS in front; readout_aa_pool.py)
import readout_aa_pool as aap  # noqa: E402
s = aap.stats([(20.0, 20.2), (20.4, 20.2), (19.8, 20.0)])
check(abs(s['sw'] - 0.1414) < 1e-3 and abs(s['sb'] - 0.1732) < 1e-3 and abs(s['sd'] - 0.2) < 1e-6 and abs(s['mde'] - 0.7925) < 1e-3 and s['df'] == 2,
      'A/A pool stats: sw = sqrt(mean d^2 / 2) 0.141, sb = sqrt(var(means) - sw^2 / 2) 0.173, sd launch 0.200, MDE 2.802 x sqrt 2 x sd = 0.79 (2 df)', str(s))
s2 = aap.stats([(20.0, 20.2), (20.4, 20.2)])
check(s2['sb'] is None and s2['mde'] is None and abs(s2['sw'] - 0.1414) < 1e-3, 'A/A pool: 2 launches -> sw only, the between-launch sd needs 3', str(s2))


def pooled(rig_items):
    def f(rig):
        for k, (item, base, fg, fgt) in enumerate(rig_items):
            d = build(rig, item, n=8, ft=(base, base), rt=(19.0, 19.0), sd=0.05, seed=10 + k, fgt=fgt, lines=ENG if item == 'submit' else ())
            if fg:
                write(d, 'profile.json', {'frameGen': fg})
    return f


v, md = run([pooled([('submit', 20.0, 'Off', None), ('mtlock', 20.3, 'Off', None), ('k2trees', 19.8, 'Off', None), ('srvspan', 20.1, 'Off', None),
                     ('cum_ramp', 21.0, 'Off', [(T_AA + 10, T_AA + 30)]), ('g13b', 25.0, 'Nvidia', None)])])
pool = md[md.find('## A/A pool'):]
row = next((l for l in pool.splitlines() if l.startswith('| FG off | frame interval |')), '')
check('## A/A pool: the G11 instrument with DCS in front' in md and row.startswith('| FG off | frame interval | 4 (3) |') and abs(float(row.split('|')[4]) - 20.05) < 0.06,
      'block 5 read-out appends the A/A pool: 4 clean FG-off launches (3 df), launch mean ~20.05 ms (window noise 0.05)', pool[:3000])
sb = float(row.split('|')[6]) if row else -1
check(0.15 < sb < 0.30, 'A/A pool: the between-launch sd follows the launch spread (20.0 / 20.3 / 19.8 / 20.1: sd 0.21)', row)
check('cum_ramp' in pool.split('Left out:')[-1] and 'DCS not in front' in pool.split('Left out:')[-1] and '21.0' not in row,
      'A/A pool: a start whose A/A window had DCS not in front is left out, with the reason (G11 must be measured with DCS in front)', pool[-1500:])
check('| FG on | frame interval | 1 (0) |' in pool and 'FG on: under 3 clean launches' in pool, 'A/A pool: FG on is its own group (profile frameGen); 1 launch -> said, no between sd', pool[-1500:])

# ---- r9c: --early (the rig watchdog's in-flight check), one OK and one ABORT case per item
import early_testlib as et  # noqa: E402


def early_case(builder, item, now_s, want_code, what, fly=True, contains='', plan=None):
    tmp = tempfile.mkdtemp(prefix='rb5e_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    d = builder(rig)
    e = et.snap(d, DAY + dt.timedelta(seconds=now_s), fly=fly)
    code, out = et.early_run(r5.main, e, item, *(['--plan', plan] if plan else []))
    check(code == want_code and contains in out, f'early {item}: {what} -> exit {want_code} (got {code}: {out[:300]})')


NOW4 = T_AA + 90 + 40 * 3 + 25     # blocks 1-3 closed, block 4 running for 25 s (the watchdog after the first ABBA)
CKR0 = [(T_AA + 90 + 40 + 1, 'Settings: live reload: applied DcsTransportWorker=1')]
CKR = CKR0 + [(T_AA + 90 + 40 + 1.3, CK_ENGAGED_L), (T_AA + 90 + 40 + 2.3, ck_eval(91, 91))]   # rev11: the worker ran


def cum_builder(lines, ck):
    def f(r):
        d = build(r, 'cum_ramp', n=24, lines=lines, cum_ck=None)
        if ck:
            cheeky(d, [(T_AA - 60, 'CheekyFoveatedDLSS engaged')] + ck)
        return d
    return f


early_case(lambda r: build(r, 'submit', n=24, lines=ENGS), 'submit', NOW4, 0, 'ENGAGED + SWITCH lines in every closed block\'s state', contains='EARLY OK')
early_case(lambda r: build(r, 'submit', n=24, lines=ENG), 'submit', NOW4, 3, 'no SWITCH line (SubmitThreadPause never acted)', contains='SubmitThreadPause did not act')
early_case(lambda r: build(r, 'submit', n=24, lines=ENG + switch_lines(flip=True)), 'submit', NOW4, 3, 'SWITCH states the wrong way round', contains='not in the block')
early_case(lambda r: build(r, 'submit', n=24, lines=ENGS), 'submit', NOW4, 3, 'FLY not reached', fly=False, contains='FLY not reached')
early_case(lambda r: build(r, 'submit', n=24, lines=NOI), 'submit', NOW4, 3, '"not installed"', contains='inert')
early_case(lambda r: build(r, 'k2trees', n=20, lines=vb_lines()), 'k2trees', NOW4, 0, 'vb spread lines with packed draws in the B blocks', contains='trees lever engaged')
early_case(lambda r: build(r, 'k2trees', n=20, lines=vb_lines(on_ok=False)), 'k2trees', NOW4, 3, 'no vb spread line in the B blocks (lever inert)', contains='inert')
early_case(lambda r: build(r, 'k2trees', n=20, lines=vb_lines(packed=False)), 'k2trees', NOW4, 3, 'packed=0 (pack not engaged)', contains='inert')
# rev12: the OK case needs the worker's lines in every closed block now (the per-block checks run in flight): the full log
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS), 'cum_ramp', NOW4, 0, 'SWITCH lines + Cheeky reload + worker lines in every closed block', contains='ran in every closed B block')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, cum_ck='real'), 'cum_ramp', NOW4, 0,
           'rev12: the a1v start\'s real worker line timings ("not used: key off" before the A mark, catch-up line after a re-engage)', contains='EARLY OK')
early_case(cum_builder(ENGS, CKR), 'cum_ramp', NOW4, 3, 'rev12: reload + engaged but no focus evaluations inside the closed B blocks (one line in the settle)', contains='0 focus evaluations off the render thread inside')
early_case(cum_builder(ENGS, None), 'cum_ramp', NOW4, 3, 'no Cheeky log (DLSS 5 off: the Cheeky lever is inert)', contains='Cheeky')
early_case(cum_builder(ENGS, [(T_AA, 'other line')]), 'cum_ramp', NOW4, 3, 'Cheeky loaded but no DcsTransportWorker reload', contains='did not switch')
# rev11 (review 10 #2): the applied line alone (key read) no longer passes once a B block closed
early_case(cum_builder(ENGS, CKR0), 'cum_ramp', NOW4, 3, 'rev11: applied line but no "DCS transport worker engaged" (key read, worker never ran)', contains='worker never ran')
E_B2 = T_AA + 90 + 40          # block 2 (on) mark in the early fixtures (n=24, 40 s blocks)
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, ck_add=[(E_B2 + 20, CK_GAVEUP_L)]),
           'cum_ramp', NOW4, 3, 'rev12: the real "a deferred done waiter gave up" line inside B block 2 -> ABORT naming the KILL', contains='KILL for the set')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, ck_add=[(E_B2 + 20, CK_STOP_L)] + [(E_B2 + 20.5 + k, CK_LATCHED_L) for k in range(1)]),
           'cum_ramp', NOW4, 3, 'rev12: the real "stopped for this session" line + "not used: stopped after a failure" inside B block 2', contains='stopped for this session')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, ck_add=[(T_AA + 30, CK_STOP_L)]),
           'cum_ramp', NOW4, 0, 'rev12: a worker stop line in the A/A (before the first block) -> note only, no abort', contains='BEFORE the first block')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, ck_add=[(E_B2 + 20, CK_NRLATCH_L)]),
           'cum_ramp', NOW4, 0, 'rev12: Cheeky\'s DLSS 5 latch ("DLSS-NR stopped for this session") inside B block 2 is not a worker failure', contains='DLSS 5 (DLSS-NR) failure latch')
# rev12 (review 11 #3): the per-block checks on the closed blocks: "not used: <reason>" inside a closed B block
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, ck_add=[(E_B2 + 8, 'DCS transport worker not used: PeripheralDlaa on; DLSS evaluation on the render thread')]),
           'cum_ramp', NOW4, 3, 'rev12: a closed B block with "not used: PeripheralDlaa on" inside -> ABORT', contains='"not used: PeripheralDlaa on" inside')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS, cum_ck='skip_off'),
           'cum_ramp', NOW4, 3, 'rev12: the worker key never applied back to 0 (closed A block 4 with the worker on) -> ABORT', contains='not in the block\'s state')
G13NOW = T_AA + 90 + 90 + 60      # block 1 (2X) closed, block 2 (3X) running for 60 s
early_case(lambda r: g13_ofxr(r), 'g13b', G13NOW, 0, 'cadence 2.00 -> 3.00 subs per app frame', contains='cadence 2X 2.00, 3X 3.00')
early_case(lambda r: g13_ofxr(r, subs=(2, 2)), 'g13b', G13NOW, 3, 'cadence 2.00 in the 3X block (no live switch)', contains='did not switch live')
early_case(lambda r: build(r, 'srvspan', n=16), 'srvspan', NOW4, 0, 'common checks only', contains='EARLY OK')
early_case(lambda r: build(r, 'srvspan', n=16, ft=(80.0, 80.0)), 'srvspan', NOW4, 3, 'fps 12.5 under the floor 16', contains='under the item')

def _wd_abort(r):
    d = build(r, 'submit', n=24, lines=ENGS)
    j = json.load(open(os.path.join(d, 'run.json'), encoding='utf-8')); j['error'] = 'watchdog ABORT (INVALID): no "d3d submit: SWITCH" line after the key changes'
    write(d, 'run.json', j)
    return d


v, md = run([_wd_abort])
want(v, md, 'submit', 'INVALID (watchdog', 'a start the in-flight watchdog stopped -> INVALID (watchdog: reason), not NO DATA (aborted)')


# ---- audit1 (2026-12-09, AUDIT F5): the next block's key is written just before its mark and may switch before it
import readout_block1 as rb  # noqa: E402


def switch_lines_early(n=24, block_sec=40, pat=None, before=0.076, stray=None):
    """SWITCH lines as on 2026-12-09: each block's switch logged `before` s BEFORE its own mark (the rig wrote the key
    ~0.29 s before the mark). stray: (block k, seconds after its mark, state) one extra SWITCH inside block k."""
    marks, pat = schedule('submit', n, block_sec, pat)
    out, cur, seq = [(T_AA - 4, 'd3d submit: SWITCH seq=1 state=PAUSED qpc=1 qpc_hz=10000000 frame=10 (the render thread, at an xrEndFrame return)')], 'off', 1
    bl = [(lab, t) for lab, t in marks if lab.startswith('block')]
    for k, (lab, t) in enumerate(bl, 1):
        w = lab.split()[2]
        if w != cur:
            seq += 1; cur = w
            out.append((t - before, f'd3d submit: SWITCH seq={seq} state={"ENGAGED" if w == "on" else "PAUSED"} qpc={int(t * 1e7)} qpc_hz=10000000 frame={int(t * 50)} (the render thread, at an xrEndFrame return)'))
        if stray and stray[0] == k:
            seq += 1
            out.append((t + stray[1], f'd3d submit: SWITCH seq={seq} state={stray[2]} qpc={int(t * 1e7)} qpc_hz=10000000 frame={int(t * 50)} (the render thread, at an xrEndFrame return)'))
            seq += 1
            out.append((t + stray[1] + 1.0, f'd3d submit: SWITCH seq={seq} state={"ENGAGED" if w == "on" else "PAUSED"} qpc={int(t * 1e7)} qpc_hz=10000000 frame={int(t * 50)} (the render thread, at an xrEndFrame return)'))
    return out


def live_writes_tsv(d, item, n, block_sec=40, before=0.29):
    """live-writes.tsv as the rig writes it: one key write `before` s before each state-changing block mark."""
    marks, pat = schedule(item, n, block_sec)
    rows, cur = [], 'off'
    for lab, t in marks:
        if lab.startswith('block'):
            w = lab.split()[2]
            if w != cur:
                cur = w
                rows.append(f'{iso(t - before)}\tC:\\x\\DcsQvCull.ini\t[D3D] SubmitThreadPause={0 if w == "on" else 1}\n')
    write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + ''.join(rows))


def with_writes(item, n, **kw):
    def f(r):
        d = build(r, item, n=n, **kw)
        live_writes_tsv(d, item, n)
        return d
    return f


# state_end: unit cases
_s, _e = DAY + dt.timedelta(seconds=100), DAY + dt.timedelta(seconds=140)
check(rb.state_end(_s, _e) == _e - dt.timedelta(seconds=2), 'state_end: no live writes -> 2 s before the next mark (the factorial\'s CONFIRM_BEFORE_S)')
check(rb.state_end(_s, _e, [_e - dt.timedelta(seconds=0.29)]) == _e - dt.timedelta(seconds=2), 'state_end: write 0.29 s before the mark -> still 2 s before it')
check(rb.state_end(_s, _e, [_e - dt.timedelta(seconds=5)]) == _e - dt.timedelta(seconds=5.25), 'state_end: an early write (5 s before the mark) -> 0.25 s before the write')
check(rb.state_end(_s, _e, [_s - dt.timedelta(seconds=7)]) == _e - dt.timedelta(seconds=2), 'state_end: the block\'s own write (before its settle) is ignored')
check(rb.state_end(_s, _s + dt.timedelta(seconds=1)) == _s, 'state_end: never before the window start')
import readout_factorial as rf  # noqa: E402
check(rb.STATE_END_MARGIN_S == rf.CONFIRM_BEFORE_S == rf.ENG_END_MARGIN_S, 'state_end margin = the factorial\'s 2 s end tolerance')

# the 1038 pattern: switches 76 ms before the next mark
SWE = ENG + switch_lines_early() + PROBE
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=SWE, images=0)])
check(v.get('submit') == 'GO', 'audit1: next block\'s SWITCH 76 ms before its mark (no live-writes.tsv) -> OK, judged (GO)', section(md, 'submit'))
v, md = run([with_writes('submit', 24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=SWE, images=0)])
check(v.get('submit') == 'GO', 'audit1: next block\'s SWITCH 76 ms before its mark, key written 0.29 s before it (live-writes.tsv) -> OK (GO)', section(md, 'submit'))
SWE5 = ENG + switch_lines_early(before=1.5) + PROBE
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=SWE5, images=0)])
check(v.get('submit') == 'GO', 'audit1: SWITCH 1.5 s before the next mark, no writes known -> inside the 2 s end tolerance, OK', section(md, 'submit'))
# wrong state inside the window still fails
SWS = ENG + switch_lines_early(stray=(5, 15.0, 'PAUSED')) + PROBE
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=SWS, images=0)])
check(v.get('submit', '').startswith('INVALID') and 'block 5 on' in section(md, 'submit'), 'audit1: a PAUSED switch 15 s into B block 5 (inside the window) -> INVALID', section(md, 'submit'))
SWS2 = ENG + switch_lines_early(stray=(4, 40 - 3.5, 'ENGAGED')) + PROBE
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=SWS2, images=0)])
check(v.get('submit', '').startswith('INVALID') and 'block 4 off' in section(md, 'submit'), 'audit1: an ENGAGED switch 3.5 s before the end of A block 4 (inside the window) -> INVALID', section(md, 'submit'))
SWF = ENG + switch_lines_early(before=0.076) + PROBE
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENG + [(t, l.replace('ENGAGED', 'X').replace('PAUSED', 'ENGAGED').replace('X', 'PAUSED')) for t, l in switch_lines_early()[1:]] + switch_lines_early()[:1], images=0)])
check(v.get('submit', '').startswith('INVALID') and 'not in the block' in section(md, 'submit'), 'audit1: states the wrong way round with early switches -> still INVALID', section(md, 'submit'))
early_case(lambda r: build(r, 'submit', n=24, lines=SWE), 'submit', NOW4, 0, 'audit1: SWITCH 76 ms before the next mark', contains='every closed block in its state')
early_case(with_writes('submit', 24, lines=SWE), 'submit', NOW4, 0, 'audit1: SWITCH 76 ms before the next mark, live-writes.tsv present', contains='every closed block in its state')
early_case(lambda r: build(r, 'submit', n=24, lines=ENG + switch_lines_early(stray=(2, 15.0, 'PAUSED'))), 'submit', NOW4, 3, 'audit1: PAUSED inside B block 2', contains='not in the block')


# k2trees: a spread window line of the next (B) block logged just before an A block's end -> no leak; mid-block -> leak
def vb_tail(off_k, before):
    marks, pat = schedule('k2trees', 20, 40)
    bl = [(lab, t) for lab, t in marks if lab.startswith('block')]
    t_end = bl[off_k][1]   # the mark after A block off_k (1-based off_k -> index off_k is the next block)
    return [(t_end - before, vb_lines()[0][1])]


assert schedule('k2trees', 20, 40)[1][0] == 'off'
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines() + vb_tail(1, 0.05), **K2)])
want(v, md, 'k2trees', 'GO (TreesByLimit default on)', 'audit1: a spread line 50 ms before the end of A block 1 (after the next key write) -> not a leak')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines() + vb_tail(1, 10.0), **K2)])
check(v.get('k2trees', '').startswith('INVALID') and 'A blocks [1]' in section(md, 'k2trees'), 'audit1: a spread line 10 s before the end of A block 1 (inside the window) -> INVALID leak', section(md, 'k2trees'))


# ---- aa1 (2026-12-09): A/A validity on the primary metric only (lrp 1159 aborted on rt A/A -0.491 with frame interval -0.022)
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, aa_rt_shift=-0.49)])
check(v.get('submit') == 'GO' and 'NOISY, not judged' in section(md, 'submit'), 'aa1: submit, rt A/A drift -0.49 with the frame interval inside -> judged (GO), rt labelled noisy', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, aa_shift=0.9)])
check(v.get('submit', '').startswith('INVALID') and 'primary metric' in section(md, 'submit'), 'aa1: submit, frame interval A/A drift 0.9 > 0.5 -> INVALID', section(md, 'submit'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), aa_rt_shift=0.4, **K2)])
check(v.get('k2trees', '').startswith('INVALID') and 'primary metric' in section(md, 'k2trees'), 'aa1: k2trees (primary = rt cycles), rt A/A drift 0.4 -> INVALID', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), aa_shift=0.9, **K2)])
check(v.get('k2trees', '').startswith('GO') and 'frame interval (secondary here) NOISY' in section(md, 'k2trees'), 'aa1: k2trees, frame interval A/A drift 0.9 (secondary there) -> judged, labelled noisy', section(md, 'k2trees'))
CUMA = dict(lines=ENG, mission='census_f4_germany_f2.miz', ofxr=True)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 20.0), rt=(19.0, 17.8), aa_rt_shift=0.45, **CUMA)])
check(v.get('cum_ramp', '').startswith('NOT RESOLVED') and 'NOISY' in section(md, 'cum_ramp'), 'aa1: cum, rt noisy and only rt lower -> NOT RESOLVED, no CYCLES ONLY', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 19.0), aa_rt_shift=0.45, **CUMA)])
check(v.get('cum_ramp', '').startswith('GO') and 'noisy, not judged' in section(md, 'cum_ramp'), 'aa1: cum, rt noisy, frame interval faster -> GO on the primary', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 19.0), **CUMA)])
check(not v.get('cum_ramp', '').startswith('GO'), 'aa1: cum, rt NOT noisy and not lower -> no GO (both endpoints still needed when rt is valid)', section(md, 'cum_ramp'))

# ---- cap1 (2026-12-09): a capped A/A (pilot FG regime at 90/3) -> cum_* read on the headroom, submit / srvspan INVALID
CAPV = ' verdict=capped 30.0 fps = 90/3 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)'
CAPC = dict(lines=ENG, mission='census_f4_germany_f2.miz', verdict=CAPV, ft=(33.33, 33.33), sd=0.03, ofxr=True)
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), **CAPC)])
want(v, md, 'cum_ramp', 'GO (headroom under the FG cap)', 'cap1: capped, render thread -1.2 ms, GPU busy same, interval same')
check('capped: frame interval cannot move' not in section(md, 'cum_ramp') and 'HEADROOM' in section(md, 'cum_ramp') and 'DCS GPU busy per app frame' in section(md, 'cum_ramp'),
      'cap1: cum capped: headroom note + table, not an INVALID', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 22.0), **CAPC)])
want(v, md, 'cum_ramp', 'NOT RESOLVED', 'cap1: capped, render thread unchanged -> NOT RESOLVED (no frame-interval GO possible)')
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), gpu=70, gpu_b=76, **CAPC)])
want(v, md, 'cum_ramp', 'NOT RESOLVED', 'cap1: capped, render thread lower but DCS GPU busy +2 ms (CPU bought with GPU)')
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 23.0), **CAPC)])
want(v, md, 'cum_ramp', 'KILL', 'cap1: capped, render-thread cycles higher (lower bound > 0)')
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), aa_rt_shift=0.45, **CAPC)])
want(v, md, 'cum_ramp', 'INVALID', 'cap1: capped -> the primary is the render thread: its A/A drift 0.45 > 0.30 is INVALID')
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM)])
want(v, md, 'cum_ramp', 'GO', 'cap1: uncapped cum keeps the old rules (GO on both endpoints)')
check('cap check: 0 perf line(s)' in section(md, 'cum_ramp') or 'not decided' in section(md, 'cum_ramp'), 'cap1: lines without a verdict -> cap check not decided', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(33.33, 33.33), rt=(19.0, 17.0), lines=ENGS, images=0, verdict=CAPV, sd=0.03)])
want(v, md, 'submit', 'INVALID', 'cap1: submit (frame-interval endpoint) with a capped A/A -> INVALID')
check('capped: frame interval cannot move' in section(md, 'submit'), 'cap1: submit INVALID names the cap', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, verdict=' verdict=capped 45.0 fps = 90/2 (0 s GPU, 0 CPU, 2 capped, 0 mixed of 2)', busy=97)])
want(v, md, 'submit', 'GO', 'cap1: "capped 45 = 90/2" with the render thread 97 % busy (submit 1038) is CPU-bound, not a cap')
early_case(lambda r: build(r, 'submit', n=24, lines=ENGS, verdict=CAPV), 'submit', NOW4, 3, 'cap1: capped A/A -> ABORT', contains='capped: frame interval cannot move')


def cum_cap_builder(r):
    return build(r, 'cum_ramp', n=24, lines=ENGS, verdict=CAPV)     # rev12: the full worker log (the per-block checks run in flight)


early_case(cum_cap_builder, 'cum_ramp', NOW4, 0, 'cap1: capped cum -> no abort, read on the headroom', contains='read on the headroom')

# ---- review rev1 (2026-12-09)
# #17: a cum guard without data cannot pass
_capc_nofx = dict(CAPC, ofxr=False)
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), **_capc_nofx)])
check(v.get('cum_ramp', '').startswith('NOT RESOLVED') and 'no OFXR cadence records' in section(md, 'cum_ramp') and 'guard cannot pass' in section(md, 'cum_ramp'),
      'rev1 #17: capped cum, render thread -1.2 ms but NO OFXR cadence records -> NOT RESOLVED (the 3X / cadence guards cannot pass; old reader: GO)', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, ofxr=False))])
check(v.get('cum_ramp', '').startswith('NOT RESOLVED') and 'cadence (subs per app frame) not measured' in section(md, 'cum_ramp'),
      'rev1 #17: uncapped cum faster on both endpoints but no FG cadence data -> NOT RESOLVED (old reader: GO)', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), **CAPC)])
check(v.get('cum_ramp', '').startswith('GO (headroom') and 'contrasts of the render-thread' not in section(md, 'cum_ramp'),
      'rev1 #17: capped cum with cadence data: pair / quad agreement read on the render thread (both -1.2 ms) -> GO (headroom)', section(md, 'cum_ramp'))
# #19: the primary (render thread) missing in the A/A is INVALID, not a 0.0 drift
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), no_aa_rt=True, **K2)])
check(v.get('k2trees', '').startswith('INVALID') and 'cannot be judged on the primary metric' in section(md, 'k2trees'),
      'rev1 #19: k2trees (primary = render thread) without rt_us/f in the A/A -> INVALID (old reader: 0.0 drift, GO)', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, no_aa_rt=True)])
check(not v.get('submit', '').startswith('INVALID') and 'render thread - vs - ms (-)' in section(md, 'submit'),
      'rev1 #19: submit (primary = frame interval) without rt in the A/A: not INVALID, the rt drift printed n/a (not +0.000)', section(md, 'submit'))
# ---- rev2 (2026-12-09 evening): exitrule 'unresolved' (no "DCS closed normally" note, WER not readable, no start time)
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, close=None)])
check(v.get('submit') == 'NOT RESOLVED' and 'exit not proven clean (no rig close note' in section(md, 'submit') and 'the statistics alone said GO' in section(md, 'submit'),
      'rev2: submit GO with no rig close note (exit unresolved) -> NOT RESOLVED "exit not proven clean"', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, close='DCS closed in the cleanup')])
check(v.get('submit') == 'NOT RESOLVED' and 'cleanup' in section(md, 'submit'), 'rev2: submit GO with a cleanup close -> NOT RESOLVED', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, close=None, exit_ok=False)])
check(v.get('submit') == 'NOT RESOLVED' and 'exit not proven clean' in section(md, 'submit'), 'rev2: submit, open dcs.log and no close note (unresolved, not report) -> NOT RESOLVED', section(md, 'submit'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=KIL, images=0, close=None)])
want(v, md, 'submit', 'NO-GO', 'rev2: KILLED line with the exit unresolved stays NO-GO (not a pass, not capped)')
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, close='DCS did not close in 90 s: killed')])
want(v, md, 'submit', 'NO-GO', 'rev2 control: the rig killed DCS -> bad exit, NO-GO (evidence, not unresolved)')
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), close=None, **CUM)])
check(v.get('cum_ramp') == 'NOT RESOLVED' and 'exit not proven clean' in section(md, 'cum_ramp'), 'rev2: cum_ramp GO (uncapped) with the exit unresolved -> NOT RESOLVED', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), close=None, **CAPC)])
check(v.get('cum_ramp') == 'NOT RESOLVED' and 'the statistics alone said GO (headroom under the FG cap)' in section(md, 'cum_ramp'),
      'rev2: cum_ramp GO (headroom under the FG cap) with the exit unresolved -> NOT RESOLVED', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 20.6), rt=(19.0, 19.6), close=None, **CUM)])
want(v, md, 'cum_ramp', 'KILL', 'rev2: cum slower with the exit unresolved stays KILL')
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), close=None, **K2)])
check(v.get('k2trees') == 'NOT RESOLVED' and 'exit not proven clean' in section(md, 'k2trees') and 'the statistics alone said GO' in section(md, 'k2trees'),
      'rev3 #2: k2trees reads the exit now (bad exit = KILL): its GO with the exit unresolved -> NOT RESOLVED (rev2: GO kept)', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)])
check(v.get('submit') == 'GO' and 'exit not proven clean' not in section(md, 'submit'), 'rev2 control: "DCS closed normally" note -> clean, GO, no note', section(md, 'submit'))
# #18: the two-sided t is exact past 10 df
b = r5.bounds([0.1 * ((-1) ** k) + 0.01 * k for k in range(16)])
_sd = b['sd'] / 4.0
check(abs((b['up2'] - b['mean']) / _sd - 2.131) < 1e-6, f'rev1 #18: 16 pairs (15 df) use t 2.131 for the two-sided interval (old: 2.042), got {(b["up2"] - b["mean"]) / _sd:.4f}')

# ---- rev3 (review 2, 2026-12-09 night): the exit is read first; a bad exit of a lever item is never hidden
CRASH = ('dcs.20261208-133000.crash', 'crash\n')
v, md = run([lambda r: write(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), *CRASH)])
check(v.get('k2trees') == 'KILL' and 'crash file' in section(md, 'k2trees'), 'rev3 #2: k2trees GO statistics with a crash file -> KILL (was GO: bad exit ignored)', section(md, 'k2trees'))
v, md = run([lambda r: write(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, fgt=[(T_AA + 200, T_AA + 2000)]), *CRASH)])
check(v.get('submit') == 'NO-GO' and 'the read-out alone said NO DATA' in section(md, 'submit') and 'crash file' in section(md, 'submit'),
      'rev3 #4: submit with pairs dropped (NO DATA) and a crash file -> NO-GO, evidence printed (was NO DATA)', section(md, 'submit'))


def skew_crash(r):
    skew(r)
    write(r5.glob.glob(os.path.join(r, 'submit_submit_*'))[0], *CRASH)


v, md = run([skew_crash])
check(v.get('submit') == 'NO-GO' and 'the read-out alone said NOT RESOLVED' in section(md, 'submit'),
      'rev3 #4: submit drop skew (NOT RESOLVED) + crash file -> NO-GO (was NOT RESOLVED)', section(md, 'submit'))
v, md = run([lambda r: write(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0, aa_shift=1.2), *CRASH)])
check(v.get('submit') == 'NO-GO' and 'the read-out alone said INVALID' in section(md, 'submit'), 'rev3 #4: submit A/A drift (INVALID) + crash file -> NO-GO', section(md, 'submit'))
v, md = run([lambda r: write(build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), fgt=[(T_AA + 200, T_AA + 2000)], **CUM), *CRASH)])
check(v.get('cum_ramp') == 'KILL' and 'crash file' in section(md, 'cum_ramp'), 'rev3 #4: cum_ramp NO DATA (pairs dropped) + crash file -> KILL (was NO DATA)', section(md, 'cum_ramp'))
v, md = run([lambda r: write(build(r, 'srvspan', n=24, ft=(20.0, 20.0), rt=(19.0, 19.0)), *CRASH)])
check(v.get('srvspan', '').startswith('REPORT') and 'exit evidence (exit1 rule)' in section(md, 'srvspan') and 'printed only' in section(md, 'srvspan'),
      'rev3: srvspan (REPORT item) with a crash file: REPORT kept, the evidence printed', section(md, 'srvspan'))


def nolog(r):
    d = build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0)
    os.remove(os.path.join(d, 'dcs.log'))


v, md = run([nolog])
check(v.get('submit') == 'NOT RESOLVED' and 'no dcs.log' in section(md, 'submit'), 'rev3 #3: submit GO without dcs.log -> NOT RESOLVED "exit not proven clean (no dcs.log)" (was GO: nolog passed)', section(md, 'submit'))
check('heavy items (submit, mtlock, srvspan) get NO mission check' in r5.__doc__, 'rev3 #3: the docstring says the heavy items are not mission-checked (--heavy-mission unused)')

# ---- rev4 (review 3, 2026-12-09 night): crash / not-running rig errors pass to the exit verdict; mission override skipped on KILL
CRASH_PATH = 'D:\\DCS-logs\\dcs.20261209-153012.crash'
ERR_CRASH = f'DCS crashed during the flight ({CRASH_PATH})'
ERR_LOAD = 'DCS exited during the mission load'
ERR_NOTRUN = 'DCS not running at stop (the flight did not end with DCS running)'


def set_rj(d, **kv):
    p = os.path.join(d, 'run.json'); j = json.load(open(p, encoding='utf-8')); j.update(kv); write(d, 'run.json', j)
    return d


v, md = run([lambda r: set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error=ERR_CRASH, crash=CRASH_PATH)])
check(v.get('k2trees') == 'KILL' and 'read through to its exit' in section(md, 'k2trees') and 'aborted by the rig' not in section(md, 'k2trees'),
      'rev4 #1: k2trees, run.json "DCS crashed during the flight (...)" + crash -> KILL (was NO DATA (aborted))', section(md, 'k2trees'))
v, md = run([lambda r: set_rj(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0), error=ERR_CRASH, crash=CRASH_PATH)])
check(v.get('submit') == 'NO-GO', 'rev4 #1: submit crash error + crash -> NO-GO (its bad-exit verdict, was NO DATA (aborted))', section(md, 'submit'))
v, md = run([lambda r: write(set_rj(build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM), error=ERR_NOTRUN, stopError='not running at stop'), *CRASH)])
check(v.get('cum_ramp') == 'KILL' and 'stopError: not running at stop' in section(md, 'cum_ramp'),
      'rev4 #1: cum_ramp stopError "not running at stop" + crash file -> KILL (was NO DATA (aborted))', section(md, 'cum_ramp'))


def crash_before_load(r, flown='[D3D]\nSubmitThread=1\n'):
    d = arm_dir(r, 'k2trees', 'k2trees', error=ERR_LOAD)
    dcslog(d, 'x.miz', mission_line=False)
    write(d, *CRASH)
    if flown is not None:
        write(d, 'engine-ini-flown.ini', flown)     # the rig copies it before the DCS start
    return d


v, md = run([crash_before_load])
check(v.get('k2trees') == 'NO DATA (crashed before the lever was switched)' and 'no "loadMission" line' in section(md, 'k2trees')
      and 'DCS died during the mission load' in section(md, 'k2trees') and 'D3D.BillboardVbSpread=0 absent from engine-ini-flown.ini' in section(md, 'k2trees')
      and 'not applied: crashed before the lever was switched' in section(md, 'k2trees') and 'read through to its exit' in section(md, 'k2trees'),
      'rev5 #3: k2trees "DCS exited during the mission load", crash file, no loadMission line, lever off at start -> NO DATA "crashed before the lever '
      'was switched", evidence printed (rev4: KILL)', section(md, 'k2trees'))
v, md = run([lambda r: crash_before_load(r, '[D3D]\nBillboardVbSpread=256\nBillboardPack=272\n')])
check(v.get('k2trees') == 'KILL' and 'already on at the start' in section(md, 'k2trees') and 'not applied: the exit verdict is a KILL' in section(md, 'k2trees'),
      'rev5 #3: the same mission-load crash with the lever already on in the flown ini -> KILL (the lever was on when DCS died)', section(md, 'k2trees'))
v, md = run([lambda r: crash_before_load(r, None)])
check(v.get('k2trees') == 'KILL' and 'not shown off' in section(md, 'k2trees'),
      'rev5 #3: the same mission-load crash without engine-ini-flown.ini (start state unknown) -> KILL kept', section(md, 'k2trees'))
_LOC = lambda h, m=0: dt.datetime(2026, 12, 8, h, m, tzinfo=dt.timezone.utc).astimezone().replace(tzinfo=None)   # dcs.log stamps are UTC


def crash_writes(r, on_after_death, crash_before_write=False):
    """k2trees flown up to the A/A, crashed during the flight; its last dcs.log line 13:00 UTC; the first on-write before / after
    that (local time); crash_before_write = the crash file's mtime 5 min before the first on-write (the rev6 "proof" case)."""
    d = crash_before_load(r)
    dcslog(d, 'census_f4_germany_f2.miz')
    rj = json.load(open(os.path.join(d, 'run.json'), encoding='utf-8')); rj['error'] = ERR_CRASH; rj['crash'] = CRASH_PATH; write(d, 'run.json', rj)
    t_on = _LOC(13) + dt.timedelta(minutes=10 if on_after_death else -10)
    write(d, 'live-writes.tsv', 'time\tfile\tsetting\n' + f'{(t_on - dt.timedelta(minutes=2)).isoformat()}\tx.ini\t[D3D] BillboardVbSpread=0, BillboardPack=0\n'
          + f'{t_on.isoformat()}\tx.ini\t[D3D] BillboardVbSpread=256, BillboardPack=272\n')
    if crash_before_write:
        p = os.path.join(d, CRASH[0]); ts_ = (t_on - dt.timedelta(minutes=5)).timestamp(); os.utime(p, (ts_, ts_))
    return d


# rev8 (exitrule REVIEW 7): only a mission-load crash is placed before the lever; a crash during the flight keeps its KILL whatever
# its timing (rev6: the crash file's mtime before the first on-write read NO DATA (crashed before))
for kw, what in ((dict(on_after_death=True), 'DCS\'s last dcs.log line 10 min before the first on-write'),
                 (dict(on_after_death=True, crash_before_write=True), 'the crash file\'s mtime 5 min before the first on-write (rev6: NO DATA)'),
                 (dict(on_after_death=False), 'the first on-write before DCS died')):
    v, md = run([lambda r, kw=kw: crash_writes(r, **kw)])
    check(v.get('k2trees') == 'KILL' and 'not a mission-load crash' in section(md, 'k2trees'),
          f'rev8: k2trees crash during the flight, {what} -> KILL (not a mission-load crash)', section(md, 'k2trees'))
# rev6 #2: [D3D] SubmitThread=1 at the start installs the submission thread's hooks whatever SubmitThreadPause says
SUB_LOAD = lambda flown: (lambda r: write(set_rj(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0), error=ERR_LOAD),
                                          'engine-ini-flown.ini', flown) and write(r5.glob.glob(os.path.join(r, 'submit_submit_*'))[0], *CRASH))
v, md = run([SUB_LOAD('[D3D]\nSubmitThread=1\nSubmitThreadPause=1\n')])
check(v.get('submit') == 'NO-GO' and 'D3D.SubmitThread=1 in engine-ini-flown.ini' in section(md, 'submit'),
      'rev6 #2: submit, SubmitThreadPause 1 (off) but SubmitThread 1 at the start -> the lever is on at the start, NO-GO kept (rev5: NO DATA (crashed before))',
      section(md, 'submit'))
v, md = run([SUB_LOAD('[D3D]\nSubmitThreadPause=1\n')])
check(v.get('submit') == 'NO DATA (crashed before the lever was switched)' and 'D3D.SubmitThread=0 absent from engine-ini-flown.ini = module default 0' in section(md, 'submit'),
      'rev6 #2 control: SubmitThread absent (module default 0) and the pause 1 -> off at the start, NO DATA (crashed before)', section(md, 'submit'))
check(r5.item_lever(type('C', (), {'plan_keys': {'submit_pause': dict(kind='engine', section='D3D', key='SubmitThreadPause', off='1', on='0')}})(),
                    {'keys': ['submit_pause']}).get('D3D.SubmitThread') == dict(off='0', on='1', ini='engine', absent='0'),
      'rev6 #2: item_lever adds D3D.SubmitThread (off 0, absent 0) to every item with submit_pause (submit, cum_ramp, cum_move)')
v, md = run([lambda r: write(set_rj(build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS, images=0), error=ERR_LOAD), 'engine-ini-flown.ini', '[D3D]\nSubmitThread=1\n')
             and write(r5.glob.glob(os.path.join(r, 'submit_submit_*'))[0], *CRASH)])
check(v.get('submit') == 'NO-GO' and 'D3D.SubmitThreadPause=0 absent from engine-ini-flown.ini = module default 0' in section(md, 'submit'),
      'rev5 #3: submit with no SubmitThreadPause write: the module default 0 = ENGAGED at the start (inverted key) -> NO-GO kept', section(md, 'submit'))
v, md = run([lambda r: write(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **dict(K2, mission='heavy_germany_f4.miz')), *CRASH)])
check(v.get('k2trees') == 'KILL' and 'not applied: the exit verdict is a KILL' in section(md, 'k2trees'),
      'rev4 #1: k2trees on another mission with a crash file -> KILL, the mission note printed (was NO DATA)', section(md, 'k2trees'))
v, md = run([lambda r: build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **dict(K2, mission='heavy_germany_f4.miz'))])
check(v.get('k2trees') == 'NO DATA', 'rev4 #1 control: k2trees on another mission, clean exit -> NO DATA (mission)', section(md, 'k2trees'))
v, md = run([lambda r: write(set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error='VRAM gate: 900 MB free; ' + ERR_CRASH), *CRASH)])
check(v.get('k2trees') == 'NO DATA (VRAM)', 'rev4 #1 control: VRAM gate error with the crash -> NO DATA (VRAM)', section(md, 'k2trees'))
v, md = run([lambda r: write(set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2),
                                    error='watchdog ABORT (INVALID): FLY not reached (no "WWT (Main): <aircraft>" line in dcs.log)'), *CRASH)])
check(v.get('k2trees', '').startswith('INVALID (watchdog'), 'rev4 #1 control: a watchdog error with a crash file stays INVALID (watchdog)', section(md, 'k2trees'))
v, md = run([lambda r: set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2, close='DCS was not running at stop'),
                              error=ERR_NOTRUN, stopError='not running at stop')])
check(v.get('k2trees') == 'NO DATA (aborted)', 'rev4 #1 control: "not running at stop" without evidence (exit unresolved) -> NO DATA (aborted)', section(md, 'k2trees'))
v, md = run([lambda r: set_rj(build(r, 'srvspan', n=24, ft=(20.0, 20.0), rt=(19.0, 19.0)), error=ERR_CRASH, crash=CRASH_PATH)])
check(v.get('srvspan') == 'NO DATA (aborted)' and 'exit evidence (exit1 rule)' in section(md, 'srvspan'),
      'rev4 #1 control: srvspan (REPORT item) crash error -> NO DATA (aborted), evidence printed', section(md, 'srvspan'))
# ---- rev4 #2: a read-out that raises on a bad-exit lever item gives the bad-exit verdict
_ri = r5._read_item


def _raise(*a, **k):
    raise KeyError('ft')


r5._read_item = _raise
try:
    v, md = run([lambda r: set_rj(build(r, 'cum_move', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM), error=ERR_CRASH, crash=CRASH_PATH),
                 lambda r: build(r, 'srvspan', n=24, ft=(20.0, 20.0), rt=(19.0, 19.0))])
finally:
    r5._read_item = _ri
check(v.get('cum_move') == 'KILL' and "KeyError: 'ft'" in section(md, 'cum_move'), 'rev4 #2: cum_move read-out raises, bad exit -> KILL with the exception noted (was ERROR)', section(md, 'cum_move'))
check(v.get('srvspan') == 'ERROR', 'rev4 #2 control: srvspan read-out raises, clean exit -> ERROR (re-raised)', section(md, 'srvspan'))
# ---- rev5 #4: a read-out exception still collects the item's arms (the rig error is not lost)
_rit = r5.read_item


def _raise2(c, it):
    raise KeyError('x')


r5.read_item = _raise2
try:
    v, md = run([lambda r: set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error='VRAM gate: 900 MB free')])
finally:
    r5.read_item = _rit
check(v.get('k2trees') == 'NO DATA (VRAM)' and 'aborted by the rig: VRAM gate' in section(md, 'k2trees') and "KeyError: 'x'" in section(md, 'k2trees')
      and 'k2trees_k2trees_' in section(md, 'k2trees'), 'rev5 #4: read_item raises: the arm is still collected, its rig error read (was ERROR, no arm)', section(md, 'k2trees'))
# ---- rev5 #1: frozen / awake / VR start errors pass only with hard evidence; "DCS is gone ..." passes
ERR_FROZEN = 'DCS frozen (no perf line for 30 s): arm aborted'
v, md = run([lambda r: write(set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error=ERR_FROZEN, awakeAbort='frozen',
                                    frozenWhy='no perf line for 30 s'), *CRASH)])
check(v.get('k2trees') == 'KILL' and 'hard evidence: crash file' in section(md, 'k2trees'), 'rev5 #1: frozen + crash file (hard evidence) -> read through, KILL', section(md, 'k2trees'))
v, md = run([lambda r: set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error=ERR_FROZEN, awakeAbort='frozen',
                              frozenWhy='no perf line for 30 s', cleanupKilled=True)])
check(v.get('k2trees') == 'NO DATA (aborted)' and 'no hard evidence' in section(md, 'k2trees'),
      'rev5 #1: frozen + cleanupKilled only (the rig\'s own kill) -> NO DATA (aborted), not a KILL', section(md, 'k2trees'))
v, md = run([lambda r: set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error='VR start failed (layers 0)', cleanupKilled=True)])
check(v.get('k2trees') == 'NO DATA (aborted)', 'rev5 #1: VR start failed + cleanupKilled only -> NO DATA (aborted)', section(md, 'k2trees'))
v, md = run([lambda r: write(set_rj(build(r, 'k2trees', n=20, ft=(20.0, 19.8), rt=(19.0, 19.8), lines=vb_lines(), **K2), error='DCS is gone during the schedule'), *CRASH)])
check(v.get('k2trees') == 'KILL' and 'read through to its exit' in section(md, 'k2trees'), 'rev5 #1: "DCS is gone during the schedule" + crash file -> KILL (rev4: NO DATA (aborted))', section(md, 'k2trees'))

# ---- rev10 (review 9): cum_* final read repeats the watchdog's engagement checks (the 1209 cum starts never switched the worker)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM)])
check(v.get('cum_ramp') == 'GO' and 'Cheeky DcsTransportWorker: 11 applied line(s), every clean block in its state' in section(md, 'cum_ramp')
      and 'ran in every clean B block, not in any clean A block' in section(md, 'cum_ramp')
      and 'submission thread: ' in section(md, 'cum_ramp'), 'rev10/rev11: cum, reload + a1v-format worker lines (engaged / not used: key off / focus evaluations) + SWITCH lines -> proceeds (GO), engagement noted', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), cum_ck='none', **CUM)])
check(v.get('cum_ramp', '').startswith('INVALID') and 'Cheeky DcsTransportWorker: no "DCS Control live reload: applied DcsTransportWorker=1"' in section(md, 'cum_ramp'),
      'rev10: cum, Cheeky loaded but no reload line -> INVALID naming the worker (was GO)', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_move', ft=(20.0, 19.0), rt=(19.0, 17.8), cum_ck='nolog', **dict(CUM, mission='census_germany_low.miz'))])
check(v.get('cum_move', '').startswith('INVALID') and 'no Cheeky log lines in this start' in section(md, 'cum_move'),
      'rev10: cum_move, no Cheeky log (DLSS 5 off) -> INVALID naming the worker', section(md, 'cum_move'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), cum_ck='skip_off', **CUM)])
check(v.get('cum_ramp', '').startswith('INVALID') and 'Cheeky DcsTransportWorker: not in the block\'s state: block 4 off: worker on' in section(md, 'cum_ramp'),
      'rev10: cum, the worker never switched back off (A blocks with the worker on) -> INVALID per block', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), cum_ck='old', **CUM)])
check(v.get('cum_ramp', '').startswith('INVALID') and 'never switched on' in section(md, 'cum_ramp'),
      'rev10: cum, the reload lines belong to an earlier DCS start (cut by rb2.cheeky_cut) -> INVALID', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, lines=ENG + [(T_AA - 4, 'd3d submit: SWITCH seq=1 state=PAUSED qpc=1 qpc_hz=10000000 frame=10 (x)')]))])
check(v.get('cum_ramp', '').startswith('INVALID') and 'submission thread: window not in the block\'s state' in section(md, 'cum_ramp'),
      'rev10: cum, the submission window never ENGAGED in the B blocks -> INVALID naming the submission thread', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, lines=SWL))])
check(v.get('cum_ramp', '').startswith('INVALID') and 'no "d3d submit: ENGAGED" line' in section(md, 'cum_ramp'),
      'rev10: cum, no "d3d submit: ENGAGED" line -> INVALID', section(md, 'cum_ramp'))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, lines=NOI))])
check(v.get('cum_ramp', '').startswith('INVALID') and 'not installed' in section(md, 'cum_ramp'), 'rev10: cum, "d3d submit: not installed" -> INVALID', section(md, 'cum_ramp'))

# ---- rev11 (review 10, silent pass): "applied" only says the key was read; the worker must RUN in every clean B block
B5 = T_AA + 90 + 4 * 40          # block 5 (on), after block 4 (off); window [B5 + 6, B5 + 40 - margin]
B4 = T_AA + 90 + 3 * 40          # block 4 (off)


def cum11(**kw):
    return lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, **kw))


def want11(v, md, what, *needles):
    s = section(md, 'cum_ramp')
    check(v.get('cum_ramp', '').startswith('INVALID') and all(n in s for n in needles), f'rev11: {what} -> INVALID naming it (got {v.get("cum_ramp")})', s)


v, md = run([cum11(ck_drop=lambda t, x: x.startswith('DCS transport worker engaged') and abs(t - (B5 + 0.8)) < 0.01)])
want11(v, md, 'no "engaged" line before B block 5 (the key was applied, the worker did not take over)', 'block 5 on: last line "not used: key off"')
v, md = run([cum11(ck_drop=lambda t, x: x.startswith('DCS transport worker engaged'))])
want11(v, md, 'no "engaged" line in the whole start (applied lines only: the 1209 silent pass)', 'no "DCS transport worker engaged" line in this start')
v, md = run([cum11(ck_add=[(B5 + 3, 'DCS transport worker not used: NGX transport parameters unavailable; DLSS evaluation on the render thread')])])
want11(v, md, '"not used: <other reason>" in B block 5', 'block 5 on: last line "not used: NGX transport parameters unavailable" (not the key')
v, md = run([cum11(ck_add=[(B4 + 10 + k, ck_eval(90, 9000 + k)) for k in range(5)])])
want11(v, md, 'focus evaluations off the render thread inside A block 4', 'block 4 off: 450 focus evaluations off the render thread inside (5 line(s))')
v, md = run([cum11(ck_drop=lambda t, x: 'focus evaluations off the render thread' in x and B5 < t <= B5 + 40)])
want11(v, md, 'zero focus evaluations inside B block 5 (engaged, then nothing ran)', 'block 5 on: 0 focus evaluations off the render thread inside')

# ---- rev12 (review 11): the worker's own failure lines inside the blocks = KILL (as a1live); outside = note; DLSS 5 latch = named note
def want12(v, md, verdict, what, *needles, item='cum_ramp'):
    s = section(md, item)
    check(v.get(item, '').startswith(verdict) and all(n in s for n in needles), f'rev12: {what} -> {verdict} (got {v.get(item)})', s)


B_END = T_AA + 90 + 16 * 40 + 80     # the fixture's "end" mark (16 blocks): the last block ends there
v, md = run([cum11(ck_add=[(B5 + 20, CK_GAVEUP_L)])])
want12(v, md, 'KILL', 'the real "a deferred done waiter gave up" line inside B block 5', 'in block 5 on', "kill: DCS transport worker: a deferred done waiter gave up after 60 s")
v, md = run([cum11(ck_add=[(B5 + 20, CK_STOP_L)] + [(B5 + 20.5 + k, CK_LATCHED_L) for k in range(1)])])
want12(v, md, 'KILL', 'the real "stopped for this session" line (+ the "not used: stopped after a failure" route line) inside B block 5 (was INVALID)',
       'kill: DCS transport worker stopped for this session: private D3D12 device removed')
v, md = run([cum11(ck_add=[(B5 + 20, CK_STOP_L)], aa_shift=2.0)])
want12(v, md, 'KILL', 'a worker stop inside B block 5 in a start whose A/A drifted (INVALID) -> the KILL is read first, not hidden', 'kill: DCS transport worker stopped')
# rev15: a real give-up line comes from the worker's ~1 s line, which runs only while the worker is used: a waiter of B block 3
# that runs out in A block 4 is logged at the next key-on period, block 5 (was: placed in A block 4 at +0.2 s, where a real
# log cannot have it). The KILL stands; the line names "a B block up to 60 s before" as the waiter's possible source
v, md = run([cum11(ck_add=[(B5 + 1.0, CK_GAVEUP_L)])])
want12(v, md, 'KILL', 'a give-up of B block 3\'s waiter logged at the next key-on period (B block 5, +1 s) is inside the blocks', 'in block 5 on',
       'logged at the next key-on period after its waiter ran 60 s: the waiter may have started in a B block up to 60 s before')
check('the waiter may have started in block 3 on' not in section(md, 'cum_ramp'), 'rev15: the give-up line names no single source block', section(md, 'cum_ramp'))
v, md = run([cum11(ck_add=[(B_END + 20, CK_STOP_L)])])
want12(v, md, 'GO', 'a worker stop line after the last block (post / exit) -> note only, the verdict stands', 'AFTER the last block', 'no block was measured with it', 'stopped for this session')
# rev15: the place rule only (synthetic: this fixture's worker is off before block 1, so a real log has no give-up there; it
# could only come from a start whose worker was on at the start, which the engagement check refuses)
v, md = run([cum11(ck_add=[(T_AA + 30, CK_GAVEUP_L)])])
want12(v, md, 'GO', 'a worker give-up line in the A/A (before block 1) -> note only (place rule, synthetic)', 'BEFORE the first block')
check('no block was measured with it' not in section(md, 'cum_ramp'),
      'rev13: a failure line before the first block does not say "no block was measured with it" (every block came after it)', section(md, 'cum_ramp'))
# rev13 (review 12 #4): the KILL wording names the line, its block and the set's other levers; the skipped engagement problems are printed
v, md = run([cum11(ck_add=[(B5 + 20, CK_GAVEUP_L)])])
want12(v, md, 'KILL', 'the KILL wording', "KILL for the set: the worker's own failure line 'DCS transport worker: a deferred done waiter gave up after 60 s",
       'in block 5 on', 'its interaction with another lever of the set (e.g. SubmitThreadPause)')
v, md = run([cum11(ck_add=[(B5 + 20, CK_GAVEUP_L)], cum_ck='skip_off')])
want12(v, md, 'KILL', 'a worker failure in a start whose engagement also failed (the worker on in A blocks): KILL, the engagement problem printed',
       'engagement problems of the start (printed only, the KILL is read first)', 'block 4 off: worker on')
v, md = run([cum11(ck_add=[(B_END + 40, CK_NRLATCH_L), (B_END + 41, 'DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures')])])
want12(v, md, 'GO', 'Cheeky\'s DLSS 5 latch at the exit ("DLSS-NR stopped for this session") -> not INVALID / KILL, a note under its own name',
       'DLSS 5 (DLSS-NR) failure latch, Cheeky\'s DLSS 5, not the transport worker (1 line(s))', 'outside the blocks')
check('Cheeky transport worker failure' not in section(md, 'cum_ramp') and 'kill:' not in section(md, 'cum_ramp'),
      'rev12: the DLSS 5 latch is never read as a worker failure (rev11\'s "stopped for this session" pattern matched it)', section(md, 'cum_ramp'))
# rev13 (review 12 #3): a DLSS 5 latch inside the blocks: only the blocks fully before its block are judged
v, md = run([cum11(ck_add=[(B5 + 20, CK_NRLATCH_L)])])
want12(v, md, 'NOT RESOLVED', 'the DLSS 5 latch inside B block 5 (4 blocks before it: fewer pairs than the minimum 6) -> NOT RESOLVED naming the latch, not a worker failure',
       'DLSS 5 (DLSS-NR) latch inside the blocks', 'in block 5 on', 'only the 4 block(s) fully before it are judged', 'NOT RESOLVED, the DLSS 5 latch cut the start')
check('kill:' not in section(md, 'cum_ramp') and 'Cheeky transport worker failure' not in section(md, 'cum_ramp'),
      'rev13: the DLSS 5 latch inside the blocks is never a worker KILL', section(md, 'cum_ramp'))
v, md = run([cum11(ck_add=[(B5 + 20, CK_NRLOST_L)])])
want12(v, md, 'KILL', 'the DLSS 5 latch with deviceRemovedReason=0x887A0005 (device removed) inside B block 5, too few pairs before it -> KILL naming it',
       'device lost: 0x887A0005', 'KILL, the latch says the device was lost')
B15 = T_AA + 90 + 14 * 40          # block 15 (off: PAT[6])
# rev14 (the user's decision 2026-12-10): a latch with a device-lost code inside the blocks is a KILL in EVERY case
v, md = run([cum11(ck_add=[(B15 + 20, CK_NRLOST_L)])])
want12(v, md, 'KILL', 'rev14: the device-lost DLSS 5 latch inside block 15, 14 blocks before it (enough pairs) -> KILL, not judged on the pairs',
       'device lost: 0x887A0005', 'KILL, the latch says the device was lost', 'a KILL whatever the blocks before it show (rev14)')
check('B - A frame interval' not in section(md, 'cum_ramp'), 'rev14: the device-lost KILL is read before the pairs (no statistics printed)', section(md, 'cum_ramp'))
v, md = run([cum11(ck_add=[(B15 + 20, CK_NRLOST_L)], aa_shift=2.0)])
want12(v, md, 'KILL', 'rev14: the device-lost latch in a start whose A/A drifted (INVALID otherwise) -> KILL', 'device lost: 0x887A0005')
v, md = run([cum11(ck_add=[(B_END + 40, CK_NRLOST_L)])])
want12(v, md, 'GO', 'rev14: a device-lost latch AFTER the last block (exit) -> not inside the blocks, a note; the verdict stands', 'DLSS 5 (DLSS-NR) failure latch')
v, md = run([cum11(ck_add=[(B15 + 20, CK_NRLATCH_L)])])
want12(v, md, 'GO', 'the DLSS 5 latch inside block 15: the 14 blocks before it give enough pairs -> judged on them (GO), the latch named',
       'DLSS 5 (DLSS-NR) latch inside the blocks', 'only the 14 block(s) fully before it are judged')
check(r5.CK_WFAIL_RX.search(CK_NRLATCH_L) is None and r5.CK_WFAIL_RX.search('DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures') is None
      and all(r5.CK_WFAIL_RX.search(x) for x in (CK_STOP_L, CK_GAVEUP_L, CK_LATCHED_L))
      and not r5.CK_WFAIL_RX.search(CK_NOTUSED_L) and not r5.CK_WFAIL_RX.search(ck_eval(1, 1)) and not r5.CK_WFAIL_RX.search(CK_ENGAGED_L),
      'rev12: CK_WFAIL_RX matches the worker\'s three failure strings only (not the DLSS 5 latch, not key off / engaged / evaluation lines)')


def _wd_worker(r):     # the in-flight watchdog aborted the start on the worker failure: the KILL stands
    d = cum11(ck_add=[(B5 + 20, CK_GAVEUP_L)])(r)
    set_rj(d, error='watchdog ABORT (INVALID): Cheeky transport worker failed inside the blocks (block 5 on at 13:05:30): KILL for the set')
    return d


v, md = run([_wd_worker])
want12(v, md, 'KILL', 'a start the watchdog aborted on the worker failure keeps the KILL (not INVALID (watchdog))', 'the KILL stands', 'kill: DCS transport worker: a deferred done waiter')


def _wd_other(r):      # the watchdog aborted for another reason, no worker failure: still INVALID (watchdog)
    d = cum11()(r)
    set_rj(d, error='watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16')
    return d


v, md = run([_wd_other])
want12(v, md, 'INVALID (watchdog', 'a watchdog abort without a worker failure stays INVALID (watchdog)')

# ---- rev13 (review 12 #1, #7): a realistic watchdog abort. The rig's watchdog fires right after a block mark (k2trees 1038:
# "block 3 on" 11:08:49.79, early-now 11:08:50.02, run.json watchdog at 11:08:50.25), aborts, DCS closes: the arm's marks.tsv
# ends at that block's mark, <arm>\early\marks.tsv has "early-now", the Cheeky cut runs to the last mark + 180 s (shutdown lines)
B2M = T_AA + 90 + 40               # "block 2 on" mark (B)
WD_NOW = B2M + 0.23                # early-now


def _wd_cut(ck_add, error="watchdog ABORT (INVALID): fps median 12.0 under the item's validity floor 16", steps_failed=True):
    def f(r):
        d = cum11(ck_add=ck_add)(r)
        et.snap(d, DAY + dt.timedelta(seconds=WD_NOW))
        rows = open(os.path.join(d, 'marks.tsv'), encoding='utf-8').read().splitlines()
        keep = [rows[0]] + [x for x in rows[1:] if dt.datetime.fromisoformat(x.split('\t')[0]) <= DAY + dt.timedelta(seconds=B2M)]
        write(d, 'marks.tsv', '\n'.join(keep) + '\n')
        set_rj(d, error=error, watchdog={'at': iso(WD_NOW + 0.23), 'exit': 3, 'out': 'EARLY ABORT: ' + error.split(': ', 1)[1]})
        if steps_failed:
            with open(os.path.join(r, 'steps.log'), 'a', encoding='utf-8') as fh:
                fh.write(f'{(DAY + dt.timedelta(seconds=WD_NOW + 1)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} FAILED: {error}\n')
        return d
    return f


v, md = run([_wd_cut([(WD_NOW + 60, CK_STOP_L)])])
want12(v, md, 'INVALID (watchdog', 'a watchdog abort for an unrelated reason, the worker latches during the shutdown 60 s later -> INVALID (watchdog), not KILL',
       'had no closing mark: it ends at', 'early-now', 'AFTER the last block')
check('kill:' not in section(md, 'cum_ramp'), 'rev13: the shutdown latch is not read inside the cut block (rev12: open to the last mark + 180 s -> KILL)', section(md, 'cum_ramp'))
v, md = run([_wd_cut([(WD_NOW + 30, CK_GAVEUP_L)])])
want12(v, md, 'INVALID (watchdog', 'a watchdog abort for an unrelated reason with a give-up 30 s after the cut B block (a KILL for the reader) -> INVALID (watchdog): the watchdog\'s error does not name the worker',
       'the reader alone would have said KILL')
v, md = run([_wd_cut([(WD_NOW + 30, CK_GAVEUP_L)], steps_failed=False)])
check(v.get('cum_ramp', '').startswith('INVALID (watchdog') and 'had no closing mark' in section(md, 'cum_ramp'),
      'rev13: the cut block ends at early-now also without the rig\'s FAILED line', section(md, 'cum_ramp'))
_spm = [(DAY + dt.timedelta(seconds=B2M - 40), 'block 1 off'), (DAY + dt.timedelta(seconds=B2M), 'block 2 on')]
check(r5.block_spans(_spm)[-1][2] is None and r5.block_spans(_spm, DAY + dt.timedelta(seconds=WD_NOW))[-1][2] == DAY + dt.timedelta(seconds=WD_NOW),
      'rev13: block_spans leaves an open last block open without a stop, ends it at the stop when given')


# ---- rev13 (review 12 #2, #7): the normal schedule with "post off" / "post on": a give-up line is logged ~60 s after its waiter
# started, so one from the last B block lands in post
P_OFF = T_AA + 90 + 16 * 40        # block 16 (on) ends at "post off"


def _post(gave_at):
    def f(r):
        d = cum11(ck_add=[(P_OFF + gave_at, CK_GAVEUP_L)])(r)
        rows = open(os.path.join(d, 'marks.tsv'), encoding='utf-8').read().splitlines()
        keep = [x for x in rows if not x.endswith('\tend')]
        keep += [f'{iso(P_OFF)}\t1\tpost off', f'{iso(P_OFF + 40)}\t2\tpost on', f'{iso(P_OFF + 80)}\t3\tend']
        write(d, 'marks.tsv', '\n'.join(keep) + '\n')
        return d
    return f


v, md = run([_post(50)])
want12(v, md, 'KILL', 'a give-up line 50 s after the last B block (in "post on", the next key-on period: post off is key off) -> KILL, '
       'attributed to a B block up to 60 s before (rev15 wording)',
       'a B block up to 60 s before (logged 50 s after block 16 on ended', "kill: DCS transport worker: a deferred done waiter gave up after 60 s")
v, md = run([_post(70)])
want12(v, md, 'GO', 'a give-up line 70 s after the last B block (in "post on", past 60 + 5 s) -> note only', 'AFTER the last block')
# the real timings (a1v start 20261209-1528): "not used: key off" just before the A mark, the catch-up evaluation line at the re-engage
v, md = run([cum11(cum_ck='real')])
want12(v, md, 'GO', 'the worker lines at the a1v start\'s real offsets (key-off line 47 ms before the A mark, catch-up "in 41.83 s" line with "engaged")',
       'ran in every clean B block, not in any clean A block')


def _ini11(val):
    def f(r):
        d = cum11()(r); ini(d, DcsTransportWorker=val); return d
    return f


v, md = run([_ini11('0')])
check(v.get('cum_ramp') == 'GO' and 'start value DcsTransportWorker=0 (off) from cheeky-ini-flown.ini' in section(md, 'cum_ramp'),
      'rev11 #3: cheeky-ini-flown.ini DcsTransportWorker=0 -> the start value read from it, proceeds (GO)', section(md, 'cum_ramp'))
v, md = run([_ini11('1')])
want11(v, md, 'cheeky-ini-flown.ini starts the worker key ON (A/A and block 1 not off)', 'block 1 off: worker on (no applied line yet: the start value)', 'block 1 off: the start value is on and no "not used: key off" line yet')
# the on / off values come from plan5.json keys: a plan whose worker on is 'true' reads the fixture's "=1" lines as neither
_p11 = json.load(open(os.path.join(HERE, 'plan5.json'), encoding='utf-8')); _p11['keys']['worker']['on'] = 'true'
_pf11 = write(tempfile.mkdtemp(prefix='rb5_p11_'), 'plan5.json', _p11)
v, md = run([cum11()], plan=_pf11)
want11(v, md, 'plan worker on = "true" (not the fixture\'s 1): values from plan5.json, not hard-coded', 'no "DCS Control live reload: applied DcsTransportWorker=true" line')
check(r5.worker_values({'w': {'kind': 'cheeky', 'key': 'DcsTransportWorker', 'on': '2', 'off': '0'}}) == (('2', '0'), None)
      and r5.worker_values({})[1] is not None and r5.worker_values({'a': {'kind': 'cheeky', 'key': 'DcsTransportWorker', 'on': '1', 'off': '1'}})[1] is not None,
      'rev11 #3: worker_values reads on / off from the plan keys; missing or unusable -> a problem')

# ---- rev10 cosmetic: exitrule lever_spec / wer prefix
import exitrule as _er10  # noqa: E402
check(_er10.lever_spec('D3D.X', dict(on='1'))['off'] is None and _er10.lever_spec('D3D.X', None)['off'] is None and _er10.lever_spec('D3D.X', 0)['off'] == '0',
      'rev10: lever_spec keeps an off of None as None (was the string "None")')
_d10 = tempfile.mkdtemp(prefix='rb5_ls_')
write(_d10, 'engine-ini-flown.ini', '[D3D]\nX=1\n')
_st10 = _er10.lever_at_start(_d10, {'D3D.X': dict(on='1', ini='engine')})
check(_st10[0] == 'unknown' and 'None' not in _st10[1], 'rev10: lever_at_start with no off value -> unknown, no "off None" text', str(_st10))
check(_er10.wer_prefix(['Application Error 1000 at x']) == _er10.WER_PREFIX and 'not readable' in _er10.wer_prefix(['Application Error [application field not readable] 1000 at x'])
      and 'for DCS.exe: ' not in _er10.wer_prefix(['Application Error [application field not readable] 1000 at x']),
      'rev10: the WER evidence prefix does not claim DCS.exe for an event whose application field was not readable')

# ---- rev15 (2026-12-10) item 2: the device-lost DLSS 5 latch KILL stands through the rig's / watchdog's errors (as the worker KILL)
# rev16 (the user's rule on review 14): it stands only when the latch came before the error time (the earliest of the rig's FAILED
# line, watchdog "at" / "early-now" of an abort, a crash file, the rig's "closing DCS" note; else run.json closeStarted); a VRAM
# gate / guard error is never overridden (NO DATA (VRAM), the latch named in a note)
WD_ERR = 'watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16'


def _steps_note(r, d, sec, text):
    """A rig note in steps.log, the file kept in time order (the rig writes "closing DCS" before its "DCS closed normally")."""
    p = os.path.join(r, 'steps.log')
    old = open(p, encoding='utf-8').read().splitlines() if os.path.exists(p) else []
    new = f'{(DAY + dt.timedelta(seconds=sec)):%Y-%m-%d %H:%M:%S} {os.path.basename(d)} {text}'
    write(r, 'steps.log', '\n'.join(sorted(old + [new], key=lambda l: l[:19])) + '\n')


def _nr_err(error, at=B15 + 20, ck=None, close_note=None, **rj):
    def f(r):
        d = cum11(ck_add=ck if ck is not None else [(at, CK_NRLOST_L)])(r)
        set_rj(d, error=error, **rj)
        if close_note is not None:
            _steps_note(r, d, close_note, 'closing DCS (rig close starts)')
        return d
    return f


for f_, what in ((_nr_err(WD_ERR, watchdog={'at': iso(B15 + 30), 'exit': 3, 'out': 'EARLY ABORT: fps median 12.0'}),
                  'a watchdog abort for another reason at block 15 + 30 s (run.json watchdog "at"), the latch at + 20 s'),
                 (_nr_err('DCS crashed during the flight', close_note=B_END + 2),
                  'the rig\'s "DCS crashed during the flight" (exit read clean), the rig\'s "closing DCS" note after the blocks'),
                 (_nr_err('DCS crashed during the flight', closeStarted=iso(B_END + 2)),
                  'the rig\'s "DCS crashed during the flight", no note: run.json closeStarted after the blocks')):
    v, md = run([f_])
    want12(v, md, 'KILL', f'rev16: the device-lost latch inside block 15 with {what} -> the KILL stands (latch before the error time)',
           'device lost: 0x887A0005', 'the KILL stands (rev15', 'came before it')
v, md = run([_nr_err('VRAM gate: 900 MB free under 1500 MB', closeStarted=iso(B_END + 2))])
want12(v, md, 'NO DATA (VRAM)', 'rev16: a device-lost latch and a VRAM gate error -> NO DATA (VRAM) stands, the latch named in a note (rev15: KILL)',
       "not read over the rig's VRAM error", 'DLSS 5 (DLSS-NR) latch at', '0x887A0005')
v, md = run([_nr_err('DCS vram guard closed (the flight did not end with DCS running); stopError: vram guard closed', closeStarted=iso(B_END + 2))])
check(not v.get('cum_ramp', '').startswith('KILL') and "not read over the rig's VRAM error" in section(md, 'cum_ramp'),
      'rev16: a device-lost latch and a VRAM guard error -> the error stands (not KILL), the latch named', section(md, 'cum_ramp'))
v, md = run([_nr_err(WD_ERR, watchdog={'at': iso(B15 + 10), 'exit': 3, 'out': 'EARLY ABORT: fps median 12.0'})])
want12(v, md, 'INVALID (watchdog', 'rev16: the latch (block 15 + 20 s) AFTER the watchdog\'s abort (+ 10 s) -> not kept, INVALID (watchdog), the latch named',
       'not before the rig\'s error', 'run.json watchdog "at" (abort)')
v, md = run([_nr_err(WD_ERR)])
want12(v, md, 'INVALID (watchdog', 'rev16: a device-lost latch and a watchdog error with no time at all (no FAILED line / "at" / early-now / crash / close note / closeStarted) -> not kept',
       'has no time')
# rev16 item 3: a worker failure AND a device-lost latch: the latch is read before the worker-KILL return, so a crash error
# (not the watchdog's own worker words) keeps the KILL through the latch (rev15: worker return first, no flag: NO DATA (aborted))
v, md = run([_nr_err('DCS crashed during the flight', ck=[(B5 + 20, CK_GAVEUP_L), (B15 + 20, CK_NRLOST_L)], close_note=B_END + 2)])
want12(v, md, 'KILL', 'rev16 #3: worker give-up in block 5 + device-lost latch in block 15, the rig\'s crash error after both -> KILL stands',
       "kill: DCS transport worker: a deferred done waiter gave up", 'device lost: 0x887A0005', 'the KILL stands (rev15')


# rev16 item 1 (cut start): the watchdog aborted right after "block 2 on" (marks end there, early-now 0.23 s later): a device-lost
# latch inside that open block before early-now -> KILL, kept through the watchdog error (latch before early-now)
def _wd_cut_lost(r):
    d = _wd_cut([(B2M + 0.1, CK_NRLOST_L)])(r)
    return d


v, md = run([_wd_cut_lost])
want12(v, md, 'KILL', 'rev16: a device-lost latch inside the block the start was cut in (open block, before early-now) -> KILL, kept through the watchdog abort',
       'in block 2 on', 'device lost: 0x887A0005', 'the KILL stands (rev15', "early-now")
v, md = run([_wd_other])
want12(v, md, 'INVALID (watchdog', 'rev15: a watchdog abort without a device-lost latch (or a worker failure) still reads INVALID (watchdog)')
check('the KILL stands' not in section(md, 'cum_ramp'), 'rev15: no KILL note without the latch', section(md, 'cum_ramp'))
v, md = run([lambda r: set_rj(cum11(ck_add=[(B15 + 20, CK_NRLATCH_L)])(r), error='watchdog ABORT (INVALID): fps median 12.0 under the item\'s validity floor 16')])
want12(v, md, 'INVALID (watchdog', 'rev15: a latch WITHOUT a device-lost code and a watchdog abort -> INVALID (watchdog) as before (no KILL to keep)')
# rev17 #5: block5's block_spans / open_block_stop give what the shared rb2 ones give with block5's BLOCK_RX, on the fixtures
# (the full schedule, the watchdog-cut start with early-now / "at" / FAILED, the cut start without the FAILED line, "post off/on")
import readout_block2 as _rb2  # noqa: E402
for _nm, _b in (('full schedule', cum11()), ('watchdog cut', _wd_cut([(B2M + 0.1, CK_NRLOST_L)])),
                ('watchdog cut, no FAILED line', _wd_cut([], steps_failed=False)), ('post off / on', _post(10))):
    _rig = os.path.join(tempfile.mkdtemp(prefix='rb5s_'), 'rig'); os.makedirs(_rig)
    _d = _b(_rig)
    _mk = rb.marks(_d)
    _st5, _st2 = r5.open_block_stop(_d, _mk), _rb2.open_block_stop(_d, _mk, r5.BLOCK_RX)
    check(len(_mk) > 2 and r5.block_spans(_mk) == _rb2.block_spans(_mk, None, r5.BLOCK_RX)
          and r5.block_spans(_mk, _st5[0]) == _rb2.block_spans(_mk, _st2[0], r5.BLOCK_RX) and _st5 == _st2
          and len(r5.block_spans(_mk)) == len([1 for _, lab in _mk if lab.startswith('block ')]),
          f'rev17 #5 ({_nm}): r5.block_spans / open_block_stop == rb2.block_spans / open_block_stop with r5.BLOCK_RX',
          f'{r5.block_spans(_mk)[-2:]} | {_rb2.block_spans(_mk, None, r5.BLOCK_RX)[-2:]} | {_st5} {_st2}')
    if _nm.startswith('watchdog cut'):
        check(_st5[0] == DAY + dt.timedelta(seconds=WD_NOW) and 'early-now' in _st5[1],
              f'rev17 #5 ({_nm}): the cut block ends at early-now (sub-second), not the FAILED line', str(_st5))

# rev18 #4: the close-note-vs-closeStarted and watchdog-exit-0 cases on block5 fixtures (r5.main end to end), with concrete stop /
# error times (the equality to rb2 above is a tautology since rev16)
_hms18 = lambda s: rb2_t._hms(DAY + dt.timedelta(seconds=s))
import readout_block2 as rb2_t  # noqa: E402
# the rig's close starts in the last block's last second (B_END - 1), the latch 0.3 s into that second inside block 16 (the
# rig's "DCS closed normally" note stays at "end" + 27 s: no exit hang, the exit verdict does not take the item)
v, md = run([_nr_err('DCS crashed during the flight', at=B_END - 0.7, close_note=B_END - 0.7, closeStarted=iso(B_END - 0.3))])
want12(v, md, 'KILL', 'rev18 #1: latch 0.3 s into the "closing DCS" note\'s second, run.json closeStarted 0.7 s into it -> error time = closeStarted, KILL kept',
       f'at {_hms18(B_END - 0.3)} (run.json closeStarted)', 'came before it', 'in block 16 ')
v, md = run([_nr_err('DCS crashed during the flight', at=B_END - 0.7, close_note=B_END - 0.7)])
want12(v, md, 'KILL', 'rev18 #1: no closeStarted: the "closing DCS" note as the end of its second -> the latch 0.3 s into it kept',
       f'at {_hms18(B_END - 0.001)} (the rig\'s "closing DCS" note (steps.log, end of its second))', 'came before it')
v, md = run([_nr_err('DCS crashed during the flight', at=B_END - 0.8, close_note=B_END - 2.5)])
check(not v.get('cum_ramp', '').startswith('KILL') and 'not before the rig\'s error' in section(md, 'cum_ramp')
      and f'at {_hms18(B_END - 2.001)}' in section(md, 'cum_ramp'),
      f'rev18 #1: no closeStarted, the latch ({_hms18(B_END - 0.8)}) after the end of the note\'s second ({_hms18(B_END - 2.001)}) -> not kept (got {v.get("cum_ramp")})',
      section(md, 'cum_ramp'))


def _wd0_cut(r):
    """rev18 #2: a watchdog that did not abort (exit 0, "at" and early-now 0.2 s after "block 2 on"), the start cut after that
    mark by the rig (FAILED 25 s after it), a device-lost latch 15 s after the mark."""
    d = cum11(ck_add=[(B2M + 15, CK_NRLOST_L)])(r)
    et.snap(d, DAY + dt.timedelta(seconds=B2M + 0.2))
    rows = open(os.path.join(d, 'marks.tsv'), encoding='utf-8').read().splitlines()
    write(d, 'marks.tsv', '\n'.join([rows[0]] + [x for x in rows[1:] if dt.datetime.fromisoformat(x.split('\t')[0]) <= DAY + dt.timedelta(seconds=B2M)]) + '\n')
    set_rj(d, error='DCS crashed during the flight', watchdog={'at': iso(B2M + 0.2), 'exit': 0, 'out': 'ok'})
    # the rig's notes of the cut start: FAILED 25 s after the mark, DCS closed 27 s after it (no exit hang; the fixture's own
    # close note after the full schedule is dropped)
    p = os.path.join(r, 'steps.log'); nm = os.path.basename(d)
    old = [l for l in open(p, encoding='utf-8').read().splitlines() if not (f' {nm} ' in l and 'DCS closed normally' in l)]
    new = [f'{(DAY + dt.timedelta(seconds=B2M + 25)):%Y-%m-%d %H:%M:%S} {nm} FAILED: DCS crashed during the flight',
           f'{(DAY + dt.timedelta(seconds=B2M + 27)):%Y-%m-%d %H:%M:%S} {nm} DCS closed normally']
    write(r, 'steps.log', '\n'.join(sorted(old + new, key=lambda l: l[:19])) + '\n')
    return d


_rig18 = os.path.join(tempfile.mkdtemp(prefix='rb5_wd0_'), 'rig'); os.makedirs(_rig18)
_d18 = _wd0_cut(_rig18)
_st18 = r5.open_block_stop(_d18)
check(_st18[0] == DAY + dt.timedelta(seconds=B2M + 25.999) and 'FAILED' in _st18[1] and rb2_t.arm_error_time(_d18)[0] == DAY + dt.timedelta(seconds=B2M + 25.999),
      f'rev18 #2: watchdog exit 0 at "block 2 on" + 0.2 s -> the open block and the error time end at the FAILED second\'s end ({_hms18(B2M + 25.999)}), not early-now',
      f'{_st18} {rb2_t.arm_error_time(_d18)}')
v, md = run([_wd0_cut])
want12(v, md, 'KILL', 'rev18 #2: watchdog exit 0 at mark + 0.2 s, latch at + 15 s, FAILED at + 25 s -> the latch read in block 2 on, KILL kept',
       'in block 2 on', 'device lost: 0x887A0005', f'at {_hms18(B2M + 25.999)} (the rig\'s FAILED line', 'came before it')

# ---- cumv2 (2026-12-10, pre-registered before the cum2 flight): the set from plan5.json keys, engagement for its levers only,
# the submit KILLED wording, the handoffs REPORT from B windows only
KILLED_L = 'd3d submit: KILLED: an OpenXR dispatch entry is no longer the section wrapper; every call goes straight to d3d11 for the rest of the session'
KPRE = [(T_AA - 2, KILLED_L)]          # 13:00:18, before the A/A ends and before any block (0810 cum_ramp: before FLY)
CUM2 = dict(lines=[], mission='census_f4_germany_f2.miz', ofxr=True, cum_sw=False, cum_esk=False)
_pl = json.load(open(PLAN_V2, encoding='utf-8-sig'))
_cum = {it['name']: it for it in _pl['blocks']['block5']['items'] if it['name'] in ('cum_ramp', 'cum_move')}
check(all(_cum[n]['keys'] == ['bpack', 'prefilter', 'worker'] and _cum[n]['blocks'] == 24 and _cum[n]['blockSec'] == 45 and _cum[n]['minutes'] == 26.7
          and not any(r.get('string') in ('SubmitThread', 'SubmitThreadPause', 'EmptySkip2', 'd3d submit: handoffs') for r in _cum[n]['requires'])
          for n in ('cum_ramp', 'cum_move')), 'cumv2: plan5.json cum items = bpack, prefilter, worker, 24 x 45 s, 26.7 min, no submit / EmptySkip2 requires row', json.dumps(_cum)[:1500])
for _n in ('cum_ramp', 'cum_move'):
    _sc = json.load(open(os.path.join(HERE, 'block5', f'{_n}.json'), encoding='utf-8-sig'))
    _pre = _sc.get('engineIniPre', {})
    _labs = [s.get('label', '') for s in _sc['arms'][0]['schedule'] if s.get('do') == 'mark']
    check(_sc['abba']['keys'] == ['bpack', 'prefilter', 'worker'] and _sc['abba']['blocks'] == 24 and _pre.get('D3D', {}).get('SubmitThread') == '0'
          and _pre.get('RtMeasure', {}).get('EmptySkip2') == '0' and _pre.get('D3D', {}).get('BillboardVbSpreadLogSec') == '5'
          and sum(1 for x in _labs if x.startswith('block ')) == 24 and not any('SubmitThreadPause' in json.dumps(s) or 'EmptySkip2' in json.dumps(s.get('set', {}))
                                                                                 for s in _sc['arms'][0]['schedule'] if s.get('do') == 'engineini'),
          f'cumv2: block5\\{_n}.json regenerated: keys v2, SubmitThread=0 + EmptySkip2=0 at start, VbSpreadLogSec 5, 24 blocks, no submit / EmptySkip2 key step',
          json.dumps({k: _sc.get(k) for k in ('abba', 'engineIniPre')}))
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **CUM2)], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp') == 'GO' and 'the set (plan5.json keys): bpack, prefilter, worker; submission thread not in the set' in s
      and 'BillboardPack (bpack): packed draws in every clean B block' in s and 'BillboardPrefilterCache (prefilter): size cache 4-way' in s
      and 'ran in every clean B block' in s and 'd3d submit handoffs' not in s and 'EmptySkip2 (esk)' not in s and 'cumv2: expected' not in s,
      'cumv2: v2 set, no submission thread, no EmptySkip2 lines: engagement of bpack / prefilter / worker shown -> GO (no submit / esk requirement)', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, cum_vb='nopack'))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'BillboardPack (bpack): not in the block\'s state: block 2 on: 7 spread window(s), 0 draws packed' in s,
      'cumv2: B windows pack nothing -> INVALID naming BillboardPack', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, cum_vb='nopf'))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'BillboardPrefilterCache (prefilter): not in the block\'s state: block 2 on:' in s and 'BillboardPack (bpack): packed draws' in s,
      'cumv2: the prefilter never 4-way / no prefilter window -> INVALID naming BillboardPrefilterCache only', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, cum_vb='packleak'))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'block 4 off: ' in s and 'draws packed' in s, 'cumv2: A block 4 packs draws -> INVALID (the pack did not switch off)', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, cum_vb=None))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'BillboardPack (bpack)' in s and 'BillboardPrefilterCache (prefilter)' in s,
      'cumv2: no engine lever line at all -> INVALID naming both engine levers', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, cum_sw=True, lines=ENG + KPRE + handoff_lines('cum_ramp', 120.0, n=16, block_sec=40)))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp') == 'GO' and 'submission thread NOT in the set but seen' in s and 'KILLED at 13:00:18: lever inert' in s and 'd3d submit handoffs' not in s,
      'cumv2: a submission thread seen (ENGAGED, SWITCH, KILLED) with submit_pause not in the set -> note only, no handoffs REPORT, GO stands', s)
v, md = run([lambda r: build(r, 'cum_move', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM2, mission='census_germany_low.miz'))], plan=PLAN_V2)
s = section(md, 'cum_move')
check(v.get('cum_move') == 'GO' and 'cumv2: expected capped (the headroom rule) on 2.9.33, the A/A says uncapped' in s,
      'cumv2: cum_move expected capped, the A/A uncapped -> read by the cap1 rule (frame interval), the difference printed', s)
v, md = run([lambda r: build(r, 'cum_ramp', rt=(22.0, 20.8), **dict(CAPC, lines=[], cum_sw=False, cum_esk=False))], plan=PLAN_V2)
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('GO (headroom') and 'cumv2: expected uncapped (read on the frame interval) on 2.9.33, the A/A says capped' in s,
      'cumv2: cum_ramp expected uncapped, the A/A capped -> the headroom rule (cap1 decides), the difference printed', s)
# the set before v2 (PLAN_V1): the KILLED line is its own problem, worded "KILLED at hh:mm:ss: lever inert"; EmptySkip2 required there
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, lines=ENG + KPRE))])
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'submission thread: KILLED at 13:00:18: lever inert (an OpenXR dispatch entry is no longer the section wrapper' in s,
      'cumv2: submit_pause in the set and a KILLED line before the blocks -> INVALID "KILLED at hh:mm:ss: lever inert (reason)"', s)
v, md = run([lambda r: build(r, 'cum_ramp', ft=(20.0, 19.0), rt=(19.0, 17.8), **dict(CUM, cum_esk=False))])
s = section(md, 'cum_ramp')
check(v.get('cum_ramp', '').startswith('INVALID') and 'EmptySkip2 (esk): not in the block\'s state: block 2 on: no "empty skip" line' in s,
      'cumv2: esk in the set (before v2) and never skipping (0810: asked=0 skipped=0) -> INVALID naming EmptySkip2', s)
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=KIL, images=0)])
check(v.get('submit') == 'NO-GO' and 'KILLED at 13:05:20: lever inert (a test reason' in section(md, 'submit'),
      'cumv2: submit item KILLED inside the blocks: NO-GO by its rule, the time and "lever inert" printed', section(md, 'submit'))
# the handoffs REPORT from B windows only (0810 cum_ramp: one line before FLY printed "met (64.0/frame, median of all lines)")
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS + [(T_AA - 30, handoff_line(64.0))], images=0)])
s = section(md, 'submit')
check(v.get('submit') == 'GO' and '1 line(s), none inside a B block window' in s and 'not evaluated' in s and ': met (' not in s and 'median of all lines' not in s,
      'cumv2: a handoffs line only before FLY -> "none inside a B block window", target not evaluated (was: met, median of all lines)', s)
v, md = run([lambda r: build(r, 'submit', n=24, ft=(20.0, 18.8), rt=(19.0, 17.0), lines=ENGS + [(T_AA - 30, handoff_line(10.0))] + handoff_lines('submit', 140.0, a_lines=True), images=0)])
s = section(md, 'submit')
check('NOT met (142.0/frame, B-block mean)' in s and 'B windows only' in s and '25 line(s) outside the B windows not used (24 inside A (paused) windows, 1 in the A/A' in s and 'max 144.0' in s,
      'cumv2: lines in A windows and before FLY counted, never used: the B-window figures only', s)
# --early: KILLED aborts the first watchdog when submit_pause is in the set; v2 (the real plan) reads only its levers
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS + KPRE), 'cum_ramp', NOW4, 3, 'cumv2: set with submit_pause, KILLED before the blocks -> ABORT at the first watchdog',
           contains='d3d submit: KILLED at 13:00:18: lever inert', plan=PLAN_V1)
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=ENGS + KPRE), 'cum_ramp', NOW4, 0, 'cumv2: v2 set (no submit_pause), a KILLED line -> info only',
           contains='submission thread not in the set but seen')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=[], cum_sw=False, cum_esk=False), 'cum_ramp', NOW4, 0, 'cumv2: v2 set without any submit / EmptySkip2 line -> OK, the levers shown',
           contains='BillboardPrefilterCache (prefilter): size cache 4-way')
early_case(lambda r: build(r, 'cum_ramp', n=24, lines=[], cum_sw=False, cum_vb='nopack'), 'cum_ramp', NOW4, 3, 'cumv2: v2 set, the closed B blocks pack nothing -> ABORT naming BillboardPack',
           contains='BillboardPack (bpack): not in the block')
early_case(lambda r: build(r, 'submit', n=24, lines=KIL), 'submit', T_AA + 90 + 40 * 8 + 5, 0, 'cumv2: the submit item keeps its rule (KILLED = NO-GO in the final read): info, no abort',
           contains='KILLED at 13:05:20: lever inert')

# ---- cumheavy (2026-12-10, pre-registered): cum_heavy on the real plan (bpack, prefilter), FG off, the A/A with the set ON
CPUV = ' verdict=CPU (0 s GPU, 2 CPU, 0 capped, 0 mixed of 2)'           # the vg_cpu perf line format (20261210-0900)
MIXV = ' verdict=mixed (0 s GPU, 0 CPU, 0 capped, 2 mixed of 2)'
HEAVY = dict(n=24, block_sec=45, lines=[], mission='heavy_germany_f4.miz', cum_sw=False, cum_esk=False, cum_ck=None, aa_on=True, verdict=CPUV)


def heavy(**kw):
    return lambda r: build(r, 'cum_heavy', **dict(HEAVY, **kw))


v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8))], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy') == 'GO' and 'CPU-bound gate: CPU share 1.00' in s and 'A/A in the shipped state: both levers acting in 2' in s
      and 'render thread ms/frame B - A' in s and 'DCS GPU use % B - A' in s and 'the set (plan5.json keys): bpack, prefilter' in s,
      'cumheavy: faster in the CPU-bound scene, A/A ON and CPU-bound -> GO with rt / GPU reported', s)
v, md = run([heavy(ft=(20.0, 21.0), rt=(19.0, 20.0))], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy') == 'KILL' and 'one-sided 95 % lower bound' in s, 'cumheavy: slower -> KILL', s)
v, md = run([heavy(ft=(20.0, 20.0), rt=(19.0, 19.0), sd=0.3)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy') == 'NOT RESOLVED' and 'neither bound clears 0' in s, 'cumheavy: no difference -> NOT RESOLVED', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), verdict=MIXV)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'not CPU-bound: CPU share 0.00' in s, 'cumheavy: A/A not CPU-bound (share 0 < 0.60) -> INVALID', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), verdict=MIXV, verdict_b=CPUV)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'not CPU-bound' in s, 'cumheavy: only the B blocks CPU-bound, the A/A not -> INVALID (the gate reads the A/A)', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), aa_on=False)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'the A/A was not in the shipped state' in s and 'aa 1: BillboardPack' in s,
      'cumheavy: A/A with the set OFF -> INVALID (not the shipped state)', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), aa_on='nopf')], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'aa 1: BillboardPrefilterCache' in s and 'aa 1: BillboardPack' not in s,
      'cumheavy: the prefilter not acting in the A/A -> INVALID naming the prefilter only', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), cum_vb='nopack')], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'BillboardPack (bpack): not in the block\'s state' in s, 'cumheavy: B blocks pack nothing -> INVALID (switch not confirmed)', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), cum_vb='packleak')], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'block 4 off: ' in s, 'cumheavy: an A block packs -> INVALID (the switch to A not confirmed)', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), aa_shift=0.7)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'frame interval +0.' in s and '> 0.5' in s, 'cumheavy: A/A frame interval drift 0.7 ms > 0.5 -> INVALID', s)
v, md = run([heavy(ft=(33.33, 33.33), rt=(19.0, 17.8), verdict=CAPV, sd=0.03)], plan=PLAN_V2)
s = section(md, 'cum_heavy')
check(v.get('cum_heavy', '').startswith('INVALID') and 'capped' in s, 'cumheavy: a capped A/A -> INVALID (frame-interval endpoint)', s)
v, md = run([heavy(ft=(20.0, 19.0), rt=(19.0, 17.8), exit_ok=False, close=None)], plan=PLAN_V2)
check(v.get('cum_heavy') != 'GO', 'cumheavy: no clean exit -> never GO', section(md, 'cum_heavy'))
NOWH = T_AA + 90 + 45 * 3 + 25
early_case(heavy(), 'cum_heavy', NOWH, 0, 'cumheavy: CPU-bound, A/A ON, levers switching -> OK', contains='CPU-bound gate: CPU share 1.00', plan=PLAN_V2)
early_case(heavy(verdict=MIXV), 'cum_heavy', NOWH, 3, 'cumheavy: the A/A not CPU-bound -> ABORT at the first watchdog', contains='not CPU-bound', plan=PLAN_V2)
early_case(heavy(aa_on=False), 'cum_heavy', NOWH, 3, 'cumheavy: the A/A not in the shipped state -> ABORT', contains='not in the shipped state', plan=PLAN_V2)
early_case(heavy(cum_vb='nopack'), 'cum_heavy', NOWH, 3, 'cumheavy: B blocks pack nothing -> ABORT naming BillboardPack', contains='BillboardPack (bpack): not in the block', plan=PLAN_V2)

print(f'\n{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
