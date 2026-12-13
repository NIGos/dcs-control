"""Synthetic test of readout_block1.py's verdicts (no flight needed): fake arm folders with the records each item reads,
in the payload's / OFXR's real line formats (dxgi_trim.h:105/123, fixation_depth.h:6799/6803, diag_kit.h FormatLine,
OFXR copy_gpu / adaptive_throughput result=6 / d3d11_bridge 16-18, ofxr-bridge-flight-<date>-<time>-pid<n>.log).
  py -3 -I test_readout_block1.py [--repo <checkout with the readers>]"""
import datetime as dt, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = sys.argv[sys.argv.index('--repo') + 1] if '--repo' in sys.argv else r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ'
DAY = dt.datetime(2026, 12, 7)
T = 21 * 3600     # 21:00:00, the flights' start (OFXR log ms=0)
ST = '1207-2100'
fails = passes = 0


def check(ok, what, detail=''):
    global fails, passes
    if ok:
        passes += 1; print('PASS ' + what)
    else:
        fails += 1; print('FAIL ' + what + ('\n' + detail[-2500:] if detail else ''))


def arm(rig, name, files):
    d = os.path.join(rig, name); os.makedirs(os.path.join(d, 'live-logs'), exist_ok=True)
    for rel, text in files.items():
        p = os.path.join(d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'w', encoding='utf-8') as fh:
            fh.write(text if isinstance(text, str) else json.dumps(text))
    return d


def ts(s):
    s = s % 86400
    return f'{int(s) // 3600:02d}:{int(s) % 3600 // 60:02d}:{s % 60:06.3f}'


def iso(s):
    return (DAY + dt.timedelta(seconds=s)).isoformat()


def marks(pairs):
    return 'time\tqpc\tlabel\n' + ''.join(f'{iso(s)}\t{int(s * 1e7)}\t{lab}\n' for s, lab in pairs)


def flight_name(rel):
    return f'ofxr-bridge-flight-{(DAY + dt.timedelta(seconds=T + rel)):%Y%m%d-%H%M%S}-pid1.log'


def perf(t0, n, p95=25.0, spikes=()):
    return [f'{ts(t0 + 2 * k)} perf: fps=45.0 ft p50/p95=22.0/{200.0 if (t0 + 2 * k) in spikes else p95:.1f} ms render-thread busy=60%'
            for k in range(n)]




def g9_flight(us, menu_us=5000, seconds=160, share=0.8):
    """copy_gpu records at 45 fps; every 5th frame 1X (no copy); menu / load copies (menu_us) before 30 s; one result=6
    record a second with 1X : 2X = 1 : 4."""
    out, seq = [], 0
    for f in range(seconds * 45):
        ms = f * 1000.0 / 45
        if f % 5 == 0:
            continue
        seq += 1
        out.append(f'seq={seq} ms={ms:.1f} tid=1 phase=E op=copy_gpu result=1 dur_us={menu_us if ms < 30000 else us} a=2 b=1000000 c={f}')
    for k in range(seconds):
        seq += 1
        out.append(f'seq={seq} ms={k * 1000 + 500:.1f} tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={9 | (36 << 16)} b=0 c=0')
    return '\n'.join(sorted(out, key=lambda l: float(l.split('ms=')[1].split()[0]))) + '\n'


def win_marks(t0, n, word, step=20, lead=30):
    return [(t0 + lead + step * k, f'win {k + 1} {word}') for k in range(n)] + [(t0 + lead + step * n, 'end')]


def small_exact(t0, n, rt_us, jitter=0.0):
    return [f'{ts(t0 + 2 * k)} small exact2: 2.00 s blocks=1 frames=90 rt_us/f={rt_us + (jitter if k % 2 else -jitter):.1f}' for k in range(n)]


def bbox_line(s, self_us):
    return (f'{ts(s)} blackbox: sec=10.0 frames=450 fps=45.0 ft_p50=22.0 ft_p95=25.0 rt_busy=12.0 cad_hz=90 cad=0/100/0/0/0 '
            f'| rt outside=1.0 gbuffer=4.0 passes=10.0 | gpu n=28 gbuffer=3.0 sum=11.000 | self_us={self_us:.2f} drop=0 gdrop=0 '
            f'gtrunc=0 gdisj=0 gtog=0 gtogleft=0')


def plan(path):
    items = [('live1_aa', ['live1_aa_1', 'live1_aa_2']), ('live1_cad', ['live1_cad_abba']), ('g9copy', ['g9copy_normal', 'g9copy_foveated']),
             ('instr', ['instr']), ('vramreg', ['vramreg']), ('lazyevict', ['lazyevict']), ('trim', ['trim', 'trim_ctl']), ('fardepth', ['fardepth']),
             ('heavy', ['heavy']), ('vramhog', ['vramhog'])]
    fg = {'g9copy_normal': 'normal', 'g9copy_foveated': 'foveated'}
    p = {'blocks': {'block1': {'items': [{'name': n, 'arms': [{'name': a, 'seconds': 165, 'fgMode': fg.get(a)} for a in arms]} for n, arms in items]}}}
    with open(path, 'w', encoding='utf-8') as fh:
        json.dump(p, fh)


def readout(root, name):
    out = os.path.join(root, name, 'readout-block1.md')
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'readout_block1.py'), '--run', os.path.join(root, name),
                        '--repo', REPO, '--plan', os.path.join(root, 'plan.json'), '--out', out], capture_output=True, text=True)
    md = open(out, encoding='utf-8').read() if os.path.exists(out) else ''
    return p, md


def section(md, item):
    s = md.find(f'### {item}:')
    return md[s:md.find('###', s + 4)] if s >= 0 else ''


def row(md, item):
    return next((l for l in md.splitlines() if l.startswith(f'| {item} |')), '')


with tempfile.TemporaryDirectory() as root:
    plan(os.path.join(root, 'plan.json'))
    lab = {'profile.json': {'frameGen': 'Off'}}
    # ------------------------------------------------------------------------------------------------- run 1: pass paths
    rig = os.path.join(root, 'run', 'rig')
    # G11: 2 A/A launches + instr's 6 A/A windows = 3 launches, small noise -> PASS
    for k, name in enumerate(['live1_aa_live1_aa_1', 'live1_aa_live1_aa_2']):
        t0 = T + 3600 * k
        arm(rig, f'{name}_{ST}_off', dict(lab, **{'marks.tsv': marks(win_marks(t0, 6, 'aa')),
                                                  'DcsQvCull.log': '\n'.join(small_exact(t0 + 20, 80, 9000 + 5 * k, 20)) + '\n'}))
    ti = T + 3 * 3600
    blocks = [(ti + 150 + 60 * k, f'block {k + 1} bbox {w}') for k, w in enumerate(['off', 'on', 'on', 'off', 'off', 'on'])]
    im = win_marks(ti, 6, 'aa')[:-1] + blocks + [(ti + 510, 'instr all on'), (ti + 690, 'end')]
    on_s = [s for s, l in blocks if l.endswith(' on')]
    ilog = small_exact(ti + 20, 330, 9003, 20) + [bbox_line(s + 6 + 10 * j, 5.0) for s in on_s for j in range(1, 6)]
    ilog += [f'{ts(s + 1)} config: ini reloaded (DcsQvCull.ini) keys changed: Diag.BlackBox {"1->0" if "off" in l else "0->1"} (1 keys)' for s, l in blocks]
    arm(rig, f'instr_instr_{ST}_off', dict(lab, **{'marks.tsv': marks(im), 'DcsQvCull.log': '\n'.join(sorted(ilog)) + '\n'}))
    # G13: one launch, x2 x3 x3 x2 blocks of 60 s, the cadence-3 share follows the blocks, pass tables every 10 s
    tc = T + 5 * 3600
    cb = [(tc + 30 + 60 * k, f'block {k + 1} cad {w}') for k, w in enumerate(['x2', 'x3', 'x3', 'x2'])]
    cad, seq = [], 0
    for sec in range(300):
        w = next((l[-2:] for s, l in reversed(cb) if tc + sec >= s), 'x2')
        a = (40 << 16) if w == 'x2' else (30 << 32)
        seq += 1; cad.append(f'seq={seq} ms={sec * 1000 + 500:.1f} tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={a} b=0 c=0')
    tabs = []
    for sec in range(20, 300, 10):      # a table at t covers t-10..t: its block is the one at t-5
        w = next((l[-2:] for s, l in reversed(cb) if tc + sec - 5 >= s), 'x2')
        g = 3.0 if w == 'x2' else 3.6
        tabs += [f'{ts(tc + sec)}   gpu passes: {g + 5:.3f} ms/frame exclusive GPU time in passes, 2 kinds',
                 f'{ts(tc + sec)}     GBufferPass   {g:.3f} {g:.3f} {g:.3f} 10 0.300 1.000',
                 f'{ts(tc + sec)}     ShadowPass   5.000 5.000 5.000 10 0.500 0.800']
    cadarm = {'marks.tsv': marks(cb + [(tc + 270, 'end')]), flight_name(tc - T): '\n'.join(cad) + '\n', 'DcsQvCull.log': '\n'.join(tabs) + '\n'}
    arm(rig, f'live1_cad_live1_cad_abba_{ST}_off', cadarm)
    # G9: normal 0.62 ms per FG frame (A3 build), foveated 0.04 ms; 1X frames and load copies must not dilute / inflate
    arm(rig, f'g9copy_g9copy_normal_{ST}_off', {flight_name(0): g9_flight(620), 'marks.tsv': marks(win_marks(T, 6, 'g9 normal')),
                                                 'run.json': {'frameGenFoveated': False}})
    arm(rig, f'g9copy_g9copy_foveated_{ST}_off', {flight_name(0): g9_flight(40), 'marks.tsv': marks(win_marks(T, 6, 'g9 foveated')),
                                                   'run.json': {'frameGenFoveated': True}})
    # C: 2 evictions, 1 made resident, no failure, no hitch
    lz = T + 7 * 3600
    arm(rig, f'lazyevict_lazyevict_{ST}_off', {flight_name(lz - T):
        'seq=1 ms=40000.0 tid=1 phase=E op=d3d11_bridge result=16 dur_us=0 a=1 b=3 c=3000\n'
        'seq=2 ms=41000.0 tid=1 phase=E op=d3d11_bridge result=16 dur_us=0 a=2 b=3 c=3000\n'
        'seq=3 ms=45000.0 tid=1 phase=E op=d3d11_bridge result=17 dur_us=900 a=1 b=3 c=0\n',
        'marks.tsv': marks(win_marks(lz, 6, 'evict leg1')), 'DcsQvCull.log': '\n'.join(perf(lz, 80)) + '\n'})
    # H: -420 MB at +10 s, no hitch (the payload's real lines)
    t = T + 9 * 3600
    trim = perf(t, 60) + [f'{ts(t + 70)} dxgi trim: #1 at flight +70 s: local usage 24000 MB -> 23500 MB (budget 29000 MB), non-local 300 -> 280 MB, Trim 900 us',
                          f'{ts(t + 72)} dxgi trim: #1 +2 s: local usage 23550 MB (-450 MB vs before the call)',
                          f'{ts(t + 80)} dxgi trim: #1 +10 s: local usage 23580 MB (-420 MB vs before the call)']
    arm(rig, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(trim)) + '\n'})
    # D: far depth active, the mask on
    arm(rig, f'fardepth_fardepth_{ST}_off', {'DcsQvCull.log':
        f'{ts(t)} far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes a 1952x1928 R8 mask instead of the HDR pair\n'
        f'{ts(t + 60)} far depth: frames 2090 (wanted 2090, mask 0xc), copies 4180, pre-overlay on: overlay arms 2090, copies 0\n',
        'hud1.png': 'x'})
    # G5: the guard closed DCS after the grace
    hdr = 'time\tgpuMemUsedMiB\tgpuMemTotalMiB\tgpuUtil\tdcsPid\tphase\tdcsBudgetMiB\tdcsUsageMiB\tdcsHeadroomMiB\tguardSource'
    rows = [hdr] + [f'{iso(T + k)}\t30000\t32607\t90\t1\tflying\t24000\t{24000 + max(0, k - 140) * 30}\t{-max(0, k - 140) * 30}\tsnap' for k in range(180)]
    arm(rig, f'vramhog_vramhog_{ST}_off', {'live-logs/vram.tsv': '\n'.join(rows) + '\n',
        'live-logs/vram-guard.txt': f'{iso(T + 179)} VRAM guard: DCS pid 1: window close, ended after 15 s if still running\n',
        'vramhog/hog-steps.tsv': f'time\tstep\ttargetMb\tstatus\n{iso(T + 150)}\t3\t6144\theld_mb=6144 target_mb=6144\n'})
    p, md = readout(root, 'run')
    o = p.stdout + p.stderr
    check(p.returncode == 0 and md, 'readout writes the summary', o)
    check('**PASS**' in row(md, 'live1_aa') and 'with 3 launches per arm' in md, 'G11: 2 A/A launches + instr A/A windows = 3 launches, MDE <= 0.1 -> PASS', row(md, 'live1_aa') + md[-4000:])
    check('**REPORT**' in row(md, 'live1_cad') and '| GBufferPass | +0.600 |' in md and 'x3 100 %' in md,
          'G13: one launch, live x2/x3 confirmed by the cadence-3 share, GBufferPass +0.6 ms', section(md, 'live1_cad'))
    check('**PASS**' in row(md, 'g9copy') and 'BUILD "reference instead of copy"' in md, 'G9: valid timers -> PASS; A3 decider builds at 0.62 ms', row(md, 'g9copy'))
    check('normal: 0.620 ms GPU of copies per FG-on in-flight frame' in md and 'foveated: 0.040 ms' in md,
          'G9 / A3: same number, per FG-on frame in the flight window (1X frames and load copies excluded)', md[:6000])
    check('**PASS**' in row(md, 'instr') and '5.00 us = 0.0050 ms per frame' in md, 'G3: self_us 5 us in the ON blocks -> ships ON', row(md, 'instr') + md[:6000])
    check('**PASS**' in row(md, 'lazyevict') and 'evicted 2, made resident 1, failures 0' in md, 'C: evictions, no failure, no hitch -> PASS', row(md, 'lazyevict'))
    check('**NOT RESOLVED**' in row(md, 'trim') and '+10 s: -420 MB' in md and 'NO CONTROL' in section(md, 'trim'), 'H: -420 MB at +10 s, no hitch, NO control arm -> NOT RESOLVED (DCS drops 2.4-2.8 GB by itself; GO/NO-GO audit)', row(md, 'trim') + section(md, 'trim'))
    check('**PILOT CHECK**' in row(md, 'fardepth') and 'hud1.png' in md, 'D: mask on + frames -> PILOT CHECK with the shots', row(md, 'fardepth'))
    check('**PASS**' in row(md, 'vramhog') and 'closed DCS: True' in md, 'G5: guard closed DCS -> PASS', row(md, 'vramhog'))
    check('**NO DATA**' in row(md, 'heavy') and '**NO DATA**' in row(md, 'vramreg'), 'missing flights -> NO DATA, not a crash', row(md, 'heavy'))

    # ------------------------------------------------------------------------------------------------- run 2: kill paths
    rig2 = os.path.join(root, 'run2', 'rig')
    arm(rig2, f'lazyevict_lazyevict_{ST}_off', {flight_name(lz - T):
        'seq=1 ms=40000.0 tid=1 phase=E op=d3d11_bridge result=16 dur_us=0 a=1 b=3 c=3000\nseq=2 ms=42000.0 tid=1 phase=E op=d3d11_bridge result=18 dur_us=0 a=1 b=2147942414 c=1\n',
        'marks.tsv': marks(win_marks(lz, 6, 'evict leg1')), 'DcsQvCull.log': '\n'.join(perf(lz, 80)) + '\n'})
    trim2 = perf(t, 60, spikes=(t + 74,)) + [f'{ts(t + 70)} dxgi trim: #1 at flight +70 s: local usage 24000 MB -> 23990 MB (budget 29000 MB), non-local 300 -> 300 MB, Trim 900 us',
                                            f'{ts(t + 80)} dxgi trim: #1 +10 s: local usage 23990 MB (-10 MB vs before the call)']
    arm(rig2, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(trim2)) + '\n'})
    arm(rig2, f'fardepth_fardepth_{ST}_off', {'DcsQvCull.log': f'{ts(t)} far depth: off, DCS uses MSAA (4x): set Anti-aliasing to DLAA\n'})
    rows2 = [hdr] + [f'{iso(T + k)}\t30000\t32607\t90\t1\tflying\t24000\t{25000 if k >= 130 else 23000}\t{-1000 if k >= 130 else 1000}\tsnap' for k in range(190)]
    arm(rig2, f'vramhog_vramhog_{ST}_off', {'live-logs/vram.tsv': '\n'.join(rows2) + '\n'})
    ilog2 = small_exact(ti + 20, 330, 9003, 20) + [bbox_line(s + 6 + 10 * j, 31.0) for s in on_s for j in range(1, 6)]
    arm(rig2, f'instr_instr_{ST}_off', dict(lab, **{'marks.tsv': marks(im), 'DcsQvCull.log': '\n'.join(sorted(ilog2)) + '\n'}))
    # the rig's VRAM gate refused the vramreg arm
    arm(rig2, f'vramreg_vramreg_{ST}_off', {'run.json': {'error': 'VRAM gate: GPU memory used before DCS still 21000 MiB after 2 min (top: vmmem): arm not flown'}})
    # G13: the multiplier never changed (cadence 2 everywhere): NO DATA
    cad2 = [l.replace(f'a={30 << 32}', f'a={40 << 16}') for l in cad]
    arm(rig2, f'live1_cad_live1_cad_abba_{ST}_off', dict(cadarm, **{flight_name(tc - T): '\n'.join(cad2) + '\n'}))
    p, md = readout(root, 'run2')
    check('**KILL**' in row(md, 'lazyevict'), 'C: a failure record -> KILL', row(md, 'lazyevict'))
    check('**KILL**' in row(md, 'trim'), 'H: -10 MB and a 200 ms p95 spike -> KILL', row(md, 'trim'))
    check('**KILL**' in row(md, 'fardepth'), 'D: "far depth: off" -> KILL', row(md, 'fardepth'))
    check('**KILL**' in row(md, 'vramhog'), 'G5: 60 s over budget past the grace, guard silent -> KILL', row(md, 'vramhog'))
    check('**KILL**' in row(md, 'instr') and 'stays OFF' in md, 'G3: self_us 31 us -> stays OFF', row(md, 'instr'))
    check('**NO DATA (VRAM)**' in row(md, 'vramreg'), 'VRAM gate refusal in run.json -> NO DATA (VRAM)', row(md, 'vramreg'))
    check('**NO DATA**' in row(md, 'live1_cad') and 'not applied' in md, 'G13: multiplier not changed live -> NO DATA', row(md, 'live1_cad'))

    # ------------------------------------------------------------------------------------------------- run 3: edge paths
    rig3 = os.path.join(root, 'run3', 'rig')
    # H across midnight: the trim at 23:59:50, a spike at 00:00:00 -> KILL even without the +10 s line
    tm = 24 * 3600 - 80
    trim3 = perf(tm, 60, spikes=(tm + 74,)) + [f'{ts(tm + 70)} dxgi trim: #1 at flight +70 s: local usage 24000 MB -> 23500 MB (budget 29000 MB), non-local 300 -> 280 MB, Trim 900 us']
    arm(rig3, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(trim3) + '\n'})
    # D: frames but no "overlay mask on" line -> NO DATA
    arm(rig3, f'fardepth_fardepth_{ST}_off', {'DcsQvCull.log': f'{ts(t)} far depth: frames 2090 (wanted 2090, mask 0xc), copies 4180, pre-overlay on: overlay arms 2090, copies 0\n'})
    # G5: 50 s over budget inside the grace only -> not a silent guard (REPORT)
    rows3 = [hdr] + [f'{iso(T + k)}\t30000\t32607\t90\t1\tflying\t24000\t{25000 if 30 <= k < 80 else 23000}\t{-1000 if 30 <= k < 80 else 1000}\tsnap' for k in range(200)]
    arm(rig3, f'vramhog_vramhog_{ST}_off', {'live-logs/vram.tsv': '\n'.join(rows3) + '\n'})
    # C: an eviction with a hitch -> KILL
    arm(rig3, f'lazyevict_lazyevict_{ST}_off', {flight_name(lz - T): 'seq=1 ms=40000.0 tid=1 phase=E op=d3d11_bridge result=16 dur_us=0 a=1 b=3 c=3000\n',
        'marks.tsv': marks(win_marks(lz, 6, 'evict leg1')), 'DcsQvCull.log': '\n'.join(perf(lz, 80, spikes=(lz + 42,))) + '\n'})
    # G11 with 2 launches only (no instr A/A windows): NO DATA
    for k, name in enumerate(['live1_aa_live1_aa_1', 'live1_aa_live1_aa_2']):
        t0 = T + 3600 * k
        arm(rig3, f'{name}_{ST}_off', dict(lab, **{'marks.tsv': marks(win_marks(t0, 6, 'aa')),
                                                   'DcsQvCull.log': '\n'.join(small_exact(t0 + 20, 80, 9000, 20)) + '\n'}))
    # H: no +10 s line, no hitch -> NO DATA (not REPORT)
    trim4 = perf(t, 60) + [f'{ts(t + 70)} dxgi trim: #1 at flight +70 s: local usage 24000 MB -> 23500 MB (budget 29000 MB), non-local 300 -> 280 MB, Trim 900 us']
    p, md = readout(root, 'run3')
    check('**KILL**' in row(md, 'trim'), 'H: a hitch across midnight, no +10 s line -> KILL (hitch checked first)', row(md, 'trim') + md[:3000])
    check('**NO DATA**' in row(md, 'fardepth') and 'mask was not on' in md, 'D: no "overlay mask on" line -> NO DATA', row(md, 'fardepth'))
    check('**REPORT**' in row(md, 'vramhog'), 'G5: over budget only inside the guard grace -> not KILL', row(md, 'vramhog'))
    check('**KILL**' in row(md, 'lazyevict') and 'hitch' in md, 'C: an eviction with a p95 spike -> KILL', row(md, 'lazyevict'))
    check('**NO DATA**' in row(md, 'live1_aa'), 'G11: 2 launches -> NO DATA', row(md, 'live1_aa'))
    rig4 = os.path.join(root, 'run4', 'rig')
    arm(rig4, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(trim4)) + '\n'})
    p, md = readout(root, 'run4')
    check('**NO DATA**' in row(md, 'trim'), 'H: no +10 s line, no hitch -> NO DATA', row(md, 'trim'))
    # ---- run 5: an aborted arm voids a KILL too (audit I3); vramhog judges seconds of a contiguous run (audit M4)
    rig5 = os.path.join(root, 'run5', 'rig')
    arm(rig5, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(trim2)) + '\n', 'run.json': {'error': 'awake lost: the headset slept'}})
    rows5 = [hdr] + [f'{iso(T + 2 * k)}\t30000\t32607\t90\t1\tflying\t24000\t{25000 if (k // 15) % 2 and k >= 60 else 23000}\t'
                     f'{-1000 if (k // 15) % 2 and k >= 60 else 1000}\tsnap' for k in range(200)]
    arm(rig5, f'vramhog_vramhog_{ST}_off', {'live-logs/vram.tsv': '\n'.join(rows5) + '\n'})
    p, md = readout(root, 'run5')
    check('**NO DATA (aborted)**' in row(md, 'trim') and 'would have said KILL' in section(md, 'trim'),
          'H: a KILL from an arm with run.json error -> NO DATA (aborted) (I3)', section(md, 'trim'))
    check('**REPORT**' in row(md, 'vramhog') and 'longest contiguous run < -512 MB past the grace: 30 s' in section(md, 'vramhog'),
          'G5: 2-s samples, over budget in 30 s runs (> 40 samples in all) -> no KILL: seconds of one run, not samples (M4)', section(md, 'vramhog'))
    # ---- run 6 / 7: trim WITH a control arm (the same rule as trim2): flat control -> PASS; the control drops 2.4 GB by itself -> NOT RESOLVED
    def trim_pair(name, ctl_drop):
        rigx = os.path.join(root, name, 'rig'); tt = T + 11 * 3600; tc = T + 12 * 3600
        tr_ = perf(tt, 60) + [f'{ts(tt + 70)} dxgi trim: #1 at flight +70 s: local usage 24000 MB -> 23500 MB (budget 29000 MB), non-local 300 -> 280 MB, Trim 900 us',
                              f'{ts(tt + 72)} dxgi trim: #1 +2 s: local usage 23550 MB (-450 MB vs before the call)',
                              f'{ts(tt + 80)} dxgi trim: #1 +10 s: local usage 23580 MB (-420 MB vs before the call)']
        arm(rigx, f'trim_trim_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(tr_)) + '\n', 'run.json': {'fly': iso(tt), 'started': iso(tt - 5)}})
        vr = [f'{ts(tc + 10 * k)} vram: DCS uses {24000 - int(ctl_drop * max(0, min(1, (10 * k - 70) / 10)))} of 29000 MB local budget (80%), non-local 300 MB' for k in range(14)]
        arm(rigx, f'trim_trim_ctl_{ST}_off', {'DcsQvCull.log': '\n'.join(sorted(perf(tc, 60) + vr)) + '\n', 'run.json': {'fly': iso(tc), 'started': iso(tc - 5)}})
        return readout(root, name)
    p, md = trim_pair('run6', 0)
    check('**PASS**' in row(md, 'trim') and 'control +0 MB' in md and 'net -420 MB' in md, 'H: control arm flat -> net -420 MB -> PASS (trim2 rule)', section(md, 'trim'))
    p, md = trim_pair('run7', 2400)
    check('**NOT RESOLVED**' in row(md, 'trim') and 'control -2400 MB' in md, 'H: the control drops 2400 MB by itself in the same window -> net +1980 MB, NOT RESOLVED', section(md, 'trim'))
    # ---- DCS not in front (foreground.tsv) is dirty for every arm, with or without keepDcsFront (GO/NO-GO audit 2026-12-09)
    sys.path.insert(0, HERE)
    import readout_block1 as rb_
    rig8 = os.path.join(root, 'run8', 'rig'); t8 = T + 20 * 3600
    fgrows = 'time\tforeground\tdcsForeground\n' + ''.join(f'{iso(t8 + s)}\tPickerHost\tfalse\n' for s in range(0, 100, 2))
    arm(rig8, f'x_x_{ST}_off', {'foreground.tsv': fgrows, 'run.json': {}})
    arm(rig8, f'y_y_{ST}_off', {'foreground.tsv': fgrows.replace('PickerHost\tfalse', 'DCS\ttrue'), 'run.json': {}})
    arm(rig8, f'z_z_{ST}_off', {'run.json': {}})
    sp, ep = DAY + dt.timedelta(seconds=t8 + 10), DAY + dt.timedelta(seconds=t8 + 60)
    check('DCS not in front' in rb_.dcs_not_front(os.path.join(rig8, f'x_x_{ST}_off'), sp, ep), 'foreground: PickerHost in front in a window of an arm WITHOUT keepDcsFront -> dirty')
    check(rb_.dcs_not_front(os.path.join(rig8, f'y_y_{ST}_off'), sp, ep) == '', 'foreground: DCS in front -> clean')
    check(rb_.dcs_not_front(os.path.join(rig8, f'z_z_{ST}_off'), sp, ep) == '', 'foreground: no foreground.tsv -> unknown, not excluded')

# ---- review rev1 #12: a time-of-day stamp of another day is not placed inside the flight; per file the last unbroken run
import readout_block1 as rb_  # noqa: E402
with tempfile.TemporaryDirectory() as _t:
    _a = os.path.join(_t, 'x_x_1209-1500_off'); os.makedirs(_a)
    with open(os.path.join(_a, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n2026-12-09T15:00:00\t1\tF2\n2026-12-09T15:20:00\t2\tend\n')
    # yesterday 15:05-15:30 (same time of day as today's flight), then today 15:00-15:20 appended after it
    ls = [f'15:{m:02d}:00.000 perf: fps=40.0 yesterday' for m in range(5, 31, 5)] + [f'15:{m:02d}:00.000 perf: fps=50.0 today' for m in range(0, 21, 5)]
    tl = rb_.timed(_a, ls)
    check(len(tl) == 5 and all('today' in l for _, l in tl), f'rev1 #12: yesterday\'s 15:05-15:30 lines before today\'s 15:00-15:20 are dropped (last unbroken run; old Clock kept them as today): {len(tl)} lines')
    # threads interleave by milliseconds, and a real midnight rolls forward: neither breaks the run
    ls2 = ['23:59:58.100 a', '23:59:58.050 b', '23:59:59.900 c', '00:00:01.000 d', '00:00:00.990 e']
    with open(os.path.join(_a, 'marks.tsv'), 'w', encoding='utf-8') as fh:
        fh.write('time\tqpc\tlabel\n2026-12-09T23:59:00\t1\tF2\n')
    tl2 = rb_.timed(_a, ls2)
    check(len(tl2) == 5 and tl2[3][0].day == 10, 'rev1 #12: millisecond interleave and a real midnight keep one run (5 lines, 00:00:01 on the next day)')
    check(len(rb_.last_run([(dt.datetime(2026, 12, 9, 15, 0), 'a'), (dt.datetime(2026, 12, 9, 14, 57, 59), 'b')])) == 1,
          'rev1 #12: a step back of more than RUN_SLACK_S (121 s) starts a new run')
print(f'{passes} passed, {fails} failed')
sys.exit(1 if fails else 0)
