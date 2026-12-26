"""readout_verify_r12.py: read-out of the r12 verify starts on DCS 2.9.33.31054 (fly-r12-verify.ps1, 2026-12-11).

  py -3 -I readout_verify_r12.py --run <round> [--repo <checkout>] [--dcs-logs <dir>]
  py -3 -I readout_verify_r12.py --early --arm <run>\\early --item verifyr12 [--arm-name verify|vsound]   (the rig's watchdog)
  py -3 -I readout_verify_r12.py --check-source [--repo <checkout>] [--commit <the package's>]   (without --commit: the files on disk)

Extends readout_verify2933.py (imported, not changed) for trial-r12 (r12/integ bc02bccf). Two arms, two DCS starts:
  verify   the pilot profile + the test flags, FG / DLSS / 3D audio as the pilot has them, census_f4_germany_f2 (F-4E ramp),
           the same developer-ini additions as r10's verify ([Shadows] CascadeCache=1, [Suite] FrameStartGap=1,
           GpuPassTiming=1, HoldPose=1, one suite step).
  vsound   the same profile with binauralAudio=false and engineCpuOptSoundCull=true (the app writes CPU Opt SoundCull=1
           only when 3D headphone audio is off: Models.cs UsesCpuOptSoundCull), no suite: only CPU Opt's init line is read.
Writes <round>\\readout-verifyr12.md / .json ({"item", "verdict", "arms": {verify: {...}, vsound: {...}}}). Exit 0 (any verdict).

PRE-REGISTERED (2026-12-11 01:20, before any r12 start flew). Literals checked against r12/integ bc02bccf.
verify arm, required rows = readout_verify2933's rows (census mode) with ONE change:
  reloc           REPORT only: r12 removed reloc.h and the sig-scan path (52cb60f3, S6); "reloc:" lines are no longer written.
                  Replaced by the two resolver rows below.
  analysed_rva    kept as in readout_verify2933, but its literal "not this build's analysed RVA" is gone from r12's
                  gpu_pass_timing.h (the resolver refuses instead, as a "resolve: <lever> off:" line, which resolve_levers
                  catches); the row still needs the GPU pass timing phase to have run.
and these r12 rows (all required):
  resolve_sum     at least one resolver summary "resolve: <module> 0x<stamp>: N verified (M moved...), R refused" (resolver.h);
                  the refused dependency counts are REPORTED (a dependency refused in a module is not a lever refusal).
  resolve_levers  no lever refusal line "resolve: <lever> off: ..." (resolver.h Lever(), ng_build.h, ovl_cpu.h), no
                  "scene: ...; view classification, culling and the collection readers off" line, no
                  "cockpit ipd overlays (cpu): ...; the cockpit symbology stays at DCS's camera" refusal.
  scene_layout    "scene: CollectionInfo and ClippingVolume layout verified from Scene.dll's code" (S6 SceneLayout, wiring.inc)
  overlay_cpu     "cockpit ipd overlays (cpu): hooked the record replay" with "sites found by content" in the line (S6
                  OverlayCpu, ovl_cpu.h); needs Depth boost (dual camera) on, as the pilot has it. If the profile has the dual
                  camera off the row is FAIL with that reason (the start cannot show it).
  prefilter_ini   the flown DcsQvCull.ini (engine-ini-flown.ini = the deployed ini as the app wrote it + the scenario's
                  pre-keys, none of which touch [D3D]) has [D3D] BillboardPrefilterCache=1 when it has BillboardVbSpread > 0
                  (Faster distant trees on: ConfigurationWriters.cs writes the cache with the spread, e4a4a41e). With the
                  spread off (0 / absent) the row is FAIL ("switch off in the profile: not shown").
  transport       Cheeky's log (arm\\cheeky\\*.log) has "DCS transport worker: N focus evaluations off the render thread" with
                  N > 0 at least once (DcsTransportWorker=1 written with DLSS 5 on; the pilot has neuralRendering on). The
                  profile's neuralRendering must be true (profile.json in the arm), else FAIL ("switch off: not shown").
  ofxr_keys       (added 2026-12-11 01:25, coordinator addition A, before any r12 flight) the flown OFXR ini
                  (arm/live/ofxr/ofxr_bridge.ini) has sharp_composition=0 (0141 not shipped: written 0 unless the pilot turned
                  it on; the pilot profile has it off) and free_cadence absent or 0 (0219's free cadence is not written by the
                  app, stays at the layer default 0). REQUIRED.
REPORT rows of the verify arm (addition A; printed, never decide): sharp_hud (lines naming Sharp HUD), fg_hud_layer (OFXR
hud_symbology value + "cockpit mask: overlay symbology" lines), far_depth ("far depth:" line count, any off / refused /
unavailable line quoted), colour ([Color] Mode in the flown ini, colour lines), pupil_shift ([PupilShift] Enabled,
PupilShift.log lines), cockpit_space ("audio: cockpit space:" lines), live_reload (reload lines; not exercised in this start),
ofxr_0219 (trim_floor / free_cadence / free-cadence lines in the OFXR flight log).
vsound arm REPORT (added 01:35, before any flight): pin_legs, the "vb pin: load total" lines with [D3D] BillboardPinAtCreation=1
and one mission restart in this arm (does a restart re-create the billboard VBs: decides fly-r12-vbpin.ps1's in-start design).
The restart and the pin key are not part of any required row (the CPU Opt init line is written at DCS start, before both).
vsound arm, required rows: dcs_version, mission, mission_done, flying, cpu_init, cpu_terrain, cpu_route, exit (as
readout_verify2933), and
  cpu_sound       CPU Opt's init line of this start has "sound=on(by=content)" (lib.rs: format!("on(by={proof})"), proof
                  "content" when resolve_sound finds SND_process's callees by content). "sound=disabled" = FAIL (the switch
                  did not reach CPU Opt), "sound=skip(...)" / "on(by=<build>[...])" = FAIL with the line.
  profile_sound   the arm's profile.json has binauralAudio false and engineCpuOptSoundCull true.
VERDICT: PASS only when every required row of BOTH arms is PASS. A missing arm folder = NO DATA (of that arm) = not PASS.
AMENDMENT 2026-12-16 (before any start of cand-r12l; the coordinator's decision on the pilot's order for a quick release round):
  --first-start-only reads the verify arm alone: PASS (first start only) when every required row of it is PASS, and no vsound arm is
  wanted. Allowed only for a package whose dcs_cpu_opt.dll is byte for byte the one whose vsound arm passed (round 20261214-2245); the
  runner's pre-flight checks the hash and fails otherwise. Without the switch nothing changed.
--early ABORT rows: verify arm = readout_verify2933's EARLY_ROWS without reloc, plus scene_layout and resolve_levers (both
logged at install); vsound arm = dcs_version, mission, mission_done, flying.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb       # noqa: E402
import readout_verify2933 as v33  # noqa: E402

ITEM = 'verifyr12'
REPO_DEFAULT = r'E:\Storage\Code Projects\DCSControl'
SCENE_OK = "scene: CollectionInfo and ClippingVolume layout verified from Scene.dll's code"
SCENE_OFF_RX = re.compile(r'scene: .*; view classification, culling and the collection readers off')
OVL_HOOK = 'cockpit ipd overlays (cpu): hooked the record replay'
OVL_OFF_RX = re.compile(r"cockpit ipd overlays \(cpu\): .*; the cockpit symbology stays at DCS's camera")
RES_SUM_RX = re.compile(r'resolve: (\S+) 0x[0-9a-fA-F]+: (\d+) verified \((\d+) moved[^)]*\), (\d+) refused')
RES_OFF_RX = re.compile(r'resolve: (.+?) off: ')
WORKER_RX = re.compile(r'DCS transport worker: (\d+) focus evaluations off the render thread')
SOUND = 'sound=on(by=content)'

R12_ROWS = [  # (id, what, source file, literals)
    ('resolve_sum', 'resolver summary lines (refused deps reported)', 'native/dcsqvcull/src/resolve/resolver.h',
     ['resolve: %ls 0x%08x: %d verified (%d moved%s), %d refused%s']),
    ('resolve_levers', 'no "resolve: <lever> off:", no scene readers off, no overlay refusal', 'native/dcsqvcull/src/resolve/resolver.h',
     # 2026-12-13 (instrument, before any cand-r12e flight): 7ded86b5 builds the line as a string (every refusing
     # dependency named); the line still starts 'resolve: <lever> off: ', which RES_OFF_RX reads unchanged.
     ['std::string("resolve: ") + l.name + " off: "']),
    ('scene_layout', f'"{SCENE_OK}"', 'native/dcsqvcull/src/main/wiring.inc',
     [SCENE_OK, 'scene: %s; view classification, culling and the collection readers off']),
    ('overlay_cpu', '"cockpit ipd overlays (cpu): hooked the record replay ... found by content"', 'native/dcsqvcull/src/ovl_cpu.h',
     ['cockpit ipd overlays (cpu): hooked the record replay', 'sites found by content: replay ']),  # 2026-12-13: b2f4f9c1 rewrapped the line
    ('prefilter_ini', 'flown ini [D3D] BillboardPrefilterCache=1 with BillboardVbSpread > 0', 'src/DcsVr.Core/ConfigurationWriters.cs',
     ['BillboardPrefilterCache={(p.UsesBillboardSpread ? 1 : 0)}']),
    ('transport', 'Cheeky "DCS transport worker: N focus evaluations off the render thread", N > 0', 'src/DcsVr.Core/ConfigurationWriters.cs',
     ['DcsTransportWorker={(p.UsesTransportWorker ? 1 : 0)}']),
    ('cpu_sound', f'CPU Opt init "{SOUND}" (vsound arm)', 'native/dcs-cpu-opt/src/lib.rs', ['format!("on(by={proof})")', 'sound={} mode={}']),
]
VERIFY_REQ = [k for k, _, req, _, _ in v33.ROWS if req and k != 'reloc'] + ['resolve_sum', 'resolve_levers', 'scene_layout',
                                                                           'overlay_cpu', 'prefilter_ini', 'transport', 'ofxr_keys']
VSOUND_REQ = ['dcs_version', 'mission', 'mission_done', 'flying', 'cpu_init', 'cpu_terrain', 'cpu_route', 'cpu_sound',
              'profile_sound', 'exit']
EARLY_VERIFY = [k for k in v33.EARLY_ROWS if k != 'reloc'] + ['scene_layout', 'resolve_levers']
EARLY_VSOUND = ['dcs_version', 'mission', 'mission_done', 'flying']


def short(l, n=220):
    return v33.short(l, n)


def ini_value(path, section, key):
    """The value of [section] key in an ini that may be UTF-16 (the deployed DcsQvCull.ini) or UTF-8; None if absent."""
    try:
        b = open(path, 'rb').read()
    except OSError:
        return None
    txt = b.decode('utf-16') if b[:2] in (b'\xff\xfe', b'\xfe\xff') else b.decode('utf-8', 'replace')
    sec, val = None, None
    for raw in txt.splitlines():
        l = raw.strip()
        if l.startswith('[') and l.endswith(']'):
            sec = l[1:-1].strip()
            continue
        if sec == section and '=' in l and not l.startswith(';'):
            k, v = l.split('=', 1)
            if k.strip() == key:
                val = v.strip()
    return val


def profile(arm):
    for n in ('profile.json', os.path.join('live', 'profile.json')):
        try:
            return json.load(open(os.path.join(arm, n), encoding='utf-8-sig'))
        except Exception:
            continue
    return {}


def r12_qv_rows(ql):
    r = {}
    sums = [m for x in ql for m in [RES_SUM_RX.search(x)] if m]
    if sums:
        r['resolve_sum'] = ('PASS', f'{len(sums)} summary line(s): ' + ', '.join(f'{m.group(1)} {m.group(2)} verified ({m.group(3)} moved), {m.group(4)} refused' for m in sums[:12]))
    else:
        r['resolve_sum'] = ('FAIL', 'no "resolve: <module> 0x..: N verified (..), R refused" line')
    off = [x for x in ql if RES_OFF_RX.search(x)] + [x for x in ql if SCENE_OFF_RX.search(x)] + [x for x in ql if OVL_OFF_RX.search(x)]
    r['resolve_levers'] = ('FAIL', f'{len(off)} refusal line(s): ' + ' || '.join(short(x, 180) for x in off[:4])) if off else ('PASS', 'no lever refusal line')
    l = v33.has(ql, SCENE_OK)
    r['scene_layout'] = ('PASS', short(l)) if l else ('FAIL', 'no "' + SCENE_OK + '" line')
    l = v33.has(ql, OVL_HOOK)
    if l and 'found by content' in l:
        r['overlay_cpu'] = ('PASS', short(l, 300))
    elif l:
        r['overlay_cpu'] = ('FAIL', 'hooked, but not "found by content" (an older payload?): ' + short(l, 300))
    else:
        r['overlay_cpu'] = ('FAIL', 'no "' + OVL_HOOK + '" line (dual camera off in the profile, or the hook refused)')
    return r


def r12_arm_rows(arm, prof):
    r = {}
    ini = os.path.join(arm, 'engine-ini-flown.ini')
    spread, cache = ini_value(ini, 'D3D', 'BillboardVbSpread'), ini_value(ini, 'D3D', 'BillboardPrefilterCache')
    try:
        sp = int(spread or 0)
    except ValueError:
        sp = 0
    if not os.path.exists(ini):
        r['prefilter_ini'] = ('FAIL', 'no engine-ini-flown.ini in the arm folder')
    elif sp <= 0:
        r['prefilter_ini'] = ('FAIL', f'BillboardVbSpread={spread}: Faster distant trees off in the profile, the write is not shown')
    else:
        r['prefilter_ini'] = (('PASS' if cache == '1' else 'FAIL'), f'[D3D] BillboardVbSpread={spread}, BillboardPrefilterCache={cache}')
    cl = []
    cdir = os.path.join(arm, 'cheeky')
    if os.path.isdir(cdir):
        for n in sorted(os.listdir(cdir)):
            if n.lower().endswith('.log'):
                cl += rb.lines(os.path.join(cdir, n))
    ev = [int(m.group(1)) for x in cl for m in [WORKER_RX.search(x)] if m]
    nr = prof.get('neuralRendering')
    if nr is not True:
        r['transport'] = ('FAIL', f'profile neuralRendering={nr}: DLSS 5 off, the worker is not written')
    elif not cl:
        r['transport'] = ('FAIL', 'no Cheeky log in the arm folder')
    elif any(e > 0 for e in ev):
        r['transport'] = ('PASS', f'{len(ev)} worker line(s), {sum(1 for e in ev if e > 0)} with evaluations > 0 (max {max(ev)}/s); neuralTransportWorker={prof.get("neuralTransportWorker", "default (true)")}')
    else:
        r['transport'] = ('FAIL', f'{len(ev)} worker line(s), none with evaluations > 0 (DcsTransportWorker not written / not running)')
    return r


def report_rows(arm, ql):
    """Addition A: REPORT rows (never decide) and the required ofxr_keys row."""
    r = {}
    oi = os.path.join(arm, 'live', 'ofxr', 'ofxr_bridge.ini')
    sc, fc, tf, hs = (ini_value(oi, 'ofxr', k) for k in ('sharp_composition', 'free_cadence', 'trim_floor', 'hud_symbology'))
    if not os.path.exists(oi):
        r['ofxr_keys'] = ('FAIL', 'no live/ofxr/ofxr_bridge.ini in the arm folder')
    else:
        ok = sc == '0' and fc in (None, '0')
        r['ofxr_keys'] = ('PASS' if ok else 'FAIL', f'sharp_composition={sc}, free_cadence={fc}, trim_floor={tf}')
    def cnt(rx, n=2):
        hits = [x for x in ql if re.search(rx, x, re.I)]
        return len(hits), ' || '.join(short(x, 150) for x in hits[-n:])
    n, t = cnt(r'sharp hud')
    r['sharp_hud'] = ('INFO', f'{n} line(s); {t}')
    n, t = cnt(r'cockpit mask: overlay symbology', 1)
    r['fg_hud_layer'] = ('INFO', f'OFXR hud_symbology={hs}; {n} symbology line(s); {t}')
    n, _ = cnt(r'far depth:')
    nb, tb = cnt(r'far depth: .*(\boff\b|refus|unavailable)', 2)
    r['far_depth'] = ('INFO', f'{n} "far depth:" line(s); off / refused lines {nb}{"; " + tb if nb else ""}')
    ini = os.path.join(arm, 'engine-ini-flown.ini')
    n, t = cnt(r'\bcolou?r (fix|enhanced|mode)|\[color\]', 2)
    r['colour'] = ('INFO', f'[Color] Mode={ini_value(ini, "Color", "Mode")}; {n} colour line(s); {t}')
    pl = rb.lines(os.path.join(arm, 'live', 'pupilshift', 'PupilShift.log'))
    pi = os.path.join(arm, 'live', 'pupilshift', 'PupilShift.ini')
    r['pupil_shift'] = ('INFO', f'[PupilShift] Enabled={ini_value(pi, "PupilShift", "Enabled")}, [DepthBoost] Enabled={ini_value(pi, "DepthBoost", "Enabled")}; PupilShift.log {len(pl)} line(s); last: {short(pl[-1] if pl else "", 150)}')
    n, t = cnt(r'audio: cockpit space:', 1)
    r['cockpit_space'] = ('INFO', f'{n} line(s); {t}')
    n, t = cnt(r'reload', 2)
    r['live_reload'] = ('INFO', f'{n} reload line(s) (not exercised in this start){"; " + t if n else ""}')
    fl = []
    for f in rb.flight_logs(arm) or []:
        f = f[0] if isinstance(f, tuple) else f
        fl += [x for x in rb.lines(f) if re.search(r'free.cadence|trim_floor', x, re.I)]
    r['ofxr_0219'] = ('INFO', f'{len(fl)} OFXR line(s) on free cadence / trim_floor; {short(fl[-1], 150) if fl else ""}')
    return r


def sound_rows(arm, prof):
    r = {}
    seg = v33.cpu_segment(os.path.join(arm, 'DcsCpuOpt.log')) if os.path.exists(os.path.join(arm, 'DcsCpuOpt.log')) else []
    init = seg[0] if seg else ''
    m = re.search(r'\bsound=(\S+)', init)
    if not init:
        r['cpu_sound'] = ('FAIL', 'no CPU Opt init line')
    elif m and 'sound=' + m.group(1) == SOUND:
        r['cpu_sound'] = ('PASS', SOUND)
    else:
        r['cpu_sound'] = ('FAIL', f'init has sound={m.group(1) if m else "(absent)"} (want {SOUND})')
    ok = prof.get('binauralAudio') is False and prof.get('engineCpuOptSoundCull') is True
    r['profile_sound'] = ('PASS' if ok else 'FAIL', f'binauralAudio={prof.get("binauralAudio")}, engineCpuOptSoundCull={prof.get("engineCpuOptSoundCull")}')
    return r


def read_verify(arm, run, dcs_logs):
    rows, notes, mode = v33.read_arm(arm, run, dcs_logs, False)
    ql = rb.lines(rb.qvlog(arm))
    rows.update(r12_qv_rows(ql))
    rows.update(r12_arm_rows(arm, profile(arm)))
    rows.update(report_rows(arm, ql))
    st, d = rows.get('reloc', ('-', ''))
    notes.append(f'reloc (REPORT, r12 removed reloc.h): {st} {d}')
    return rows, notes


def read_vsound(arm, run, dcs_logs):
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    mode = v33.mission_mode(dl, False)
    rows = {}
    rows.update(v33.dcs_rows(dl, mode))
    rows.update(v33.cpu_rows(arm, mode))
    rows.update(sound_rows(arm, profile(arm)))
    rows['exit'], notes = v33.exit_row(arm, run, dcs_logs)
    pins = [x for x in rb.lines(rb.qvlog(arm)) if 'vb pin: load total' in x]
    legs = rb.run_json(arm).get('legs') or []
    rows['pin_legs'] = ('INFO', f'{len(pins)} "vb pin: load total" line(s) over {1 + len(legs)} leg(s) (vbpin feasibility); ' + ' || '.join(short(x, 170) for x in pins[-2:]))
    return rows, notes


def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    arm_name = 'vsound' if a.arm_name == 'vsound' else 'verify'
    rows = {}
    rows.update(v33.dcs_rows(rb.lines(os.path.join(a.arm, 'dcs.log'))))
    keys = EARLY_VSOUND
    if arm_name == 'verify':
        ql = rb.lines(rb.qvlog(a.arm))
        rows.update(v33.qv_rows(ql, early=True))
        rows.update(r12_qv_rows(ql))
        keys = EARLY_VERIFY
    for k in keys:
        st, d = rows[k]
        if st != 'PASS':
            probs.append(f'{k}: {d}')
    info.append(f'start-up rows PASS ({arm_name}): {", ".join(k for k in keys if rows[k][0] == "PASS")}')
    return early.finish(probs, info)


def check_source(repo, commit=''):
    out = []
    for k, _, f, lits in R12_ROWS:
        txt = v33.source_text(repo, f, commit)
        for s in lits:
            out.append((k, s, f, txt is not None and s in txt))
    for k, s, f, ok in v33.check_source(repo, commit):
        if k == 'reloc':
            continue
        out.append((k, s, f, ok))
    return out


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', default='')
    ap.add_argument('--repo', default=REPO_DEFAULT)
    ap.add_argument('--dcs-logs', default=os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs'))
    ap.add_argument('--check-source', action='store_true')
    ap.add_argument('--commit', default='')
    ap.add_argument('--first-start-only', action='store_true')
    a = ap.parse_args(argv)
    if a.check_source:
        res = check_source(a.repo, a.commit)
        for k, s, f, ok in res:
            print(f'{"OK  " if ok else "MISS"} {k}: {s!r} in {f}')
        miss = [x for x in res if not x[3]]
        print(f'{len(res) - len(miss)} of {len(res)} literals found in {a.repo}{" at " + a.commit if a.commit else ""}')
        return 1 if miss else 0
    if not a.run:
        ap.error('--run is required')
    res = {}
    md = [f'# Read-out verify r12 on DCS {v33.DCS_BUILD}: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_verify_r12.py (criteria pre-registered in its docstring).', '']
    body = []
    for arm_name, reader, req in (('verify', read_verify, VERIFY_REQ), ('vsound', read_vsound, VSOUND_REQ))[:1 if a.first_start_only else 2]:
        arm, older = v33.find_arm(a.run, ITEM, arm_name)
        if not arm:
            res[arm_name] = {'verdict': 'NO DATA', 'failing': [], 'rows': {}}
            body += [f'## {arm_name}: NO DATA (no arm folder {ITEM}_{arm_name}_*)', '']
            continue
        rows, notes = reader(arm, a.run, a.dcs_logs)
        bad = [k for k in req if rows.get(k, ('FAIL',))[0] != 'PASS']
        st = v33.outcome(arm, 'PASS' if not bad else 'FAIL')
        res[arm_name] = {'verdict': st, 'failing': bad, 'arm': os.path.basename(arm), 'rows': {k: list(v) for k, v in rows.items()}}
        body += [f'## {arm_name}: {st}' + (f' (failing: {", ".join(bad)})' if bad else ''), '', f'Arm folder: {os.path.basename(arm)}', '',
                 '| row | state | detail |', '|---|---|---|']
        for k in list(dict.fromkeys(req + list(rows.keys()))):
            s, d = rows.get(k, ('-', 'not read'))
            body.append(f'| {k} | {s if k in req else "REPORT " + s} | {str(d).replace("|", "/")} |')
        body += [''] + [f'- {n}' for n in notes if n] + ([f'- older arm folders not read: {", ".join(os.path.basename(x) for x in older)}'] if older else []) + \
                [f'- {rb.arm_info(arm)} (whole arm)', '']
    vs = [res[k]['verdict'] for k in ('verify', 'vsound') if k in res]
    verdict = 'PASS' if all(v == 'PASS' for v in vs) else ('NO DATA' if all(v == 'NO DATA' for v in vs) else 'FAIL')
    if 'NOT FLOWN' in vs and 'FAIL' not in vs:
        verdict = 'NOT FLOWN'
    if a.first_start_only and verdict == 'PASS':
        verdict = 'PASS (first start only)'
    vs += ['not flown by plan'] if a.first_start_only else []
    md += [f'**Verdict: {verdict}** (verify {vs[0]}, vsound {vs[1]})', ''] + body
    out = os.path.join(a.run, f'readout-{ITEM}.md')
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(a.run, f'readout-{ITEM}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': ITEM, 'verdict': verdict, 'arms': res, 'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1)
    print(f'VERDICT {ITEM}: {verdict} (verify {vs[0]}, vsound {vs[1]})')
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
