"""readout_verify2933.py: read-out of the r10 verify start on DCS 2.9.33.31054 (fly-r10-verify.ps1, 2026-12-10).

  py -3 -I readout_verify2933.py --run <round> [--repo <checkout>] [--dcs-logs <dir>] [--out <md>]
                                 [--proof] [--item <item>] [--arm-name <arm>]
  py -3 -I readout_verify2933.py --early --arm <run>\\early --item verify2933 [--arm-name verify]     (the rig's watchdog)
  py -3 -I readout_verify2933.py --check-source [--repo <checkout>]      every source literal below is in the repo's source
                                                                         (a file, or the parts in the folder named like it)

Writes <round>\\readout-verify2933.md and <round>\\readout-verify2933.json ({"item", "verdict", "rows"}). Exit 0 (any
verdict), 2 on bad arguments. Read only; standard library + readout_block1 / early / exitrule.

The start (fly-r10-verify.ps1): trial-r10 (r10/integ c1ab305e) with its own payload, the pilot profile with the test flags
(freeVram=false, lowerMonitor=false, keepDcsFront=true), census_f4_germany_f2 (F-4E ramp), FG / DLSS as the pilot has them.
Three things on top of the pilot profile, each only so a checked line CAN appear (the pilot's own flights do not log them):
[Shadows] CascadeCache=1 (the pilot has it off; "cascade cache: ready" needs it), [Suite] FrameStartGap=1 + GpuPassTiming=1
and one suite step (frame_start.h InstallXr logs "frame start: OpenXR dispatch hooked" only inside a suite phase;
gpu_pass_timing.h InstallXr runs only inside its phase), [Suite] HoldPose=1 (the suite's held view, as every rig start).

PRE-REGISTERED (2026-12-10, before the start flew). Every format below was checked against r10/integ (worktree r10-integ,
c1ab305e); the "src" column of ROWS names the file. One row per check, PASS / FAIL; REPORT rows print but never decide.
  dcs.log (the arm's copy):
    dcs_version     "APP (Main): DCS/2.9.33.31054"
    mission         "Dispatcher (Main): loadMission <path>" whose file is census_f4_germany_f2.miz
    mission_done    "Dispatcher (Main): loadMission Done"
    flying          "DcsQvCull (Main): rig autostart: flying"
  DcsQvCull.log (the arm's copy):
    frame_start     "frame start: OpenXR dispatch hooked"                             (frame_start.h InstallXr)
    cockpit_mask    "cockpit mask: xrEndFrame hooked"                                 (cockpit_mask.h InstallXr)
    vis_analysed    no "Visualizer.dll is not an analysed build" line (any part: cockpit mask, frame start, view profile,
                    frame timeline, the submit wire's refusal text)
    analysed_rva    no "pass flush: ... not this build's analysed RVA" / "gpu pass timing: ... not this build's analysed RVA"
                    line, AND the GPU pass timing phase ran ("-- render passes, GPU time" heading of suite.inc), so the
                    absence means something. Pass flush installs its OpenXR hook only with [Model] PassFlush's after-xrBegin
                    bit (the pilot has PassFlush=0): said in the row, not required.
    suite           "==== suite finished ====" (suite.inc; "aborted" = FAIL): the suite step ran
    cascade_cache   "cascade cache: ready (" and no "cascade cache: ...; unavailable" / "...; off for this session" line
    gbuffer_rec     "gbuffer recorder: ready (" and none of: "collection descriptors differ" (gb_rec.h, the cockpit
                    descriptors' reason), "gbuffer recorder: ...; unavailable", "gbuffer recorder: disabled for this
                    session", "gbuffer recorder not available"
    shadow_batching "shadow batching: ready ("
    gbuffer_inst    "gbuffer inst: ready ("
    shadow_tex      "shadow texture skip: installed (" AND at least one mask line "shadow texture skip: shader ... N
                    parameters, M read by the shadow passes of our compile" with N > 0 and M > 0 (texture sets read: the
                    masks are built from real reads); FAIL on a build refusal ("shadow texture skip: ... skipped") or "not
                    installed". Reported: mask lines with M = 0, and "its texture sets are kept" lines (masks unknown).
    audio           "audio: hooks in (ed_sound.dll 0x6b127b3f" (2.9.33's ed_sound stamp, audio_sigs.h kTimestamp)
    reloc           every reloc summary "reloc: <dll> is [not] the analysed build ..." resolved: "..., C not found" with
                    C = 0, and no "reloc: <id> not found (" line; at least one summary line. "reloc: <id>: the source has
                    ..." (hook_sigs.h to regenerate) is reported.
  DcsCpuOpt.log (copied by fly-r10-verify.ps1 into the arm folder after the flight; this start = from the last "event=init "
  line; the file is next to dcs_cpu_opt.dll, Saved Games\\DCS\\Scripts\\DcsQvCull\\cpu-opt\\, read only):
    cpu_init        an "event=init " line (lib.rs install_hook), written during this start (fly-r10-verify's copy meta)
    cpu_terrain     "terrain=flat_hash@0x15870(ins=0x105f0,by=content)" in the init line, or the deferred
                    "event=terrain_init flat_hash@0x15870(ins=0x105f0,by=content)"
    cpu_route       "route=fast_route@0xa1600(by=content)" in the init line, or "event=route_init fast_route@0xa1600(by=content)"
    cpu_terr_calls  AMENDED 2026-12-10 after the 20261210-0710 start (post hoc; see below). Was: an interval line with
                    "terr_calls=N", N > 0. Now:
                      census ramp (a mission with no scenery destruction / removal): PASS when this start has interval
                      lines carrying "terr_calls=" (the hook's counter is running); the count is reported, 0 is expected;
                      proof mission (PROOF MODE): at least one interval line with terr_calls > 0.
                    PROOF MODE is on with --proof, or when the loaded mission (dcs.log loadMission) is
                    census_f4_germany_f2_terrproof.miz, or when the loaded .miz's trig actions call
                    a_scenery_destruction_zone( / a_remove_scene_objects( (a mission that destroys or removes map objects
                    must show calls). A .miz that cannot be read is treated as one without scenery actions (said in the row).
  exit:
    exit            no rig error in run.json, and exitrule.judge 'clean' or 'report' (an open dcs.log alone is a report);
                    'kill' or 'unresolved' (a clean exit not proven) = FAIL
  VERDICT: PASS only when every required row is PASS; else FAIL (the failing rows named). No arm folder = NO DATA.
  --early ABORT (exit 3): early.common (FLY, perf fresh, fps floor 16) and the start-up rows, logged before the snapshot:
  dcs_version, mission, mission_done, flying, cockpit_mask, vis_analysed, audio, reloc. The rest is read at the end only.

AMENDMENT 2026-12-10 (post hoc, written after 20261210-0710 read FAIL on cpu_terr_calls alone, terr_calls=0 in all 10
interval lines): the old criterion was wrong, not the build. edterrain4.dll 0x15870 has one caller (+0x162f4 in 0x15ea0),
reached only from ITerrainContextImpl4 destroySceneObject (vtable slot 21), removeSceneObject (22) and
removeSceneObjectsInRegion (26) (RTTI names of the proxy's lambdas): it runs only when a map object is destroyed or
removed. The census ramp start destroys nothing, so 0 calls is the expected value there; a user's 2.9.32 log (issue 41)
shows the same hook counting 48 / 264 calls in mission-load intervals and 0 in flight. The hook's counter counts every
call that reaches the detour (inline jump at the function entry). So the census start can only show that the counter
runs; a call count needs a mission that destroys map objects: census_f4_germany_f2_terrproof.miz
(artifacts\\gpu-review\\live\\missions\\make_terrproof_miz.py, flown by fly-r10-terrproof.ps1 with --proof). In PROOF MODE
the required rows are dcs_version, mission (census_f4_germany_f2_terrproof.miz), mission_done, flying, cockpit_mask,
vis_analysed, audio, reloc, cpu_init, cpu_terrain, cpu_route, cpu_terr_calls (> 0) and exit; the suite-dependent rows
(frame_start, analysed_rva, suite, cascade_cache, gbuffer_rec, shadow_batching, gbuffer_inst, shadow_tex) are REPORT
(the proof start runs no suite). --item / --arm-name select the arm folder (<item>_<arm>_MMDD-HHMM_on|off) and name the
read-out files (readout-<item>.md / .json); defaults verify2933 / verify.

AMENDMENT 2026-12-14 evening (round 20261214-1802, stopped at the idle gate; labelled; also in readout_verify_r12, _rcsmoke, _soak,
_rcextra, _r12f): a FAIL of a start without run.json whose steps.log has no "DCS started pid" reads NOT FLOWN. It never turns into a PASS.
AMENDMENT 2026-12-14 (test audit Claude A13; labelled; also read by readout_verify_r12.py): cpu_init needs DcsCpuOpt.copy.json with
writtenThisStart = true. Without that file the last init line could be an older start's, and it read PASS "freshness not proven".
"""
import argparse
import datetime as dt
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb     # noqa: E402

ITEM = 'verify2933'
ARM = 'verify'
# 2.9.33 verify of round r10 (superseded by readout_verify_r12.py); its literals are r10's, so the default stays r10-integ (removed 12-13: --check-source skips)
REPO_DEFAULT = r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r10-integ'
MISSION = 'census_f4_germany_f2.miz'
PROOF_MISSION = 'census_f4_germany_f2_terrproof.miz'
SCENERY_ACTIONS = ('a_scenery_destruction_zone(', 'a_remove_scene_objects(')
# 2026-12-17, before any flight on 2.9.34: the DCS build wanted. A round flown on an older one: DCSC_DCS_VERSION=2.9.33.31054 first.
DCS_BUILD = os.environ.get('DCSC_DCS_VERSION', '2.9.34.31370')
DCS_VERSION = f'APP (Main): DCS/{DCS_BUILD}'
ED_SOUND = 'audio: hooks in (ed_sound.dll ' + {'2.9.33.31054': '0x6b127b3f', '2.9.34.31370': '0x6b1c53d8'}[DCS_BUILD]
TERRAIN = 'flat_hash@0x15870(ins=0x105f0,by=content)'
ROUTE = 'fast_route@0xa1600(by=content)'

MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (?!Done)(.+)$')
RELOC_SUM_RX = re.compile(r'reloc: (\S+) is not the analysed build \([^)]*\): (\d+) locations, (\d+) unchanged, (\d+) relocated, (\d+) not found')
RELOC_SAME_RX = re.compile(r'reloc: (\S+) is the analysed build \(0x[0-9a-fA-F]+\)')
RELOC_NF_RX = re.compile(r'reloc: (\S+) not found \(')
RELOC_SRC_RX = re.compile(r'reloc: (\S+): the source has 0x')
STEX_MASK_RX = re.compile(r'shadow texture skip: shader \S+ \([^)]*\): (\d+) parameters, (\d+) read by the shadow passes of our compile')
STEX_BAD_RX = re.compile(r'shadow texture skip: .*(?:; skipped$|not installed)')
GBREC_BAD_RX = re.compile(r'collection descriptors differ|gbuffer recorder: .*; unavailable$|gbuffer recorder: disabled for this session'
                          r'|gbuffer recorder not available')
CASCADE_BAD_RX = re.compile(r'cascade cache: .*(?:; unavailable$|; off for this session$)')
RVA_RX = re.compile(r'(pass flush|gpu pass timing): .*not this build\'s analysed RVA')
TERR_CALLS_RX = re.compile(r'\bterr_calls=(\d+)')

# (id, what, required, source file of the literal(s) in r10/integ, [literals checked by --check-source])
ROWS = [
    ('dcs_version', f'dcs.log "{DCS_VERSION}"', True, None, []),
    ('mission', f'dcs.log loadMission {MISSION}', True, None, []),
    ('mission_done', 'dcs.log "loadMission Done"', True, None, []),
    ('flying', 'dcs.log "DcsQvCull (Main): rig autostart: flying"', True, None, []),
    ('frame_start', '"frame start: OpenXR dispatch hooked"', True, 'native/dcsqvcull/src/frame_start.h', ['frame start: OpenXR dispatch hooked']),
    ('cockpit_mask', '"cockpit mask: xrEndFrame hooked"', True, 'native/dcsqvcull/src/cockpit_mask.h', ['cockpit mask: xrEndFrame hooked']),
    ('vis_analysed', 'no "Visualizer.dll is not an analysed build"', True, 'native/dcsqvcull/src/cockpit_mask.h', ['Visualizer.dll is not an analysed build']),
    ('analysed_rva', 'no "not this build\'s analysed RVA" from pass flush / gpu pass timing (GPU pass timing phase ran)', True,
     'native/dcsqvcull/src/gpu_pass_timing.h', ["not this build's analysed RVA", 'gpu pass timing: OpenXR vt[']),
    ('suite', '"==== suite finished ===="', True, 'native/dcsqvcull/src/main/suite.inc', ['==== suite %s ====', '-- render passes, GPU time']),
    ('cascade_cache', '"cascade cache: ready", no unavailable / off line', True, 'native/dcsqvcull/src/cascade_cache.h', ['cascade cache: ready (']),
    ('gbuffer_rec', '"gbuffer recorder: ready", no descriptors differ / unavailable / disabled', True, 'native/dcsqvcull/src/gb_rec.h',
     ['gbuffer recorder: ready (', "GraphicsCore's collection descriptors differ", 'gbuffer recorder: %s; unavailable', 'gbuffer recorder: disabled for this session']),
    ('shadow_batching', '"shadow batching: ready"', True, 'native/dcsqvcull/src/shadow_batch.h', ['shadow batching: ready (']),
    ('gbuffer_inst', '"gbuffer inst: ready"', True, 'native/dcsqvcull/src/shadow_inst.h', ['gbuffer inst: ready (']),
    ('shadow_tex', 'shadow texture skip installed, masks with texture sets read', True, 'native/dcsqvcull/src/shadow_tex.h',
     ['shadow texture skip: installed (', 'parameters, %u read by the shadow passes of our compile', 'its texture sets are kept']),
    ('audio', f'"{ED_SOUND}"', True, 'native/dcsqvcull/src/main/audio.inc', ['audio: hooks in (ed_sound.dll 0x%08x, %s)']),
    ('reloc', 'reloc lines resolved (0 not found)', True, 'native/dcsqvcull/src/reloc.h',
     ['reloc: %ls is not the analysed build (0x%08x, analysed 0x%08x): %d locations, %d unchanged, %d relocated, ', 'reloc: %s not found (%s)']),
    ('cpu_init', 'CPU Opt "event=init" of this start', True, 'native/dcs-cpu-opt/src/lib.rs', ['event=init version={}']),
    ('cpu_terrain', f'CPU Opt terrain={TERRAIN}', True, 'native/dcs-cpu-opt/src/lib.rs', ['flat_hash@0x{:x}(ins=0x{:x},by={})', 'event=terrain_init {}']),
    ('cpu_route', f'CPU Opt route={ROUTE}', True, 'native/dcs-cpu-opt/src/lib.rs', ['fast_route@0x{:x}(by={})', 'event=route_init {}']),
    ('cpu_terr_calls', 'CPU Opt terr_calls: counter lines (census) / > 0 (proof mission)', True,'native/dcs-cpu-opt/src/lib.rs', [' terr_calls={} terr_core={:.2}%']),
    ('exit', 'clean exit (no rig error; exitrule clean / report)', True, None, []),
]
EARLY_ROWS = ('dcs_version', 'mission', 'mission_done', 'flying', 'cockpit_mask', 'vis_analysed', 'audio', 'reloc')
PROOF_REPORT_ONLY = ('frame_start', 'analysed_rva', 'suite', 'cascade_cache', 'gbuffer_rec', 'shadow_batching', 'gbuffer_inst', 'shadow_tex')


def has(ls, s):
    return next((l for l in ls if s in l), None)


def short(l, n=200):
    l = (l or '').strip()
    return l if len(l) <= n else l[:n] + '...'


# ---------------------------------------------------------------------------------------------------- the checks
def miz_scenery(path):
    """True / False: the .miz's mission calls a scenery destruction / removal action; None: the file could not be read."""
    import zipfile
    try:
        with zipfile.ZipFile(path) as z:
            txt = z.read('mission').decode('utf-8', 'replace')
    except Exception:
        return None
    return any(a in txt for a in SCENERY_ACTIONS)


def mission_mode(dl, proof_flag=False):
    """{path, name, scenery, proof, why}: which cpu_terr_calls rule applies (see the AMENDMENT)."""
    ms = [m.group(1).strip() for x in dl for m in [MISSION_RX.search(x)] if m]
    path = ms[-1] if ms else None
    name = os.path.basename(path.replace('\\', '/')) if path else None
    scen = miz_scenery(path) if path else None
    why = []
    if proof_flag:
        why.append('--proof')
    if name and name.lower() == PROOF_MISSION.lower():
        why.append(f'mission {PROOF_MISSION}')
    if scen:
        why.append('the .miz calls a scenery destruction / removal action')
    return {'path': path, 'name': name, 'scenery': scen, 'proof': bool(why), 'flag': proof_flag, 'why': ', '.join(why)}


def dcs_rows(dl, mode=None):
    mode = mode or mission_mode(dl)
    r = {}
    l = has(dl, DCS_VERSION)
    other = next((x for x in dl if 'APP (Main): DCS/' in x), None)
    r['dcs_version'] = ('PASS', short(l)) if l else ('FAIL', f'not found; the log says: {short(other)}' if other else 'no "APP (Main): DCS/" line in dcs.log')
    if not mode['path']:
        r['mission'] = ('FAIL', 'no "loadMission <path>" line')
    else:
        want = PROOF_MISSION if mode['flag'] else (mode['name'] if mode['name'].lower() in (MISSION.lower(), PROOF_MISSION.lower()) else MISSION)
        ok = mode['name'].lower() == want.lower()
        r['mission'] = ('PASS' if ok else 'FAIL', mode['path'] + ('' if ok else f' (want {want})'))
    l = has(dl, 'Dispatcher (Main): loadMission Done')
    r['mission_done'] = ('PASS', short(l)) if l else ('FAIL', 'no "loadMission Done" line: the mission did not finish loading')
    l = has(dl, 'DcsQvCull (Main): rig autostart: flying')
    r['flying'] = ('PASS', short(l)) if l else ('FAIL', 'no "rig autostart: flying" line: FLY not reached by the rig autostart')
    return r


def qv_rows(ql, early=False):
    r = {}
    l = has(ql, 'frame start: OpenXR dispatch hooked')
    fs_bad = [x for x in ql if 'frame start:' in x and ('not timed' in x or 'could not hook' in x)]
    r['frame_start'] = (('PASS', short(l)) if l else
                        ('FAIL', 'no "frame start: OpenXR dispatch hooked" line' + (f'; {short(fs_bad[0])}' if fs_bad else ' (the suite FrameStartGap phase did not run?)')))
    l = has(ql, 'cockpit mask: xrEndFrame hooked')
    r['cockpit_mask'] = ('PASS', short(l)) if l else ('FAIL', 'no "cockpit mask: xrEndFrame hooked" line')
    bad = [x for x in ql if 'Visualizer.dll is not an analysed build' in x]
    r['vis_analysed'] = ('FAIL', f'{len(bad)} line(s): {short(bad[0])}') if bad else ('PASS', 'no "Visualizer.dll is not an analysed build" line')
    rva = [x for x in ql if RVA_RX.search(x)]
    ran = has(ql, '-- render passes, GPU time')
    pf = [x for x in ql if re.search(r'\bpass flush: ', x)]
    pf_note = (f'pass flush lines {len(pf)}' if pf else 'pass flush not exercised ([Model] PassFlush=0, as the pilot has it)')
    if rva:
        r['analysed_rva'] = ('FAIL', f'{len(rva)} line(s): {short(rva[0])}; {pf_note}')
    elif not ran and not early:
        r['analysed_rva'] = ('FAIL', 'no line, but the GPU pass timing phase did not run ("-- render passes, GPU time" missing): its OpenXR check was not exercised; ' + pf_note)
    else:
        r['analysed_rva'] = ('PASS', ('GPU pass timing phase ran, ' if ran else '') + 'no "not this build\'s analysed RVA" line; ' + pf_note)
    fin, ab = has(ql, '==== suite finished ===='), has(ql, '==== suite aborted')
    r['suite'] = ('PASS', short(fin)) if fin and not ab else ('FAIL', short(ab) if ab else 'no "==== suite finished ====" line')
    l = has(ql, 'cascade cache: ready (')
    bad = [x for x in ql if CASCADE_BAD_RX.search(x)]
    r['cascade_cache'] = ('FAIL', short(bad[0])) if bad else (('PASS', short(l)) if l else ('FAIL', 'no "cascade cache: ready" line ([Shadows] CascadeCache=1 in the developer ini?)'))
    l = has(ql, 'gbuffer recorder: ready (')
    bad = [x for x in ql if GBREC_BAD_RX.search(x)]
    r['gbuffer_rec'] = ('FAIL', f'{len(bad)} line(s): {short(bad[0])}') if bad else (('PASS', short(l)) if l else ('FAIL', 'no "gbuffer recorder: ready" line'))
    l = has(ql, 'shadow batching: ready (')
    r['shadow_batching'] = ('PASS', short(l)) if l else ('FAIL', 'no "shadow batching: ready" line')
    l = has(ql, 'gbuffer inst: ready (')
    r['gbuffer_inst'] = ('PASS', short(l)) if l else ('FAIL', 'no "gbuffer inst: ready" line')
    inst = has(ql, 'shadow texture skip: installed (')
    stb = [x for x in ql if STEX_BAD_RX.search(x)]
    masks = [(int(m.group(1)), int(m.group(2))) for x in ql for m in [STEX_MASK_RX.search(x)] if m]
    good = [m for m in masks if m[0] > 0 and m[1] > 0]
    kept = [x for x in ql if 'shadow texture skip: shader' in x and 'its texture sets are kept' in x]
    tail = f'; mask lines {len(masks)} (with texture sets read {len(good)}, read 0: {sum(1 for m in masks if m[1] == 0)}), "texture sets are kept" lines {len(kept)}'
    if stb:
        r['shadow_tex'] = ('FAIL', short(stb[0]) + tail)
    elif not inst:
        r['shadow_tex'] = ('FAIL', 'no "shadow texture skip: installed" line' + tail)
    elif not good and not early:
        r['shadow_tex'] = ('FAIL', 'installed, but no mask line with texture sets read (parameters > 0 and read > 0)' + tail)
    else:
        r['shadow_tex'] = ('PASS', 'installed' + tail)
    l = has(ql, ED_SOUND)
    other = next((x for x in ql if 'audio: hooks in (' in x), None)
    r['audio'] = ('PASS', short(l)) if l else ('FAIL', f'not found; the log says: {short(other)}' if other else 'no "audio: hooks in" line')
    sums = [m for x in ql for m in [RELOC_SUM_RX.search(x)] if m]
    same = [m.group(1) for x in ql for m in [RELOC_SAME_RX.search(x)] if m]
    nf = [m.group(1) for x in ql for m in [RELOC_NF_RX.search(x)] if m]
    src = [m.group(1) for x in ql for m in [RELOC_SRC_RX.search(x)] if m]
    nf_sum = [f'{m.group(1)} {m.group(5)} not found' for m in sums if int(m.group(5)) > 0]
    txt = (f'{len(sums)} relocated module(s) ({", ".join(f"{m.group(1)} {m.group(4)} moved" for m in sums)}), {len(same)} analysed as is'
           + (f'; hook_sigs.h differs from the source for {", ".join(sorted(set(src)))} (report)' if src else ''))
    if nf or nf_sum:
        r['reloc'] = ('FAIL', 'not found: ' + ', '.join(nf_sum + sorted(set(nf))) + '; ' + txt)
    elif not sums and not same:
        r['reloc'] = ('FAIL', 'no reloc summary line')
    else:
        r['reloc'] = ('PASS', txt)
    return r


def cpu_segment(path):
    """The lines of DcsCpuOpt.log from its last "event=init " line on (this DCS start's; init_again is not a new start)."""
    ls = rb.lines(path)
    k = max((i for i, l in enumerate(ls) if l.startswith('event=init ')), default=None)
    return ls[k:] if k is not None else []


def cpu_rows(arm, mode=None):
    mode = mode or {'proof': False, 'scenery': None, 'why': '', 'name': None}
    r = {}
    p = os.path.join(arm, 'DcsCpuOpt.log')
    meta = {}
    try:
        meta = json.load(open(os.path.join(arm, 'DcsCpuOpt.copy.json'), encoding='utf-8-sig'))
    except Exception:
        pass
    if not os.path.exists(p):
        why = 'no DcsCpuOpt.log in the arm folder (the rig copies it before its restore' + (f': {meta.get("why")}' if meta.get('why') else '') + ')'
        return {k: ('FAIL', why) for k in ('cpu_init', 'cpu_terrain', 'cpu_route', 'cpu_terr_calls')}
    seg = cpu_segment(p)
    fresh = meta.get('writtenThisStart')
    if not seg:
        r['cpu_init'] = ('FAIL', 'no "event=init" line in DcsCpuOpt.log (CPU Opt did not start)')
    elif fresh is False:
        r['cpu_init'] = ('FAIL', f'DcsCpuOpt.log was not written during this start (last write {meta.get("lastWrite")}, start {meta.get("started")}): an older start\'s line')
    elif fresh is not True:
        r['cpu_init'] = ('FAIL', 'no DcsCpuOpt.copy.json with writtenThisStart: the init line is not proven to be this start\'s')
    else:
        r['cpu_init'] = ('PASS', short(seg[0], 260))
    init = seg[0] if seg else ''
    for k, want, ev in (('cpu_terrain', TERRAIN, 'event=terrain_init '), ('cpu_route', ROUTE, 'event=route_init ')):
        key = 'terrain=' if k == 'cpu_terrain' else 'route='
        got = re.search(re.escape(key) + r'(\S+)', init)
        late = next((l for l in seg if l.startswith(ev)), None)
        if (got and got.group(1) == want) or (late and late[len(ev):].strip() == want):
            r[k] = ('PASS', f'{key}{got.group(1)}' if got and got.group(1) == want else late)
        else:
            r[k] = ('FAIL', f'init {key}{got.group(1) if got else "(absent)"}' + (f'; {late}' if late else '') + f' (want {want})')
    calls = [int(m.group(1)) for l in seg for m in [TERR_CALLS_RX.search(l)] if m]
    pos = [c for c in calls if c > 0]
    counts = f'{len(calls)} interval line(s) with terr_calls, {len(pos)} > 0' + (f' (max {max(pos)}, total {sum(pos)})' if pos else '')
    if not calls:
        r['cpu_terr_calls'] = ('FAIL', 'no interval line with terr_calls (the terrain counter is not running)')
    elif mode['proof']:
        r['cpu_terr_calls'] = (('PASS' if pos else 'FAIL'), f'proof mode ({mode["why"]}): {counts}' + ('' if pos else '; the map objects were destroyed / removed but the hook counted nothing'))
    else:
        scen = ('mission file not read: scenery actions unknown' if mode['scenery'] is None else
                'no scenery destruction / removal in the mission')
        r['cpu_terr_calls'] = ('PASS', f'counter running: {counts}; {scen}, 0 calls expected (hook reached only by destroyed / removed map objects)')
    return r


def exit_row(arm, run, dcs_logs):
    if not rb.run_json(arm):
        return ('FAIL', 'run.json missing or unreadable: the start has no rig record'), []
    errs = rb.arm_errors([arm])
    if errs:
        return ('FAIL', f'the rig reports: {errs[0][1][:240]}'), []
    try:
        import exitrule
        j = exitrule.judge(arm, None, dcs_logs or None, run=run)
    except Exception as e:  # the exit rule is shared code: say it, never PASS on it
        return ('FAIL', f'exit rule failed ({type(e).__name__}: {e})'), []
    v = j.get('verdict')
    notes = [str(x) for x in (j.get('notes') or [])]
    if v in ('clean', 'report'):
        return ('PASS', f'exitrule {v}'), notes
    why = '; '.join(j.get('kill') or j.get('unresolved') or [])
    return ('FAIL', f'exitrule {v}' + (f': {why[:240]}' if why else '')), notes


def outcome(arm, st):
    """st, or NOT FLOWN for a FAIL of a start without run.json whose steps.log has no DCS start (AMENDMENT 2026-12-14)."""
    ls = [x for x in rb.lines(os.path.join(os.path.dirname(arm), 'steps.log')) if os.path.basename(arm) in x]
    bg = rb.bgrule.record(arm)
    err = str(rb.run_json(arm).get('error') or '')
    if bg and err.startswith('background: '):   # 2026-12-16: the pilot's stop or low memory ended it: no verdict on the package
        return f'INVALID ({err})'
    if bg:
        st += ' (background)'
    return 'NOT FLOWN' if 'FAIL' in st and ls and not rb.run_json(arm) and not any(' DCS started pid ' in x for x in ls) else st


def unproven(arm, run, dcs_logs, mission=''):
    """'' or why this start proves nothing: never flew, other mission, rig error, exit not clean / report (AMENDMENT 2026-12-14:
    the one check the measuring readers share; without it their GO / PASS is capped)."""
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    if not has(dl, 'DcsQvCull (Main): rig autostart: flying'):
        return 'no "rig autostart: flying" line in dcs.log'
    ms = [m.group(1).strip().replace('\\', '/').split('/')[-1] for x in dl for m in [MISSION_RX.search(x)] if m]
    if mission and (not ms or ms[-1].lower() != mission.lower()):
        return f'mission {ms[-1] if ms else "unknown"}, want {mission}'
    st, d = exit_row(arm, run, dcs_logs)[0]
    return '' if st == 'PASS' else f'exit: {d}'


def read_arm(arm, run=None, dcs_logs=None, proof=False):
    """{row id: (state, detail)}, notes, mode."""
    dl = rb.lines(os.path.join(arm, 'dcs.log'))
    ql = rb.lines(rb.qvlog(arm))
    mode = mission_mode(dl, proof)
    r = {}
    r.update(dcs_rows(dl, mode))
    r.update(qv_rows(ql))
    r.update(cpu_rows(arm, mode))
    r['exit'], notes = exit_row(arm, run or os.path.dirname(os.path.dirname(arm)), dcs_logs)
    notes.append(f'cpu_terr_calls rule: {"PROOF MODE (" + mode["why"] + "): terr_calls > 0" if mode["proof"] else "census: counter lines present (no scenery destruction / removal in " + str(mode["name"]) + ")"}')
    return r, notes, mode


def required(k, req, proof):
    return req and not (proof and k in PROOF_REPORT_ONLY)


def verdict(rows, proof=False):
    bad = [k for k, _, req, _, _ in ROWS if required(k, req, proof) and rows.get(k, ('FAIL',))[0] != 'PASS']
    return ('PASS' if not bad else 'FAIL'), bad


def find_arm(run, item=ITEM, arm_name=ARM):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    rx = re.compile(rf'^{re.escape(item)}_{re.escape(arm_name)}_\d{{4}}-\d{{4}}_(on|off)$')
    if not os.path.isdir(rig):
        return None, []
    found = sorted((os.path.join(rig, d) for d in os.listdir(rig) if rx.match(d) and os.path.isdir(os.path.join(rig, d))), reverse=True)
    return (found[0] if found else None), found[1:]


# ---------------------------------------------------------------------------------------------------- --early
def early_check(argv):
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, need_marks=True)
    rows = {}
    rows.update(dcs_rows(rb.lines(os.path.join(a.arm, 'dcs.log'))))
    rows.update(qv_rows(rb.lines(rb.qvlog(a.arm)), early=True))
    for k in EARLY_ROWS:
        st, d = rows[k]
        if st != 'PASS':
            probs.append(f'{k}: {d}')
    info.append(f'start-up rows PASS: {", ".join(k for k in EARLY_ROWS if rows[k][0] == "PASS")}')
    return early.finish(probs, info)


# ---------------------------------------------------------------------------------------------------- --check-source
def source_text(repo, f, commit=''):
    """The text of a source file and of its parts, the files in the folder named like it (x.h: x/*). None: no such file.
    With a commit: as that commit has them, whatever the checkout holds."""
    parts = os.path.splitext(f)[0]
    if commit:
        def git(*a):
            return subprocess.run(['git', '-C', repo, *a], capture_output=True, text=True, encoding='utf-8', errors='replace')
        names = git('ls-tree', '-r', '-z', '--name-only', commit, '--', f, parts + '/').stdout.split('\0')
        texts = [git('show', f'{commit}:{n}').stdout for n in names if n] if f in names else []
    else:
        def read(p):
            with open(p, encoding='utf-8', errors='replace') as h:
                return h.read()
        p, folder = os.path.join(repo, *f.split('/')), os.path.join(repo, *parts.split('/'))
        files = [p] + [os.path.join(d, n) for d, _, ns in os.walk(folder) for n in sorted(ns)]
        texts = [read(x) for x in files] if os.path.isfile(p) else []
    return '\n'.join(texts) if texts else None


def check_source(repo, commit=''):
    """[(row, literal, file, found)] for every literal of ROWS in the repo's source."""
    out = []
    for k, _, _, f, lits in ROWS:
        if not f:
            continue
        txt = source_text(repo, f, commit)
        for s in lits:
            out.append((k, s, f, txt is not None and s in txt))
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
    ap.add_argument('--out', default='')
    ap.add_argument('--check-source', action='store_true')
    ap.add_argument('--proof', action='store_true', help='the terrain proof start: terr_calls > 0 required, suite rows REPORT')
    ap.add_argument('--item', default=ITEM)
    ap.add_argument('--arm-name', default=ARM)
    a = ap.parse_args(argv)
    item = a.item
    if a.check_source:
        res = check_source(a.repo)
        for k, s, f, ok in res:
            print(f'{"OK  " if ok else "MISS"} {k}: {s!r} in {f}')
        miss = [x for x in res if not x[3]]
        print(f'{len(res) - len(miss)} of {len(res)} literals found in {a.repo}')
        return 1 if miss else 0
    if not a.run:
        ap.error('--run is required (or --check-source / --early)')
    out = a.out or os.path.join(a.run, f'readout-{item}.md')
    arm, older = find_arm(a.run, item, a.arm_name)
    proof = a.proof
    if not arm:
        rows, notes, st, bad = {}, [f'no arm folder {item}_{a.arm_name}_* in {a.run}'], 'NO DATA', []
    else:
        rows, notes, mode = read_arm(arm, a.run, a.dcs_logs, a.proof)
        proof = mode['proof']
        st, bad = verdict(rows, proof)
        st = outcome(arm, st)
        if older:
            notes.append('older arm folders not read: ' + ', '.join(os.path.basename(x) for x in older))
        notes.append(rb.arm_info(arm) + ' (whole arm)')
    md = [f'# Read-out verify DCS {DCS_BUILD}{" (terrain proof)" if proof else ""}: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_verify2933.py (criteria pre-registered in its docstring; '
          'cpu_terr_calls amended post hoc on 2026-12-10, see AMENDMENT).', '',
          f'**Verdict: {st}**' + (f' (failing: {", ".join(bad)})' if bad else ''), '',
          f'Arm folder: {os.path.basename(arm) if arm else "none"}', '', '| row | state | what | detail |', '|---|---|---|---|']
    for k, what, req, _, _ in ROWS:
        s, d = rows.get(k, ('-', 'not read'))
        md.append(f'| {k} | {s if required(k, req, proof) else "REPORT " + s} | {what} | {str(d).replace("|", "/")} |')
    md += [''] + [f'- {n}' for n in notes if n] + ['']
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    with open(os.path.join(os.path.dirname(os.path.abspath(out)), f'readout-{item}.json'), 'w', encoding='utf-8') as fh:
        json.dump({'item': item, 'verdict': st, 'failing': bad, 'proof': proof, 'rows': {k: list(v) for k, v in rows.items()},
                   'written': dt.datetime.now().isoformat(timespec='seconds')}, fh, indent=1)
    print(f'VERDICT {item}: {st}' + (f' (failing: {", ".join(bad)})' if bad else ''))
    print('wrote', out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
