"""Synthetic test of readout_block4.py's verdicts (no flight needed), revised after the live-ready review: fake arm
folders in the real line formats (engine DcsQvCull.log perf / vram / dlss repair / ini reload lines, Cheeky's log with
the transport texture lines, cheeky-ini-flown.ini, the rig's marks.tsv / run.json / steps.log / foreground.tsv,
tap\\capNN_<tag> captures of 2 frames, window-shot PNGs, etwcap dump.txt + status.json, dcs.log with DCS's real
['maxFPS'] line). Every outcome of every rule, failure modes included; plus the go-fgdiag clickFly passthrough test (B1).
  py -3 -I test_readout_block4.py"""
import datetime as dt, json, os, random, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block4 as r4  # noqa: E402

DAY = dt.datetime(2026, 12, 8)
ST = '1208-1300'
T0 = 13 * 3600
fails = passes = skips = 0


def skip(what):
    """rev1 #25: a real-data check whose folder is missing is counted and shown in the summary (its synthetic twin still runs)."""
    global skips
    skips += 1; print('SKIP ' + what)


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


# ------------------------------------------------------------------------------------------------ run helper
def run(build, extra=()):
    tmp = tempfile.mkdtemp(prefix='rb4_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    build(rig)
    out = os.path.join(tmp, 'readout-block4.md')
    import io, contextlib
    with contextlib.redirect_stdout(io.StringIO()):
        r4.main(['--run', tmp, '--out', out, '--plan', os.path.join(HERE, 'plan4.json')] + list(extra))
    md = open(out, encoding='utf-8').read()
    v = {}
    for l in md.splitlines():
        if l.startswith('| ') and '**' in l:
            p = [x.strip() for x in l.strip('|').split('|')]
            v[p[0]] = p[2].strip('*')
    return v, md


def want(v, md, item, verdict, what):
    check(v.get(item, '').startswith(verdict), f'{what}: {item} -> {verdict} (got {v.get(item)})', md)


def section(md, item):
    s = md.find(f'### {item}:')
    return md[s:md.find('\n### ', s + 4)] if s >= 0 else ''


# ------------------------------------------------------------------------------------------------ stereonr / edgepark
DLAA_LINES = ['Transport texture peripheral DLAA color shared via D3D12->D3D11 size=1464x1446 format=10 flags12=0x0',
              'Transport texture peripheral DLAA output shared via D3D12->D3D11 size=1952x1928 format=10 flags12=0x4']


def snr_arm(rig, word, dlaa='0', images=None, views=2, fail=None, nr=True, park=None, mission='census_f4_germany_f2.miz', rj=None,
            dlaa_lines=None, vram=None, old_fail_before_start=False, user_img=None, no_dcslog=False, no_mission_line=False, ck_vram=None, dlss=None,
            nr_active=None, route1=None, nr_times=None):
    """ck_vram: Cheeky delta_mb per allocation line (default: NR 2 x 40 MB in both arms, + the hidden DLAA 2 x 130 MB in snr_old; [] none:
    the stereo upstream Cheeky 0.5.4, which has no VRAM probe). dlss: DLSSPass GPU ms in the engine's pass tables (None: no tables).
    nr_active: the "DLSS-NR active ... evaluations=N" values (default 1, 301, ..., 3001 every 10 s from T0 - 28 to T0 + 72 when nr, so
    they rise inside the measured window "win 4" (review rev1 #15); [] none; a given list: every 5 s from T0 - 28 unless nr_times
    gives the seconds after T0). route1: 'ok' = Cheeky's first
    sharing route fails and the second shares (20261209-1506 lines), 'bad' = the first route fails and nothing is shared."""
    d = arm_dir(rig, 'stereonr', f'snr_{word}', **(rj or {}))
    if not no_dcslog:
        dcslog(d, mission, mission_line=not no_mission_line)
    ini(d, PeripheralDlaa=dlaa, DcsTransportWorker=0)
    m = [(T0, 'lead'), (T0 + 20, 'img 1'), (T0 + 30, 'img 2'), (T0 + 40, 'img 3'), (T0 + 50, f'win 4 snr {word}'), (T0 + 80, 'end')]
    ev = [perf(T0 + 52 + 2 * i, views=views) for i in range(13)]
    vb = vram if vram is not None else (9000 if word == 'new' else 9250)
    if vb:
        ev += [vram_line(T0 + 51 + 10 * i, vb) for i in range(3)]
    ck = [(T0 - 30, 'DLSS-NR feature 1 created view=0'), (T0 - 30, 'DLSS-NR feature 2 created view=1')] if nr else []
    na = nr_active if nr_active is not None else ([1 + 300 * i for i in range(11)] if nr else [])
    tt = nr_times or ([-28 + 10 * i for i in range(len(na))] if nr_active is None else [-28 + 5 * i for i in range(len(na))])
    ck += [(T0 + tt[i], f'DLSS-NR active route=DX11 -> DX12 Transport view={i % 2} region=1800x1064@672,1024 working=1800x1064 evaluations={n}')
           for i, n in enumerate(na)]
    if route1:
        ck.append((T0 - 32, 'Transport texture color D3D12->D3D11 failed hr=0x80070057; sharing route unavailable'))
        if route1 == 'ok':
            ck.append((T0 - 32, 'Transport texture color shared via D3D11->D3D12 size=3148x3108 format=10 bind11=0x8 misc11=0x802'))
    if (dlaa_lines if dlaa_lines is not None else word == 'old'):
        ck += [(T0 - 31, x) for x in DLAA_LINES]
    cv = ck_vram if ck_vram is not None else ([40, 40] + ([130, 130] if word == 'old' else []))
    ck += [(T0 - 29, f'VRAM_STAGE DLSS-NR feature create view={i} input=2000x2000 vram_before_mb=8000.0 vram_after_mb={8000 + d:.1f} delta_mb={d:+.1f}') if i < 2 else
           (T0 - 29, f'FEATURE_VRAM create route=peripheral feature={i} handle=0000000000001234 result=0x00000001 input=1000x1000 output=2000x2000 elapsed_ms=3 '
                     f'vram_before_mb=8000.0 vram_after_mb={8000 + d:.1f} delta_mb={d:+.1f} budget_mb=15000.0 live_game_features=0') for i, d in enumerate(cv)]
    if dlss is not None:
        for i in range(3):
            s = T0 + 60 + 5 * i
            ev += [(s, f'  gpu passes: {dlss + 8:.3f} ms/frame exclusive GPU time in passes, 2 kinds'), (s, f'    DLSSPass   {dlss:.3f} {dlss:.3f} {dlss:.3f} 10 0.300 1.000'),
                   (s, '    ShadowPass   8.000 8.000 8.000 10 0.500 0.800')]
    if fail:
        ck.append((T0 + 60, fail))
    if old_fail_before_start:   # the previous start's exit lines, appended to the same Cheeky log before this DCS start
        ck.append((T0 - 150, 'transport failing for view 0 (0x887a0005) at exit'))
    if park:
        pm, pe = park(T0 + 80)
        m += pm; ev += pe
    mk(d, m); qv(d, ev); cheeky(d, ck)
    for k, fr in (images or {}).items():
        if isinstance(fr, tuple):
            write(d, f'snr_{word}_{k}.png', png(fr[1]))
        else:
            capture(d, 'snr', k, fr)
    if user_img:
        steps_user(rig, d, [T0 + u for u in user_img])   # seconds after T0 (images at +20, +30, +40; the reader's 30 s lead)
    return d


def reload_line(s, a, b):
    return (s, f'config: ini reloaded at {ts(s)[:8]}, keys changed: DLSS.EdgeRepairLowLightLevel {a}->{b} (1 keys, 1 engine)')


def park_ok(t, fail=False, unpark=True, gate=True, hitch=False, before=True, reload=True, bad_cycle=None):
    """Marks and engine lines of the park check: 2 views parked before, two open/close cycles. bad_cycle: that cycle's
    switch has no reload line (the other is fine)."""
    m, e = [(t, 'park check')], []
    if before:
        e += [(t - 10, 'dlss repair: view 0 parked after 600 frames with the gate shut [DLSS] EdgeRepairParkAfter=600'),
              (t - 10, 'dlss repair: view 1 parked after 600 frames with the gate shut [DLSS] EdgeRepairParkAfter=600')]
    e.append((t - 60, 'dlss repair: parts running edge=1 vapour=1'))
    for c in (1, 2):
        o = t + 20 + 60 * (c - 1); cl = o + 20
        m += [(o, f'park open {c}'), (cl, f'park close {c}')]
        if reload and c != bad_cycle:
            e += [reload_line(o + 0.5, 1000, 100000), reload_line(cl + 0.5, 100000, 1000)]
        if gate:
            e.append((o + 1, 'dlss repair: low light gate open (scene level 0.05 < 1.0)'))
        if unpark and not fail:
            e += [(o + 2, 'dlss repair: view 0 unparked: the gate opened, textures made again'),
                  (o + 2, 'dlss repair: view 1 unparked: the gate opened, textures made again')]
        if fail:
            e.append((o + 2, 'dlss repair: view 1: the gate opened but its repair textures could not be made again'))
        e += [perf(o + 1 + 2 * i, p95=(120.0 if hitch and i == 1 else 25.0)) for i in range(9)]
        e += [(cl + 30, 'dlss repair: view 0 parked after 600 frames with the gate shut'), (cl + 30, 'dlss repair: view 1 parked after 600 frames with the gate shut')]
    m.append((t + 20 + 60 * 2, 'end park'))
    return m, e


def b_snr(new_imgs, old_imgs, new=None, old=None):
    def f(rig):
        snr_arm(rig, 'new', images=new_imgs, **(new or {}))
        snr_arm(rig, 'old', dlaa='1', images=old_imgs, **(old or {}))
    return f


SAME_NEW, SAME_OLD = imgs(1), imgs(2)
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'park': park_ok}))
want(v, md, 'stereonr', 'GO', 'same picture, path valid, positive control ok')
want(v, md, 'edgepark', 'GO', 'every cycle applied, every parked view unparks')
check('frame 0 vs 1 of each capture' in md and 'positive control: peripheral DLAA texture lines snr_old 2, snr_new 0' in md,
      'stereonr: noise from frame 0 vs 1 (I5), positive control counted', section(md, 'stereonr'))

v, md = run(b_snr({k: [pattern(random.Random(10 + k), black=(0, 32, 0, 32))] * 2 for k in (1, 2, 3)}, SAME_OLD, new={'park': lambda t: park_ok(t, fail=True)}))
want(v, md, 'stereonr', 'NO-GO', 'a black quadrant in snr_new')
want(v, md, 'edgepark', 'NO-GO', 'textures could not be made again')

v, md = run(b_snr(imgs(3, add=40), SAME_OLD, new={'park': lambda t: park_ok(t, unpark=False, gate=False)}))
want(v, md, 'stereonr', 'NO-GO', 'snr_new 40 levels brighter (noise rule, over the drift)')
want(v, md, 'edgepark', 'INVALID', 'the switch applied but the gate never opened')

v, md = run(b_snr(imgs(4, add=4), SAME_OLD, new={'park': lambda t: park_ok(t, unpark=False)}))
want(v, md, 'stereonr', 'NOT RESOLVED', 'a +4 level shift sits between the GO and NO-GO limits')
want(v, md, 'edgepark', 'NO-GO', 'the gate opened but the views stayed parked')

v, md = run(b_snr(imgs(5, drift=6), imgs(6, drift=6, add=12), new={'park': lambda t: park_ok(t, hitch=True)}))
want(v, md, 'stereonr', 'NOT RESOLVED', 'a moving scene: new-old over the noise but not over the drift within one arm')
want(v, md, 'edgepark', 'NO-GO', 'a hitch right after the unpark')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'park': lambda t: park_ok(t, reload=False)}))
want(v, md, 'edgepark', 'INVALID', 'no "ini reloaded" line: the live switch was not applied (m4)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'park': lambda t: park_ok(t, bad_cycle=2)}))
want(v, md, 'edgepark', 'INVALID', 'cycle 1 GO, cycle 2 not applied: GO needs every cycle (m4)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'dlaa': '1', 'park': lambda t: park_ok(t, before=False)}))
want(v, md, 'stereonr', 'INVALID', 'snr_new flew PeripheralDlaa=1')
want(v, md, 'edgepark', 'NO DATA', 'no view parked before the switch')

v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'dlaa_lines': False}))
want(v, md, 'stereonr', 'INVALID', 'positive control: no peripheral DLAA texture line in snr_old (I5)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'dlaa_lines': True}))
want(v, md, 'stereonr', 'INVALID', 'positive control: a peripheral DLAA texture line in snr_new')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'vram': 9240}))
want(v, md, 'stereonr', 'GO', 'Cheeky VRAM lines present (old - new 260 MB) and the cross-start DXGI medians (-10 MB): both reports, not judged')
check('report (not judged, cross-start): DXGI VRAM' in section(md, 'stereonr') and 'snr_old 340 MB (4 lines)' in section(md, 'stereonr')
      and 'old - new +260 MB' in section(md, 'stereonr'),
      'stereonr: the Cheeky sums per arm (QV-style VRAM lines present: still reported) and the DXGI report are printed', section(md, 'stereonr'))
# 2026-12-09 (20261209-1506 snr_new abort): Cheeky's VRAM lines are a report only; the stereo upstream Cheeky 0.5.4 writes none
v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'ck_vram': [40, 40, 20]}))
want(v, md, 'stereonr', 'GO', 'Cheeky VRAM old - new +20 MB: reported, not judged (old reader: INVALID)')
check('old - new +20 MB (expected >= 50 MB' in section(md, 'stereonr'), 'stereonr: the small Cheeky VRAM drop is said in the report', section(md, 'stereonr'))
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'ck_vram': []}))
want(v, md, 'stereonr', 'GO', 'no Cheeky VRAM line in snr_new only: reported, not judged (old reader: NO DATA)')
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'ck_vram': [], 'route1': 'ok'}, old={'ck_vram': [], 'route1': 'ok'}))
want(v, md, 'stereonr', 'GO', 'upstream-Cheeky arms (stereo, 20261209-1506 lines): no VRAM line in either arm, first sharing route failing then shared by the second')
check('no Cheeky FEATURE_VRAM / VRAM_STAGE line in either arm' in section(md, 'stereonr') and 'transport failure' not in section(md, 'stereonr'),
      'stereonr upstream arms: "no VRAM line" said; the route fallback is not a transport failure', section(md, 'stereonr'))
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'route1': 'bad'}))
want(v, md, 'stereonr', 'NO-GO', 'snr_new: first sharing route failed and nothing shared after it: a real transport failure')
v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'dlaa_lines': False, 'ck_vram': []}, new={'ck_vram': []}))
want(v, md, 'stereonr', 'INVALID', 'upstream Cheeky: snr_old flew PeripheralDlaa=1 but has no DLAA texture line (positive control, not a pass)')
check('the hidden DLAA was not made' in section(md, 'stereonr'), 'stereonr: the missing-DLAA message is printed', section(md, 'stereonr'))
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'nr_active': []}))
want(v, md, 'stereonr', 'INVALID', 'snr_new: NR feature created but no "DLSS-NR active" line')
v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'nr_active': [300, 300]}))
want(v, md, 'stereonr', 'INVALID', 'snr_old: "DLSS-NR active" evaluations not growing')
check('not growing' in section(md, 'stereonr'), 'stereonr: the not-growing message is printed', section(md, 'stereonr'))
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'dlss': 1.10}, old={'dlss': 1.45}))
check('new - old DLSSPass -0.350 ms GPU' in section(md, 'stereonr'), 'stereonr cost: DLSSPass ms new - old from the pass tables', section(md, 'stereonr'))
check('DLSSPass not measured' in section(run(b_snr(SAME_NEW, SAME_OLD))[1], 'stereonr'), 'stereonr cost: no pass tables -> "DLSSPass not measured" said')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'vram': 0}))
want(v, md, 'stereonr', 'GO', 'no DXGI vram lines in snr_new: only the DXGI report is missing (old reader: NO DATA)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'views': 4}))
want(v, md, 'stereonr', 'INVALID', 'Quad Views ran (views=4)')
want(v, md, 'edgepark', 'NO DATA', 'no park check marks')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'nr': False}))
want(v, md, 'stereonr', 'INVALID', 'no DLSS-NR feature created in snr_new')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'fail': 'transport failing for view 0 (0x887a0005)'}))
want(v, md, 'stereonr', 'NO-GO', 'a transport failure in snr_new only')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'fail': "DCS's own feature is created: Cheeky steps back"}, old={'fail': "DCS's own feature is created: Cheeky steps back"}))
want(v, md, 'stereonr', 'INVALID', 'a fallback in both arms')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'old_fail_before_start': True}))
want(v, md, 'stereonr', 'GO', 'the previous start\'s exit failure before this DCS start is not this arm\'s (m3)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'user_img': [22]}))
want(v, md, 'stereonr', 'NO DATA', 'the user active at every snr_new image: all left out (m2)')
check('image 1 left out: user active' in md, 'stereonr: dirty images named', section(md, 'stereonr'))

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'user_img': [48]}))
want(v, md, 'stereonr', 'GO', 'image 3 dirty (user at +48 s) left out, images 1-2 still judge')
check('image 3 left out' in md and 'image 1 left out' not in md, 'stereonr: only image 3 left out', section(md, 'stereonr'))

v, md = run(b_snr({k: [x[0]] for k, x in SAME_NEW.items()}, {k: [x[0]] for k, x in SAME_OLD.items()}))
want(v, md, 'stereonr', 'GO', 'captures of one frame: noise from the scene drift')

v, md = run(b_snr({1: [SAME_NEW[1][0]]}, {1: [SAME_OLD[1][0]]}))
want(v, md, 'stereonr', 'NO DATA', 'one single-frame image per arm (no noise estimate)')

v, md = run(b_snr({k: ('png', x[0]) for k, x in SAME_NEW.items()}, {k: ('png', x[0]) for k, x in SAME_OLD.items()}))
want(v, md, 'stereonr', 'GO', 'window-shot PNGs when no capture exists')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'rj': {'error': 'DCS frozen (awake check)'}}))
want(v, md, 'stereonr', 'NO DATA (aborted)', 'an aborted snr_new')

v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'mission': 'other.miz'}))
want(v, md, 'stereonr', 'NO DATA', 'another mission flown')

v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'no_dcslog': True}))
want(v, md, 'stereonr', 'NO DATA', 'no dcs.log in snr_old (m5)')

v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'no_mission_line': True}))
want(v, md, 'stereonr', 'NO DATA', 'no loadMission line in snr_old (m5)')

v, md = run(lambda rig: snr_arm(rig, 'new', images=SAME_NEW))
want(v, md, 'stereonr', 'NO DATA', 'snr_old missing')


# ------------------------------------------------------------------------------------------------ fsr
def fsr_arm(rig, name, scale, centre, per, flown=None, fail=None, created=True, dlss=None, direct=None):
    d = arm_dir(rig, 'fsr', name)
    dcslog(d, 'census_germany_low.miz')
    f = dict(PeripheralDlaa=1, PeripheralDlaaScale=scale, PeripheralDlaaPreset=per, CenterPreset=centre, DcsTransportWorker=0)
    f.update(flown or {})
    ini(d, **f)
    w = name[4:]
    mk(d, [(T0, 'lead'), (T0 + 15, 'img 1'), (T0 + 25, f'win 6 fsr {w}'), (T0 + 55, 'end')])
    ev = [perf(T0 + 27 + 2 * i, fps=(48.0 if scale == 0.75 else 52.0)) for i in range(13)]
    if dlss is not None:
        for i in range(3):
            s = T0 + 35 + 5 * i
            ev += [(s, f'  gpu passes: {dlss + 8:.3f} ms/frame exclusive GPU time in passes, 2 kinds'), (s, f'    DLSSPass   {dlss:.3f} {dlss:.3f} {dlss:.3f} 10 0.300 1.000'),
                   (s, '    ShadowPass   8.000 8.000 8.000 10 0.500 0.800')]
    qv(d, ev)
    ck = [(T0 - 20, x) for x in DLAA_LINES] if created else []
    if direct is not None:   # refly: the direct DX11 path (flown D3D11D3D12Transport=0) logs no feature creation
        ck = [(T0 - 20, x) for x in direct]
    if fail:
        ck.append((T0 + 30, fail))
    cheeky(d, ck)
    capture(d, f'fsr_{w}', 1, [pattern(random.Random(7))])
    return d


def b_fsr(mk_=None, mk050=None, **over):
    def f(rig):
        fsr_arm(rig, 'fsr_075', 0.75, 0, 5, **over.get('075', {}))
        fsr_arm(rig, 'fsr_020', 0.2, 0, 5, **over.get('020', {}))
        if mk_ is not None:
            fsr_arm(rig, 'fsr_mk', 0.75, 13, 11, **mk_)
        if mk050 is not None:
            fsr_arm(rig, 'fsr_050', 0.5, 0, 5, **mk050)
    return f


v, md = run(b_fsr())
want(v, md, 'fsr', 'GO (+ PILOT CHECK', 'both arms valid without failures')
check('fsr_mk (optional): not flown' in md and '0.75 - 0.2 frame time' in md, 'fsr: optional arm said, cost REPORT given', md)
v, md = run(b_fsr(**{'020': {'flown': {'PeripheralDlaaScale': 0.75}}}))
want(v, md, 'fsr', 'INVALID', 'fsr_020 flew scale 0.75')
v, md = run(b_fsr(**{'075': {'flown': {'PeripheralDlaa': 0}}}))
want(v, md, 'fsr', 'INVALID', 'fsr_075 flew PeripheralDlaa=0')
v, md = run(b_fsr(**{'075': {'flown': {'PeripheralDlaaPreset': 11}}}))
want(v, md, 'fsr', 'INVALID', 'fsr_075 flew periphery preset K')
v, md = run(b_fsr(**{'075': {'created': False}}))
want(v, md, 'fsr', 'INVALID', 'Cheeky created no feature')
v, md = run(b_fsr(**{'020': {'fail': 'SL eval=12 peripheral DLAA failed result=0xBAD00005'}}))
want(v, md, 'fsr', 'NO-GO', 'peripheral DLAA failed in fsr_020')
v, md = run(b_fsr(mk_={'fail': "DCS's own feature is created: Cheeky steps back"}))
want(v, md, 'fsr', 'NO-GO (presets M/K)', 'the defaults run, presets M/K fall back')
v, md = run(b_fsr(mk_={}))
want(v, md, 'fsr', 'GO (+ PILOT CHECK', 'presets M/K valid too')
v, md = run(b_fsr(mk_={'flown': {'CenterPreset': 0}}))
want(v, md, 'fsr', 'GO (+ PILOT CHECK', 'an INVALID optional arm does not change the main verdict')
check('fsr_mk: INVALID' in md, 'fsr_mk INVALID is said', md)
v, md = run(lambda rig: fsr_arm(rig, 'fsr_075', 0.75, 0, 5))
want(v, md, 'fsr', 'NO DATA', 'fsr_020 missing')
# gpu-vram.md 3: the cost is DLSSPass ms; the threshold is the pilot's
v, md = run(b_fsr(**{'075': {'dlss': 1.9}, '020': {'dlss': 0.7}}))
sec = section(md, 'fsr')
check('0.75 - 0.2 DLSSPass +1.200 ms GPU' in sec and 'threshold 0.5 ms (pilot 2026-12-09)' in sec and 'decision rule (pilot 2026-12-09)' in sec and 'FLY 0.5 ARM' in sec,
      'fsr: DLSSPass 0.75 - 0.2 +1.2 ms printed with the pilot\'s 0.5 ms threshold and the decision rule (old reader: frame time only)', sec)
want(v, md, 'fsr', 'GO (+ PILOT CHECK: cost +1.20 > 0.5 ms', 'fsr cost +1.2 ms over 0.5 without the pilot\'s look -> the look decides (both branches named)')
# the pilot's decision (2026-12-09): one test per branch
v, md = run(b_fsr(**{'075': {'dlss': 1.1}, '020': {'dlss': 0.7}}))
want(v, md, 'fsr', 'GO (KEEP 0.75: cost +0.40 <= 0.5 ms', 'fsr branch 1: cost +0.4 <= 0.5 ms -> KEEP 0.75 (old reader: PILOT DECIDES)')
v, md = run(b_fsr(**{'075': {'dlss': 1.9}, '020': {'dlss': 0.7}}), ['--fsr-look', 'same'])
want(v, md, 'fsr', 'GO (LOWER DEFAULT to 0.2: cost +1.20 > 0.5 ms', 'fsr branch 2: cost +1.2 > 0.5 and the pilot sees no difference at 0.2 -> LOWER DEFAULT to 0.2')
v, md = run(b_fsr(**{'075': {'dlss': 1.9}, '020': {'dlss': 0.7}}), ['--fsr-look', 'worse'])
want(v, md, 'fsr', 'GO (FLY 0.5 ARM: cost +1.20 > 0.5 ms, 0.2 looks worse; default stays 0.75 until then', 'fsr branch 3: cost +1.2 > 0.5 and 0.2 looks worse -> FLY 0.5 ARM, default stays 0.75')
check('fsr_050 (conditional): not flown' in section(md, 'fsr'), 'fsr: the conditional 0.5 arm is said not flown', section(md, 'fsr'))
v, md = run(b_fsr(**{'075': {'dlss': 1.9}, '020': {'dlss': 0.7}}, mk050={'dlss': 1.0}), ['--fsr-look', 'worse'])
check('fsr_050 (conditional, flown): GO; cost 0.5 - 0.2 DLSSPass +0.300 ms GPU (within the 0.5 ms threshold)' in section(md, 'fsr'),
      'fsr: the 0.5 arm flown -> its function verdict and its cost against 0.2 and the threshold are printed', section(md, 'fsr'))
v, md = run(b_fsr(**{'075': {'dlss': 1.1}, '020': {'dlss': 0.7}}), ['--fsr-cost-limit', '0.3'])
want(v, md, 'fsr', 'GO (+ PILOT CHECK: cost +0.40 > 0.3 ms', 'fsr: --fsr-cost-limit overrides the 0.5 ms default')
pl = json.load(open(os.path.join(HERE, 'plan4.json'), encoding='utf-8-sig'))
fa = {a['name']: a for it in pl['blocks']['block4']['items'] if it['name'] == 'fsr' for a in it['arms']}
s = json.load(open(os.path.join(HERE, 'block4', 'fsr.json'), encoding='utf-8-sig'))
a050 = next((a for a in s['arms'] if a['name'] == 'fsr_050'), None)
check(fa.get('fsr_050', {}).get('conditional') is True and fa['fsr_050'].get('optional') is True and not fa['fsr_mk'].get('conditional')
      and a050 and a050['profileOverrides']['foveatedDlssPeripheralScale'] == 0.5 and sum(1 for x in a050['schedule'] if x['do'] == 'suite') == 6,
      'gen-block4: the conditional arm fsr_050 (scale 0.5, DLSSPass timed) is in plan4 as conditional, not in the default or -WithOptional set', str(fa))
rb4 = open(os.path.join(HERE, 'run-block4.ps1'), encoding='utf-8').read()
check('WithFsr050' in rb4 and 'WithFsr050' in open(os.path.join(HERE, 'run-block1.ps1'), encoding='utf-8').read(),
      'run-block4 -WithFsr050 passes to run-block1 (the conditional arm flies only with it)')
v, md = run(b_fsr())
check('DLSSPass not measured' in section(md, 'fsr') and 'GpuPassTiming' in section(md, 'fsr'), 'fsr: no pass tables -> "not measured ([Suite] GpuPassTiming)" said', section(md, 'fsr'))


# ------------------------------------------------------------------------------------------------ issue34
# 2 x 2 (module x DCS maxFPS) at the headset's own 90 Hz, 8 starts ao85 ni85 ni300 ao300 | ao300 ni300 ni85 ao85 (2026-12-09)
P90 = 1000.0 / 90
I34_ORDER = [('i34_ao85_1', True, 85), ('i34_ni85_1', False, 85), ('i34_ni300_1', False, 300), ('i34_ao300_1', True, 300),
             ('i34_ao300_2', True, 300), ('i34_ni300_2', False, 300), ('i34_ni85_2', False, 85), ('i34_ao85_2', True, 85)]


def dump(n, doubled_share, rng, base=P90, start=1_000_000):
    """etwcap dump lines (us) of DCS.exe present packets at the 90 Hz period, a share doubled, plus noise lines."""
    out, t = [], start
    for i in range(n):
        d = base * (2 if int((i + 1) * doubled_share) > int(i * doubled_share) else 1) + rng.gauss(0, 0.3)   # exactly that share doubled
        t += int(d * 1000)
        out.append(f'Microsoft-Windows-DxgKrnl/QueuePacket/win:Start,     {t},          DCS.exe (38916),      25720,   9, , , , , '
                   f'"hContext : 0xffff", "PacketType : 7", "SubmitSequence : {i}", "bPresent : true", "ProgressFenceValue : 0"\n')
        out.append(f'Microsoft-Windows-DxgKrnl/QueuePacket/win:Start,     {t + 50},          DCS.exe (38916),      25720,   9, , , , , '
                   f'"hContext : 0xffff", "PacketType : 1", "bPresent : false"\n')
        out.append(f'Microsoft-Windows-DxgKrnl/QueuePacket/win:Start,     {t + 70},          dwm.exe (1200),      300,   2, , , , , "bPresent : true"\n')
    return ''.join(out)


def i34_start(rig, name, dbl, module, n=900, maxfps=85, seed=0, mod_lines=None, user=None, dumped=True, status=None, base=P90, views=2, t0=T0, quad=None):
    d = arm_dir(rig, 'issue34', name, t_start=t0 - 100)
    if quad is not None:    # rev14: the applied profile (profile.json) as gen-block4.ps1 -I34Views writes it
        write(d, 'profile.json', {'quadViews': 'QuadViewsFoveated' if quad else None})
    dcslog(d, 'qvbench_pf_hamburg_fl270.miz', maxfps)
    mk(d, [(t0, 'settle'), (t0 + 20, 'etw 1'), (t0 + 60, 'etw 2'), (t0 + 100, 'end')])
    ev = []
    if (module if mod_lines is None else mod_lines):
        ev = [(t0 - 30, 'DcsQvCull 0.7.5 loaded: every part off'), perf(t0 + 30, views=views)]
    if mod_lines == 'stale':   # a log left by an earlier start, before this DCS start
        ev = [(t0 - 300, 'DcsQvCull 0.7.5 loaded: every part off')]
    qv(d, ev)
    rng = random.Random(seed)
    for k in (1, 2):
        f = f'etw-present{k}'
        if dumped:
            write(d, os.path.join(f, 'dump.txt'), dump(n, dbl, rng, base=base))
        else:
            os.makedirs(os.path.join(d, f), exist_ok=True)
        st = (status or {}).get(k, {'ok': True, 'eventsLost': 0, 'profile': 'gpuqueue'})
        if st is not None:
            write(d, os.path.join(f, 'status.json'), st)
    if user:
        steps_user(rig, d, [t0 + u for u in user])
    return d


def b34(share=None, only=None, kw=None):
    """8 starts in the flown order. share: {(module, cap): doubled share, or a pair for the two starts of the cell}; kw: {start name: extra kwargs}."""
    kw = kw or {}
    share = share or {}

    def f(rig):
        seen = {}
        for i, (nm, mod, cap) in enumerate(I34_ORDER):
            if only and nm not in only:
                continue
            s = share.get((mod, cap), 0.05); j = seen.get((mod, cap), 0); seen[(mod, cap)] = j + 1
            s = s[j] if isinstance(s, (tuple, list)) else s
            i34_start(rig, nm, s, mod, **dict(dict(seed=i + 1, t0=T0 + 600 * i, maxfps=cap), **kw.get(nm, {})))
    return f


def w(v, md, mod, cap, what):
    got = v.get('issue34', '')
    check(got.startswith(f'module {mod}; cap {cap}'), f'{what}: issue34 -> module {mod}; cap {cap} (got {got[:70]})', md)


v, md = run(b34({(True, 85): 0.30, (True, 300): 0.30, (False, 85): 0.05, (False, 300): 0.05}))
w(v, md, 'REPRODUCED', 'NOT REPRODUCED', 'ao ~30 % doubled at both caps, ni ~5 %: the module costs, the cap does not')
check('stereo, 90 Hz' in v.get('issue34', ''), 'issue34: the qualifier (stereo, 90 Hz) is in the verdict cell', v.get('issue34', ''))
check('doubled = interval > 16.67 ms' in md, 'issue34: doubled against the 90 Hz period (16.67 ms)', section(md, 'issue34'))
v, md = run(b34({(True, 85): 0.08, (False, 85): 0.08, (True, 300): 0.02, (False, 300): 0.02}))
w(v, md, 'NOT REPRODUCED', 'REPRODUCED', 'cap 85 +6 points in both module states, module equal: the cap costs, the module does not')
v, md = run(b34())
w(v, md, 'NOT REPRODUCED', 'NOT REPRODUCED', 'every start ~5 % doubled')
v, md = run(b34({(True, 85): (0.30, 0.05), (True, 300): 0.05}))
w(v, md, 'NOT RESOLVED', 'NOT RESOLVED', 'the ao85 launches disagree (30 % and 5 %): neither the module nor the cap inside ao is shown')
v, md = run(b34({(True, 85): 0.065, (True, 300): 0.065}))
w(v, md, 'NOT REPRODUCED', 'NOT REPRODUCED', 'ao +1.5 points (+0.17 ms): inside the NOT REPRODUCED limits')
v, md = run(b34({(True, 85): 0.085, (True, 300): 0.085}))
w(v, md, 'NOT RESOLVED', 'NOT REPRODUCED', 'ao +3.5 points (mean +0.39 ms): between the module limits (REPRODUCED 10 pts or 0.5 ms; NOT REPRODUCED 5 pts and 0.3 ms)')
v, md = run(b34({(True, 85): 0.30, (True, 300): 0.30, (False, 85): 0.05, (False, 300): 0.05}, only=('i34_ao85_1', 'i34_ni85_1')))
check(v.get('issue34', '').startswith('module NOT RESOLVED; cap NO DATA'), 'issue34: one start per module level and no cap-300 start: module NOT RESOLVED, cap NO DATA', v.get('issue34', ''))
v, md = run(b34(kw={'i34_ni300_2': {'mod_lines': True}}))
want(v, md, 'issue34', 'INVALID', 'module lines after the DCS start in an ni start')
v, md = run(b34(kw={'i34_ni85_1': {'mod_lines': 'stale'}, 'i34_ao85_1': {}}, share={(True, 85): 0.30, (True, 300): 0.30}))
w(v, md, 'REPRODUCED', 'NOT REPRODUCED', 'a stale module log from before this DCS start does not void the ni start')
v, md = run(b34(kw={'i34_ao300_2': {'mod_lines': False}}))
want(v, md, 'issue34', 'INVALID', 'no module line in an ao start (a trial with fix A)')
v, md = run(b34(kw={'i34_ni85_1': {'maxfps': 300}}))
want(v, md, 'issue34', 'INVALID', "dcs.log ['maxFPS'] = 300 in a cap-85 start")
v, md = run(b34(kw={'i34_ao300_1': {'maxfps': 85}}))
want(v, md, 'issue34', 'INVALID', "dcs.log ['maxFPS'] = 85 in a cap-300 start")
v, md = run(b34(kw={'i34_ao85_1': {'maxfps': None}}))
want(v, md, 'issue34', 'INVALID', "no ['maxFPS'] line in dcs.log")
v, md = run(b34(kw={'i34_ni300_1': {'base': 10.0}}))
want(v, md, 'issue34', 'INVALID', 'a start at 100 fps: the headset was not at 90 Hz')
v, md = run(b34(kw={'i34_ao85_1': {'status': {1: {'ok': True, 'eventsLost': 12}}}}))
want(v, md, 'issue34', 'INVALID', 'ETW events lost (m1)')
v, md = run(b34(kw={'i34_ni300_2': {'status': {2: {'ok': False, 'why': 'the NT Kernel Logger is in use'}}}}))
want(v, md, 'issue34', 'INVALID', 'a failed ETW capture (m1)')
v, md = run(b34(kw={'i34_ao85_1': {'views': 4}}))
want(v, md, 'issue34', 'INVALID', 'Quad Views ran in an ao start (m6)')
v, md = run(b34(kw={n: {'n': 100} for n, _, _ in I34_ORDER}))
want(v, md, 'issue34', 'NO DATA', 'under 300 intervals per start')
v, md = run(b34(kw={'i34_ao85_1': {'user': [25, 65]}}))
want(v, md, 'issue34', 'NO DATA', 'the user active in both captures of one start: it has no clean interval')
v, md = run(b34({(True, 85): 0.30, (True, 300): 0.30}, kw={'i34_ao85_1': {'user': [25]}}))
w(v, md, 'REPRODUCED', 'NOT REPRODUCED', 'the user active in one capture of a start: the other still counts')
check('etw-present1: left out (user active' in md, 'issue34: the dirty capture is named', section(md, 'issue34'))
v, md = run(b34(kw={'i34_ni85_1': {'dumped': False}}))
want(v, md, 'issue34', 'NO DATA', 'etw captures not exported')
check('readout-block1.ps1 -Export' in md, 'issue34 says how to export', md)
v, md = run(b34(only=('i34_ao85_1', 'i34_ao85_2', 'i34_ao300_1', 'i34_ao300_2')))
want(v, md, 'issue34', 'NO DATA', 'no ni start flown')
# the cap cannot bind: DCS held at 80 fps even with maxFPS 300 (12.5 ms), every start alike
v, md = run(b34(kw={n: {'base': 12.5} for n, _, _ in I34_ORDER}))
want(v, md, 'issue34', 'INVALID', 'DCS at 80 fps in the cap-300 starts (under 0.9 x 90 Hz): the scene is too heavy (method audit 2026-12-09)')
check('too heavy' in section(md, 'issue34'), 'issue34: says the scene is too heavy', section(md, 'issue34'))
# 48 fps: the Germany ramp (18-21 ms render thread): the old scene is INVALID, not an empty NOT REPRODUCED
v, md = run(b34(kw={n: {'base': 20.8} for n, _, _ in I34_ORDER}))
want(v, md, 'issue34', 'INVALID', 'DCS at 48 fps (the Germany ramp): too heavy, no empty NOT REPRODUCED')
# cap first: only the four ni starts flown (no module): the cap verdict stands, the module says NO DATA
v, md = run(b34(only={'i34_ni85_1', 'i34_ni300_1', 'i34_ni300_2', 'i34_ni85_2'}, share={(False, 85): 0.30, (False, 300): 0.05}))
check(v.get('issue34', '').startswith('module NO DATA; cap REPRODUCED'), f'cap first, no module start: cap REPRODUCED, module NO DATA (got {v.get("issue34")})', section(md, 'issue34'))
# rev14 (issue34 Quad): the views check follows the arm's I34Views (profile.json quadViews): Quad -> views 4 expected
SH = {(True, 85): 0.30, (True, 300): 0.30, (False, 85): 0.05, (False, 300): 0.05}
v, md = run(b34(SH, kw={n: {'quad': True, 'views': 4} for n, _, _ in I34_ORDER}))
w(v, md, 'REPRODUCED', 'NOT REPRODUCED', 'rev14 Quad fixture: every start Quad (profile.json quadViews), views 4')
check('(Quad Views, 90 Hz' in v.get('issue34', '') and 'Quad Views ran' not in section(md, 'issue34') and 'Quad Views did not run' not in section(md, 'issue34'),
      'rev14 Quad: views 4 is what a Quad start expects (no INVALID), the verdict cell says Quad Views', v.get('issue34', ''))
v, md = run(b34(SH, kw={n: {'quad': True, 'views': 2} for n, _, _ in I34_ORDER}))
want(v, md, 'issue34', 'INVALID', 'rev14 Quad: a Quad start whose perf lines say views 2')
check('Quad Views did not run (this issue34 start flies Quad: views 4 expected)' in section(md, 'issue34'), 'rev14 Quad: the reason names the expected 4 views', section(md, 'issue34'))
v, md = run(b34(SH, kw={n: {'quad': False, 'views': 4} for n, _, _ in I34_ORDER}))
want(v, md, 'issue34', 'INVALID', 'rev14: profile.json quadViews None (Stereo) with views 4 stays INVALID as before')
check('Quad Views ran (issue34 flies stereo)' in section(md, 'issue34'), 'rev14 Stereo: the old reason, word for word', section(md, 'issue34'))
v0, md0 = run(b34(SH))
v1, md1 = run(b34(SH, kw={n: {'quad': False} for n, _, _ in I34_ORDER}))
check(v0.get('issue34') == v1.get('issue34') and '(stereo, 90 Hz' in v0.get('issue34', '') and section(md0, 'issue34').replace('\\', '/').count('stereo') == section(md1, 'issue34').replace('\\', '/').count('stereo'),
      'rev14 default: no profile.json and quadViews None read the same, stereo wording unchanged', f'{v0.get("issue34")} | {v1.get("issue34")}')
# the present parser on a real dump, when the block 1 heavy capture is still on disk
REAL = os.path.join(HERE, '..', '..', 'motion-study', 'fg-diag', 'runs', '20261208-0736', 'rig', 'heavy_heavy_1208-0915_off', 'etw-gpuqueue', 'dump.txt')
if os.path.exists(REAL):
    tmp = tempfile.mkdtemp(prefix='rb4_real_'); head = os.path.join(tmp, 'dump.txt')
    with open(REAL, encoding='utf-8', errors='replace') as src, open(head, 'w', encoding='utf-8') as dst:
        n = 0
        for l in src:
            if l.startswith('Microsoft-Windows-DxgKrnl/QueuePacket/win:Start'):
                dst.write(l); n += ('DCS.exe' in l and '"bPresent : true"' in l)
                if n >= 400:
                    break
    x = r4.stats(r4.present_intervals(head))
    check(x is not None and x['n'] > 50 and 25 < x['median'] < 45, f'real block 1 heavy dump: DCS present median {x and round(x["median"], 2)} ms, '
          f'mean {x and round(x["mean"], 2)} ms over {x and x["n"]} intervals (perf p50 33.3-33.5 ms)')
else:
    print('SKIP real dump check (block 1 heavy dump not on disk)')

# B1: go-fgdiag's clickFly passthrough, by the real parser (not a text search)
FG = os.path.normpath(os.path.join(HERE, '..', '..', 'motion-study', 'fg-diag'))
T = os.path.join(HERE, 'test-clickfly-passthrough.ps1')
for name, want_rc in (('go-fgdiag.ps1', 0), ('go-fgdiag.next.ps1', 0), ('go-fgdiag.ps1.bak-clickfly', 1)):
    g = os.path.join(FG, name)
    if not os.path.exists(g):
        skip(f'clickFly passthrough {name} (not on disk)'); continue
    p = subprocess.run(['pwsh', '-NoProfile', '-File', T, '-GoFgdiag', g], capture_output=True, text=True)
    check(p.returncode == want_rc, f'clickFly passthrough test on {name}: exit {p.returncode} (wanted {want_rc}: '
          f'{"passes" if want_rc == 0 else "the copy from before the fix lacks it"})', (p.stdout or '') + (p.stderr or ''))

# ---- the generated scenarios measure DLSSPass ms (gen-block4.ps1, fable strategy audit 2026-12-09): [Suite] GpuPassTiming in
# stereonr and fsr only, one suite step per cost window past the reader's settle; issue34 untouched (no developer ini)
B4 = os.path.join(HERE, 'block4')
sc = {n: json.load(open(os.path.join(B4, f'{n}.json'), encoding='utf-8-sig')) for n in ('stereonr', 'fsr', 'issue34')}
for n, k in (('stereonr', 4), ('fsr', 6)):
    s = sc[n]
    ok = (s.get('engineIniPre') or {}).get('Suite', {}).get('GpuPassTiming') == '1' and (s['engineIniPre']['Suite'].get('HoldPose') == '1')
    per = [sum(1 for x in a['schedule'] if x['do'] == 'suite') for a in s['arms']]
    gap = []
    for a in s['arms']:
        sch, w = a['schedule'], None
        for x in sch:
            if x['do'] == 'mark':
                w = x['label'] if x['label'].startswith('win ') else None; lead = 0
            elif x['do'] == 'wait' and w:
                lead += x['seconds']
            elif x['do'] == 'suite':
                gap.append(lead if w else -1)
    check(ok and all(p == k for p in per) and gap and all(r4.rb2.SETTLE < g < 30 for g in gap),
          f'gen-block4 {n}: [Suite] GpuPassTiming=1 (HoldPose kept), one suite step in each of the {k} cost windows of every arm, after the {r4.rb2.SETTLE:g} s settle', f'{ok} {per} {gap}')
check(not (sc['issue34'].get('engineIniPre') or {}) and not any(x['do'] == 'suite' for a in sc['issue34']['arms'] for x in a['schedule']),
      'gen-block4 issue34: no pass timing (not in $PreStd; no developer ini, no suite step)')
rb1 = open(os.path.join(HERE, 'run-block1.ps1'), encoding='utf-8').read()
check("(& $passT $s 4)" in rb1 and "(& $passT $s 6)" in rb1, 'run-block1 pre-flight checks the pass timing keys of stereonr / fsr')

# ---- r9c: --early (the rig watchdog's in-flight check), one OK and one ABORT case per item
import early_testlib as et  # noqa: E402


def early4(what, item, arm_name, builder, now_s, want_code, contains, fly=True):
    tmp = tempfile.mkdtemp(prefix='rb4e_'); rig = os.path.join(tmp, 'rig'); os.makedirs(rig)
    d = builder(rig)
    e = et.snap(d, DAY + dt.timedelta(seconds=now_s), fly=fly)
    code, out = et.early_run(r4.main, e, item, '--arm-name', arm_name)
    check(code == want_code and contains in out, f'early {item} {arm_name}: {what} -> exit {want_code} (got {code}: {out[:300]})')


early4('PeripheralDlaa 1 flown, NR created, hidden DLAA made, Cheeky VRAM lines', 'stereonr', 'snr_old', lambda r: snr_arm(r, 'old', dlaa='1'), T0 + 78, 0, 'Cheeky VRAM')
early4('no peripheral DLAA texture line (positive control missing)', 'stereonr', 'snr_old', lambda r: snr_arm(r, 'old', dlaa='1', dlaa_lines=False), T0 + 78, 3, 'hidden DLAA was not made')
early4('flown PeripheralDlaa 1 in snr_new', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new', dlaa='1'), T0 + 78, 3, 'flown PeripheralDlaa=1 (wanted 0)')
early4('no Cheeky VRAM line (stereo upstream Cheeky): not required since 2026-12-09', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new', ck_vram=[]), T0 + 78, 0, 'DLSS-NR: 2 feature(s) created')
early4('QV-style Cheeky VRAM lines: still reported', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new'), T0 + 78, 0, 'Cheeky VRAM 80 MB in 2 line(s) (report)')
early4('snr_old without DLAA lines, no VRAM lines (upstream Cheeky)', 'stereonr', 'snr_old', lambda r: snr_arm(r, 'old', dlaa='1', dlaa_lines=False, ck_vram=[]), T0 + 78, 3, 'hidden DLAA was not made')
early4('NR created but no "DLSS-NR active" line', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new', nr_active=[]), T0 + 78, 3, 'not shown to evaluate')
early4('NR evaluations not growing', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new', nr_active=[900, 900]), T0 + 78, 3, 'not growing')
early4('scale 0.75 flown, feature created', 'fsr', 'fsr_075', lambda r: fsr_arm(r, 'fsr_075', 0.75, 0, 5), T0 + 53, 0, 'EARLY OK')
early4('flown scale 0.5 in fsr_075', 'fsr', 'fsr_075', lambda r: fsr_arm(r, 'fsr_075', 0.75, 0, 5, flown={'PeripheralDlaaScale': 0.5}), T0 + 53, 3, 'PeripheralDlaaScale=0.5')
early4('no Cheeky feature', 'fsr', 'fsr_020', lambda r: fsr_arm(r, 'fsr_020', 0.2, 0, 5, created=False), T0 + 53, 3, 'Cheeky created no feature')
early4('cap 300, ~90 fps, no module', 'issue34', 'i34_ni300_1', lambda r: i34_start(r, 'i34_ni300_1', 0.0, False, maxfps=300), T0 + 95, 0, 'fps over')
early4('rev14 Quad start, module lines with views 4', 'issue34', 'i34_ao85_1', lambda r: i34_start(r, 'i34_ao85_1', 0.0, True, maxfps=85, quad=True, views=4), T0 + 95, 0, 'EARLY OK')
early4('rev14 Quad start, views 2', 'issue34', 'i34_ao85_1', lambda r: i34_start(r, 'i34_ao85_1', 0.0, True, maxfps=85, quad=True, views=2), T0 + 95, 3, 'views 4 expected')
early4('rev14 Stereo start, views 4 (unchanged)', 'issue34', 'i34_ao85_1', lambda r: i34_start(r, 'i34_ao85_1', 0.0, True, maxfps=85, views=4), T0 + 95, 3, 'Quad Views ran (issue34 flies stereo)')
early4('cap 300 at ~70 fps (too heavy)', 'issue34', 'i34_ni300_1', lambda r: i34_start(r, 'i34_ni300_1', 0.0, False, maxfps=300, base=1000.0 / 70), T0 + 95, 3, 'too heavy')
early4('maxFPS 85 flown in a cap-300 start', 'issue34', 'i34_ni300_1', lambda r: i34_start(r, 'i34_ni300_1', 0.0, False, maxfps=85), T0 + 95, 3, "['maxFPS'] = 85 (wanted 300)")
early4('module lines in an ni start', 'issue34', 'i34_ni85_1', lambda r: i34_start(r, 'i34_ni85_1', 0.0, False, maxfps=85, mod_lines=True), T0 + 95, 3, 'the module was installed')
early4('capture lost events', 'issue34', 'i34_ni85_1', lambda r: i34_start(r, 'i34_ni85_1', 0.0, False, maxfps=85, status={1: {'ok': True, 'eventsLost': 7}}), T0 + 95, 3, '7 events lost')

# refly (2026-12-09): the direct DX11 path (D3D11D3D12Transport=0, stereo with DLSS 5 off) logs no feature creation
DIRECT = ['[3] NGX D3D11/D3D12 interception armed.',
          'FEATURE_CREATE end route=D3D11-public feature=1(SR) count=1 result=0x00000001 handle=000001C2F25A6470 elapsed_ms=62',
          'VR gaze mapping established view=2047750268832 eye=0 route=pixel-marker']
early4('direct DX11 path: armed + DCS feature + gaze mapping', 'fsr', 'fsr_075', lambda r: fsr_arm(r, 'fsr_075', 0.75, 0, 5, flown={'D3D11D3D12Transport': 0}, direct=DIRECT), T0 + 53, 0, 'not logged (not judged)')
early4('direct DX11 path without the gaze mapping', 'fsr', 'fsr_075', lambda r: fsr_arm(r, 'fsr_075', 0.75, 0, 5, flown={'D3D11D3D12Transport': 0}, direct=DIRECT[:2]), T0 + 53, 3, 'VR gaze mapping established')
early4('direct DX11 path: no Cheeky line', 'fsr', 'fsr_020', lambda r: fsr_arm(r, 'fsr_020', 0.2, 0, 5, flown={'D3D11D3D12Transport': 0}, direct=[]), T0 + 53, 3, 'no Cheeky line of this start')
early4('transport path (D3D11D3D12Transport=1) still needs the feature creation', 'fsr', 'fsr_075', lambda r: fsr_arm(r, 'fsr_075', 0.75, 0, 5, flown={'D3D11D3D12Transport': 1}, direct=DIRECT), T0 + 53, 3, 'Cheeky created no feature')
v, md = run(b_fsr(**{'075': {'flown': {'D3D11D3D12Transport': 0}, 'direct': DIRECT}, '020': {'flown': {'D3D11D3D12Transport': 0}, 'direct': DIRECT}}))
want(v, md, 'fsr', 'GO (+ PILOT CHECK', 'fsr on the direct DX11 path: valid, "not judged" said')
check('feature creation/fallback not logged (not judged)' in section(md, 'fsr'), 'fsr direct path: the not-judged note is in the read-out', section(md, 'fsr'))
# the real start the old reader aborted (runs\20261209-1430 fsr_075, early snapshot): OK now
_real = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1430\rig\fsr_fsr_075_1209-1432_off\early'
if os.path.isdir(_real):
    import io, contextlib
    _buf = io.StringIO()
    with contextlib.redirect_stdout(_buf):
        try:
            _code = r4.main(['--early', '--arm', _real, '--item', 'fsr', '--arm-name', 'fsr_075'])
        except SystemExit as e:
            _code = e.code
    _out = _buf.getvalue()
    check(_code in (0, None) and 'EARLY OK' in _out and 'direct DX11 path' in _out, f'early fsr fsr_075: the real 20261209-1430 snapshot is no longer INVALID (got {_code}: {_out[:300]})')
else:
    skip(f'real fsr snapshot: {_real} not there (synthetic twin: "direct DX11 path: armed + DCS feature + gaze mapping")')


def _real_early(path, item, arm_name):
    import io, contextlib
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        try:
            code = r4.main(['--early', '--arm', path, '--item', item, '--arm-name', arm_name])
        except SystemExit as e:
            code = e.code
    return code, buf.getvalue()


# 2026-12-09: the real stereo snr_new start the old reader aborted at FLY+~150 s ("no Cheeky FEATURE_VRAM / VRAM_STAGE line"): the
# upstream Cheeky 0.5.4 ran NR all flight (2 features created, evaluations 1 -> 9900) and has no VRAM probe: OK now
_snr = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1506\rig\stereonr_snr_new_1209-1508_off\early'
if os.path.isdir(_snr):
    _code, _out = _real_early(_snr, 'stereonr', 'snr_new')
    check(_code in (0, None) and 'EARLY OK' in _out and 'DLSS-NR: 2 feature(s) created' in _out and 'transport failure' not in _out,
          f'early stereonr snr_new: the real 20261209-1506 snapshot is OK (NR proven, no VRAM line needed, route fallback not a failure) (got {_code}: {_out[:300]})')
else:
    skip(f'real stereonr snapshot: {_snr} not there (synthetic twins: "upstream-Cheeky arms ..." and "no Cheeky VRAM line (stereo upstream Cheeky)")')
# a real QV arm (patched cheeky-focus build) still has its VRAM lines read and reported
_qv = r'E:\Storage\Code Projects\DCSControl\artifacts\motion-study\fg-diag\runs\20261209-1307\rig\lrp_lrpfg_1209-1309_off'
if os.path.isdir(os.path.join(_qv, 'cheeky')):
    _v, _rows = r4.cheeky_vram(_qv)
    check(_v is not None and len(_rows) >= 3 and any(x[0].startswith('VRAM_STAGE') for x in _rows),
          f'real QV arm 20261209-1307 lrp_lrpfg: Cheeky VRAM lines still read ({_v} MB, {len(_rows)} lines)')
else:
    skip(f'real QV arm: {_qv} not there (synthetic twin: "QV-style Cheeky VRAM lines: still reported")')

# ------------------------------------------------------------------------------------------------ review rev1 (2026-12-09)
# #11: no run.json started -> INVALID (no 240 s lead fallback, no keep-everything)
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'rj': {'started': None}}))
want(v, md, 'stereonr', 'INVALID', 'rev1 #11: snr_new without run.json started (its Cheeky lines cannot be cut to the start)')
check('no "started"' in section(md, 'stereonr'), 'rev1 #11: the no-started reason is printed', section(md, 'stereonr'))
early4('rev1 #11: no run.json started', 'stereonr', 'snr_new', lambda r: snr_arm(r, 'new', rj={'started': None}), T0 + 78, 3, 'no "started"')
early4('rev1 #11: fsr arm without run.json started', 'fsr', 'fsr_075', lambda r: (lambda d: (write(d, 'run.json', {'run': os.path.basename(d)}), d)[1])(fsr_arm(r, 'fsr_075', 0.75, 0, 5)), T0 + 53, 3, 'no "started"')
# #10 (block 4 side): a failure line 60 s before "started" (inside the old 240 s lead) is not this start's
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'old_fail_before_start': True}))
want(v, md, 'stereonr', 'GO', 'rev1 #10: the previous start\'s failure line before run.json started is cut')
# #15: NR evaluations must rise inside the last measured window
v, md = run(b_snr(SAME_NEW, SAME_OLD, new={'nr_active': [1, 300, 600, 900], 'nr_times': [-28, -20, 0, 20]}))
want(v, md, 'stereonr', 'INVALID', 'rev1 #15: NR evaluations grew before the measured window only (old reader: GO)')
check('do not rise inside the last measured window' in section(md, 'stereonr'), 'rev1 #15: the in-window reason is printed', section(md, 'stereonr'))
v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'nr_active': [1, 300, 600, 900, 900, 900], 'nr_times': [-28, -20, 0, 52, 62, 72]}))
want(v, md, 'stereonr', 'INVALID', 'rev1 #15: snr_old NR count flat inside the last measured window (900 -> 900)')
v, md = run(b_snr(SAME_NEW, SAME_OLD))
check('last measured window' in section(md, 'stereonr') and v.get('stereonr', '').startswith('GO'), 'rev1 #15: rising inside the window -> valid, the window rise printed', section(md, 'stereonr'))
early4('rev1 #15: the watchdog judges growth so far (windows not all closed)', 'stereonr', 'snr_new',
       lambda r: snr_arm(r, 'new', nr_active=[1, 300, 600, 900], nr_times=[-28, -20, 0, 20]), T0 + 78, 0, 'DLSS-NR: 2 feature(s) created')
# #16: a transport failure in snr_old only -> INVALID (no valid reference arm)
v, md = run(b_snr(SAME_NEW, SAME_OLD, old={'fail': 'transport failing for view 0 (0x887a0005)'}))
want(v, md, 'stereonr', 'INVALID', 'rev1 #16: a transport failure in snr_old only (old reader: a note, GO)')
check('snr_old only' in section(md, 'stereonr'), 'rev1 #16: the reason is printed', section(md, 'stereonr'))
# #20: eventsLost not reported (xperf -stop): a visible NOTE, the check not claimed, not blocking
v, md = run(b34(kw={'i34_ao85_1': {'status': {1: {'ok': True}}}}))
check(not v.get('issue34', '').startswith('INVALID') and 'events lost NOT REPORTED' in section(md, 'issue34') and 'events lost not reported' not in section(md, 'issue34'),
      'rev1 #20: eventsLost null -> "events lost NOT REPORTED" NOTE, not INVALID, no "status ok, events lost not reported" pass wording', section(md, 'issue34'))
check(r4.etw_status.__doc__ is not None and 'events lost NOT REPORTED' in r4.__doc__, 'rev1 #20: the docstring no longer claims "0 events lost (else INVALID)" as a passed check')

# ---- passrows (fable 2026-12-09 night, CHANGED AFTER SEEING DATA 20261209-1750): the module's kind table never names the DLSS
# pass (it sits in "PassData"); its GPU time is in the "by call order" rows named "DLSSPass", one per view. Real line shapes.
DLSS_TYPE = ('.?AV?$TBaseRenderingPassWithData@UPassData@?1??addDLSSPass@MainViewportModule@render@@AEAA?AVRenderGraphTexture@4@AEAVRenderGraph@4@'
             'AEBUParams@34@AEBVVec2i@osg@@V54@3333_NAEBVViewportTag@4@@Z@render@@ name "DLSSPass" +0x0=SceneRenderer.dll+0x51f88 +0xc0=SceneRenderer.dll+0x1000')


def real_table(s, ms, order=True):
    ev = [(s, '  gpu passes: 321 frames read of 323 measured (disjoint 0, truncated 0, dropped unread 0, missing 0), unmatched pass events 0'),
          (s, '  gpu passes: 15.23 ms/frame exclusive GPU time in passes, 30 kinds (CPU: pass_timing, render thread, measured with these hooks on)'),
          (s, '    pass kind                                      GPU ms     p95     incl   calls  ms/call   CPU ms'),
          (s, '    GBufferPassData                                 1.629   4.935    1.629     1.4   1.1268  354.062'),
          (s, '    PassData                                        1.164   3.561    1.164     3.6   0.3216   63.464')]
    if order:
        ev += [(s, '  gpu passes by call order within the frame (exclusive GPU ms per frame; kinds with several calls, >= 0.05 ms):'),
               (s, f'    #3  {ms / 2:.3f} ms: {DLSS_TYPE}'),
               (s, '    #5  0.300 ms: .?AV?$TBaseRenderingPassWithData@UPassData@?1??addSSAOPass@render@@ name "SSAOPass" +0x0=SceneRenderer.dll+0x1'),
               (s, f'    #8  {ms / 2:.3f} ms: {DLSS_TYPE}')]
    return ev


def fsr_rows(rig, name, scale, tables, active=None, order=True, park=None, gov=(), bench=()):
    """A fsr start with 6 x 30 s windows and one real-format pass table 13 s into each window listed in tables {window: ms}.
    active: window whose table is measured while the user is active (steps.log note)."""
    d = arm_dir(rig, 'fsr', name)
    dcslog(d, 'census_germany_low.miz')
    ini(d, PeripheralDlaa=1, PeripheralDlaaScale=scale, PeripheralDlaaPreset=5, CenterPreset=0, DcsTransportWorker=0)
    w = name[4:]
    pm, pe = park(T0 + 210) if park else ([], [])
    mk(d, [(T0, 'lead'), (T0 + 15, 'img 1')] + [(T0 + 25 + 30 * k, f'win {k + 1} fsr {w}') for k in range(6)] + [(T0 + 205, 'end' if not park else 'windows done')] + pm)
    tt = {k: T0 + 25 + 30 * (k - 1) + 13 for k in tables}     # rev14: gov = windows whose table span has governor stage 1 in the perf lines
    ev = [(lambda x: (x[0], x[1].replace('governor=0', 'governor=1')) if any(tt[k] - 6 <= x[0] <= tt[k] for k in gov if k in tt) else x)(perf(T0 + 27 + 2 * i, fps=(48.0 if scale == 0.75 else 52.0)))
          for i in range(88)] + pe
    for k in bench:      # rev14: the suite's own lines before the table
        ev += [(tt[k] - 5.5, 'suite: started by run_suite.flag'), (tt[k] - 5.5, 'governor: back to stage 0 for the benchmark')]
    for k, ms in tables.items():
        ev += real_table(T0 + 25 + 30 * (k - 1) + 13, ms, order)
    qv(d, sorted(ev, key=lambda x: x[0]))
    cheeky(d, [(T0 - 20, x) for x in DLAA_LINES])
    capture(d, f'fsr_{w}', 1, [pattern(random.Random(7))])
    if active:
        steps_user(rig, d, [T0 + 25 + 30 * (active - 1) + 10])
    return d


def b_rows(t075, t020, **kw):
    def f(rig):
        fsr_rows(rig, 'fsr_075', 0.75, t075, **kw.get('075', {}))
        fsr_rows(rig, 'fsr_020', 0.2, t020, **kw.get('020', {}))
    return f


check([(round(ms, 3), n) for _, ms, n in r4.dlss_tables([(0, f'{ts(T0)} {l}') for _, l in real_table(0, 0.780)])] == [(0.78, 2)],
      'passrows: dlss_tables sums the two "DLSSPass" call rows of a real-format table (0.390 + 0.390), other call rows left out')
v, md = run(b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}))
sec = section(md, 'fsr')
want(v, md, 'fsr', 'GO (KEEP 0.75: cost +0.25 <= 0.5 ms', 'passrows: the 20261209-1750 shape (tables in windows 1 and 6 of both starts) -> KEEP 0.75, cost +0.25 ms (old reader: "DLSSPass not measured")')
check('win 1: 0.780 - 0.528 = +0.252 ms' in sec and 'win 6: 0.892 - 0.644 = +0.248 ms' in sec, 'passrows: the cost is printed per window (same FLY offset in both starts)', sec)
check(v.get('fsr', '').endswith('(1 start per arm)'), 'rev14: the fsr verdict line ends "(1 start per arm)"', v.get('fsr', ''))
check('fsr_075 pass tables: spans' in sec and '321 frames / 48.0 fps = 6.7 s' in sec and '321 frames / 52.0 fps = 6.2 s' in sec,
      'rev14 passrows: each table\'s span = frames read / fps (321 / 48 = 6.7 s, 321 / 52 = 6.2 s), printed', sec)
v, md = run(b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}, **{'075': {'gov': (1,)}}))
sec = section(md, 'fsr')
want(v, md, 'fsr', 'GO (+ PILOT CHECK: look; cost not measured', 'rev14 passrows: governor stage 1 inside fsr_075 table 1\'s span, no "back to stage 0" line -> the table is left out, one pair left: no decision')
check('governor stage in the table\'s span' in sec, 'rev14 passrows: the governor reason is printed', sec)
v, md = run(b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}, **{'075': {'gov': (1,), 'bench': (1,)}}))
want(v, md, 'fsr', 'GO (KEEP 0.75: cost +0.25 <= 0.5 ms', 'rev14 passrows: the same governor stage after "governor: back to stage 0 for the benchmark" of that suite run -> waived, KEEP 0.75')
v, md = run(b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}, **{'075': {'bench': (1,)}}))
want(v, md, 'fsr', 'GO (KEEP 0.75: cost +0.25 <= 0.5 ms', 'rev14 passrows: no governor stage in the span -> clean with or without the bench line')
v, md = run(b_rows({k: 1.9 for k in range(1, 7)}, {k: 0.7 for k in range(1, 7)}))
want(v, md, 'fsr', 'GO (+ PILOT CHECK: cost +1.20 > 0.5 ms', 'passrows: six windows, +1.2 ms -> over the threshold, the look decides')
v, md = run(b_rows({1: 0.780, 6: 0.892}, {2: 0.528, 5: 0.644}))
sec = section(md, 'fsr')
want(v, md, 'fsr', 'GO (+ PILOT CHECK: look; cost not measured', 'passrows: tables in different windows of the two starts -> no decision')
check('cost not decided: 0 window(s) with a pass table in both starts (need 2)' in sec and 'unpaired mean difference' in sec, 'passrows: unpaired tables are a report, not a decision', sec)
v, md = run(b_rows({1: 0.780}, {1: 0.528}))
want(v, md, 'fsr', 'GO (+ PILOT CHECK: look; cost not measured', 'passrows: one common window only (< 2) -> no decision')
v, md = run(b_rows({1: 1.20, 6: 0.80}, {1: 0.50, 6: 0.60}))
sec = section(md, 'fsr')
want(v, md, 'fsr', 'GO (+ PILOT CHECK: look; cost not measured', 'passrows: +0.70 and +0.20 ms fall on both sides of 0.5 ms -> no decision')
check('both sides of the 0.5 ms threshold' in sec, 'passrows: the split is said', sec)
v, md = run(b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}, **{'075': {'order': False}}))
sec = section(md, 'fsr')
check('fsr_075 DLSSPass not measured' in sec and 'with a "DLSSPass" row' in sec, 'passrows: a table without call-order rows (kind table only) is "not measured", the reason names the row', sec)
v, md = run(b_rows({1: 0.780, 3: 0.800, 6: 0.892}, {1: 0.528, 3: 0.540, 6: 0.644}, **{'020': {'active': 3}}))
sec = section(md, 'fsr')
check('win 3:' not in sec and 'win 1:' in sec and 'win 6:' in sec, 'passrows: a table measured while the user was active is left out, its window is not paired', sec)
# ---- parkscene (fable 2026-12-09 night): edgepark is read on fsr_075 (the low flight, gate closed by day), else on snr_new
def b_both(snr_park=None, fsr_park=None):
    def f(rig):
        b_snr(SAME_NEW, SAME_OLD, new=({'park': snr_park} if snr_park else None))(rig)
        b_rows({1: 0.780, 6: 0.892}, {1: 0.528, 6: 0.644}, **{'075': {'park': fsr_park}})(rig)
    return f


v, md = run(b_both(fsr_park=park_ok))
want(v, md, 'edgepark', 'GO', 'parkscene: the cycles on fsr_075 (views parked before the first open) -> GO, snr_new without a park check')
check('read on fsr_075' in section(md, 'edgepark'), 'parkscene: the read-out names the start it read', section(md, 'edgepark'))
want(v, md, 'fsr', 'GO (KEEP 0.75: cost +0.25 <= 0.5 ms', 'parkscene: the park cycles after the windows do not touch the fsr cost')
v, md = run(b_both(snr_park=park_ok, fsr_park=lambda t: park_ok(t, before=False)))
want(v, md, 'edgepark', 'GO', 'parkscene: nothing parked on fsr_075 before the open -> the item falls back to snr_new')
check('read on snr_new' in section(md, 'edgepark'), 'parkscene: the fallback start is named', section(md, 'edgepark'))
v, md = run(b_both(snr_park=lambda t: park_ok(t, before=False), fsr_park=lambda t: park_ok(t, before=False)))
want(v, md, 'edgepark', 'NO DATA', 'parkscene: no view parked before the first open in either start -> NO DATA')
check('fsr_075: no view parked before the first open' in section(md, 'edgepark') and 'snr_new: no view parked before the first open' in section(md, 'edgepark'),
      'parkscene: both starts are named in the NO DATA', section(md, 'edgepark'))
v, md = run(b_both(snr_park=park_ok, fsr_park=lambda t: park_ok(t, fail=True)))
want(v, md, 'edgepark', 'NO-GO', 'parkscene: "could not be made again" on fsr_075 is NO-GO (a GO on snr_new does not hide it)')
lab = {a['name']: [x.get('label') for x in a['schedule'] if x['do'] == 'mark'] for a in sc['fsr']['arms']}
lv = [x['set']['EdgeRepairLowLightLevel'] for x in next(a for a in sc['fsr']['arms'] if a['name'] == 'fsr_075')['schedule'] if x['do'] == 'engineini']
check(lab['fsr_075'][-6:] == ['park check', 'park open 1', 'park close 1', 'park open 2', 'park close 2', 'end'] and lv == ['100000', '1000', '100000', '1000']
      and not any('park' in (l or '') for l in lab['fsr_020']) and sc['fsr']['engineIniPre']['DLSS'] == {'EdgeRepairParkAfter': '600', 'EdgeRepairLowLightLevel': '1000'},
      'gen-block4 fsr_075: two park open / close cycles after the cost windows (level 100000 / 1000, ParkAfter 600); fsr_020 has none', f'{lab["fsr_075"]} {lv}')

# gen-block4: the suite step is the 5 s pass timing only, and the governor is off in the fsr cost starts
for n in ('stereonr', 'fsr'):
    check(sc[n]['engineIniPre']['Suite'].get('BenchEngine') == '0', f'gen-block4 {n}: [Suite] BenchEngine=0 (the suite step no longer runs the ~2 min optimisations A/B inside the cost windows; 20261209-1750 got 2 tables of 6)')
check((sc['fsr']['engineIniPre'].get('Governor') or {}).get('Enabled') == '0' and 'Governor' not in sc['stereonr']['engineIniPre'],
      'gen-block4 fsr: [Governor] Enabled=0 in the cost starts (1750: 2-3 of 6 windows dirty by governor stages); stereonr unchanged')
g4 = open(os.path.join(HERE, 'gen-block4.ps1'), encoding='utf-8-sig').read()
check("[ValidateSet('Stereo', 'Quad')][string]$I34Views = 'Stereo'" in g4 and sc['issue34']['profileOverrides']['quadViews'] == 'None'
      and sc['issue34']['flyOrder'][:2] == ['i34_ni85_1', 'i34_ni300_1'],
      'gen-block4 -I34Views: default Stereo leaves issue34 as flown (quadViews None, ni85 first); Quad is opt-in')

# ---- rev15 (2026-12-10) item 1: flown_cheeky_ini reads BOM-aware (exitrule.ini_text): a UTF-16 LE copy gave no key with the
# UTF-8-only read
with tempfile.TemporaryDirectory() as _r15:
    for enc, bom in (('utf-16-le', b'\xff\xfe'), ('utf-8', b'')):
        _d = os.path.join(_r15, enc); os.makedirs(_d)
        with open(os.path.join(_d, 'cheeky-ini-flown.ini'), 'wb') as fh:
            fh.write(bom + '[Settings]\r\nPeripheralDlaa=1\r\nFocusScale=1.25\r\n'.encode(enc))
        _kv = r4.flown_cheeky_ini(_d)
        check(_kv == {'PeripheralDlaa': '1', 'FocusScale': '1.25'}, f'rev15 #1: flown_cheeky_ini reads a {enc} cheeky-ini-flown.ini', str(_kv))

print(f'\n{passes} passed, {fails} failed, {skips} skipped (real data folders missing)')
sys.exit(1 if fails else 0)
