"""Scenario files for the unattended rig (Fable audit 2026-12-07: G8a night run, G11 launch-to-launch A/A, G13 forced
cadence, the instrumented live block). Writes JSON only; starts nothing.

Usage:
  py -3 -I rigplan.py <plan> --template <scenario.json> --out <folder> [options]

Plans:
  aa5      G11. --launches 5 identical arms (one DCS start each), same mission and pose, --minutes 2 in the cockpit,
           a "win <k> aa" mark every --window 20 s. Read with launchvar.py (between- / within-launch variance).
  cadence  G13. The same scene with the OFXR multiplier forced to 2 and to 3 (profile frameGenFactor), ABBA over 4
           launches, [Suite] GpuPassTiming=1 and PassTimelineSec, --minutes 2 each. Read with passtab.py.
  night    G8a. N levers x --lever-minutes (30) of frame-block or minute-block A/B, A/A first and last, <= 2 levers per
           flight (DCS is restarted between flights: VRAM, R134). --levers is a JSON list (see LEVERS below).
           Writes night-plan.json for nightrun.py.
  heavy    G5 / G7 / G2 on a heavy mission: etwcap.ps1 mainstacks, dpcisr, gpuqueue and rtmiss as side scripts at fixed
           times, then nsys-gpumetrics.ps1; one flight, --mission required.
  live1    The first instrumented live hour: aa5 (2 launches, lab profile), cadence (2, pilot profile), one heavy flight
           (pilot profile) on --mission (default the template's). The profile of each part is fixed (LIVE_PLAN).
  loadprobe  One plain start (no new key): loadprobe.py reads whether our OpenXR layers and the Lua loader were in the
           process before DCS's shader loadCache (REVIEW-2 addition 6; the pilot flight of 2026-12-06 already answers it).

Live-prep plans (2026-12-07, LIVE_PLAN block 1 and the night run; one scenario file each, pilot profile unless said):
  instr    G3 black box / B1 / G6 field instruments ([Diag]), lab profile: ABBA 60 s blocks of BlackBox 0/1 (its cost,
           ab_verdict --metric rt --group bbox), then TerrainItems + TerrainPhases on. Read: diag_report.py, ab_verdict.
  g9copy   G9 / A3: OFXR copy GPU timers ([diagnostics] copy_timers=1), two arms: normal FG (A3's decider) and foveated
           FG, --minutes in F1 each. Read: copy_gpu.py per arm, ab_verdict --budget (T3).
  vramreg  G3 OFXR (VRAM audit) + G4: [diagnostics] vram_registry=1, [Suite] VramCount=1, --minutes in F1, a mission
           restart, --minutes again. Read: vram_registry.py, vramcount.py, vramsnap.py.
  lazyevict  C: as vramreg with [ofxr] lazy_runtime_evict_ms=3000 (registry on to count evictions). Read: vram_registry
           (evicted / made resident / failures), against the vramreg flight.
  fardepth D: [Perception] FarDepthOverlayMask=1 on an F-16 HUD scene (--mission, default the template's), 3 min in F1
           with three DCS window shots for the pilot's look. Read: the "far depth:" lines, vram lines.
  trim     H: [Dev] TrimAfterFlySec=70, --minutes past the trim. Read: the "dxgi trim:" lines, perf lines around it.
  vramhog  G5: the VRAM guard on, vramhog.exe holding a ramp of MB from FLY+30 s (tools\\vram\\hog-side.ps1) until the
           guard closes DCS or the ramp ends. Read: vram-guard.txt, vram.tsv, hog-steps.tsv.
  dfr      DFR study (LIVE_PLAN last section): three arms per scene, (i) bundled Quad Views, (ii) stereo + Foveated SR,
           (iii) stereo + plain DLSS; FG off, DLSS 5 off, GPU pass timing; --mission (ramp) and --mission2 (low flight).

Common options: --profile lab|pilot (lab = FG off, DLSS 5 off, LAB_PROFILES.md; pilot = the pilot's profile copy as is,
freeVram and lowerMonitor false in both), --mission <miz> (default: the template's), --tools <folder> (the tools\\etw folder on the
rig; default: next to this file, or <--repo>\\tools\\etw), --repo <checkout> (where the rig finds tools\\etw and tools\\vram;
for a placeholder filled later), --holdpose (adds [Suite] HoldPose=1 to engineIniPre: the module holds the pose on
top of the simulated head), --playlist (also writes playlist.json for go-fgdiag.next.ps1 -Playlist), --fg foveated|normal
(the frame-generation mode of every flight with FG on, written as the scenario's "fgMode" for the rig runner; default
foveated = what the pilot flies. VRAM audit item A, 2026-12-07: rig flights used to run normal FG, +2-2.5 GB the pilot
never has. Use --fg normal only for a test of normal FG itself).

LEVERS (night): [{"name": "spread", "kind": "frameab", "mask": 2048, "frames": 32}, {"name": "k16", "kind": "ini",
"section": "D3D", "key": "K16", "a": "0", "b": "1", "block": 60}]. kind frameab = the payload's FrameAb (RtLeanOff bits
only, today); kind ini = ABBA minute blocks written through engineini, read by ab_verdict.py (block = seconds).

Every scenario keeps the template's machine paths (payload, developer ini, rig extension) and sets freeVram and lowerMonitor false.
"""
import argparse, copy, json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.normpath(os.path.join(HERE, '..', 'etw'))
LAB = {'frameGen': 'Off', 'neuralRendering': False}
SETTLE = [  # F2 (outside) then F1 (cockpit), then a settle: the template frameab.json's start
    {'do': 'orbit', 'cmd': {'view': 'air', 'mode': 'off'}, 'label': 'F2'},
    {'do': 'wait', 'seconds': 15},
    {'do': 'orbit', 'cmd': {'view': 'cockpit', 'mode': 'off'}, 'label': 'F1'},
    {'do': 'wait', 'seconds': 10},
]


class Sched:
    """A sequential schedule: every action at 15 s + a small step (the runner runs them in order; 'wait' holds)."""
    def __init__(self):
        self.items, self.t, self.sec = [], 15.0, 15.0

    def add(self, act, seconds=0.0):
        self.t = round(self.t + 0.01, 2)
        a = dict(act); a['at'] = self.t
        self.items.append(a)
        self.sec += seconds
        return self

    def wait(self, s):
        return self.add({'do': 'wait', 'seconds': s}, s)

    def mark(self, label):
        return self.add({'do': 'mark', 'label': label})

    def ini(self, section, kv):
        return self.add({'do': 'engineini', 'section': section, 'set': {k: str(v) for k, v in kv.items()}})

    def side(self, script, name, seconds, **args):
        a = {'do': 'sidescript', 'script': script, 'name': name, 'seconds': int(seconds)}
        if args:
            a['args'] = {k: str(v) for k, v in args.items()}
        return self.add(a)

    def settle(self):
        for x in SETTLE:
            self.add(x, x.get('seconds', 0))
        return self


def base(o, name, measures, cannot):
    sc = copy.deepcopy(o.tpl)
    sc['name'] = name
    sc['status'] = 'ready'
    sc['measures'] = measures
    sc['cannotJudge'] = cannot
    if o.mission:
        sc['mission'] = o.mission
    po = sc.setdefault('profileOverrides', {})
    po['freeVram'] = False
    po['lowerMonitor'] = False   # 2026-12-08: the monitor mode switch moved windows over DCS's (shots of the desktop)
    sc['fgMode'] = o.fg
    if o.profile == 'lab':
        po.update(LAB)
    else:
        for k in ('frameGen', 'neuralRendering', 'frameGenFactor'):
            po.pop(k, None)
    pre = sc.setdefault('engineIniPre', {})
    pre.setdefault('General', {})['Beeps'] = '0'
    pre.setdefault('Log', {})['PerfIntervalSec'] = '2'
    pre['Log']['VramIntervalSec'] = '10'   # the payload's DXGI budget/usage line: the rig VRAM guard's second source
    if o.holdpose:
        pre.setdefault('Suite', {})['HoldPose'] = '1'
    sc['schedule'] = []
    sc['arms'] = []
    sc['flyOrder'] = []
    sc['sideEffects'] = [
        'no input, no focus; rig autostart; simulated head and gaze; F2 then F1',
        f'frame generation, where on: {o.fg} (fgMode {o.fg})',
        f'the pilot profile copy, freeVram off, {"lab profile: FG off, DLSS 5 off" if o.profile == "lab" else "pilot profile as is"}',
        'the pilot profile re-applied after']
    return sc


def arm(sc, o, name, sched, extra_overrides=None):
    a = {'name': name, 'options': [False], 'mission': sc['mission'], 'seconds': int(sched.sec + 5), 'schedule': sched.items}
    if extra_overrides:
        a['profileOverrides'] = extra_overrides
    sc['arms'].append(a)
    sc['flyOrder'].append(name)
    sc['seconds'] = max(int(sc.get('seconds') or 0), a['seconds'])


def write(o, sc):
    p = os.path.join(o.out, sc['name'] + '.json')
    with open(p, 'w', encoding='utf-8') as fh:
        json.dump(sc, fh, indent=2)
    o.written.append(p)
    return p


def plan_aa5(o, launches=None, name='aa5'):
    n = launches or o.launches
    sc = base(o, name, f'G11: {n} launches of the same scene (A/A between DCS starts), {o.minutes} min in F1 each, a mark every '
             f'{o.window} s. Verdict: launchvar.py (between- and within-launch sd, ICC, launches needed for an MDE).',
             'Anything that changes between launches by design (none here); scenes other than this one.')
    sc['engineIniPre'].setdefault('D3D', {})['SmallExactLogSec'] = '2'     # "small exact2" rt_us/f lines (render-thread ms/frame)
    for i in range(1, n + 1):
        s = Sched().settle()
        for k in range(1, int(o.minutes * 60 // o.window) + 1):
            s.mark(f'win {k} aa').wait(o.window)
        s.mark('end')
        arm(sc, o, f'{name}_{i}', s)
    sc['sideEffects'].append(f'{n} DCS starts')
    return write(o, sc)


def plan_cadence(o, launches=4, name='cadence'):
    order = ['2', '3', '3', '2'][:launches] if launches <= 4 else (['2', '3', '3', '2'] * 4)[:launches]
    sc = base(o, name, f'G13: the same scene with the OFXR multiplier forced to 2 and to 3 (profile frameGenFactor), ABBA over '
             f'{launches} launches, {o.minutes} min each, GPU pass timing on. Verdict: passtab.py (per pass, cadence 3 - 2).',
             'Pass timing costs ~0.6 ms of render thread in both arms; the pilot\'s adaptive cadence (frameGenFactor 0).')
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    pre = sc['engineIniPre'].setdefault('Suite', {})
    pre['GpuPassTiming'] = '1'
    pre['PassTimelineSec'] = '10'
    for i, f in enumerate(order, 1):
        s = Sched().settle()
        for k in range(1, int(o.minutes * 60 // o.window) + 1):
            s.mark(f'block {k} cad{f} x{f}').wait(o.window)
        s.mark('end')
        arm(sc, o, f'{name}_{i}_x{f}', s, {'frameGenFactor': int(f)})
    sc['sideEffects'].append(f'{launches} DCS starts; OFXR fixed at 2X / 3X')
    return write(o, sc)


def plan_heavy(o, name='heavy'):
    t = o.tools
    sc = base(o, name, 'G7 main-thread stacks, G5 DPC/ISR with stacks, G2 GPU queue, R1.4B RT cache-miss proxy, G4 NVIDIA '
             'counters, one after the other on a heavy mission (each capture alone: they share the kernel logger). '
             'Readers: stacks.py main / kernel / miss, gpuqueue.py, nsys_passes.py.',
             'Costs of the captures themselves (mainstacks ~1 kHz sampling with stacks); anything outside the captured windows.')
    s = Sched().settle()
    sec = {'mainstacks': 30, 'dpcisr': 20, 'gpuqueue': 10, 'rtmiss': 15}
    for prof in ('mainstacks', 'dpcisr', 'gpuqueue', 'rtmiss'):
        s.mark(f'etw {prof}')
        s.side(os.path.join(t, 'etwcap.ps1'), f'etw-{prof}', sec[prof], Profile=prof, Export='later')
        s.wait(sec[prof] + 25)            # capture + stop + merge before the next session starts
    s.mark('nsys gpumetrics')
    s.side(os.path.join(t, 'nsys-gpumetrics.ps1'), 'nsys', 8, Export='later')
    s.wait(30)
    s.mark('end')
    arm(sc, o, name, s)
    sc['sideEffects'].append('elevated ETW / Nsight captures (UAC prompt-free only when the runner is elevated); exports after the flight')
    return write(o, sc)


def plan_loadprobe(o, name='loadprobe'):
    sc = base(o, name, "REVIEW-2 addition 6: whether our code is in the process before DCS's shader loadCache. Read with "
             "loadprobe.py: dcs.log OpenXR instance / D3D11 device / loadCache lines against our layers' first log lines and "
             "the Lua loader's start (no new key: the logs every flight writes).",
             'Whether early shader bytes are usable (a later step); anything after FLY.')
    s = Sched().settle().mark('end')
    arm(sc, o, name, s)
    return write(o, sc)


def plan_night(o):
    levers = json.loads(open(o.levers, encoding='utf-8').read() if os.path.exists(o.levers) else o.levers)
    flights, cur = [], []
    for lv in levers:
        cur.append(lv)
        if len(cur) == 2:
            flights.append(cur); cur = []
    if cur:
        flights.append(cur)
    plan = {'plan': 'night', 'leverMinutes': o.lever_minutes, 'aaMinutes': o.aa_minutes, 'flights': []}
    for fi, group in enumerate(flights, 1):
        name = f'night{fi}'
        sc = base(o, name, f'G8a night run, flight {fi}: ' + ', '.join(l['name'] for l in group) + f', {o.lever_minutes} min each, '
                 f'A/A {o.aa_minutes} min first and last. Verdict: nightrun.py report (frame_ab.py / ab_verdict.py, MDE).',
                 'Cost moved to other threads (frame-block levers read the render thread only); other scenes.')
        s = Sched().settle()
        fa = [l for l in group if l['kind'] == 'frameab']
        if any(l['kind'] == 'ini' for l in group):          # ab_verdict.py --metric rt reads the "small exact2" lines
            sc['engineIniPre'].setdefault('D3D', {})['SmallExactLogSec'] = '2'
        if fa:
            s.ini('Bench', {'FrameAbFrames': fa[0].get('frames', 32), 'FrameAbGuard': fa[0].get('guard', 4), 'FrameAbLogSec': 10,
                            'FrameAbPassMs': 1, 'FrameAbLever': 'RtLeanOff'}).wait(5)
            s.mark('aa').ini('Bench', {'FrameAb': 2, 'FrameAbMask': 0}).wait(o.aa_minutes * 60)
        else:
            s.mark('aa')
            for k in range(1, int(o.aa_minutes * 60 // 60) + 1):
                s.mark(f'block {k} aa {"a" if k % 2 else "b"}').wait(60)
        entries = []
        for lv in group:
            if lv['kind'] == 'frameab':
                s.mark(f'ab{lv["mask"]} {lv["name"]}').ini('Bench', {'FrameAb': 1, 'FrameAbMask': lv['mask']}).wait(o.lever_minutes * 60)
                entries.append({'name': lv['name'], 'kind': 'frameab', 'mask': lv['mask'], 'metric': lv.get('metric', 'rt')})
            else:
                blk = int(lv.get('block', 60)); n = max(4, int(o.lever_minutes * 60 // blk))
                pattern = ['off', 'on', 'on', 'off']
                if fa:
                    s.ini('Bench', {'FrameAb': 0})
                for k in range(n):
                    w = pattern[k % 4]
                    s.ini(lv['section'], {lv['key']: lv['b'] if w == 'on' else lv['a']})
                    s.mark(f'block {k + 1} {lv["name"]} {w}').wait(blk)
                s.ini(lv['section'], {lv['key']: lv['a']})
                entries.append({'name': lv['name'], 'kind': 'ini', 'key': f'{lv["section"]}.{lv["key"]}', 'group': lv['name'],
                                'metric': lv.get('metric', 'rt'), 'settle': lv.get('settle', 6)})
        if fa:
            s.mark('aa2').ini('Bench', {'FrameAb': 2, 'FrameAbMask': 0}).wait(o.aa_minutes * 60).ini('Bench', {'FrameAb': 0})
        s.mark('end')
        arm(sc, o, name, s)
        write(o, sc)
        plan['flights'].append({'arm': name, 'levers': entries, 'minutes': round(s.sec / 60, 1)})
    p = os.path.join(o.out, 'night-plan.json')
    with open(p, 'w', encoding='utf-8') as fh:
        json.dump(plan, fh, indent=2)
    o.written.append(p)


def plan_simple(o, name, measures, cannot, build, profile=None, fg=None):
    """One scenario, one arm: build(sc, sched) adds keys and the schedule after the settle."""
    keep = (o.profile, o.fg)
    if profile:
        o.profile = profile
    if fg:
        o.fg = fg
    try:
        sc = base(o, name, measures, cannot)
    finally:
        o.profile, o.fg = keep
    s = Sched().settle()
    build(sc, s)
    s.mark('end')
    arm(sc, o, name, s)
    return sc


def f1_windows(s, minutes, window, tag):
    for k in range(1, int(minutes * 60 // window) + 1):
        s.mark(f'win {k} {tag}').wait(window)


def plan_instr(o, name='instr'):
    def build(sc, s):
        sc['engineIniPre'].setdefault('D3D', {})['SmallExactLogSec'] = '2'
        sc['engineIniPre'].setdefault('Diag', {}).update({'BlackBox': '0', 'BlackBoxSec': '10', 'TerrainItems': '0',
                                                          'TerrainPhases': '0', 'FrameMarks': '0'})
        for k, w in enumerate(['off', 'on', 'on', 'off', 'off', 'on', 'on', 'off'], 1):   # ABBA BAAB, 60 s blocks
            s.ini('Diag', {'BlackBox': 1 if w == 'on' else 0}).mark(f'block {k} bbox {w}').wait(60)
        s.ini('Diag', {'BlackBox': 1, 'TerrainItems': 1, 'TerrainPhases': 1, 'FrameMarks': 1}).mark('instr all on').wait(o.minutes * 60)
        s.ini('Diag', {'BlackBox': 0, 'TerrainItems': 0, 'TerrainPhases': 0, 'FrameMarks': 0})
    sc = plan_simple(o, name, 'G3 black box cost (ABBA 60 s blocks, BlackBox 0/1: ab_verdict --metric rt --group bbox; ON if '
                     '<= 0.02 ms/frame), then B1 terrain items, G6 terrain phases and G8b frame marks on together. Read: '
                     'diag_report.py on DcsQvCull.log.', 'GPU-side cost of the black box (GpuEvery 16); other scenes.', build,
                     profile='lab')
    return write(o, sc)


def plan_g9copy(o, name='g9copy'):
    sc = base(o, name, 'G9 / A3: GPU time of every OFXR copy (OFXR 0156 [diagnostics] copy_timers=1) per application '
             'frame, normal FG (A3 decider: build "reference instead of copy" if >= 0.4 ms/frame) and foveated FG. Read: '
             'copy_gpu.py on each flight log; ab_verdict --budget (T3).', 'Copies of other OFXR modes; the cost of the '
             'timers themselves (upper bounds, see copy_gpu.py).')
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    sc['diagnostics'] = dict(sc.get('diagnostics') or {}, logging_enabled='1', copy_timers='1')
    for fg in ('normal', 'foveated'):
        s = Sched().settle()
        f1_windows(s, o.minutes, o.window, f'g9 {fg}')
        s.mark('end')
        arm(sc, o, f'{name}_{fg}', s)
        sc['arms'][-1]['fgMode'] = fg
    sc['sideEffects'].append('2 DCS starts: normal FG then foveated FG (arm fgMode)')
    return write(o, sc)


def restart_legs(s, minutes, window, tag):
    """--minutes in F1, a mission restart, F1 again in leg 2, --minutes again."""
    f1_windows(s, minutes, window, f'{tag} leg1')
    s.add({'do': 'restart', 'label': f'{tag} restart', 'timeoutSec': 120, 'awakeSec': 40})
    for x in SETTLE:   # leg 2: the same F2 -> F1 settle after the new FLY
        a = dict(x); a['leg'] = 2
        s.add(a, x.get('seconds', 0))
    for k in range(1, int(minutes * 60 // window) + 1):
        s.add({'do': 'mark', 'label': f'win {k} {tag} leg2', 'leg': 2})
        s.add({'do': 'wait', 'seconds': window, 'leg': 2}, window)
    s.add({'do': 'mark', 'label': 'end', 'leg': 2})
    s.sec += 90   # the restart's load


def plan_vramreg(o, name='vramreg', evict_ms=0):
    lazy = evict_ms > 0
    sc = base(o, name, ('C: lazy runtime swapchains Evicted after %d ms instead of destroyed ([ofxr] lazy_runtime_evict_ms), '
                        'registry on to count them; the same schedule as vramreg (its baseline). Read: vram_registry.py '
                        '(evicted / made resident / failures, lazy_runtime live bytes) against vramreg.' % evict_ms) if lazy else
             'G3 (VRAM audit): OFXR allocation registry ([diagnostics] vram_registry=1, vram_status result=20-25) and G4 '
             '[Suite] VramCount across a mission restart. Read: vram_registry.py, vramcount.py, vramsnap.py (DCS.exe).',
             'Allocations outside OFXR and the engine module (DCS, Cheeky, the runtime); scenes other than this one.')
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    sc['diagnostics'] = dict(sc.get('diagnostics') or {}, logging_enabled='1', vram_registry='1')
    if lazy:
        sc['ofxr'] = dict(sc.get('ofxr') or {}, lazy_runtime_evict_ms=str(evict_ms))
    else:
        sc['engineIniPre'].setdefault('Suite', {}).update({'VramCount': '1', 'VramCountSec': '20', 'VramCountCreates': '1'})
    s = Sched().settle()
    restart_legs(s, o.minutes, o.window, 'evict' if lazy else 'reg')
    arm(sc, o, name, s)
    sc['sideEffects'].append('1 DCS start, 1 mission restart (+57..186 MB of DLSS features per load, R134)')
    return write(o, sc)


def plan_fardepth(o, name='fardepth'):
    def build(sc, s):
        sc['engineIniPre'].setdefault('Perception', {})['FarDepthOverlayMask'] = '1'
        sc['engineIniPre']['Log']['VramIntervalSec'] = '10'
        s.mark('fd on')
        for k, t in enumerate((60, 60, 50), 1):
            s.wait(t).add({'do': 'shot', 'name': f'hud{k}'})
            # the headset image itself (capture layer, inside the process): no window, focus or desktop mode in the way
            s.add({'do': 'capture', 'frames': 2, 'budget_mb': 400, 'tag': f'hud{k}'})
        s.wait(10)
    sc = plan_simple(o, name, 'D: Far depth R8 overlay mask ([Perception] FarDepthOverlayMask=1, post read in place) on an '
                     'F-16 HUD scene, 3 min in F1; three DCS window shots and three headset captures (capture layer) for the pilot. Read: the "far depth:" lines (no '
                     'fallback, no off), vram lines; the pilot looks at the HUD in the shots and captures.', 'HUDs of other aircraft.',
                     build, fg='foveated')
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    if o.mission2:
        sc['mission'] = o.mission2
        sc['arms'][0]['mission'] = o.mission2
    return write(o, sc)


def plan_trim(o, name='trim'):
    def build(sc, s):
        sc['engineIniPre'].setdefault('Dev', {})['TrimAfterFlySec'] = '70'
        sc['engineIniPre']['Log']['VramIntervalSec'] = '10'
        f1_windows(s, max(o.minutes, 2.5), o.window, 'trim')
    sc = plan_simple(o, name, 'H: one IDXGIDevice3::Trim on DCS\'s device 70 s into steady flight ([Dev] TrimAfterFlySec=70), '
                     'DXGI usage before / after / +2 s / +10 s. Read: the "dxgi trim:" lines; perf lines around it (hitch).',
                     'Whether the memory stays freed past +10 s under load; other scenes.', build)
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    return write(o, sc)


def plan_vramhog(o, name='vramhog'):
    hog = os.path.join(o.repo, 'tools', 'vram', 'hog-side.ps1') if o.repo else os.path.normpath(os.path.join(HERE, '..', 'vram', 'hog-side.ps1'))
    def build(sc, s):
        s.mark('hog start')
        s.side(hog, 'vramhog', 300, Steps='0:2048,30:4096,60:6144,90:8192,120:10240,150:12288')
        f1_windows(s, 5, 30, 'hog')
    sc = plan_simple(o, name, 'G5: over-budget behaviour with the rig VRAM guard on: vramhog.exe holds 2 GB more every 30 s '
                     '(2 -> 12 GB) from FLY+25 s. Expected: the guard closes DCS (budget - usage > 512 MB for 20 s) before '
                     'any freeze. Read: vram-guard.txt, vram.tsv (headroom), vramhog\\hog-steps.tsv, perf lines.',
                     'Behaviour under other kinds of pressure (another game, a video); the pilot\'s own budget.', build)
    sc['profileOverrides'].update({'frameGen': 'Nvidia'})
    sc['sideEffects'].append('holds up to 12 GB of VRAM in a test process during the flight; the guard is expected to close DCS')
    return write(o, sc)


DFR_ARMS = [('qv', {'quadViews': 'QuadViewsFoveated', 'foveatedDlss': False}),
            ('fsr', {'quadViews': 'None', 'foveatedDlss': True}),
            ('dlss', {'quadViews': 'None', 'foveatedDlss': False})]


def plan_dfr(o, name='dfr'):
    sc = base(o, name, 'DFR study (LIVE_PLAN, user suggestion 2026-12-07): (i) bundled Quad Views with per-view presets, '
             '(ii) stereo + eye-tracked Foveated SR (simulated gaze, centre), (iii) stereo + plain DLSS; FG off, DLSS 5 off, '
             'same Pimax render resolution; per scene. Read: rt (small exact2), fps, GPU frame / pass ms (GpuPassTiming, '
             'the DLSS pass), DCS VRAM (vramsnap) per arm.', 'The periphery look (pilot\'s eyes); FG and DLSS 5 on top.')
    sc['profileOverrides'].update({'frameGen': 'Off', 'neuralRendering': False})
    sc['engineIniPre'].setdefault('D3D', {})['SmallExactLogSec'] = '2'
    sc['engineIniPre'].setdefault('Suite', {}).update({'GpuPassTiming': '1', 'PassTimelineSec': '10'})
    scenes = [('ramp', sc['mission'])] + ([('low', o.mission2)] if o.mission2 else [])
    for scene, miz in scenes:
        for arm_name, ov in DFR_ARMS:
            s = Sched().settle()
            f1_windows(s, o.minutes, o.window, f'dfr {scene} {arm_name}')
            s.mark('end')
            arm(sc, o, f'{name}_{scene}_{arm_name}', s, dict(ov))
            sc['arms'][-1]['mission'] = miz
    sc['sideEffects'].append(f'{len(sc["arms"])} DCS starts (Quad Views / stereo switch needs a start)')
    return write(o, sc)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('plan', choices=['aa5', 'cadence', 'night', 'heavy', 'live1', 'loadprobe', 'instr', 'g9copy', 'vramreg',
                                     'lazyevict', 'fardepth', 'trim', 'vramhog', 'dfr'])
    ap.add_argument('--template', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--profile', choices=['lab', 'pilot'], default='lab')
    ap.add_argument('--mission', default='')
    ap.add_argument('--mission2', default='')   # fardepth: the F-16 HUD scene; dfr: the second scene (low flight)
    ap.add_argument('--tools', default='')
    ap.add_argument('--repo', default='')   # the checkout whose tools the rig runs (a placeholder such as @@REPO@@ is kept as is)
    ap.add_argument('--holdpose', action='store_true')
    ap.add_argument('--launches', type=int, default=5)
    ap.add_argument('--minutes', type=float, default=2.0)
    ap.add_argument('--window', type=int, default=20)
    ap.add_argument('--levers', default='[]')
    ap.add_argument('--lever-minutes', type=float, default=30.0)
    ap.add_argument('--aa-minutes', type=float, default=10.0)
    ap.add_argument('--playlist', action='store_true')
    ap.add_argument('--fg', choices=['foveated', 'normal'], default='foveated')
    o = ap.parse_args(argv)
    if not o.tools:
        o.tools = os.path.join(o.repo, 'tools', 'etw') if o.repo else TOOLS
    with open(o.template, encoding='utf-8') as fh:
        o.tpl = json.load(fh)
    for k in ('arms', 'schedule', 'flyOrder'):
        o.tpl.pop(k, None)
    os.makedirs(o.out, exist_ok=True)
    o.written = []
    if o.plan == 'aa5':
        plan_aa5(o)
    elif o.plan == 'cadence':
        plan_cadence(o, launches=4)
    elif o.plan == 'heavy':
        plan_heavy(o)
    elif o.plan == 'loadprobe':
        plan_loadprobe(o)
    elif o.plan == 'night':
        plan_night(o)
    elif o.plan == 'live1':
        keep = o.profile
        o.profile = 'lab'
        plan_aa5(o, launches=2, name='live1_aa')
        o.profile = 'pilot'
        plan_cadence(o, launches=2, name='live1_cad')
        plan_heavy(o, name='live1_heavy')
        o.profile = keep
    elif o.plan == 'instr':
        plan_instr(o)
    elif o.plan == 'g9copy':
        plan_g9copy(o)
    elif o.plan == 'vramreg':
        plan_vramreg(o)
    elif o.plan == 'lazyevict':
        plan_vramreg(o, name='lazyevict', evict_ms=3000)
    elif o.plan == 'fardepth':
        plan_fardepth(o)
    elif o.plan == 'trim':
        plan_trim(o)
    elif o.plan == 'vramhog':
        plan_vramhog(o)
    elif o.plan == 'dfr':
        plan_dfr(o)
    if o.playlist:
        items = []
        for p in o.written:
            if p.endswith('.json') and not p.endswith('night-plan.json'):
                sc = json.load(open(p, encoding='utf-8'))
                items.append({'scenario': p, 'arms': ','.join(sc['flyOrder']), 'label': sc['name']})
        pl = os.path.join(o.out, 'playlist.json')
        with open(pl, 'w', encoding='utf-8') as fh:
            json.dump({'items': items, 'pauseSec': 60, 'keepGoing': False}, fh, indent=2)
        o.written.append(pl)
    for p in o.written:
        print('wrote', p)
    return 0


if __name__ == '__main__':
    sys.exit(main())
