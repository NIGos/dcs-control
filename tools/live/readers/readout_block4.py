"""Read-out of block 4 (2026-12-08, live-ready round, revised after the live-ready review): stereonr (integ-review m2:
stereo DLSS 5 on Cheeky's nr_in_place path vs the old hidden DLAA), edgepark (EdgeRepair parking, rides on snr_new), fsr
(Foveated SR periphery 0.75 vs 0.2 and the presets), issue34 (GitHub #34: the engine module not installed vs installed
with every part off). Read only; standard library; the helpers of readout_block1.py (rb) and readout_block2.py (rb2).

  py -3 -I readout_block4.py --run <go-fgdiag runs\\<stamp> folder> [--repo <checkout>] [--plan plan4.json] [--out <file.md>]

Verdicts: GO / NO-GO / INVALID (the lever or the condition was not what the item needs: no verdict on the lever) /
NO DATA (missing or dirty data) / NOT RESOLVED (data fine, between the GO and NO-GO limits), plus PILOT CHECK and REPORT
parts named in the verdict. issue34 says REPRODUCED (= "the loaded module costs frames": fix B first) / NOT REPRODUCED.
Rules (LIVE_READY.md has the reasons):
  every item  NO DATA when an arm's dcs.log or its "loadMission" line is missing, or another mission was flown; an arm the
            rig aborted -> NO DATA (aborted) (rb.aborted_status).
  stereonr  INVALID: the flown Cheeky ini does not hold the arm's PeripheralDlaa (snr_new 0, snr_old 1); 4 views; no
            "DLSS-NR feature N created" in an arm, or no "DLSS-NR active route=... evaluations=N" lines with N growing (NR
            created but not shown to evaluate); a failure / fallback in both arms; the positive control fails: snr_old
            has no "Transport texture peripheral DLAA ... shared" line (the hidden DLAA was not made), snr_new has one.
            review rev1: Cheeky's lines are THE shared cut (rb2.cheeky_cut: at / after run.json "started"); no "started"
            -> INVALID (#11); the evaluations must rise inside the last measured "win k snr" window (#15); a transport
            failure in snr_old only -> INVALID (#16: no valid reference arm).
            Cheeky's own VRAM lines (FEATURE_VRAM / VRAM_STAGE delta_mb) are a REPORT, only when present (changed
            2026-12-09 after the 20261209-1506 snr_new abort: up to 0.8.1 stereo profiles deployed the UNMODIFIED upstream
            Cheeky 0.5.4 (components/cheeky), which has no VRAM probe; only DCS Control's build (components/cheeky-focus, since
            then for every profile) writes those lines). A "Transport texture X D3D12->D3D11 failed ...; sharing route
            unavailable" line followed by "Transport texture X shared via D3D11->D3D12" is Cheeky's normal second route, not a
            failure.
            NO-GO: a failure / fallback in snr_new only; images (OpenXR captures, left eye, frame 0): the median new-old
            luma MAD over NO-GO limit max(NOISE_K x noise, noise + NOISE_ADD) AND over the scene drift (the same arm's image
            k vs k+1), or a tile far over its noise and drift in 2 of 3 pairs, or a black snr_new image. noise = frame 0 vs
            frame 1 of the same capture (consecutive frames, review I5). GO: median MAD <= max(GO_K x noise, noise +
            GO_ADD), no structural tile. Images taken while the user was active or DCS was not in front are left out
            (review m2). Window shots (PNG) only when no capture exists: noise = the scene drift. Cost: REPORT.
  edgepark  2 cycles on fsr_075 (parkscene, 2026-12-09 night: the low flight, where the gate is closed and views park), else on
            snr_new (the ramp: gate open the whole start, nothing parks: NO DATA by the scene). Per cycle INVALID: no engine "ini reloaded ... EdgeRepairLowLightLevel ...->100000" line
            within RELOAD_S s of "park open k" (the switch was not applied), or no unpark and no gate line (the gate did not
            open). NO-GO: "could not be made again", a parked view not unparked with the gate open, a hitch (perf p95 >
            HITCH_K x median and > HITCH_MIN ms within HITCH_S s of an unpark). NO DATA: nothing parked before the first
            open. GO only when EVERY cycle is GO (review m4).
  fsr       per arm INVALID: no flown Cheeky ini or it lacks PeripheralDlaa=1 / the arm's scale / presets, 4 views, no
            Cheeky feature. NO-GO: a transport failure or fallback. GO (function) + PILOT CHECK (look). Cost: DLSSPass GPU ms
            0.75 - 0.2 (pass tables; "not measured" without [Suite] GpuPassTiming; passrows 2026-12-09 night, CHANGED AFTER
            SEEING DATA: the pass's time is the sum of the table's call-order rows named "DLSSPass", paired by window between
            the two starts, FSR_PAIRS_MIN common windows all on one side of the threshold, see cost(); rev14 2026-12-10: a table's
            span = its "frames read" / fps, the governor waived only after "back to stage 0 for the benchmark"; the verdict line
            ends "(1 start per arm)"). Decision (pilot 2026-12-09, FSR_COST_LIMIT
            0.5 ms): cost <= 0.5 -> KEEP 0.75; > 0.5 and the pilot sees no difference at 0.2 (--fsr-look same) -> LOWER DEFAULT to
            0.2; > 0.5 and 0.2 looks worse (--fsr-look worse) -> FLY 0.5 ARM (conditional fsr_050, run-block4.ps1 -WithFsr050).
            stereonr cost: DLSSPass too.
  issue34   2 x 2 at the headset's own 90 Hz (redesigned 2026-12-09): engine module (ni = not installed, ao = installed, every
            part off, Developer mode off) x DCS maxFPS (85 = the user's ON, 300 = his OFF), 8 starts ao85 ni85 ni300 ao300 |
            ao300 ni300 ni85 ao85 (i34_<module><cap>_<n>), stereo (views 2; rev14: an -I34Views Quad start, profile.json
            quadViews set, expects views 4). Frame intervals from the DxgKrnl present packets
            of DCS.exe (QueuePacket Start, bPresent true) in each etw-present* dump; per start: the mean interval and the
            doubled share (intervals > DOUBLED x the 90 Hz period = 16.67 ms). A capture counts only with status.json ok and
            no events lost reported (a count > 0 is INVALID, review m1; xperf -stop reports no count, so eventsLost is null:
            a visible NOTE "events lost NOT REPORTED", the check not made, not blocking: review rev1 #20), not while the
            user was active or DCS was not in front. INVALID (any
            start): an ni start shows module lines after its DCS start, an ao start none, dcs.log has no ['maxFPS'] line or
            another value than the arm's (review I1), perf views other than the arm's (2, Quad 4), or a start runs faster than 90 x 1.05 fps (the
            headset was not at 90 Hz). NO DATA: a start under MIN_INTERVALS clean intervals; no ao or no ni start.
            Two verdicts, reported separately ("module X; cap Y"), each REPRODUCED / NOT REPRODUCED / NOT RESOLVED:
              module = ao - ni inside each cap (strata 85 and 300), cap = 85 - 300 inside each module state; strata average.
              REPRODUCED: pooled doubled >= REPRO_PTS points with the closest treated start >= REPRO_PTS / 2 over the farthest
              control start in EVERY stratum, or mean interval >= REPRO_MS ms longer with every treated start over every
              control start in every stratum. NOT REPRODUCED: pooled within SAME_PTS points and SAME_MS ms and every treated
              start within 2 x those of its stratum's control mean. Else NOT RESOLVED (also fewer than 2 starts per level).
              module limits 10 / 0.5 / 5 / 0.3 (pts, ms); cap limits 3 / 0.4 / 1.5 / 0.2: a cap of 85 under a 90 Hz refresh
              mechanically costs ~0.65 ms of mean interval and ~5-6 points of doubled share when DCS can reach 85 fps.
              The cap verdict is NOT RESOLVED (cap cannot bind) when the cap-300 starts average under 85 fps.Exit 0 when the summary was written.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): image_verdict: images black in both arms are NO DATA.
"""
import argparse, datetime as dt, glob, json, os, re, statistics, struct, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402

NOISE_K, NOISE_ADD = 3.0, 4.0     # NO-GO: between-arm MAD > max(NOISE_K x noise, noise + NOISE_ADD) (luma levels 0-255)
GO_K, GO_ADD = 2.0, 2.0           # GO: between-arm MAD <= max(GO_K x noise, noise + GO_ADD)
TILE_K, TILE_ADD = 4.0, 12.0      # structural tile: between > max(TILE_K x tile reference, tile reference + TILE_ADD)
GRID = 8
SAMPLES = 192                     # sampled pixels per axis (stdlib only: a grid, not every pixel)
BLACK = 2.0                       # mean luma below this: a black image
IMG_S = 10.0                      # an image's moment: its mark "img k" to +10 s (dirty check)
VRAM_DROP_MB = 50.0               # REPORT only since 2026-12-09 (was the positive control): the expected Cheeky VRAM drop old - new, said when both arms have
                                  # FEATURE_VRAM / VRAM_STAGE lines; the stereo (upstream 0.5.4) Cheeky writes none, so it cannot be a rule
DLSS_KIND = 'DLSSPass'            # the pass kind of the DLSS evaluations in the engine's gpu pass tables
FSR_COST_LIMIT = 0.5              # ms DLSSPass 0.75 - 0.2 (pilot 2026-12-09): <= KEEP 0.75; over: the pilot's look decides (--fsr-cost-limit overrides)
FSR_PAIRS_MIN = 2                 # passrows: windows with a DLSS pass table in both fsr starts that the cost decision needs
CK_VRAM_RX = re.compile(r'\b(FEATURE_VRAM|VRAM_STAGE)\b(.*?)\bdelta_mb=([+-]?[\d.]+)')
HITCH_K, HITCH_MIN, HITCH_S = 3.0, 50.0, 6.0
RELOAD_S = 10.0
MIN_INTERVALS = 300
DOUBLED = 1.5
REPRO_PTS, REPRO_MS = 10.0, 0.5      # issue34 module effect (points of doubled share, ms of mean interval)
SAME_PTS, SAME_MS = 5.0, 0.3
CAP_REPRO_PTS, CAP_REPRO_MS = 3.0, 0.4    # issue34 cap effect (85 under 90 Hz: ~5-6 points / 0.65 ms mechanically)
CAP_SAME_PTS, CAP_SAME_MS = 1.5, 0.2
CAP_BIND_FPS = 85.0
TOO_SLOW = 0.9            # cap-300 starts under this share of the refresh rate: the scene is too heavy, INVALID (method audit 2026-12-09)                       # the cap-300 starts must reach this fps, else the 85 cap cannot bind
I34_REFRESH = 90.0                # the headset's own rate; run.json / plan4.json refreshHz override
REFRESH_TOL = 1.05                # a start at > 1.05 x the stated refresh: the headset was not at that refresh
G11_SD_BETWEEN = 0.132            # ms, block 1 G11 (lab, FG off): launch-to-launch sd of a start's mean frame time
CK_LEAD_S, CK_TAIL_S = 240, 180
MISSION = {'stereonr': 'census_f4_germany_f2.miz', 'fsr': 'census_germany_low.miz', 'issue34': 'qvbench_pf_hamburg_fl270.miz'}
FAIL_RX = re.compile(r"transport failing for|Transport texture [^\n]*? D3D1[12]->D3D1[12] failed|Transport command allocator/query creation failed|"
                     r"DCS's own feature is created|peripheral DLAA failed|private DLSS feature creation failed|evaluation failed")
NR_CREATED_RX = re.compile(r'DLSS-NR feature \d+ created')
# 2026-12-09 (20261209-1506 snr_new): NR evaluating, per view: "DLSS-NR active route=DX11 -> DX12 Transport view=V ... evaluations=N"
NR_ACTIVE_RX = re.compile(r'DLSS-NR active route=.*?\bview=(\d+)\b.*?\bevaluations=(\d+)')
# Cheeky's first sharing route failing, then its second route (upstream d3d11_d3d12_transport.cpp: D3D12->D3D11 first, D3D11->D3D12
# next): "Transport texture color D3D12->D3D11 failed hr=0x80070057; sharing route unavailable" + "Transport texture color shared
# via D3D11->D3D12 ..." in every 20261209-1506 snr_new view. A failure only when no "<label> shared via" line follows for that label.
ROUTE1_FAIL_RX = re.compile(r'Transport texture (.+?) D3D12->D3D11 failed hr=0x[0-9A-Fa-f]+; sharing route unavailable')
SHARED_RX = re.compile(r'Transport texture (.+?) shared via ')
DLAA_TEX_RX = re.compile(r'Transport texture peripheral DLAA \w+(?: \w+)? (?:shared|\d+x\d+ shared)')
CREATE_RX = re.compile(r'feature create|feature \d+ created|Transport texture peripheral DLAA')
# refly (2026-12-09): with D3D11D3D12Transport=0 (stereo, DLSS 5 off: ConfigurationWriters.cs) Cheeky takes the direct DX11
# path (hooks.cpp, d3d11_peripheral_dlaa.cpp), which logs no feature creation: CREATE_RX cannot match there. That path is
# proven instead by this start's Cheeky lines holding the interception armed, DCS's own SR feature created through the
# hook (FEATURE_CREATE end ... result=0x00000001) and the VR gaze mapping.
ARMED_RX = re.compile(r'NGX D3D11/D3D12 interception armed')
DCS_FEATURE_OK_RX = re.compile(r'FEATURE_CREATE end .*\bresult=0x00000001\b')
GAZE_MAP_RX = re.compile(r'VR gaze mapping established')
VIEWS_RX = re.compile(r'perf: .*?\bviews=(\d+)')
VRAM_RX = re.compile(r' vram: DCS uses (\d+) of (\d+) MB local budget')
PARK_RX = re.compile(r'dlss repair: view (\d+) parked')
UNPARK_RX = re.compile(r'dlss repair: view (\d+) unparked')
UNPARK_FAIL_RX = re.compile(r'dlss repair: view (\d+): the gate opened but its repair textures could not be made again')
GATE_OPEN_RX = re.compile(r'low light gate open\b|low light gate blind \(held open\)')
RELOAD_OPEN_RX = re.compile(r'ini reloaded.*EdgeRepairLowLightLevel \S*->100000\b')
MAXFPS_RX = re.compile(r"\[\s*'maxFPS'\s*\]\s*=\s*(\d+)")
MISSION_RX = re.compile(r'Dispatcher \(Main\): loadMission (.+)$')
PRESENT_RX = re.compile(r'^Microsoft-Windows-DxgKrnl/QueuePacket/win:Start,\s*(\d+),\s*DCS\.exe \(')


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


# ---------------------------------------------------------------------------------------------------- shared
def started(arm):
    return rb2.arm_started(arm)


def cheeky_lines(arm):
    """This DCS start's Cheeky lines: THE shared cut rb2.cheeky_cut (review rev1 #10: at / after run.json "started", from
    this process's first "Standalone initializing" line, to CK_TAIL_S after the last mark). No "started": [] and the
    callers make it INVALID (review rev1 #11: no 240 s lead fallback, no keep-everything without marks)."""
    return rb2.cheeky_lines(arm)


SNR_WIN_RX = r'^win \d+ snr (?P<w>new|old)$'


def measured_windows(arm, rx=SNR_WIN_RX):
    """[(start, end)] of the arm's measured windows (marks matching rx, settle applied), in time order."""
    return sorted((s, e) for _, _, s, e, _ in rb.block_windows(rb.marks(arm), rx, rb2.SETTLE))


def flown_cheeky_ini(arm):
    """{key: value} of the arm's cheeky-ini-flown.ini (the rig keeps it when the arm has cheekyIni), or None."""
    p = os.path.join(arm, 'cheeky-ini-flown.ini')
    if not os.path.exists(p):
        return None
    import exitrule as er
    out = {}
    for l in (er.ini_text(p) or '').splitlines():     # rev15: BOM-aware (a UTF-16 copy read as UTF-8 gave no key)
        if '=' in l and not l.startswith(('[', ';')):
            k, v = l.split('=', 1); out[k.strip()] = v.strip()
    return out


def arm_span(arm):
    mk = rb.marks(arm)
    return (mk[0][0], mk[-1][0]) if mk else (None, None)


def views_seen(tl, s=None, e=None):
    return sorted({int(m.group(1)) for t, l in tl for m in [VIEWS_RX.search(l)] if m and (s is None or s <= t <= e)})


def moment_dirty(arm, t, sec):
    """'' or why the moment [t, t + sec] is dirty: the user active (rb.user_in's 30 s lead) or DCS not in front."""
    end = t + dt.timedelta(seconds=sec)
    why = []
    u = rb.user_in(arm, t, end)
    if u:
        why.append('user active at ' + ', '.join(f'{a:%H:%M:%S}' for a in u[:3]))
    nf = rb.dcs_not_front(arm, t, end)
    if nf:
        why.append(nf)
    return '; '.join(why)


# passrows (fable 2026-12-09 night, CHANGED AFTER SEEING DATA: run 20261209-1750 fsr read "DLSSPass not measured" although both
# starts logged two pass tables each). Cause: the module's "pass kind" table groups the DLSS pass under its C++ data type
# ("PassData", with other passes), so no kind row is ever called DLSSPass; the pass is named only in the table's "by call
# order" rows:  "#3  0.389 ms: <type> name "DLSSPass" ..." (exclusive GPU ms per frame, one row per call = per eye / view).
# The DLSS pass's GPU time of a table is now the SUM of its call-order rows named "DLSSPass". A table counts when it was written
# inside one of the item's windows and its measured span before it had no user activity and DCS in front (moment_dirty; was a
# fixed PASS_MEASURE_S, see rev14 below). The window's own "governor stage" dirt is not applied to the table as such (the suite
# takes the governor back to stage 0 before it measures: "governor: back to stage 0 for the benchmark"); rev14 applies the
# governor inside the table's span unless that line is there. Cost between two starts: tables are paired by window number (the
# same FLY offset in both starts); see fsr.
# rev14 (2026-12-10, adversarial review of passrows): (1) a table's measured span is no longer a fixed 6 s: it is the table's
# own "gpu passes: N frames read of M measured" divided by DCS's fps (the mean of the perf lines in the PASS_FPS_S before the
# table); without either the old PASS_MEASURE_S is used and said. The user / foreground check covers that span. (2) The governor
# is no longer waived unconditionally: a perf line with a governor stage != 0 inside the span makes the table dirty, UNLESS the
# suite run that wrote the table logged "governor: back to stage 0 for the benchmark" (between its "suite: started" line and the
# table; no "suite: started" line: within the span plus PASS_FPS_S before the table).
DLSS_ROW_RX = re.compile(r'#\d+\s+([\d.]+) ms: .*\bname "' + DLSS_KIND + '"')
FRAMES_READ_RX = re.compile(r'gpu passes: (\d+) frames read of \d+ measured')
PASS_MEASURE_S = 6.0      # fallback span (no frames-read line or no fps)
PASS_FPS_S = 10.0         # perf lines this long before the table give its fps
GOV_BENCH = 'governor: back to stage 0 for the benchmark'
SUITE_START = 'suite: started'


def dlss_tables(tl, frames=False):
    """[(t, ms, rows)] per "gpu passes:" table that has call-order rows named DLSS_KIND: their summed exclusive GPU ms per frame.
    frames=True: [(t, ms, rows, frames read or None)] (rev14: the table's "N frames read" line before its header)."""
    out, cur, fr = [], None, None
    for t, l in tl:
        body = l[rb.TS.match(l).end():]
        m = FRAMES_READ_RX.search(body)
        if m:
            fr = int(m.group(1)); continue
        if rb.PH.match(body):
            cur = [t, 0.0, 0, fr]; fr = None; out.append(cur); continue
        if cur is not None:
            m = DLSS_ROW_RX.search(body)
            if m:
                cur[1] += float(m.group(1)); cur[2] += 1
    return [(t, ms, n, f) if frames else (t, ms, n) for t, ms, n, f in out if n]


def table_span(tl, t, fr):
    """rev14: (seconds the table measured, how): frames read / the fps of the perf lines in the PASS_FPS_S before it."""
    p = rb2.perf_in(tl, t - dt.timedelta(seconds=PASS_FPS_S), t)
    fps = statistics.mean(x['fps'] for x in p) if p else None
    if fr and fps:
        return fr / fps, f'{fr} frames / {fps:.1f} fps = {fr / fps:.1f} s'
    return PASS_MEASURE_S, f'{PASS_MEASURE_S:g} s (fallback: ' + ('no "frames read" line' if not fr else 'no perf line') + ')'


def table_governor(tl, t, span):
    """rev14: '' or why the governor makes the table dirty: a perf line with a stage != 0 inside the span, not waived by the
    suite's "back to stage 0 for the benchmark" line of this suite run."""
    lo = t - dt.timedelta(seconds=span)
    if not any(x['gov'] for x in rb2.perf_in(tl, lo, t)):
        return ''
    st = [u for u, l in tl if u <= t and SUITE_START in l]
    since = st[-1] if st else lo - dt.timedelta(seconds=PASS_FPS_S)
    if any(since <= u <= t and GOV_BENCH in l for u, l in tl):
        return ''
    return 'governor stage in the table\'s span (no "back to stage 0 for the benchmark" line before the table)'


def cost(arm, tl, rx):
    bw = rb.block_windows(rb.marks(arm), rx, rb2.SETTLE)
    ws = [(s, e, rb2.perf_in(tl, s, e), rb2.dirty(tl, s, e, arm, mark)) for lab, w, s, e, mark in bw]
    clean = [w for w in ws if not w[3] and w[2]]
    p = [x for w in clean for x in w[2]]
    vr = vram(tl)
    fps = statistics.mean(x['fps'] for x in p) if p else None
    # the DLSS pass's own GPU time (gpu-vram.md 3: the cost of a DLSS change is DLSSPass ms, not a cross-start frame time);
    # tables only when the arm's engine ini had [Suite] GpuPassTiming=1
    dl = [k[DLSS_KIND][0] for t, tot, k in rb.pass_tables(tl) if DLSS_KIND in k and any(s <= t <= e for s, e, _, _ in clean)]
    by_win, skipped, spans = {}, [], []
    if not dl:      # passrows: the call-order rows (the kind table never names the DLSS pass)
        for t, ms, n, fr in dlss_tables(tl, frames=True):
            k = next((i + 1 for i, (s, e, _, _) in enumerate(ws) if s - dt.timedelta(seconds=rb2.SETTLE) <= t <= e), None)
            if k is None:
                continue
            span, how = table_span(tl, t, fr)
            spans.append(f'{t:%H:%M:%S} {how}')
            why = '; '.join(x for x in (moment_dirty(arm, t - dt.timedelta(seconds=span), span), table_governor(tl, t, span)) if x)
            if why:
                skipped.append(f'{t:%H:%M:%S}: {why}'); continue
            by_win.setdefault(k, []).append(ms)
        by_win = {k: statistics.mean(v) for k, v in by_win.items()}
        dl = list(by_win.values())
    return dict(fps=fps, ft=(1000.0 / fps if fps else None), util=(statistics.mean(x['dcs'] for x in p if x['dcs'] is not None) if any(x['dcs'] is not None for x in p) else None),
                vram=vr, clean=len(clean), n=len(ws), dirty=[f'{s:%H:%M:%S}: {"; ".join(d)}' for s, e, _, d in ws if d],
                dlss=(statistics.mean(dl) if dl else None), dlss_n=len(dl), dlss_win=by_win, dlss_skipped=skipped, dlss_spans=spans)


def paired_cost(a, b):
    """passrows: (mean difference a - b, [(window, a ms, b ms)]) over the windows that have a DLSS pass table in both starts
    (same FLY offset); (None, []) without a common window."""
    ks = sorted(set(a.get('dlss_win') or {}) & set(b.get('dlss_win') or {}))
    pr = [(k, a['dlss_win'][k], b['dlss_win'][k]) for k in ks]
    return (statistics.mean(x - y for _, x, y in pr) if pr else None), pr


def vram(tl):
    v = [int(m.group(1)) for t, l in tl for m in [VRAM_RX.search(l)] if m]
    return statistics.median(v) if v else None


def cost_line(name, x):
    return (f'{name}: {x["clean"]}/{x["n"]} clean windows, {dlss_text(x)}, fps {f3(x["fps"], 1, False)}, frame time {f3(x["ft"], 2, False)} ms, '
            f'DCS GPU util {f3(x["util"], 0, False)} %, DXGI VRAM {f3(x["vram"], 0, False)} MB' + (f'; dirty: {"; ".join(x["dirty"][:3])}' if x['dirty'] else ''))


def dlss_text(x):
    return (f'{DLSS_KIND} {x["dlss"]:.3f} ms GPU ({x["dlss_n"]} pass tables)' if x.get('dlss') is not None
            else f'{DLSS_KIND} not measured (no "gpu passes:" table with a "{DLSS_KIND}" row in the windows: [Suite] GpuPassTiming=1 and a suite step per window are needed'
                 + (f'; tables left out: {"; ".join(x["dlss_skipped"][:3])}' if x.get('dlss_skipped') else '') + ')')


def transport_failures(ck):
    """FAIL_RX lines of Cheeky's lines, without a first-route sharing failure whose label is shared by the second route
    after it (Cheeky's normal fallback between its two sharing routes; review 2026-12-09)."""
    out = []
    for i, l in enumerate(ck):
        if not FAIL_RX.search(l):
            continue
        m = ROUTE1_FAIL_RX.search(l)
        if m and any((s := SHARED_RX.search(x)) and s.group(1) == m.group(1) for x in ck[i + 1:i + 40]):
            continue
        out.append(l.strip()[:200])
    return out


def nr_evaluations(ck):
    """{view: [evaluations, ...]} from Cheeky's "DLSS-NR active ... evaluations=N" lines, in log order."""
    ev = {}
    for l in ck:
        m = NR_ACTIVE_RX.search(l)
        if m:
            ev.setdefault(m.group(1), []).append(int(m.group(2)))
    return ev


def nr_proof(ck, tck=None, wins=None):
    """(problems, info) of the NR proof: a "DLSS-NR feature N created" line and "DLSS-NR active" lines whose evaluations
    grow (2026-12-09: NR created but never evaluated is not NR running). With wins (the final read; review rev1 #15) the
    growth must be IN TIME: the evaluation count must rise inside the LAST measured window (a line in it above the last
    count before it, or above its own first line), so NR is shown still evaluating while the arm was measured, not only at
    some point of the start. tck: [(datetime, line)] (rb2.cheeky_cut). wins None (the --early watchdog, windows not all
    closed yet): growth over the lines so far."""
    probs, info = [], []
    created = sum(1 for l in ck if NR_CREATED_RX.search(l))
    if not created:
        probs.append('no "DLSS-NR feature N created" in Cheeky\'s lines: DLSS 5 did not run')
        return probs, info
    # the evaluations counter is Cheeky's total over the views (20261209-1506: +300 every ~5 s at ~32 fps x 2 eyes, the line
    # naming whichever view reached the step), so growth is judged over all "active" lines, not per view
    ev = nr_evaluations(ck)
    allv = [n for l in ck for m in [NR_ACTIVE_RX.search(l)] if m for n in [int(m.group(2))]]
    if len(allv) < 2 or max(allv) <= allv[0]:
        probs.append('DLSS-NR feature created but no "DLSS-NR active ... evaluations=N" lines with N growing'
                     + (f' ({len(allv)} line(s), not growing)' if allv else '') + ': DLSS 5 not shown to evaluate')
        return probs, info
    if wins is not None:
        tv = [(t, int(m.group(2))) for t, l in (tck or []) for m in [NR_ACTIVE_RX.search(l)] if m]
        if not wins:
            probs.append('no measured window ("win k snr ...") in the marks: the NR evaluations are not shown to grow while the arm was measured')
            return probs, info
        s, e = wins[-1]
        inside = [n for t, n in tv if s <= t <= e]
        before = [n for t, n in tv if t < s]
        ref = before[-1] if before else (inside[0] if inside else None)
        if not inside or ref is None or max(inside) <= ref:
            probs.append(f'the DLSS-NR evaluations do not rise inside the last measured window ({s:%H:%M:%S}-{e:%H:%M:%S}: '
                         f'{len(inside)} "active" line(s)' + (f', {ref} -> {max(inside)}' if inside and ref is not None else '')
                         + '): NR not shown evaluating while the arm was measured')
            return probs, info
        info.append(f'DLSS-NR: {created} feature(s) created, evaluations {allv[0]} -> {max(allv)} over {len(allv)} "active" lines ({len(ev)} view(s) named); '
                    f'last measured window {s:%H:%M:%S}-{e:%H:%M:%S}: {ref} -> {max(inside)} ({len(inside)} line(s))')
        return probs, info
    info.append(f'DLSS-NR: {created} feature(s) created, evaluations {allv[0]} -> {max(allv)} over {len(allv)} "active" lines ({len(ev)} view(s) named)')
    return probs, info


def cheeky_vram(arm):
    """(sum of delta_mb, rows) of Cheeky's own VRAM lines in this start (FEATURE_VRAM create / first-evaluation and VRAM_STAGE:
    what its features and private device took, measured by Cheeky around each allocation), or (None, []) without any."""
    rows = []
    for l in cheeky_lines(arm):
        m = CK_VRAM_RX.search(l)
        if m:
            rows.append((m.group(1) + ' ' + m.group(2).strip()[:60], float(m.group(3))))
    return (sum(d for _, d in rows) if rows else None), rows


def mde_note():
    m = 2.802 * G11_SD_BETWEEN * 2 ** 0.5
    return f'cross-launch: 1 start per arm, G11 launch sd {G11_SD_BETWEEN} ms (lab, FG off) -> MDE ~{m:.2f} ms (80 % power): a smaller cost difference is not shown'


# ---------------------------------------------------------------------------------------------------- images
def png_luma(path):
    """(w, h, get(x, y) -> luma) of an 8-bit non-interlaced RGB / RGBA PNG (the rig's window shots), or None."""
    try:
        with open(path, 'rb') as fh:
            b = fh.read()
    except OSError:
        return None
    if b[:8] != b'\x89PNG\r\n\x1a\n':
        return None
    i, w, h, ct, idat = 8, 0, 0, 0, []
    while i + 8 <= len(b):
        n, typ = struct.unpack('>I4s', b[i:i + 8]); d = b[i + 8:i + 8 + n]; i += 12 + n
        if typ == b'IHDR':
            w, h, bd, ct, _, _, il = struct.unpack('>IIBBBBB', d)
            if bd != 8 or ct not in (2, 6) or il:
                return None
        elif typ == b'IDAT':
            idat.append(d)
        elif typ == b'IEND':
            break
    if not w or not idat:
        return None
    bpp = 3 if ct == 2 else 4
    raw = zlib.decompress(b''.join(idat)); stride = w * bpp
    rows, prev, o = [], bytearray(stride), 0
    for _ in range(h):
        f = raw[o]; cur = bytearray(raw[o + 1:o + 1 + stride]); o += 1 + stride
        for x in range(stride):
            a = cur[x - bpp] if x >= bpp else 0; up = prev[x]; c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                cur[x] = (cur[x] + a) & 255
            elif f == 2:
                cur[x] = (cur[x] + up) & 255
            elif f == 3:
                cur[x] = (cur[x] + ((a + up) >> 1)) & 255
            elif f == 4:
                p = a + up - c; pa, pb, pc = abs(p - a), abs(p - up), abs(p - c)
                cur[x] = (cur[x] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        rows.append(bytes(cur)); prev = cur
    return w, h, lambda x, y: 0.2126 * rows[y][x * bpp] + 0.7152 * rows[y][x * bpp + 1] + 0.0722 * rows[y][x * bpp + 2]


def capture_frames(folder, view=0):
    """[(w, h, get)] of one view of every submission of a rig capture (capture.jsonl + raw RGBA/BGRA w*h*4)."""
    p = os.path.join(folder, 'capture.jsonl')
    out = []
    if not os.path.exists(p):
        return out
    for l in rb.lines(p):
        try:
            o = json.loads(l)
        except ValueError:
            continue
        if not isinstance(o, dict) or 'header' in o or 'end' in o:
            continue
        for lay in o.get('layers', []):
            vs = lay.get('views') or []
            if lay.get('type') != 'projection' or len(vs) <= view:
                continue
            v = vs[view]; f = os.path.join(folder, v.get('file') or '')
            w, h = int(v.get('w', 0)), int(v.get('h', 0))
            if not w or not h or not os.path.exists(f) or os.path.getsize(f) != w * h * 4:
                continue
            with open(f, 'rb') as fh:
                data = fh.read()
            r, b_ = (2, 0) if v.get('bgra') else (0, 2)
            out.append((w, h, (lambda d, w_, r_, b2: (lambda x, y: 0.2126 * d[(y * w_ + x) * 4 + r_] + 0.7152 * d[(y * w_ + x) * 4 + 1] + 0.0722 * d[(y * w_ + x) * 4 + b2]))(data, w, r, b_)))
            break
    return out


def sample(img):
    w, h, get = img
    xs = [min(w - 1, int((i + 0.5) * w / SAMPLES)) for i in range(SAMPLES)]
    ys = [min(h - 1, int((j + 0.5) * h / SAMPLES)) for j in range(SAMPLES)]
    return [[get(x, y) for x in xs] for y in ys]


def diff(a, b):
    """(mean abs luma difference, [GRID x GRID tile means]) of two sampled grids."""
    n = len(a); t = n // GRID
    tiles = [[0.0] * GRID for _ in range(GRID)]; tot = 0.0
    for y in range(n):
        ra, rb_ = a[y], b[y]; ty = min(GRID - 1, y // t)
        for x in range(n):
            d = abs(ra[x] - rb_[x]); tot += d; tiles[ty][min(GRID - 1, x // t)] += d
    return tot / (n * n), [[v / (t * t) for v in row] for row in tiles]


def mean_luma(g):
    return sum(map(sum, g)) / (len(g) * len(g))


def tmax(a, b):
    return [[max(a[i][j], b[i][j]) for j in range(GRID)] for i in range(GRID)]


ZERO = [[0.0] * GRID for _ in range(GRID)]


def arm_images(arm, prefix, tag):
    """{k: dict(g0, g1 (frame 1 or None), src, size)} for k = 1..3, the dirty ones left out; plus notes. Capture
    tap\\capNN_<tag>_k (left eye, frames 0 and 1), else the window shot <prefix>_k.png (one frame)."""
    out, notes = {}, []
    mk = dict((lab, t) for t, lab in rb.marks(arm))
    for k in (1, 2, 3):
        t = mk.get(f'img {k}')
        why = moment_dirty(arm, t, IMG_S) if t else ''
        if why:
            notes.append(f'{os.path.basename(arm)} image {k} left out: {why}'); continue
        fr, src = [], ''
        for d in sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_{tag}_{k}'))):
            fr = capture_frames(d)
            if fr:
                src = 'capture'; break
        if not fr:
            p = os.path.join(arm, f'{prefix}_{k}.png')
            img = png_luma(p) if os.path.exists(p) else None
            fr, src = ([img], 'shot') if img else ([], '')
        if fr:
            out[k] = dict(g0=sample(fr[0]), g1=(sample(fr[1]) if len(fr) > 1 and fr[1][:2] == fr[0][:2] else None), src=src, size=fr[0][:2])
    return out, notes


def image_verdict(new, old):
    """(GO / NO-GO / NOT RESOLVED / NO DATA, notes) of the matched images of two arms (review I5: noise = frame 0 vs
    frame 1 of one capture; the scene drift = image k vs k+1 of one arm is a second guard against a moving scene)."""
    notes = []
    srcs = {x['src'] for d in (new, old) for x in d.values()}
    if len(srcs) > 1:
        return 'NO DATA', [f'image sources differ ({", ".join(sorted(srcs))}): not compared']
    ks = [k for k in (1, 2, 3) if k in new and k in old]
    if not ks:
        return 'NO DATA', [f'images: snr_new {sorted(new)}, snr_old {sorted(old)}: no matched pair']
    frame, tile_f = [], ZERO
    for d in (new, old):
        for x in d.values():
            if x['g1'] is not None:
                m, t = diff(x['g0'], x['g1']); frame.append(m); tile_f = tmax(tile_f, t)
    drift, tile_d = [], ZERO
    for d in (new, old):
        for k in (1, 2):
            if k in d and k + 1 in d and d[k]['size'] == d[k + 1]['size']:
                m, t = diff(d[k]['g0'], d[k + 1]['g0']); drift.append(m); tile_d = tmax(tile_d, t)
    src = srcs.pop()
    if frame:
        noise = max(frame); basis = f'frame 0 vs 1 of each capture, max over {len(frame)}'
    elif drift:
        noise = max(drift); basis = f'no frame pair (window shots): the scene drift k vs k+1, max over {len(drift)}'
    else:
        return 'NO DATA', [f'images ({src}): no frame pair and no image pair in an arm: no noise estimate']
    dmax = max(drift) if drift else None
    notes.append(f'images ({src}): noise {noise:.2f} luma levels ({basis}); scene drift within an arm {f3(dmax, 2, False)}')
    tile_ref = tmax(tile_f, tile_d)
    betw, struct_hits = [], 0
    for k in ks:
        if new[k]['size'] != old[k]['size']:
            return 'NO-GO', notes + [f'image {k}: sizes differ ({new[k]["size"]} vs {old[k]["size"]}): a different crop or resolution']
        m, t = diff(new[k]['g0'], old[k]['g0']); betw.append(m)
        hot = [(i, j, t[i][j]) for i in range(GRID) for j in range(GRID) if t[i][j] > max(TILE_K * tile_ref[i][j], tile_ref[i][j] + TILE_ADD)]
        struct_hits += bool(hot)
        notes.append(f'image {k}: new vs old MAD {m:.2f}; tiles over the tile rule: {len(hot)}'
                     + (f' (worst {max(h[2] for h in hot):.1f})' if hot else '') + f'; mean luma new {mean_luma(new[k]["g0"]):.1f} old {mean_luma(old[k]["g0"]):.1f}')
    med = statistics.median(betw)
    nogo, go = max(NOISE_K * noise, noise + NOISE_ADD), max(GO_K * noise, noise + GO_ADD)
    if any(mean_luma(new[k]['g0']) < BLACK <= mean_luma(old[k]['g0']) for k in ks):
        return 'NO-GO', notes + ['snr_new image black where snr_old is not']
    if all(mean_luma(x[k]['g0']) < BLACK for x in (new, old) for k in ks):
        return 'NO DATA', notes + ['every image is black in both arms: nothing compared']
    if struct_hits >= min(2, len(ks)):
        return 'NO-GO', notes + [f'structural difference (a tile far over its noise and the drift) in {struct_hits} of {len(ks)} pairs: crop / offset / missing region']
    if med > nogo:
        if dmax is not None and med <= dmax:
            return 'NOT RESOLVED', notes + [f'median new-old MAD {med:.2f} > {nogo:.2f}, but the scene moved as much within one arm ({dmax:.2f})']
        return 'NO-GO', notes + [f'median new-old MAD {med:.2f} > {nogo:.2f} (noise rule) and over the scene drift']
    if med <= go:
        return 'GO', notes + [f'median new-old MAD {med:.2f} <= {go:.2f}: the same picture within the noise']
    return 'NOT RESOLVED', notes + [f'median new-old MAD {med:.2f} between the GO ({go:.2f}) and NO-GO ({nogo:.2f}) limits']


# ---------------------------------------------------------------------------------------------------- stereonr
def path_state(arm, want_dlaa, final=True):
    """(problems for INVALID, failures, notes, timed engine lines, dlaa texture lines) of one stereonr arm. final: the NR
    growth is judged inside the last measured window (review rev1 #15); the --early watchdog passes False."""
    bad, notes = [], []
    ini = flown_cheeky_ini(arm)
    if ini is None:
        bad.append('no cheeky-ini-flown.ini (the flown PeripheralDlaa is unknown)')
    elif ini.get('PeripheralDlaa') != want_dlaa:
        bad.append(f'flown PeripheralDlaa={ini.get("PeripheralDlaa")} (wanted {want_dlaa})')
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    v = views_seen(tl)
    if v and v != [2]:
        bad.append(f'perf views {v}: Quad Views ran (stereo wanted)')
    if not v:
        notes.append('no "views=" in the perf lines: stereo not confirmed by the engine (said, not judged)')
    tck, ckp = rb2.cheeky_cut(arm)
    ck = [l for _, l in tck]
    if ckp:
        bad.append(ckp)
    np_, ni_ = nr_proof(ck, tck, measured_windows(arm) if final else None)
    bad += np_; notes += ni_
    fails = transport_failures(ck)
    dlaa = [l for l in ck if DLAA_TEX_RX.search(l)]
    return bad, fails, notes, tl, dlaa


def r_stereonr(c, it):
    new = c.newest(it['name'], 'snr_new'); old = c.newest(it['name'], 'snr_old')
    used = new + old
    if not new or not old:
        return 'NO DATA', [f'arms: snr_new {"yes" if new else "missing"}, snr_old {"yes" if old else "missing"}'], used
    notes = []
    bn, fn, nn, tln, dn = path_state(new[0], '0'); bo, fo, no, tlo, do = path_state(old[0], '1')
    notes += ['snr_new: ' + x for x in nn] + ['snr_old: ' + x for x in no]
    notes += [f'snr_new transport failure: {x}' for x in fn[:3]] + [f'snr_old transport failure: {x}' for x in fo[:3]]
    cn, co = cost(new[0], tln, r'^win \d+ snr (?P<w>new)$'), cost(old[0], tlo, r'^win \d+ snr (?P<w>old)$')
    notes += ['cost (REPORT): ' + cost_line('snr_new', cn), 'cost (REPORT): ' + cost_line('snr_old', co)]
    if cn['dlss'] is not None and co['dlss'] is not None:
        notes.append(f'cost (REPORT): new - old {DLSS_KIND} {cn["dlss"] - co["dlss"]:+.3f} ms GPU (the DLSS pass\'s own time, inside each start)')
    else:
        notes.append(f'cost (REPORT): {DLSS_KIND} new - old not measured (no pass tables in ' + ', '.join(n for n, x in (('snr_new', cn), ('snr_old', co)) if x['dlss'] is None)
                     + '); the cross-start frame time below is the only cost')
    if cn['ft'] and co['ft']:
        notes.append(f'cost (REPORT): new - old frame time {cn["ft"] - co["ft"]:+.2f} ms; {mde_note()}')
    # positive control (review I5; changed 2026-12-09 after the 20261209-1506 data): the hidden DLAA exists in snr_old only, shown by
    # its "Transport texture peripheral DLAA ... shared" lines (upstream 0.5.4 d3d11_d3d12_transport.cpp creates and logs them when
    # PeripheralDlaa=1 on the transport path); NR runs in both (nr_proof in path_state). Cheeky's own VRAM lines are a REPORT, only
    # when present: the stereo Cheeky (upstream 0.5.4) has no VRAM probe, only the patched QV cheeky-focus build writes them.
    vn, rn = cheeky_vram(new[0]); vo, ro = cheeky_vram(old[0])
    notes.append(f'positive control: peripheral DLAA texture lines snr_old {len(do)}, snr_new {len(dn)}')
    if vn is not None or vo is not None:
        notes.append(f'report (not judged): Cheeky VRAM (sum of FEATURE_VRAM / VRAM_STAGE delta_mb) snr_new {f3(vn, 0, False)} MB ({len(rn)} lines), '
                     f'snr_old {f3(vo, 0, False)} MB ({len(ro)} lines)'
                     + (f'; old - new {vo - vn:+.0f} MB (expected >= {VRAM_DROP_MB:.0f} MB for the hidden DLAA)' if vn is not None and vo is not None else ''))
    else:
        notes.append('report: no Cheeky FEATURE_VRAM / VRAM_STAGE line in either arm (the stereo upstream Cheeky has no VRAM probe; not judged)')
    notes.append(f'report (not judged, cross-start): DXGI VRAM median snr_new {f3(cn["vram"], 0, False)} MB, snr_old {f3(co["vram"], 0, False)} MB')
    if not do:
        bo = bo + ['no "Transport texture peripheral DLAA ... shared" line: the hidden DLAA was not made (positive control; '
                   'PeripheralDlaa=1 flown but no DLAA texture: the comparison has no "old" arm)']
    if dn:
        bn = bn + [f'{len(dn)} peripheral DLAA texture line(s): the DLAA still runs with PeripheralDlaa=0']
    if bn or bo:
        return 'INVALID', notes + ['snr_new: ' + x for x in bn] + ['snr_old: ' + x for x in bo], used
    if fn and fo:
        return 'INVALID', notes + ['transport failures in both arms: stereo DLSS 5 did not run as Cheeky\'s; not the m2 change'], used
    if fn:
        return 'NO-GO', notes + ['transport failure / fallback in snr_new only: the nr_in_place path fails in stereo'], used
    if fo:      # review rev1 #16: the reference arm failed, the comparison has no valid "old" arm
        return 'INVALID', notes + ['transport failure / fallback in snr_old only: the old hidden-DLAA reference did not run cleanly, '
                                   'there is no valid "old" arm to compare with'], used
    ni_, nn_ = arm_images(new[0], 'snr_new', 'snr'); oi_, on_ = arm_images(old[0], 'snr_old', 'snr')
    st, im = image_verdict(ni_, oi_)
    return st, notes + nn_ + on_ + im, used


# ---------------------------------------------------------------------------------------------------- edgepark
def r_edgepark(c, it):
    """parkscene (fable 2026-12-09 night, CHANGED AFTER SEEING DATA 20261209-1750 / -1717 / -1307): on the F-4E ramp (snr_new)
    the scene level is 0.006-0.013, under the low-light gate's 0.01 / 0.02, so the gate is open for the whole start and no
    view ever parks: NO DATA by the scene. The same two cycles now also fly at the end of fsr_075 (the low flight: gate
    closed, level 0.05-0.2, every view parked ~13 s after the first evaluations). The item is read on fsr_075 when it has
    "park open" marks and a view parked before the first open, else on snr_new as before; the per-cycle rules are unchanged."""
    tried = []
    for scen, name in (('fsr', 'fsr_075'), ('stereonr', 'snr_new')):
        arms = c.newest(scen, name)
        if not arms:
            continue
        st, notes, used = edgepark_arm(arms)
        if st != 'NO DATA':
            return st, [f'read on {name} ({"the low flight: gate closed by day" if name == "fsr_075" else "the ramp"})'] + notes, used
        tried.append((name, notes, used))
    if not tried:
        return 'NO DATA', ['snr_new not flown (edgepark rides on it); fsr_075 not flown either'], []
    if len(tried) == 1 and tried[0][0] == 'snr_new':
        return 'NO DATA', tried[0][1], tried[0][2]
    return 'NO DATA', [f'{n}: {x}' for n, notes, _ in tried for x in notes[-1:]], [a for _, _, u in tried for a in u]


def edgepark_arm(new):
    arm = new[0]
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    mk = rb.marks(arm)
    opens = [(t, lab) for t, lab in mk if re.match(r'^park open \d+$', lab)]
    if not opens:
        return 'NO DATA', ['no "park open" mark: the park check did not run'], new

    def nxt(t):
        return next((s for s, _ in mk if s > t), t + dt.timedelta(seconds=60))
    parked0 = {int(m.group(1)) for t, l in tl for m in [PARK_RX.search(l)] if m and t < opens[0][0]}
    notes = [l.strip()[:200] for t, l in tl if ('dlss repair: view' in l and ('parked' in l or 'could not' in l))][-8:]
    if not parked0:
        running = any('dlss repair: parts running' in l for _, l in tl)
        return 'NO DATA', notes + ['no view parked before the first open' + ('' if running else ' (no "dlss repair: parts running" line: the repair did not run)')], new
    notes.append(f'parked before the switch: views {sorted(parked0)}')
    pf = rb.perf_p95(tl)
    med = statistics.median([p for _, _, p in pf]) if pf else None
    verdicts = []
    for t_open, lab in opens:
        k = lab.split()[-1]
        t_close = next((t for t, l2 in mk if l2 == f'park close {k}'), nxt(t_open))
        t_end = nxt(t_close)
        rel = [l for t, l in tl if RELOAD_OPEN_RX.search(l) and t_open - dt.timedelta(seconds=2) <= t <= t_open + dt.timedelta(seconds=RELOAD_S)]
        un = [(t, int(m.group(1))) for t, l in tl for m in [UNPARK_RX.search(l)] if m and t_open <= t <= t_close]
        fail = [l for t, l in tl if UNPARK_FAIL_RX.search(l) and t_open <= t <= t_close + dt.timedelta(seconds=5)]
        gate = [l for t, l in tl if GATE_OPEN_RX.search(l) and t_open <= t <= t_close]
        repark = sorted({int(m.group(1)) for t, l in tl for m in [PARK_RX.search(l)] if m and t_close <= t <= t_end})
        hitch = [(t, p) for t, _, p in pf for u, _ in un if u <= t <= u + dt.timedelta(seconds=HITCH_S) and med and p > max(HITCH_K * med, HITCH_MIN)]
        missing = sorted(parked0 - {v for _, v in un})
        notes.append(f'cycle {k}: live reload line {"yes" if rel else "NO"}, unparked {sorted({v for _, v in un}) or "none"}, gate-open lines {len(gate)}, '
                     f'failures {len(fail)}, re-parked after the close {repark or "none"}' + (f', hitch p95 {max(p for _, p in hitch):.0f} ms (median {med:.0f})' if hitch else ''))
        if fail or hitch:
            verdicts.append('NO-GO')
        elif not rel:
            verdicts.append('INVALID'); notes.append(f'cycle {k}: no "ini reloaded ... EdgeRepairLowLightLevel ...->100000" line within {RELOAD_S:.0f} s: the switch was not applied')
        elif not un and not gate:
            verdicts.append('INVALID'); notes.append(f'cycle {k}: the switch was applied but the gate did not open')
        elif missing:
            verdicts.append('NO-GO'); notes.append(f'cycle {k}: views {missing} stayed parked with the gate open')
        else:
            verdicts.append('GO')
        if not repark:
            notes.append(f'cycle {k}: no re-park within {int((t_end - t_close).total_seconds())} s of the close (VRAM only, not judged)')
    if 'NO-GO' in verdicts:
        return 'NO-GO', notes, new
    if verdicts and all(v == 'GO' for v in verdicts):
        return 'GO', notes + [f'{len(verdicts)} cycle(s), each valid: every parked view unparked, no failure, no hitch'], new
    return 'INVALID', notes + [f'cycles {verdicts}: GO needs every cycle valid and GO (review m4)'], new


# ---------------------------------------------------------------------------------------------------- fsr
FSR_ARMS = {'fsr_075': (0.75, 0, 5), 'fsr_020': (0.2, 0, 5), 'fsr_mk': (0.75, 13, 11), 'fsr_050': (0.5, 0, 5)}   # fsr_050: conditional (pilot 2026-12-09)


def fsr_arm(arm, name):
    """(state INVALID / NO-GO / GO, notes, cost dict) of one Foveated SR arm."""
    scale, centre, per = FSR_ARMS[name]
    bad, notes = [], []
    ini = flown_cheeky_ini(arm)
    if ini is None:
        bad.append('no cheeky-ini-flown.ini (the flown scale is unknown)')
    else:
        try:
            sc_ = float(ini.get('PeripheralDlaaScale', 'nan'))
        except ValueError:
            sc_ = float('nan')
        if ini.get('PeripheralDlaa') != '1':
            bad.append(f'flown PeripheralDlaa={ini.get("PeripheralDlaa")} (Foveated SR writes 1)')
        if not abs(sc_ - scale) <= 0.005:
            bad.append(f'flown PeripheralDlaaScale={ini.get("PeripheralDlaaScale")} (wanted {scale})')
        if ini.get('PeripheralDlaaPreset') != str(per):
            bad.append(f'flown PeripheralDlaaPreset={ini.get("PeripheralDlaaPreset")} (wanted {per})')
        if centre and ini.get('CenterPreset') != str(centre):
            bad.append(f'flown CenterPreset={ini.get("CenterPreset")} (wanted {centre})')
        notes.append(f'flown: PeripheralDlaa={ini.get("PeripheralDlaa")} scale={ini.get("PeripheralDlaaScale")} periphery preset={ini.get("PeripheralDlaaPreset")} centre={ini.get("CenterPreset", "-")}')
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    v = views_seen(tl)
    if v and v != [2]:
        bad.append(f'perf views {v}: Quad Views ran (Foveated SR is stereo only)')
    ck = cheeky_lines(arm)
    if rb2.cheeky_problem(arm):
        bad.append(rb2.cheeky_problem(arm))
    if ini is not None and ini.get('D3D11D3D12Transport') == '0':
        notes.append('direct DX11 path (flown D3D11D3D12Transport=0): feature creation/fallback not logged (not judged)')
        if not ck:
            bad.append("no Cheeky line of this start: Foveated SR not shown to run")
        else:
            for rx, what in ((ARMED_RX, '"NGX D3D11/D3D12 interception armed"'), (DCS_FEATURE_OK_RX, 'DCS "FEATURE_CREATE end ... result=0x00000001"'),
                             (GAZE_MAP_RX, '"VR gaze mapping established"')):
                if not any(rx.search(l) for l in ck):
                    bad.append(f'direct DX11 path: no {what} in Cheeky\'s lines of this start: Foveated SR not shown to run')
    elif not any(CREATE_RX.search(l) for l in ck):
        bad.append('Cheeky created no feature: Foveated SR did not run')
    fails = transport_failures(ck)
    co = cost(arm, tl, rf'^win \d+ fsr (?P<w>{name[4:]})$')
    if bad:
        return 'INVALID', notes + bad, co
    if fails:
        return 'NO-GO', notes + ['transport failure / fallback: ' + x for x in fails[:3]], co
    return 'GO', notes, co


def r_fsr(c, it):
    got = {n: c.newest(it['name'], n) for n in FSR_ARMS}
    used = [a for v in got.values() for a in v]
    if not got['fsr_075'] or not got['fsr_020']:
        return 'NO DATA', [f'arms: {", ".join(f"{n} {"yes" if got[n] else "missing"}" for n in ("fsr_075", "fsr_020"))}'], used
    res, notes = {}, []
    for n in FSR_ARMS:
        if got[n]:
            res[n] = fsr_arm(got[n][0], n)
            notes += [f'{n}: {res[n][0]}'] + [f'{n}: {x}' for x in res[n][1]] + ['cost (REPORT): ' + cost_line(n, res[n][2])]
        elif n == 'fsr_mk':
            notes.append('fsr_mk (optional): not flown')
    a, b = res['fsr_075'][2], res['fsr_020'][2]
    # cost (gpu-vram.md 3): the DLSS pass's own GPU time 0.75 - 0.2. Threshold FSR_COST_LIMIT 0.5 ms (pilot 2026-12-09;
    # --fsr-cost-limit overrides). The decision (fsr_decision): <= limit KEEP 0.75; over it, the pilot's look decides
    # (--fsr-look same: LOWER DEFAULT to 0.2; worse: FLY 0.5 ARM, the conditional fsr_050, default 0.75 until then).
    lim = getattr(c.a, 'fsr_cost_limit', None) if hasattr(c, 'a') else None
    lim = FSR_COST_LIMIT if lim is None else lim
    look = getattr(c.a, 'fsr_look', None) if hasattr(c, 'a') else None
    cost_d = a['dlss'] - b['dlss'] if a['dlss'] is not None and b['dlss'] is not None else None
    # passrows (CHANGED AFTER SEEING DATA, 20261209-1750): with call-order tables the cost is the mean of the differences of the
    # windows measured in BOTH starts (same FLY offset: the pass's time follows the scene). The decision needs FSR_PAIRS_MIN such
    # windows with every difference on the same side of the threshold; otherwise the cost is printed and not decided.
    pd_, pr_ = paired_cost(a, b)
    if a.get('dlss_win') or b.get('dlss_win'):
        if pr_:
            notes.append(f'cost by window (same FLY offset in both starts, {DLSS_KIND} call rows summed over the views): '
                         + ', '.join(f'win {k}: {x:.3f} - {y:.3f} = {x - y:+.3f} ms' for k, x, y in pr_))
        for n_, x_ in (('fsr_075', a), ('fsr_020', b)):     # rev14: each table's span (frames read / fps) and the tables left out
            if x_.get('dlss_spans') or x_.get('dlss_skipped'):
                notes.append(f'{n_} pass tables: spans ' + ('; '.join(x_.get('dlss_spans') or []) or 'none')
                             + (f'; left out: {"; ".join(x_["dlss_skipped"])}' if x_.get('dlss_skipped') else ''))
        same_side = len({(x - y) <= lim for _, x, y in pr_}) == 1
        if len(pr_) >= FSR_PAIRS_MIN and same_side:
            cost_d = pd_
        else:
            notes.append(f'cost not decided: {len(pr_)} window(s) with a pass table in both starts (need {FSR_PAIRS_MIN})'
                         + ('' if same_side or not pr_ else f', and the differences fall on both sides of the {lim:g} ms threshold')
                         + (f'; unpaired mean difference {cost_d:+.3f} ms (report)' if cost_d is not None else ''))
            cost_d = None
    if cost_d is not None:
        notes.append(f'cost: 0.75 - 0.2 {DLSS_KIND} {cost_d:+.3f} ms GPU ({a["dlss"]:.3f} vs {b["dlss"]:.3f} ms); threshold {lim:g} ms (pilot 2026-12-09)')
    elif a['dlss'] is None or b['dlss'] is None:
        notes.append(f'cost: 0.75 - 0.2 {DLSS_KIND} not measured (' + '; '.join(f'{n} {dlss_text(x)}' for n, x in (('fsr_075', a), ('fsr_020', b)) if x['dlss'] is None)
                     + f'); threshold {lim:g} ms')
    notes.append(f'decision rule (pilot 2026-12-09): cost <= {lim:g} ms -> KEEP 0.75; cost > {lim:g} ms and the pilot sees no difference at 0.2 -> '
                 f'LOWER DEFAULT to 0.2; cost > {lim:g} ms and 0.2 looks worse -> FLY 0.5 ARM (conditional fsr_050, ~9 min, run-block4.ps1 '
                 f'-WithFsr050; the default stays 0.75 until then)')
    if 'fsr_050' in res:
        e = res['fsr_050'][2]
        notes.append(f'fsr_050 (conditional, flown): {res["fsr_050"][0]}; cost 0.5 - 0.2 {DLSS_KIND} '
                     + (f'{e["dlss"] - b["dlss"]:+.3f} ms GPU ({"within" if e["dlss"] - b["dlss"] <= lim else "over"} the {lim:g} ms threshold)' if e['dlss'] is not None and b['dlss'] is not None else 'not measured')
                     + '; the pilot compares 0.5 with 0.75 and 0.2 in the captures')
    else:
        notes.append('fsr_050 (conditional): not flown')
    if a['ft'] and b['ft']:
        notes.append(f'cost (REPORT): 0.75 - 0.2 frame time {a["ft"] - b["ft"]:+.2f} ms, DCS GPU util {f3((a["util"] or 0) - (b["util"] or 0), 0)} points, '
                     f'VRAM {f3((a["vram"] or 0) - (b["vram"] or 0), 0) if a["vram"] and b["vram"] else "-"} MB; {mde_note()}')
    main = [res['fsr_075'][0], res['fsr_020'][0]]
    if 'NO-GO' in main:
        return 'NO-GO', notes, used
    if 'INVALID' in main:
        return 'INVALID', notes, used
    if 'fsr_mk' in res and res['fsr_mk'][0] == 'NO-GO':
        return 'NO-GO (presets M/K)', notes + ['the defaults run; centre M / periphery K failed'], used
    caps = [os.path.basename(d) for n in ('fsr_075', 'fsr_020') for d in sorted(glob.glob(os.path.join(got[n][0], 'tap', 'cap*_fsr_*')))]
    notes.append(f'for the pilot: captures {", ".join(caps) or "none (window shots only)"}; same FLY offsets in both arms')
    # rev14: one DCS start per arm: the cost carries no launch-to-launch spread, the verdict line says so
    return 'GO (' + fsr_decision(cost_d, lim, look) + ') (1 start per arm)', notes, used


def fsr_decision(cost_d, lim, look):
    """The default decision the pilot set on 2026-12-09 (cost = DLSSPass 0.75 - 0.2, ms GPU; look = the pilot's verdict on
    0.2 against 0.75: 'same', 'worse' or None = not given yet)."""
    if cost_d is None:
        return f'+ PILOT CHECK: look; cost not measured: no decision (threshold {lim:g} ms)'
    if cost_d <= lim:
        return f'KEEP 0.75: cost {cost_d:+.2f} <= {lim:g} ms'
    if look == 'same':
        return f'LOWER DEFAULT to 0.2: cost {cost_d:+.2f} > {lim:g} ms, the pilot sees no difference at 0.2'
    if look == 'worse':
        return f'FLY 0.5 ARM: cost {cost_d:+.2f} > {lim:g} ms, 0.2 looks worse; default stays 0.75 until then'
    return (f'+ PILOT CHECK: cost {cost_d:+.2f} > {lim:g} ms: the pilot looks at 0.2 vs 0.75 (no difference -> LOWER DEFAULT to 0.2; '
            f'worse -> FLY 0.5 ARM); --fsr-look same|worse')


# ---------------------------------------------------------------------------------------------------- issue34
# (name, module installed, DCS maxFPS) in the flown order: each factor balanced against drift (2026-12-09)
I34 = [('i34_ao85_1', True, 85), ('i34_ni85_1', False, 85), ('i34_ni300_1', False, 300), ('i34_ao300_1', True, 300),
       ('i34_ao300_2', True, 300), ('i34_ni300_2', False, 300), ('i34_ni85_2', False, 85), ('i34_ao85_2', True, 85)]

def present_intervals(dump):
    """Intervals (ms) between DCS.exe's present packets (DxgKrnl QueuePacket Start with bPresent true) of an etwcap
    dump. The dumper's time stamps are microseconds. Gaps > 500 ms (a pause) are dropped."""
    ts = []
    try:
        fh = open(dump, encoding='utf-8', errors='replace')
    except OSError:
        return []
    with fh:
        for l in fh:
            if not l.startswith('Microsoft-Windows-DxgKrnl/QueuePacket/win:Start') or '"bPresent : true"' not in l:
                continue
            m = PRESENT_RX.match(l)
            if m:
                ts.append(int(m.group(1)))
    ts.sort()
    return [d for d in ((b - a) / 1000.0 for a, b in zip(ts, ts[1:])) if 0 < d <= 500]


def stats(iv, period=None):
    """n, mean interval, fps, median, p95, doubled share (intervals > DOUBLED x the refresh period; without a period:
    x the median, as before the review)."""
    if not iv:
        return None
    md = statistics.median(iv); q = sorted(iv); ref = period or md
    return dict(n=len(iv), mean=sum(iv) / len(iv), median=md, fps=1000.0 * len(iv) / sum(iv), p95=q[int(0.95 * (len(q) - 1))],
                doubled=100.0 * sum(1 for x in iv if x > DOUBLED * ref) / len(iv))


def stat_line(x):
    return f'{x["n"]} intervals, mean {x["mean"]:.2f} ms ({x["fps"]:.1f} fps), median {x["median"]:.2f}, p95 {x["p95"]:.2f} ms, doubled {x["doubled"]:.1f} %'


def etw_status(d):
    """('' or the INVALID reason, note) from etwcap's status.json (review m1)."""
    p = os.path.join(d, 'status.json')
    try:
        s = json.load(open(p, encoding='utf-8-sig'))
    except (OSError, ValueError):
        return 'no status.json (capture state unknown)', ''
    if not s.get('ok'):
        return f'capture failed ({s.get("why") or "status ok false"})', ''
    lost = s.get('eventsLost')
    if lost:
        return f'{lost} events lost', ''
    if lost is None:    # review rev1 #20: xperf -stop prints no "Events Lost": the 0-lost check is not made, say so (not blocking)
        return '', 'status ok; NOTE: events lost NOT REPORTED (xperf -stop prints no count): the "0 events lost" check was not made'
    return '', 'status ok, 0 events lost'


def i34_views(arm):
    """rev14 (issue34 Quad): (expected perf views, 'Stereo' | 'Quad') of an issue34 start, from the profile the rig applied
    (profile.json quadViews, as gen-block4.ps1 -I34Views writes it): None / absent -> Stereo (views 2), else Quad (views 4)."""
    try:
        q = json.load(open(os.path.join(arm, 'profile.json'), encoding='utf-8-sig')).get('quadViews')
    except (OSError, ValueError, AttributeError):
        q = None
    return ([4], 'Quad') if q not in (None, '', 'None') else ([2], 'Stereo')


def i34_views_problem(v, vlab):
    return (f'perf views {v}: Quad Views ran (issue34 flies stereo)' if vlab == 'Stereo'
            else f'perf views {v}: Quad Views did not run (this issue34 start flies Quad: views 4 expected)')


def i34_start(arm, module, cap, period, refresh):
    """(problems for INVALID, pooled stats of the clean captures or None, notes)."""
    bad, notes = [], []
    s0, e = arm_span(arm)
    lo = started(arm) or (s0 - dt.timedelta(seconds=120) if s0 else None)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    inwin = [l for t, l in tl if lo and lo <= t <= (e or t)]
    if module and not inwin:
        bad.append('no engine module line after the DCS start: the module was not installed')
    if not module and inwin:
        bad.append(f'{len(inwin)} engine module line(s) after the DCS start: the module was installed ({inwin[0].strip()[:90]})')
    v = views_seen(tl, lo, e) if lo and e else []
    want_v, vlab = i34_views(arm)
    if v and v != want_v:
        bad.append(i34_views_problem(v, vlab))
    mf = [int(m.group(1)) for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [MAXFPS_RX.search(l)] if m]
    if not mf:
        bad.append("dcs.log has no ['maxFPS'] line: the cap is not verified")
    elif mf[-1] != cap:
        bad.append(f"dcs.log ['maxFPS'] = {mf[-1]} (wanted {cap})")
    else:
        notes.append(f"dcs.log ['maxFPS'] = {mf[-1]}")
    ivs, mk = [], rb.marks(arm)
    for d in sorted(glob.glob(os.path.join(arm, 'etw-present*'))):
        k = re.sub(r'\D', '', os.path.basename(d)) or '?'
        name = os.path.basename(d)
        mt = next((t for t, lab in mk if lab == f'etw {k}'), None)
        why = moment_dirty(arm, mt, 15) if mt else ''
        if why:
            notes.append(f'{name}: left out ({why})'); continue
        if not os.path.exists(os.path.join(d, 'dump.txt')):
            notes.append(f'{name}: no dump.txt (export not run: readout-block1.ps1 -Export)'); continue
        sbad, snote = etw_status(d)
        if sbad:
            bad.append(f'{name}: {sbad}'); continue
        iv = present_intervals(os.path.join(d, 'dump.txt'))
        x = stats(iv, period)
        if x:
            ivs += iv; notes.append(f'{name}: {stat_line(x)}; {snote}')
        else:
            notes.append(f'{name}: no DCS.exe present packet')
    p = stats(ivs, period)
    if p and p['fps'] > refresh * REFRESH_TOL:
        bad.append(f'{p["fps"]:.1f} fps > {refresh:g} Hz x {REFRESH_TOL}: the headset was not at {refresh:g} Hz')
    return bad, p, notes


def _pool(xs):
    n = sum(x['n'] for x in xs)
    return dict(doubled=sum(x['doubled'] * x['n'] for x in xs) / n, mean=sum(x['mean'] * x['n'] for x in xs) / n)


def i34_factor(label, strata, lim, treated, control):
    """(verdict, notes) of one factor. strata: {stratum name: (treated starts' stats, control starts' stats)}. lim = (repro
    points, repro ms, same points, same ms). Agreement in EVERY stratum that has both levels (the other factor's level
    changes the base, so a start is only compared inside its stratum)."""
    rp, rm, sp, sm = lim
    notes = []
    ok = {k: v for k, v in strata.items() if v[0] and v[1]}
    nt = sum(len(v[0]) for v in strata.values()); nc = sum(len(v[1]) for v in strata.values())
    if not nt or not nc:
        return 'NO DATA', [f'{label}: no {treated if not nt else control} start flown']
    dps, dms, seps_p, seps_m, near = [], [], [], [], True
    for k, (tr, co) in ok.items():
        pt, pc = _pool(tr), _pool(co)
        dps.append(pt['doubled'] - pc['doubled']); dms.append(pt['mean'] - pc['mean'])
        seps_p.append(min(x['doubled'] for x in tr) - max(x['doubled'] for x in co))
        seps_m.append(min(x['mean'] for x in tr) - max(x['mean'] for x in co))
        near = near and all(abs(x['doubled'] - pc['doubled']) <= 2 * sp and abs(x['mean'] - pc['mean']) <= 2 * sm for x in tr)
        notes.append(f'{label} {k}: {treated} - {control} doubled {dps[-1]:+.1f} points, mean interval {dms[-1]:+.2f} ms; closest {treated} start over the farthest '
                     f'{control} start {seps_p[-1]:+.1f} points, {seps_m[-1]:+.2f} ms ({len(tr)} vs {len(co)} starts)')
    if not ok or nt < 2 or nc < 2:
        return 'NOT RESOLVED', notes + [f'{label}: fewer than 2 starts per level ({nt} {treated}, {nc} {control}) or no stratum with both: the launches cannot agree']
    dp, dm = sum(dps) / len(dps), sum(dms) / len(dms)
    notes.append(f'{label} overall (strata averaged): doubled {dp:+.1f} points, mean interval {dm:+.2f} ms; limits REPRODUCED {rp:g} points / {rm:g} ms, NOT REPRODUCED within {sp:g} points and {sm:g} ms')
    if (dp >= rp and all(s >= rp / 2 for s in seps_p)) or (dm >= rm and all(s > 0 for s in seps_m)):
        return 'REPRODUCED', notes
    if abs(dp) <= sp and abs(dm) <= sm and near:
        return 'NOT REPRODUCED', notes
    return 'NOT RESOLVED', notes + [f'{label}: between the REPRODUCED and NOT REPRODUCED limits, or the launches disagree']


def r_issue34(c, it):
    refresh = float(it.get('refreshHz') or I34_REFRESH)
    got = {n: c.newest(it['name'], n) for n, _, _ in I34}
    planned = {a['name'] for a in it.get('arms', [])} or None
    used = [a for v in got.values() for a in v]
    if not any(got[n] for n, m, _ in I34 if not m):
        return 'NO DATA', [f'starts flown: {", ".join(n for n, _, _ in I34 if got[n]) or "none"} (need the ni starts: the cap flies first, the ao starts are optional)'], used
    rf = {rb.run_json(got[n][0]).get('refreshHz') for n, _, _ in I34 if got[n]} - {None}
    if rf:
        refresh = float(sorted(rf)[0])
    period = 1000.0 / refresh
    src = 'run.json' if rf else 'plan4.json refreshHz = the headset own rate, nothing switched'
    vl = {i34_views(got[n][0])[1] for n, _, _ in I34 if got[n]}
    vw = 'stereo' if vl <= {'Stereo'} else 'Quad Views' if vl == {'Quad'} else 'mixed Stereo / Quad starts'   # rev14: the arm's I34Views
    notes = [f'refresh {refresh:g} Hz ({src}): period {period:.2f} ms, '
             f'doubled = interval > {DOUBLED * period:.2f} ms; DCS maxFPS 85 is below it, 300 above it; {vw}']
    res = {}
    for n, mod, cap in I34:
        if not got[n]:
            if planned is None or n in planned:
                notes.append(f'{n}: not flown')
            continue
        bad, p, nt = i34_start(got[n][0], mod, cap, period, refresh)
        res[n] = (mod, cap, bad, p)
        notes += [f'{n}: {x}' for x in nt] + [f'{n}: INVALID: {x}' for x in bad] + ([f'{n} start: {stat_line(p)}'] if p else [])
    if any(r[2] for r in res.values()):
        return 'INVALID', notes, used
    short = [n for n, r in res.items() if not r[3] or r[3]['n'] < MIN_INTERVALS]
    if short:
        return 'NO DATA', notes + [f'under {MIN_INTERVALS} clean present intervals: {", ".join(short)}'], used

    def cell(mod, cap):
        return [r[3] for r in res.values() if r[0] == mod and r[1] == cap]
    # method audit 2026-12-09 (e): too slow = INVALID. The cap-300 starts are DCS unconstrained: under TOO_SLOW x the refresh rate the
    # scene is too heavy for any cap effect (and a module cost of tens of us is invisible in an 18 ms frame): no verdict on the item.
    hi300 = cell(False, 300) or cell(True, 300)   # stock DCS (no module) when flown: a module that costs frames must not make the scene look too heavy
    if hi300:
        f300 = sum(x['fps'] * x['n'] for x in hi300) / sum(x['n'] for x in hi300)
        notes.append(f'cap-300 starts (DCS unconstrained): {f300:.1f} fps = {100 * f300 / refresh:.0f} % of the {refresh:g} Hz refresh (INVALID below {100 * TOO_SLOW:.0f} %)')
        if f300 < TOO_SLOW * refresh:
            return 'INVALID', notes + [f'the scene is too heavy: stock DCS runs at {f300:.1f} fps, under {TOO_SLOW:g} x {refresh:g} Hz; the 85 cap can never bind and the frame is set by the render thread, not the cap or the module. Fly a lighter scene'], used
    mod_strata = {f'at cap {cap}': (cell(True, cap), cell(False, cap)) for cap in (85, 300)}
    # the 85 cap can only bind where DCS reaches 85 fps: a module state whose cap-300 starts run slower says nothing about the cap
    cap_strata, cap_skip = {}, []
    for mod in (True, False):
        hi, lo_ = cell(mod, 85), cell(mod, 300)
        fps300 = (sum(x['fps'] * x['n'] for x in lo_) / sum(x['n'] for x in lo_)) if lo_ else None
        if fps300 is not None and fps300 < CAP_BIND_FPS:
            cap_skip.append(f'{"ao" if mod else "ni"}: cap-300 starts at {fps300:.1f} fps (< {CAP_BIND_FPS:g}): the 85 cap cannot bind there')
            continue
        cap_strata['ao' if mod else 'ni'] = (hi, lo_)
    mv, mn = i34_factor('module', mod_strata, (REPRO_PTS, REPRO_MS, SAME_PTS, SAME_MS), 'ao', 'ni')
    cv, cn = i34_factor('cap', cap_strata, (CAP_REPRO_PTS, CAP_REPRO_MS, CAP_SAME_PTS, CAP_SAME_MS), 'maxFPS 85', 'maxFPS 300')
    cn = [f'cap, left out: {x}' for x in cap_skip] + cn
    cn.append(f'a cap of 85 under {refresh:g} Hz mechanically costs ~{1000 / 85 - 1000 / refresh:.2f} ms of mean interval and ~{100 * (1 - 85 / refresh):.0f} points of doubled share when DCS reaches 85 fps')
    if not cap_strata and cell(True, 300) + cell(False, 300):
        cv = 'NOT RESOLVED'; cn.append('the cap cannot bind: DCS held under 85 fps in every cap-300 state (a scene that never reaches 85 fps)')
    notes += mn + cn
    if mv == 'NO DATA' and cv == 'NO DATA':
        return 'NO DATA', notes, used
    qual = f' ({vw}, {refresh:g} Hz; module = ao - ni inside each cap, cap = 85 - 300 inside each module state)'
    if mv == 'REPRODUCED':
        notes.append('module: both ao starts above both ni starts in every cap: the loaded module with every part off costs frames here: fix B (idle mode) first')
    return f'module {mv}; cap {cv}' + qual, notes, used

# ---------------------------------------------------------------------------------------------------- main
LABEL = {'stereonr': 'm2: stereo DLSS 5, nr_in_place vs old hidden DLAA (2 starts)', 'edgepark': 'EdgeRepair parking day park/unpark (rides on snr_new)',
         'fsr': 'Foveated SR periphery 0.75 vs 0.2 (+ presets M/K optional)', 'issue34': '#34 DCS maxFPS 85 vs 300 first (no module), then the module at cap 85 (optional), 90 Hz, light scene'}


def mission_check(arm, mis):
    """'' or the NO DATA reason (review m5: a missing dcs.log or mission line is NO DATA too)."""
    p = os.path.join(arm, 'dcs.log')
    if not os.path.exists(p):
        return f'{os.path.basename(arm)}: no dcs.log'
    flown = next((m.group(1).strip() for l in rb.lines(p) for m in [MISSION_RX.search(l)] if m), '')
    if not flown:
        return f'{os.path.basename(arm)}: no "loadMission" line in dcs.log'
    if mis and os.path.basename(flown.replace('\\', '/')).lower() != mis.lower():
        return f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not {mis}'
    return ''


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py). --arm-name names the arm (snr_new, fsr_075, i34_ni300_1 ...).
      stereonr    FLY, marks, perf fresh, fps >= 16; the flown Cheeky ini holds the arm's PeripheralDlaa (snr_new 0, snr_old 1),
                  perf views 2 (stereo), "DLSS-NR feature N created" and "DLSS-NR active ... evaluations=N" growing in Cheeky's
                  lines; snr_old: the peripheral DLAA texture line (positive control); snr_new: none. Cheeky VRAM lines: said
                  when present, never required (2026-12-09: the stereo upstream Cheeky 0.5.4 has no VRAM probe).
      fsr         FLY, marks, perf fresh, fps >= 16; fsr_arm's INVALID list (flown PeripheralDlaa 1, the arm's scale / presets,
                  views 2, Cheeky created a feature).
      issue34     FLY (click fly), dcs.log ['maxFPS'] = the arm's cap, engine module lines only in ao starts, views 2 (Quad: 4); for each
                  exported ETW capture (the watchdog exports them after the second capture): status ok, 0 events lost, and in
                  the cap-300 starts fps >= TOO_SLOW x the refresh (0.9 x 90 = 81: under it the scene is too heavy, INVALID)."""
    import early
    a = early.args(argv)
    name = a.arm_name or a.item
    arm = a.arm
    if a.item == 'issue34':
        probs, info = early.common(arm, None, module=False)
        x = next((r for r in I34 if r[0] == name), None)
        if x is None:
            return early.finish(probs + [f'arm name {name!r} is not an issue34 start'], info)
        _, module, cap = x
        refresh = float(rb.run_json(arm).get('refreshHz') or I34_REFRESH)
        tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
        lo = started(arm)
        inwin = [l for t, l in tl if lo is None or t >= lo]
        if module and not inwin:
            probs.append('no engine module line after the DCS start: the module was not installed (ao start)')
        if not module and inwin:
            probs.append(f'{len(inwin)} engine module line(s) after the DCS start: the module was installed (ni start)')
        v = views_seen(tl)
        want_v, vlab = i34_views(arm)
        if v and v != want_v:
            probs.append(i34_views_problem(v, vlab))
        mf = [int(m.group(1)) for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [MAXFPS_RX.search(l)] if m]
        if not mf:
            probs.append("dcs.log has no ['maxFPS'] line: the cap is not verified")
        elif mf[-1] != cap:
            probs.append(f"dcs.log ['maxFPS'] = {mf[-1]} (wanted {cap})")
        ivs = []
        for d in sorted(glob.glob(os.path.join(early.run_dir(arm), 'etw-present*'))):
            if not os.path.exists(os.path.join(d, 'dump.txt')):
                info.append(f'{os.path.basename(d)}: not exported yet'); continue
            sbad, _ = etw_status(d)
            if sbad:
                probs.append(f'{os.path.basename(d)}: {sbad}'); continue
            ivs += present_intervals(os.path.join(d, 'dump.txt'))
        p = stats(ivs, 1000.0 / refresh)
        if p:
            info.append(f'{p["fps"]:.1f} fps over {p["n"]} present intervals')
            if cap == 300 and p['fps'] < TOO_SLOW * refresh:
                probs.append(f'the cap-300 start runs at {p["fps"]:.1f} fps, under {TOO_SLOW:g} x {refresh:g} Hz: the scene is too heavy (INVALID)')
            if p['fps'] > refresh * REFRESH_TOL:
                probs.append(f'{p["fps"]:.1f} fps > {refresh:g} Hz x {REFRESH_TOL}: the headset was not at {refresh:g} Hz')
        return early.finish(probs, info)
    probs, info = early.common(arm, a.min_fps)
    if a.item in ('stereonr', 'edgepark'):
        want = {'snr_new': '0', 'snr_old': '1'}.get(name)
        if want is None:
            return early.finish(probs + [f'arm name {name!r} is not snr_new / snr_old'], info)
        bad, fails, notes, tl, dlaa = path_state(arm, want, final=False)    # windows not all closed yet: growth so far
        probs += bad
        if name == 'snr_old' and not dlaa:
            probs.append('no "Transport texture peripheral DLAA ... shared" line: the hidden DLAA was not made (positive control)')
        if name == 'snr_new' and dlaa:
            probs.append(f'{len(dlaa)} peripheral DLAA texture line(s): the DLAA still runs with PeripheralDlaa=0')
        info += notes   # the NR proof's info (feature created, evaluations growing); its problems are in bad
        vm, rows = cheeky_vram(arm)   # 2026-12-09: a report only (the stereo upstream Cheeky has no VRAM probe)
        if vm is not None:
            info.append(f'Cheeky VRAM {vm:.0f} MB in {len(rows)} line(s) (report)')
        if fails:
            info.append(f'{len(fails)} transport failure line(s) (judged by the final read)')
    elif a.item == 'fsr':
        if name not in FSR_ARMS:
            return early.finish(probs + [f'arm name {name!r} is not a Foveated SR arm'], info)
        st, notes, _ = fsr_arm(arm, name)
        if st == 'INVALID':
            probs += [n for n in notes if not n.startswith('flown:') and not n.startswith('direct DX11 path (flown')]
        else:
            info += [n for n in notes if n.startswith('flown:') or n.startswith('direct DX11 path')]
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan4.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')   # accepted (readout-block1.ps1 passes it), not used
    ap.add_argument('--judder', default='')
    ap.add_argument('--fsr-cost-limit', type=float, default=None, help='ms of DLSSPass 0.75 - 0.2 (default FSR_COST_LIMIT 0.5, pilot 2026-12-09)')
    ap.add_argument('--fsr-look', choices=['same', 'worse'], default=None, help='the look of 0.2 vs 0.75 by the pilot (needed when the cost is over the threshold)')
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-block4.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = rb2.Ctx2(a)
    fn = {'stereonr': r_stereonr, 'fsr': r_fsr, 'issue34': r_issue34}
    rows, body = [], []
    pitems = plan['blocks']['block4']['items']
    seq = []
    for it in pitems:
        seq.append(it['name'])
        if it['name'] == 'stereonr':
            seq.append('edgepark')
    for name in seq:
        it = next((x for x in pitems if x['name'] == name), {'name': name})
        c.older = []
        try:
            st, notes, arms = (r_edgepark(c, it) if name == 'edgepark' else fn[name](c, it))
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
        errs = rb.arm_errors(sorted(set(arms)))
        for arm, e in errs:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        st = rb.aborted_status(st, errs, notes)
        mis = MISSION.get('stereonr' if name == 'edgepark' else name)
        for arm in sorted(set(arms)):
            # parkscene (2026-12-09 night): edgepark read on fsr_075 flies the fsr mission, on snr_new the stereonr one
            why = mission_check(arm, MISSION['fsr'] if name == 'edgepark' and os.path.basename(os.path.normpath(arm)).startswith('fsr_') else mis)
            if why:
                notes.insert(0, why)
                if not st.startswith('NO DATA'):
                    notes.insert(1, f'the reader alone would have said {st}')
                st = 'NO DATA'
        notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
        notes += list(dict.fromkeys(c.older))
        rows.append(f'| {name} | {LABEL.get(name, "")} | **{st}** | {len(set(arms))} |')
        body.append(f'### {name}: {LABEL.get(name, "")} -> {st}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out block4: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block4.py.' + (f' DRY RUN: every arm read from {a.substitute}.' if a.substitute else ''), '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
