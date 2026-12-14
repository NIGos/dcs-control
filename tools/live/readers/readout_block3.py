"""Read-out of block 3 (2026-12-08), the refly block: vbpin (16 ABBA blocks per start), a2slots (A B B A, two matched
pairs; since the rig of 2026-12-08 six starts A1 B1 C1 C2 B2 A2, C mandatory; no a2c item), a1worker (2 starts, pooled with block 2's 4), a1live (DcsTransportWorker switched
live, ABBA in one start), optional emptyskip2 (after the watch fix), fardepth (shots + OpenXR captures), trim2 (trim at
FLY +180 s against a control start), exitcheck (DCS's exit). Read only; standard library; the helpers of
readout_block1.py (rb) and readout_block2.py (rb2), same folder.

  py -3 -I readout_block3.py --run <go-fgdiag runs\\<stamp> folder> [--repo <checkout>] [--plan plan3.json]
                             [--block2-run <block 2 round>] [--block1-run <block 1 round>] [--judder <judder.py>]
                             [--dcs-logs <Saved Games\\DCS\\Logs>] [--heavy-mission <.miz>] [--out <file.md>]
                             [--step0 <step0.py>] [--scout-run <round with the a2scout start>]

Verdicts as blocks 1-2 (PASS / KILL / REPORT / PILOT CHECK / NO DATA / NOT RESOLVED / INVALID / TOOL MISSING), plus
FAIL (exitcheck: DCS did not exit cleanly) and NOT FLOWN (an optional item with no arm folder).
Rules new in block 3 (block 2 verdicts and the review of blocks 1-2, 2026-12-08):
  exact levers (vbpin, emptyskip2, A1): the pilot's rule, they ship even when the gain is small: no "gain surely below
    X" kill, only "slower" (the 95 % interval above 0) or a worse GPU / hitch / defect kills; faster with the interval
    below 0 passes.
  A2: per matched pair (A1/B1, B2/A2); a criterion passes or kills only when both pairs say so, else NOT RESOLVED.
    Render thread B - A > +0.5 ms in both pairs kills; repeats / late ratios need >= A2_COUNT_FLOOR events; NO DATA
    without record 41 a=3 in a B start, or without a per-refresh step for a C start; step sd only against a flown C.
  A1 across starts: window 1 of each start dropped; launch-to-launch sd from the pooled starts (floor A1_SD_FLOOR while
    an arm has fewer than 5 starts); a watchdog "wait ended after >= 100 ms (worker idle)" is a defect (KILL).
  legs come from the FLY marks / run.json (rb.leg_starts); a perf-line gap no FLY explains is a hitch.
Measurement audit 2026-12-08 (I1-I6, M1-M12; the coordinator's foreground rules):
  primary criterion per item (M9); every other criterion is a guard that kills only at 99 % (or, where two matched
  pairs must both say so, at 97.5 % one-sided per pair: ~0.06 % jointly, stricter than 99 %):
    vbpin       render thread B - CP (ABBA, one start); guard GPU per pass.
    a2slots     (fable strategy audit 2026-12-09, fg.md c1) the per-refresh shown-content step sd, the same definition in
                both arms: B = record 41 a=3 (measured, clean windows); C = 41 a=3 when logged, else judder.py's 'today'
                model on C's flight log cut to C's clean windows (its time range). B / C <= 0.9 in both C/B pairs passes,
                >= 1.0 kills. The real-frame judder sd (41 a=1) is a REPORT line only: under slots a real frame's told
                time stays on the refresh grid while it is shown on the smooth line, so B / C on it is ~1.4 x by
                construction. Guards: latency (told lead per real frame, B - C: pass p50 <= +5 and p95 <= +10 ms, kill
                p95 > +15 ms, between NOT RESOLVED + pilot check; the model expects +3.4 / +7.5 ms), sharpness (fine detail retained B / C
                over every submission of 3 OpenXR captures per start: >= 0.97 passes, < 0.93 kills; metric at A2_DETAIL_PASS),
                fall-backs (40 a=2 over 1 per 5 min in both B starts: NOT RESOLVED), repeats / late
                (count floor), render thread B - A (or B - C in C B B C) over 0.5 + 1.96 sqrt(2) sd_launch in both pairs
                (sd_launch = max(A1_SD_FLOOR, the sd measured between same-arm starts), I5). fps: report only.
                Model check (rev14, pre-registered 2026-12-10 before any a2slots flight; report only): the scout's
                free-cadence model gain printed next to B's measured real-frame gain, "MODEL DISAGREES" when they differ by
                more than 50 % of the prediction (a2_model_check).
                a2c engagement (AMENDMENT 2026-12-10, PRE-REGISTERED before any a2slots start flew; goes with the a2c
                change of the scout rule below): a scene now reaches a2slots on the free-cadence model alone (C pinned),
                and that model was never checked against a flight. So the flight must show that the lever was exercised:
                when B's measured real-frame gain over C (fps B / C - 1 over the clean windows, pairs C1/B1 and C2/B2) is
                under A2_EXERCISED_PCT (+2.5 %, half the scout's +5 % gate) in BOTH pairs (a pair without fps counts as
                under), the verdict is NOT RESOLVED "free cadence did not change the schedule" whatever the criteria say:
                no PASS and no KILL from a start pair the lever did not change (NO-GO needs evidence). Read after NO DATA
                and the foreground check, before KILL. Scope: a verdict flown on a model-GO scene holds for that scene's
                base cadence (20261210-1003: C at 2X, B mixing 1X / 2X); the 3X-base regime (C at 3X) needs its own start set.
                a2d (AMENDMENT 2026-12-11 02:00, PRE-REGISTERED before the r12 / OFXR 0219 a2slots flight; the "for future
                rounds" rule of artifacts/audit-2026-12-10/a2slots-1040/FINDINGS.md, written after the 1040 round and
                applied only to rounds read with the environment variable DCSC_A2D=1, set by fly-r12-ofxr.ps1; earlier
                read-outs are unchanged): (1) the lever counts as exercised also when B's real-frame change over C is
                <= -A2_EXERCISED_PCT (a harm is a change of the schedule) or when B's cadence mix (1X / 2X / 3X shares of
                the clean seconds) differs from its paired C by >= A2D_MIX_PTS (10 points) in any share, in at least one
                pair; (2) fall-backs (40 a=2) are counted only inside the clean windows, per 5 minutes of clean window
                time (1040's fell at warm-up and after the last window, outside every window).
                a2h (AMENDMENT 2026-12-13, PRE-REGISTERED before any start of it flew; labelled; queue Q6, OFXR 0223): the
                next a2slots A/B flies on the HEAVY scene, heavy_germany_f4.miz (fly-r12-q6heavy.ps1: block3\a2slots_v2.json
                with only the mission changed and the in-flight watchdog after each start's 4th "win" mark; same four
                starts C B B C, same OFXR / profile keys, 6 x 50 s windows, simulated head sweep, 3 captures), read with
                DCSC_A2D=1 (a2c + a2d) on that round alone. EVERY THRESHOLD IS UNCHANGED: step sd pass <= 0.9 / kill >= 1.0,
                latency pass p50 <= +5 and p95 <= +10 ms / kill p95 > +15 ms, sharpness >= 0.97 / < 0.93, fall-backs, repeats
                and render-thread guards, engagement (|B - C| real frames >= 2.5 % or a mix change >= 10 points in a pair,
                else NOT RESOLVED). Why: the 12-12 A/B (round 20261212-0519) was NOT RESOLVED because C held 45.0 fps = 90/2 on
                the low scene: no headroom. Evidence for the heavy scene, offline (all FG-on adaptive starts of rounds
                20261209..20261213, perf fps after FLY + 60 s, OFXR result=6 cadence seconds): C sits at 3X, under the 2X
                ceiling: 20261212-0241 q40 29.7 fps 3X 1.00; -0742 sgx 29.6 fps 3X 1.00; -1826 / -1941 ctxlock 30.1 / 30.0
                fps 3X 1.00; 20261211-1025 cand_K_cpilot08 29.9 fps 3X 0.95 (FG off the same mission runs 45-51 fps, a DCS
                frame of 20-22 ms, between two and three 11.1 ms periods). step0 grid g3 on those starts' WHOLE flight logs
                (not cut to windows; a report, not a gate): real frames +28.2 / +27.1 / +23.3 % central, +20.4 / +20.2 /
                +15.7 % p90. Scope (a2c): this is the 3X-base regime's own start set; the 2X-base verdict of 12-12 stands for
                its scene. Expected differences, not rule changes: the latency model figures printed (+3.4 / +7.5 ms) are the
                2X-base model's; with no heavy a2scout start the model check line reads "no a2scout start found" unless
                --scout-run is given (report only). The engage check is not repeated (0223 engage GO 12-12, round
                20261212-0254); fly-r12-q6heavy.ps1 -WithEngage flies it on the registered low scene, rule unchanged.
    a1worker    render thread ON - OFF, start means pooled over starts of one build (M12); guards: hitches (I6).
    a1live      render thread ON - OFF (ABBA, one start); guards GPU p90, hitches (>= 3 more merged events in ON and an
                exposure-weighted Poisson test at 95 %, I6), watchdog defects.
                rev15 (2026-12-10, the user's decision: block5's DLSS 5 latch rule for a1live and a1worker): a DLSS 5
                (DLSS-NR) latch line inside the blocks / windows (rb2.nr_latch_in): a device-lost code (cheeky_lines
                DEVICE_LOST) -> KILL, read before the gates and the pairs; otherwise only the blocks (a1worker: each start's
                windows) before the latch's block are judged, and fewer than the minimum (a1live 2 clean pairs; a1worker an
                ON and an OFF start) -> NOT RESOLVED naming the latch. A worker failure line keeps its own KILL.
                rev16 (2026-12-10, the user's decisions on review 14): the latch is read on rb2.block_spans (an open last
                block / window of a cut start included); a1worker: a device-lost latch is a KILL only in an ON start kept by
                the build filter (an OFF start's or another build's: a note), window 1 (warm-up) not counted as kept, and a
                start the latch left without any window is "cut by the latch", not "outside cause"; main(): the device-lost
                KILL stands through the rig's errors under rb2.nr_keep_through (latch before the error time; never over a
                VRAM gate / guard error). flown_mask: the FIRST FarDepthOverlayMask value (duplicate keys), BOM-aware.
    emptyskip2  render thread ON - OFF; no skip or covered=0: INVALID first (I1).
    trim2       the +10 s change net of the control's change over the same FLY offsets (interpolated, M7).
    exitcheck   the exit itself. exit1 (2026-12-09, CHANGED AFTER SEEING DATA, run 20261209-1307; exitrule.py has the
                evidence): FAIL needs exit evidence (crash file / dump, WER / Application Error event for DCS.exe, killed,
                exit hang incl. "rendering thread is stopping unexpectedly long time", a Cheeky second-chance line) or an
                unclosed dcs.log while the same-mission / same-regime control arms close theirs; an unclosed dcs.log alone
                is reported with its baseline and passes. (Was: any dcs.log not ending with "=== Log closed." -> FAIL.)
                rev2 (2026-12-09 evening, follows exitrule rev1; not changed after seeing a block 3 exit): an exit that
                exitrule.judge reads 'unresolved' (no evidence, but its absence is not shown: no rig "DCS closed normally"
                note, WER not readable, no run.json start time) is NOT RESOLVED "exit not proven clean (reason)", never PASS
                (was: PASS). Several exit arms: any FAIL -> FAIL; else a missing arm -> NO DATA; else any NOT RESOLVED ->
                NOT RESOLVED (was NO DATA); PASS needs every exit shown clean.
    a2scout     3 min of arm C alone before a2slots (fg.md c1 problem 4): GO (fly a2slots) when 2X and 3X each hold 15-85 % of
                the clean seconds; STOP (pinned: re-pick the scene) otherwise; run-block3.ps1 gates a2slots on this row.
                scout2 (fable 2026-12-09 night, CHANGED AFTER SEEING DATA: runs 20261209-1228 "pinned at 2X" and 20261209-1717
                "pinned at 3X", both read NOT TESTABLE). The rule above asked arm C (adaptive cadence) to alternate, but
                adaptive cadence holds every frame to a whole cadence: C sits at ONE cadence whenever DCS's own frame lies
                between two (2.3 periods a frame is held to 3), and that hold is exactly what free cadence removes (0160).
                A pinned C is the lever's regime, not its absence; only "DCS needs >= 3 periods" (or runs at 1X) has
                nothing to free. So a pinned scout is now judged by the lever's own planner on C's flight log cut to the
                clean windows (tools\\fgpace\\step0.py, grid 'g3' = 0160 as built: N <= 3, synthesis queued, GPU-queue guard;
                100.000 % agreement with the C++ planner, patch 0160), run twice: central GPU estimate and --p90
                (pessimistic). "GO (model scout, unvalidated: step0 free-cadence model, never checked against a flight)"
                when in BOTH runs the modelled real-frame gain is >= A2_SCOUT_GAIN_PCT and the second most used planned
                cadence holds >= A2_SCOUT_LO of the TIME (rev14: unit = share of the modelled display time, a planned frame
                at cadence N lasting N refresh periods, i.e. N x its frame count over the sum; was: share of the planned
                frames, which overstates the lower cadence). STOP (at a cadence cap) when either run misses that. Model not
                run (tool missing, no frames): STOP as before, the reason printed. The measured-mix GO is unchanged.
                The model GO is a post-hoc rule: the read-out header names it ("post-hoc rule: scout2"), and a2slots prints
                the model's predicted gain next to B's measured gain (pre-registered, rev14; see r_a2).
                Evidence at the change (whole logs, share of FRAMES as then computed): 1717 (ramp, C 100 % 3X at 30.0 fps,
                GPU 69-79 %, render thread 60-70 % busy): model +23.2 % / +16.0 % (p90), N 2:3 = 54:45 / 40:60. 1228 (low,
                C at 2X): +11.5 % / +7.6 %, N 1:2 = 18:79 / 12:83 -> central GO, p90 second cadence 12 % < 15 %: STOP.
                Block 2 arm C of 2026-12-08: pinned at 3X like every block 2 arm (fg.md c1 problem 4 and d5: "block 2 was
                pinned at 3X"); the model gives +28.4 % / +23.4 % on its log, a model number only (d5: never seen live).
                Its B arm also fell back on repeat bursts (40 a=2), which r_a2 counts (problem 5).
                a2c (AMENDMENT 2026-12-10, CHANGED AFTER SEEING DATA: the v1 / v2 low-flight scouts 20261210-0700 and
                20261210-1003 read STOP under rev14; written before any a2slots start flew, no recorded verdict changed).
                scout2's share clause reused A2_SCOUT_LO (0.15, the bound of the MEASURED 2X / 3X mix of arm C) as a floor
                on the MODEL's second-cadence share of the time. With N <= 3 and a whole-cadence base that share and the
                modelled real-frame gain are one quantity: base 2X, a share t of the time at 1X gives a gain of ~t; base 3X,
                a share t at 2X gives ~t / 2 (step0 outputs, g3: 1003 central t 0.151 / +15.4 %, p90 0.105 / +10.8 %; 0700
                0.110 / +11.7 %, 0.075 / +8.0 %; 1717 p90, 3X base, 0.317 / +16.4 %). So the clause asked +15 % real frames
                of a 2X-base scene and +7.5 % of a 3X-base one, and the +5 % gain clause never bound: a filter on the base
                cadence that nothing a2slots judges calls for. a2slots compares B with C on one scene (step sd, latency,
                sharpness, fps): what it needs is a B schedule that differs from C's, which the gain states directly (and
                a2slots' own engagement rule now checks in flight, above). Rule now, central AND --p90: gain >=
                A2_SCOUT_GAIN_PCT (+5 %, unchanged: set 2026-12-09 night, before 0700 / 1003 flew) and the second cadence
                >= A2_SCOUT_MIX_MIN (0.05) of the time: the share a +5 % gain implies at a 2X base, the lowest of any base,
                so for a self-consistent model it never binds before the gain clause; it only stops a gain the cadence mix
                does not explain. Not adopted: "second cadence >= 0.10 of the time" (proposed): still base-dependent (+10 %
                at 2X, +5 % at 3X) and 0.005 under 1003's p90 share 0.105, a bar placed by the data. Under this rule 1228
                (+11.5 / +7.6), 0700 and 1003 would read GO and 1717 stays GO; their recorded verdicts stand (re-reads go to
                new files, e.g. runs\\20261210-1003\\a2c\\). The measured-mix GO, the GO wording (run-block3.ps1's gate
                matches '**GO') and "post-hoc rule: scout2" in the header are unchanged; the GO notes name a2c.
    fardepth    counters (rb.r_fardepth), then complete OpenXR captures, then the HUD inside a focus view in >= HUD_FOCUS_MIN
                of the captures (Quad Views' overlay coverage line, fg.md c3), else NO DATA (HUD not in focus): PILOT CHECK.
                fdpair (post-hoc, see fd_pair): only in readout_refly.py (its --fdref; this reader has no such option): a
                mask-off fardepth start of the same plan may only VETO (NO-GO) or add notes; it never turns the PILOT CHECK
                into a GO (rev14).
  dirty windows: user activity (steps.log, 30 s lead before the mark, I2), other processes over the arm's baseline + 5
    points (M2), governor; arms flown with run.json keepDcsFront: DCS not in front > 10 % of a window's samples. Older
    arms: arms whose foreground differs (top process, or DCS-in-front share > 20 points apart) are not compared.
  A1 starts are left out only for an outside cause (foreground, every window dirty), never for their FG cadence: each
    start's cadence and the ON - OFF cadence shift are an outcome line.
  an aborted arm (run.json error): NO DATA (aborted), except exitcheck (I3).
Exit 0 when the summary was written.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): a guard of a2slots not measured is open
(it was left out of the PASS); exits with one planned arm of several flown: NO DATA; trim2 needs a perf line at the trim;
a1live needs focus evaluations off the render thread in every ON block.
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import cheeky_lines as cl  # noqa: E402     rev13: the shared worker-failure / DLSS 5 latch patterns

A2_COUNT_FLOOR = 20       # repeats / late events per start (A and B) before a ratio may pass or kill
A2_RT_KILL = 0.5          # B render thread more than +0.5 ms over A in both pairs: kill
A2_LAT_P50, A2_LAT_P95, A2_LAT_KILL = 5.0, 10.0, 15.0   # ms, told lead B - C (fg.md c1 problem 3): pass p50 / p95 under, kill p95 over
A2_LAT_MODEL = (3.4, 7.5)  # ms, judder.py: free cadence + slots add this much told lead (p50 / p95)
A2_LAT_MIN = 50           # told-lead frames per start before the latency guard is read
A2_PIN_SHARE = 0.98       # one cadence in >= 98 % of the seconds of every start: the scene sits at a cap
A1_SD_FLOOR = 1.0         # ms: launch-to-launch sd floor for FG / pilot-mission starts (block 2: a1_on1 vs a1_on2 2.4 ms apart)
A1_SD_MIN_STARTS = 5      # below this many starts per arm the floor applies
A1_TARGET = 0.5           # ms: the gain the starts-needed estimate is for (PLAN's A1 pass)
A1_WATCHDOG_MS = 100.0    # "the render thread's wait ended after N ms (worker idle)" with N >= this: a defect
TRIM_AT_MIN = 150         # s after FLY: the trim must fire where the controls are flat
TRIM_PASS, TRIM_KILL = -100.0, -50.0
EXIT_GRACE_S = 180        # crash files up to 3 min after the arm's end
DCS_LOGS = os.path.join(os.path.expanduser('~'), 'Saved Games', 'DCS', 'Logs')
SETTLE = rb2.SETTLE
T975 = rb2.T975


def t975(df):
    return rb2.t975(df)     # review rev1 #18: exact to 30 df (was 1.96 from 11 df)


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


def fly_times(arm):
    return rb.leg_starts(arm)


# ---------------------------------------------------------------------------------------------------- vbpin, emptyskip2
NI_MARGIN = 0.15  # ms (method audit 2026-12-09: was 0.3; levers are worth 0.1-0.37 ms, a 0.3 margin passes a +0.2 ms lever 39 % of the time). Live-ready review I6: the non-inferiority margin of the exact levers vbpin / a1live, stated before the flight
T95 = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812, 11: 1.796, 12: 1.782, 13: 1.771,
       14: 1.761, 15: 1.753, 16: 1.746, 17: 1.740, 18: 1.734, 19: 1.729, 20: 1.725, 22: 1.717, 24: 1.711, 30: 1.697}


def t95(df):
    if df < 1:
        return float('inf')
    return T95.get(df) or T95[max(k for k in T95 if k <= df)]


def r_vbpin(c, it):
    return rb2.r_vbpin(c, it, exact=True, ni_margin=NI_MARGIN)


def r_es2(c, it):
    st, notes, arms = rb2.r_es2(c, it, exact=True)
    if not arms:
        return st, notes, arms
    wl = [m for m in (rb2.WATCH_RX.search(l) for l in rb.lines(rb.qvlog(arms[0]))) if m]
    if wl and wl[-1].group(2) == '0':     # rb2.r_es2 already gave INVALID before any KILL (audit I1)
        notes.append('covered=0 is block 2\'s fault: the watch fix is not in this build')
    if not wl:
        notes.append('no "empty skip2 watch:" line: the watch fix cannot be confirmed')
    return st, notes, arms


# ---------------------------------------------------------------------------------------------------- A2 (A B B A)
def a2_start(arm, word):
    """rb2.a2_arm plus render thread, repeats per window and the cadence shares of one A2 start."""
    x = rb2.a2_arm(arm, word)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    recs = rb2.records(arm)
    wins = [(s, e) for _, w, s, e, _ in rb.block_windows(rb.marks(arm), rf'^win \d+ a2 (?P<w>{word})$', SETTLE)]
    clean = [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]
    rt_w = rt_f = 0.0
    for s, e in clean:
        r, f = rb2.rt_in(tl, s, e)
        if r is not None:
            rt_w += r * f; rt_f += f
    x['rt'] = rt_w / rt_f if rt_f else None
    per = []
    for k, (s, e) in enumerate(wins, 1):
        rep = sum(rb2.u16(a, 3) for t, op, r, a, b, c_ in recs if op == 'submission_timing' and r == 1 and s <= t <= e)
        per.append(f'w{k} {s:%H:%M} {rep}{"" if (s, e) in clean else " (dirty)"}')
    x['per_window'] = per
    cs = [(t, f) for t, f in rb.cadence_seconds(arm) if any(s <= t <= e for s, e in clean)]
    tot = [sum(f[i] for _, f in cs) for i in range(3)]
    n = sum(tot)
    x['share'] = [v / n for v in tot] if n else None
    x['start'] = wins[0][0] if wins else None
    x['a3'] = x['sd3'] is not None
    x['clean_w'] = clean
    x['arm'] = arm
    x['lead'] = told_lead(arm, clean)
    x['slot_l'] = [signed32(c_ & 0xFFFFFFFF) / 1000.0 for t, op, r, a, b, c_ in recs
                   if op == 'adaptive_switch' and r == 42 and a == 1 and any(s <= t <= e for s, e in clean)]
    x['span_min'] = ((wins[-1][1] - wins[0][0]).total_seconds() / 60.0) if wins else 0.0
    x['fell_clean'] = sum(1 for t, op, r, a, b, c_ in recs if op == 'adaptive_switch' and r == 40 and a == 2 and any(s <= t <= e for s, e in clean))
    x['clean_min'] = sum((e - s).total_seconds() for s, e in clean) / 60.0
    x['detail'], x['ncap'], x['nframes'] = start_detail(arm, word)
    return x


# ---------------------------------------------------------------------------------------------------- A2 sharpness
# fg.md c1 problem 2 (written before the flight, fable strategy audit 2026-12-09): slots replace most real frames by generated
# ones, which hold 70-75 % of a real frame's fine detail (fg-lowlight). Metric: FINE DETAIL = the mean absolute luma step to
# the right and to the lower neighbour pixel (BT.709 luma, 0-255), on a grid of every DETAIL_STEP-th pixel (DETAIL_STEP =
# min side // DETAIL_GRID, at least 1), view 0 (left eye), averaged over EVERY submission of the start's A2_CAP_MIN OpenXR
# captures (consecutive submissions, real and generated, as the eye gets them; held pose, same FLY offsets in every start).
# Detail retained = B / C per adjacent pair: >= A2_DETAIL_PASS passes, < A2_DETAIL_KILL kills, between open; C1 / C2 (and
# B1 / B2) is printed as the instrument's own spread. Fewer than A2_CAP_MIN complete captures in a start: not measured, no PASS.
A2_DETAIL_PASS, A2_DETAIL_KILL = 0.97, 0.93
A2_CAP_MIN = 3
DETAIL_GRID = 256
A2D = os.environ.get('DCSC_A2D') == '1'   # a2d amendment (2026-12-11, pre-registered; see the docstring)
A2D_MIX_PTS = 0.10
A2_FELL_PER_5MIN = 1.0    # fg.md c1 problem 5: free cadence fall-backs (40 a=2) per 5 minutes above this in BOTH B starts: NOT RESOLVED
A2_SCOUT_LO, A2_SCOUT_HI = 0.15, 0.85    # fg.md c1 problem 4: the scout's 2X and 3X shares of the clean seconds must each lie in this range
A2_SCOUT_GAIN_PCT = 5.0   # scout2: modelled real-frame gain of free cadence (step0 grid 'g3') on C's clean windows, central AND --p90
A2_SCOUT_GRID = 'g3'      # step0.py: free cadence as built (N <= 3, synthesis queued, GPU-queue guard)
A2_SCOUT_MIX_MIN = 0.05   # a2c (2026-12-10): the model's second cadence, share of the TIME, central AND --p90 (was A2_SCOUT_LO 0.15)
A2_EXERCISED_PCT = 2.5    # a2c (2026-12-10, pre-registered): B's measured real-frame gain over C under this in BOTH pairs: NOT RESOLVED


def fine_detail(img):
    w, h, get = img
    step = max(1, min(w, h) // DETAIL_GRID)
    tot = n = 0
    for y in range(0, h - 1, step):
        for x in range(0, w - 1, step):
            v = get(x, y)
            tot += abs(get(x + 1, y) - v) + abs(get(x, y + 1) - v); n += 1
    return tot / n if n else None


def start_detail(arm, word):
    """(fine detail over every submission of the start's complete a2 captures, captures used, submissions)."""
    import readout_block4 as r4
    vals, ncap = [], 0
    for d in sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_a2_{word}_*'))):
        fr = r4.capture_frames(d, 0)
        if not fr:
            continue
        ncap += 1
        vals += [v for v in (fine_detail(im) for im in fr) if v is not None]
    return (statistics.fmean(vals) if vals else None), ncap, len(vals)


def scout_windows(arm):
    """(windows, clean windows) of a scout start ("win k a2 scout", SETTLE dropped, rb2.dirty)."""
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    wins = [(s, e) for _, w, s, e, _ in rb.block_windows(rb.marks(arm), r'^win \d+ a2 (?P<w>scout)$', SETTLE)]
    return wins, [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]


def r_a2scout(c, it):
    """The 3-minute scout (arm C alone, fg.md c1 problem 4): GO (fly a2slots) when 2X and 3X each hold A2_SCOUT_LO..HI of the
    clean seconds; STOP when the scene sits at a cadence (re-pick it before the 41 minutes); NO DATA without cadence seconds."""
    arms = c.newest(it['name'], 'a2_scout')
    if not arms:
        return 'NO DATA', ['no a2_scout arm'], []
    arm = arms[0]
    wins, clean = scout_windows(arm)
    cs = [f for t, f in rb.cadence_seconds(arm) if any(s <= t <= e for s, e in clean)]
    notes = [f'{len(clean)}/{len(wins)} clean windows, {len(cs)} cadence seconds (OFXR adaptive_throughput result=6)']
    if not cs:
        return 'NO DATA', notes + ['no cadence second in the clean windows: the scene mix cannot be read'], arms
    tot = [sum(f[i] for f in cs) for i in range(3)]
    n = sum(tot) or 1
    sh = [v / n for v in tot]
    notes.append(f'cadence shares of the clean seconds: 1X {sh[0]:.2f}, 2X {sh[1]:.2f}, 3X {sh[2]:.2f} (both 2X and 3X must lie in {A2_SCOUT_LO:.2f}-{A2_SCOUT_HI:.2f})')
    if A2_SCOUT_LO <= sh[1] <= A2_SCOUT_HI and A2_SCOUT_LO <= sh[2] <= A2_SCOUT_HI:
        return 'GO (fly a2slots)', notes + ['the scene moves between 2X and 3X: the free cadence can show'], arms
    at = '3X' if sh[2] > A2_SCOUT_HI else '2X' if sh[1] > A2_SCOUT_HI else 'neither 2X nor 3X'
    # scout2 (CHANGED AFTER SEEING DATA 20261209-1228 / -1717, see the docstring): a pinned C is judged by the lever's planner
    ok, mnotes, _g = a2_scout_model(c, it, arm, clean)
    notes += mnotes
    if ok:
        c.posthoc = 'scout2'        # rev14: the header names the post-hoc rule that decided (readout_refly / main)
        return A2_SCOUT_MODEL_GO, notes + [f'arm C sits at {at} (adaptive cadence holds every frame to a whole cadence); the free schedule '
                                           'mixes two cadences on this scene in the model, central and pessimistic: the free cadence can show '
                                           '(post-hoc rule scout2: a model prediction, never checked against a flight; a2slots prints it next to '
                                           'B\'s measured gain)',
                                           f'scout2 as amended a2c (2026-12-10): gain >= {A2_SCOUT_GAIN_PCT:+.1f} % and second cadence >= '
                                           f'{A2_SCOUT_MIX_MIN:.2f} of the time, central and p90 (was >= {A2_SCOUT_LO:.2f} of the time); a2slots '
                                           f'needs B to gain >= {A2_EXERCISED_PCT:+.1f} % real frames in a pair, else NOT RESOLVED'], arms
    return f'STOP (pinned at {at}: re-pick the scene)', notes + ['run-block3.ps1 drops a2slots from this run'], arms


A2_SCOUT_MODEL_GO = 'GO (model scout, unvalidated: step0 free-cadence model, never checked against a flight)'


def time_shares(hist):
    """rev14: {N: share of the modelled display TIME} of a planned-cadence histogram {N: frames}: a frame planned at cadence N
    is shown for N refresh periods, so its time weight is N x its count (was: the share of frames)."""
    tot = sum(k * v for k, v in hist.items())
    return {k: (k * v / tot if tot else 0.0) for k, v in hist.items()}


def a2_scout_model(c, it, arm, clean, tags=(('central', []), ('p90', ['--p90']))):
    """scout2: (GO?, notes, {tag: gain_pct}). step0.py's grid A2_SCOUT_GRID on the arm's OFXR flight log cut to the clean
    windows, central and --p90. GO needs, in both, gain_pct >= A2_SCOUT_GAIN_PCT and the second most used planned cadence
    >= A2_SCOUT_MIX_MIN of the TIME (time_shares, rev14; a2c 2026-12-10: was A2_SCOUT_LO)."""
    cut = trim_log(arm, clean, os.path.join(c.out, f'{it["name"]}-scout-clean.log')) if clean else None
    if not cut:
        return False, ['free-cadence model not run: no OFXR flight log lines in the clean windows'], {}
    notes, good, gains = [], True, {}
    for tag, extra in tags:
        jout = os.path.join(c.out, f'{it["name"]}-step0-{tag}.json')
        if os.path.exists(jout):
            os.remove(jout)
        code, _ = c.run(it['name'], 'step0', [jout, f'scout={cut}'] + extra, f'-{tag}')
        if code is None:
            return False, notes + ['free-cadence model not run: tools/fgpace/step0.py not found (--step0, --judder folder, --repo)'], gains
        try:
            g = json.load(open(jout, encoding='utf-8'))['logs'][0]['grid'][A2_SCOUT_GRID]
            gain, hist = float(g['gain_pct']), {int(k): int(v) for k, v in g['n_hist'].items()}
            n = sum(hist.values())
            if n <= 0:
                raise ValueError('no planned frame')
        except Exception as e:
            return False, notes + [f'free-cadence model not run ({tag}): step0.py exit {code}, no grid {A2_SCOUT_GRID} ({type(e).__name__}: {e})'], gains
        gains[tag] = gain
        ts = time_shares(hist)
        top = sorted(ts.items(), key=lambda kv: -kv[1])
        second = top[1][1] if len(top) > 1 else 0.0
        okk = gain >= A2_SCOUT_GAIN_PCT and second >= A2_SCOUT_MIX_MIN
        good = good and okk
        notes.append(f'free-cadence model ({tag} GPU, step0 grid {A2_SCOUT_GRID}, {n} frames of the clean windows): real frames {gain:+.1f} % '
                     f'(need >= {A2_SCOUT_GAIN_PCT:+.1f} %), planned cadence share of TIME (N x frames) ' + ', '.join(f'{k}X {v:.2f}' for k, v in sorted(ts.items()))
                     + ' [of frames: ' + ', '.join(f'{k}X {v / n:.2f}' for k, v in sorted(hist.items())) + ']'
                     + f' (second cadence {second:.2f} of the time, need >= {A2_SCOUT_MIX_MIN:.2f}) -> {"ok" if okk else "at a cap"}')
    return good, notes, gains


# rev14 (PRE-REGISTERED 2026-12-10, before any a2slots start flew): the scout's model against the flight. When a2slots is read,
# the free-cadence model's predicted real-frame gain for the SCOUT's scene (step0 grid A2_SCOUT_GRID on the scout start's clean
# windows, central GPU; the --p90 run printed as the pessimistic end) is printed next to B's measured real-frame gain (fps B / C - 1
# of each adjacent pair C1/B1, C2/B2, clean windows, and their mean). |measured - predicted| > A2_MODEL_DISAGREE x |predicted|
# (50 % relative) is flagged "MODEL DISAGREES". A REPORT line only: it changes no a2slots verdict; it is the check of scout2's
# model, which nothing else checks. The scout start: this run's a2scout arm, else the newest a2scout_a2_scout_* arm of
# --scout-run (readout_refly: run-refly.ps1 passes the round of refly\last-a2scout.json; rev15: run-block3.ps1 passes the scout's
# own round through run-block1.ps1 / readout-block1.ps1 -ScoutRun). A --substitute dry run never takes the substitute arm for the
# scout (rev15). No scout start or no model: said.
A2_MODEL_DISAGREE = 0.5


def scout_arm(c):
    # rev15: with --substitute every c.newest returns the substitute arm (a dry run): never take it for the scout start
    if not (getattr(getattr(c, 'a', None), 'substitute', '') or ''):
        arms = c.newest('a2scout', 'a2_scout')
        if arms:
            return arms[0]
    sr = getattr(getattr(c, 'a', None), 'scout_run', '') or ''
    if not sr:
        return None
    rig = os.path.join(sr, 'rig') if os.path.isdir(os.path.join(sr, 'rig')) else sr
    rx = re.compile(r'^a2scout_a2_scout_\d{4}-\d{4}_(on|off)$')
    found = sorted((os.path.join(rig, d) for d in (os.listdir(rig) if os.path.isdir(rig) else []) if rx.match(d)), reverse=True)
    return found[0] if found else None


def a2_model_check(c, got):
    """rev14 pre-registered report: [notes] of the scout model's predicted gain against B's measured gain."""
    pairs = [(lab, got[cn]['fps'], got[bn]['fps']) for lab, cn, bn in A2_PAIRS_C if got.get(cn) and got.get(bn)]
    meas = [(lab, 100.0 * (b / a - 1.0)) for lab, a, b in pairs if a and b]
    mtxt = ', '.join(f'{lab} {v:+.1f} %' for lab, v in meas) or 'not measured (no fps in a pair)'
    mm = statistics.fmean(v for _, v in meas) if meas else None
    head = 'model check (pre-registered rev14, report only): '
    arm = scout_arm(c)
    if not arm:
        return [head + f'no a2scout start found (this run, --scout-run): no model prediction; B measured real-frame gain {mtxt}']
    _w, clean = scout_windows(arm)
    _ok, mn, gains = a2_scout_model(c, {'name': 'a2slots-scoutmodel'}, arm, clean)
    if 'central' not in gains:
        return [head + f'the model did not run on the scout start {os.path.basename(arm)} ({"; ".join(mn)[-200:]}); B measured real-frame gain {mtxt}']
    pred = gains['central']
    txt = (f'{head}free-cadence model on the scout {os.path.basename(arm)} predicts real frames {pred:+.1f} % (central'
           + (f'; p90 {gains["p90"]:+.1f} %' if 'p90' in gains else '') + f'); B measured {mtxt}'
           + (f', mean {mm:+.1f} %' if mm is not None else ''))
    if mm is None:
        return [txt + ': no comparison']
    off = abs(mm - pred)
    lim = A2_MODEL_DISAGREE * abs(pred)
    return [txt + (f': MODEL DISAGREES (|{mm:+.1f} - {pred:+.1f}| = {off:.1f} points > {A2_MODEL_DISAGREE:.0%} of the prediction, {lim:.1f})'
                   if off > lim else f': agrees within {A2_MODEL_DISAGREE:.0%} relative (|diff| {off:.1f} <= {lim:.1f} points)')]


LEAD_RX = re.compile(r'ms=([\d.]+) tid=\d+ phase=(\w) op=(internal_wait_frame|app_wait_frame) result=-?\d+ dur_us=-?\d+ a=(\d+)')


def signed32(v):
    return v - (1 << 32) if v >= (1 << 31) else v


def told_lead(arm, wins):
    """Told lead per real frame (ms) inside the windows: the display time OFXR tells DCS at its xrWaitFrame return
    (app_wait_frame E a) over the runtime's own predicted display time (the latest internal_wait_frame E a), less the log
    time between the two returns (fg-ideas-2026-12-03 fgcost.py told_lead: 67-72 ms at 2X, 89-104 ms at 3X). The same
    instrument in both arms; free cadence + slots move it by +3.4 / +7.5 ms p50 / p95 (judder.py model, fg.md c1)."""
    out = []
    for path, t0 in rb.flight_logs(arm):
        if not t0:
            continue
        last = None
        for l in rb.lines(path):
            if 'wait_frame' not in l:
                continue
            m = LEAD_RX.search(l)
            if not m or m.group(2) != 'E' or int(m.group(4)) <= 0:
                continue
            ms, a = float(m.group(1)), int(m.group(4))
            if m.group(3) == 'internal_wait_frame':
                last = (ms, a)
            elif last:
                t = t0 + dt.timedelta(milliseconds=ms)
                if any(s <= t <= e for s, e in wins):
                    out.append((a - last[1]) / 1e6 - (ms - last[0]))
    return out


def pctl(v, q):
    s = sorted(v)
    return s[min(len(s) - 1, max(0, int(round(q * (len(s) - 1)))))] if s else None


def trim_log(arm, wins, out_path):
    """A copy of the arm's OFXR flight log with only the lines inside the windows (judder.py has no time range: this is
    its time range). Returns the path, or None without a log."""
    path = rb.flightlog(arm)
    t0 = rb.flight_t0(path)
    if not path or not t0:
        return None
    rng = [((s - t0).total_seconds() * 1000.0, (e - t0).total_seconds() * 1000.0) for s, e in wins]
    n = 0
    with open(out_path, 'w', encoding='utf-8') as fh:
        for l in rb.lines(path):
            m = re.match(r'seq=\d+ ms=([\d.]+)', l)
            if m and any(a <= float(m.group(1)) <= b for a, b in rng):
                fh.write(l + '\n'); n += 1
    return out_path if n else None


A2_STARTS = (('a2_a1', 'a'), ('a2_b1', 'b'), ('a2_c1', 'c'), ('a2_c2', 'c'), ('a2_b2', 'b'), ('a2_a2', 'a'))
A2_PAIRS_A = (('A1/B1', 'a2_a1', 'a2_b1'), ('B2/A2', 'a2_a2', 'a2_b2'))     # B vs A, matched in clock time (guards)
A2_PAIRS_C = (('C1/B1', 'a2_c1', 'a2_b1'), ('C2/B2', 'a2_c2', 'a2_b2'))     # B vs C, adjacent starts (primary: step sd)


def a2_launch_sd(got):
    """(sd used, sd measured, df) of the launch-to-launch render-thread noise of A2: the sd between the two starts of each
    arm (A1/A2, B1/B2, C1/C2), pooled (df = number of arms with both starts), floored at A1_SD_FLOOR (audit I5)."""
    ss = df = 0
    for a, b in (('a2_a1', 'a2_a2'), ('a2_b1', 'a2_b2'), ('a2_c1', 'a2_c2')):
        x, y = (got.get(a) or {}).get('rt'), (got.get(b) or {}).get('rt')
        if x is not None and y is not None:
            ss += (x - y) ** 2 / 2.0; df += 1
    sm = math.sqrt(ss / df) if df else None
    return max(sm or 0.0, A1_SD_FLOOR), sm, df


def pair_crit(A, B, sd_launch=A1_SD_FLOOR):
    """Per matched pair: {criterion: (verdict, text)}. fps: 'report' (window-level noise only; no launch term exists for
    fps, audit I5). repeats / late: count-floor rule. render thread: a guard, kill only when B - A exceeds
    A2_RT_KILL + 1.96 sqrt(2) sd_launch (audit I5)."""
    out = {}
    if A['fps'] and B['fps']:
        d = 100.0 * (B['fps'] / A['fps'] - 1.0)
        se = math.sqrt(sum((statistics.stdev(x['fps_w']) / x['fps']) ** 2 / len(x['fps_w']) for x in (A, B) if len(x['fps_w']) > 1)) * 100.0
        out['fps'] = ('report', f'fps B vs A {d:+.2f} % (+-{1.96 * se:.2f} within the starts; launch noise not included)')
    if A['nsub'] and B['nsub'] and A['minutes'] and B['minutes']:
        rr = (B['rep'] / B['minutes']) / (A['rep'] / A['minutes']) if A['rep'] else None
        lr = (B['late'] / B['minutes']) / (A['late'] / A['minutes']) if A['late'] else None
        txt = f'repeats A {A["rep"]} / B {B["rep"]}, late A {A["late"]} / B {B["late"]}'
        if B['rep'] < A2_COUNT_FLOOR and B['late'] < A2_COUNT_FLOOR:
            v = 'pass'; txt += f' (B below the count floor {A2_COUNT_FLOOR}: no ratio, nothing to worsen)'
        elif A['rep'] < A2_COUNT_FLOOR or A['late'] < A2_COUNT_FLOOR or rr is None or lr is None:
            v = 'kill' if (rr is not None and A['rep'] >= A2_COUNT_FLOOR and rr > rb2.A2_REP_KILL) else 'open'
            txt += f' (A below the count floor {A2_COUNT_FLOOR}: ratio not used)' if v == 'open' else f', repeats B/A {rr:.2f} x'
        else:
            v = 'kill' if rr > rb2.A2_REP_KILL else 'pass' if lr <= rb2.A2_LATE_PASS and rr <= rb2.A2_LATE_PASS else 'open'
            txt += f', per min B/A: repeats {rr:.2f} x, late {lr:.2f} x'
        out['repeats'] = (v, txt)
    if A['rt'] is not None and B['rt'] is not None:
        d = B['rt'] - A['rt']
        lim = A2_RT_KILL + 1.96 * math.sqrt(2.0) * sd_launch
        out['render thread'] = ('kill' if d > lim else 'pass', f'render thread B - A {d:+.3f} ms (kill > {lim:.2f} ms)')
    return out


def agree(v1, v2):
    if v1 == v2:
        return v1
    if {v1, v2} == {'pass', 'kill'}:
        return 'disagree'
    return 'open'


def a2_exercised(got):
    """a2c (pre-registered 2026-12-10): (exercised?, note). B's measured real-frame gain over C (fps B / C - 1, clean windows)
    in the adjacent pairs; exercised when it reaches A2_EXERCISED_PCT in at least one pair (a pair without fps: not shown)."""
    g = []
    for lab, cn, bn in A2_PAIRS_C:
        fc, fb = (got.get(cn) or {}).get('fps'), (got.get(bn) or {}).get('fps')
        g.append((lab, 100.0 * (fb / fc - 1.0) if fc and fb else None))
    ok = any(v is not None and v >= A2_EXERCISED_PCT for _, v in g)
    if A2D:
        mix = []
        for lab, cn, bn in A2_PAIRS_C:
            sc, sb = (got.get(cn) or {}).get('share'), (got.get(bn) or {}).get('share')
            mix.append((lab, max(abs(sb[i] - sc[i]) for i in range(3)) if sc and sb else None))
        ok2 = ok or any(v is not None and v <= -A2_EXERCISED_PCT for _, v in g) or any(m is not None and m >= A2D_MIX_PTS for _, m in mix)
        return ok2, ('engagement (a2d, pre-registered 2026-12-11): B real frames over C ' + ', '.join(f'{lab} ' + (f'{v:+.1f} %' if v is not None else 'not measured') for lab, v in g)
                     + ' (need |change| >= ' + f'{A2_EXERCISED_PCT:.1f} %), cadence mix difference ' + ', '.join(f'{lab} ' + (f'{100 * m:.0f} pts' if m is not None else 'n/a') for lab, m in mix)
                     + f' (or >= {100 * A2D_MIX_PTS:.0f} pts) -> ' + ('exercised' if ok2 else 'NOT exercised'))
    return ok, ('engagement (a2c, pre-registered): B real frames over C ' + ', '.join(f'{lab} ' + (f'{v:+.1f} %' if v is not None else 'not measured') for lab, v in g)
                + f' (need >= {A2_EXERCISED_PCT:+.1f} % in at least one pair) -> ' + ('exercised' if ok else 'NOT exercised'))


def r_a2(c, it):
    """Four starts C1 B1 B2 C2 (arm A dropped, method audit 2026-12-09), or six A1 B1 C1 C2 B2 A2 (free_cadence/slots 10 11
    00 00 11 10). Primary: the per-refresh step sd (41 a=3 in B; 41 a=3 or judder.py's model of the clean windows in C) of
    B against C in the adjacent pairs C1/B1 and C2/B2. Guards: latency (told lead, B against C), repeats / late and render
    thread (B against A, or against C in four starts). A criterion passes or kills only when both of its pairs say so."""
    want = {'a': {40: True, 42: False}, 'b': {40: True, 42: True}, 'c': {40: False, 42: False}}
    got, used, notes = {}, [], []
    # method audit 2026-12-09: arm A is dropped (the pilot chose "only the best implementation"): C B B C = four starts
    # a2_c1 a2_b1 a2_b2 a2_c2. With no A start flown, C (today's behaviour) is the guard reference too.
    four = not c.newest(it['name'], 'a2_a1') and not c.newest(it['name'], 'a2_a2')
    starts = tuple(x for x in A2_STARTS if x[1] != 'a') if four else A2_STARTS
    pairs_a = tuple((lab, cn, bn) for lab, cn, bn in A2_PAIRS_C) if four else A2_PAIRS_A
    if four:
        notes.append('four starts C B B C (arm A dropped, method audit 2026-12-09): the guards (repeats, render thread) compare B against C')
    for n, w in starts:
        arms = c.newest(it['name'], n)
        if arms:
            used += arms; got[n] = a2_start(arms[0], w)
    miss = [n for n, _ in starts if n not in got]
    if miss:
        return 'NO DATA', [f'start(s) not flown: {", ".join(miss)}'], used
    for n, w in starts:
        x = got[n]
        bad = [f'{k}={"present" if x["conf"][k] else "absent"}' for k, v in want[w].items() if x['conf'][k] != v]
        if not x['conf'][41]:
            bad.append('41 a=0 absent (frame_contract)')
        if bad:
            return 'NO DATA', [f'{n}: OFXR configured records do not match the start\'s keys (record {", ".join(bad)}): keys not confirmed'], used
    for n, w in starts:
        x = got[n]
        sh = x['share']
        t0 = f'{x["start"]:%H:%M}' if x['start'] else '?'
        notes.append(f'{n} ({t0}): {x["clean"]}/{x["windows"]} clean windows, fps {f3(x["fps"], 2, False)}, '
                     f'RT {f3(x["rt"], 3, False)} ms, repeats {x["rep"]}, late {x["late"]}, cadence 1X/2X/3X '
                     + ('/'.join(f'{v:.2f}' for v in sh) if sh else '-') + f', judder sd (41 a=1) {f3(x["sd1"], 2, False)} ms'
                     + (f', step sd (41 a=3) {f3(x["sd3"], 2, False)} ms' if w == 'b' else '')
                     + (f', free cadence fell back {x["fell"]} time(s)' if w != 'c' else '')
                     + f'; {rb.fg_text(x["fg"])}' + (f'; dropped: {"; ".join(x["dropped"][:3])}' if x['dropped'] else ''))
        notes.append(f'{n} repeats per window (clock time): ' + ', '.join(x['per_window']))
    sdl, sdm, df = a2_launch_sd(got)
    notes.append(f'launch noise for the render-thread guard: measured sd between same-arm starts {f3(sdm, 3, False)} ms (df {df}), used {sdl:.3f} ms '
                 f'(floor {A1_SD_FLOOR} ms)')
    try:                                # rev15: a report line must never break the a2slots verdict
        notes += a2_model_check(c, got)     # rev14, pre-registered: the scout model's gain against B's measured gain (report)
    except Exception as e:
        notes.append(f'model check (pre-registered rev14, report only): not run, it failed ({type(e).__name__}: {e}); the verdict does not use it')
    conf = [f'{lab}: {w}' for lab, a, b in pairs_a + A2_PAIRS_C for w in [rb.fg_confound(got[a]['fg'], got[b]['fg'])] if w]
    pc = [(lab, pair_crit(got[a], got[b], sdl)) for lab, a, b in pairs_a]
    crit = {}
    for k in ('fps', 'repeats', 'render thread'):
        vs = [p.get(k) for _, p in pc]
        if all(vs):
            if k != 'fps':
                crit[k] = agree(vs[0][0], vs[1][0])
            notes.append(f'{k} (B vs A): ' + '; '.join(f'{lab} {p[k][1]} -> {p[k][0]}' for lab, p in pc) + (f' => {crit[k].upper()}' if k in crit else ' (report)'))
        else:
            notes.append(f'{k} (B vs A): not measured in both pairs')
            if k != 'fps':
                crit[k] = 'open'
    nod = []
    if not all(got[n]['a3'] for n in ('a2_b1', 'a2_b2')):
        nod.append('no record 41 a=3 in ' + ', '.join(n for n in ('a2_b1', 'a2_b2') if not got[n]['a3']) + ' (frame_contract + slots): B\'s per-refresh step is not measured')
    # report only (fg.md c1): 41 a=1 is the told-versus-content step of REAL frames. Under slots a real frame is released early
    # and shown within 1 ms of the smooth line; its told time stays on the grid: B / C on it is ~1.4 x by construction.
    if all(got[n]['sd1'] is not None for n in ('a2_b1', 'a2_b2', 'a2_c1', 'a2_c2')):
        notes.append('report (not judged: slots decouple a real frame from its told time, fg.md c1): real-frame judder sd (41 a=1) '
                     + '; '.join(f'{lab} B {got[bn]["sd1"]:.2f} vs C {got[cn]["sd1"]:.2f} ms = {got[bn]["sd1"] / got[cn]["sd1"]:.2f} x' for lab, cn, bn in A2_PAIRS_C))
    # primary (fg.md c1): the per-refresh shown-content step sd, the same definition in both arms. B: record 41 a=3 (measured).
    # C: record 41 a=3 when OFXR logs it under adaptive cadence; otherwise judder.py's 'today' model on C's own flight log cut to
    # C's clean windows (its time range).
    cstep = {}
    for cn in ('a2_c1', 'a2_c2'):
        x = got[cn]
        if x['sd3'] is not None:
            cstep[cn] = (x['sd3'], 'measured 41 a=3')
            continue
        cut = trim_log(x['arm'], x['clean_w'], os.path.join(c.out, f'a2slots-{cn}-clean.log')) if x['clean_w'] else None
        if not cut:
            continue
        jout = os.path.join(c.out, f'a2slots-judder-{cn}.json')
        code, out = c.run(it['name'], 'judder', [jout, f'{cn}={cut}', '--variants=today'], '-c')
        try:
            v = json.load(open(jout, encoding='utf-8'))['table']['today']['step_sd'] if code is not None else None
        except Exception:
            v = None
        if v:
            cstep[cn] = (float(v), "judder.py 'today' model on C's clean windows (C logs no 41 a=3)")
    primary = None
    miss_c = [n for n in ('a2_c1', 'a2_c2') if n not in cstep]
    if miss_c:
        nod.append(f'no per-refresh step for {", ".join(miss_c)}: no record 41 a=3 and no judder.py model of its clean windows')
    elif all(got[n]['a3'] for n in ('a2_b1', 'a2_b2')):
        vs = []
        for lab, cn, bn in A2_PAIRS_C:
            cv, src = cstep[cn]
            r = got[bn]['sd3'] / cv
            vs.append('kill' if r >= 1.0 else 'pass' if r <= rb2.A2_SD_PASS else 'open')
            notes.append(f'per-refresh step sd (primary, clean windows) {lab}: B {got[bn]["sd3"]:.2f} ms (measured 41 a=3) vs C {cv:.2f} ms ({src}) '
                         f'= {r:.2f} x (pass <= {rb2.A2_SD_PASS}, kill >= 1.0) -> {vs[-1]}')
        primary = agree(*vs)
        crit['step sd'] = primary
        notes.append(f'per-refresh step sd => {primary.upper()}')
    # latency guard (fg.md c1 problem 3, X3): told lead per real frame, B against C in each pair. The model expects
    # +A2_LAT_MODEL (p50 / p95). Pass: p50 <= C + A2_LAT_P50, p95 <= C + A2_LAT_P95; kill: p95 > C + A2_LAT_KILL; else open.
    notes.append(f'latency (told lead per real frame, clean windows; model expects B - C +{A2_LAT_MODEL[0]} / +{A2_LAT_MODEL[1]} ms p50 / p95; '
                 f'limits: pass p50 <= C + {A2_LAT_P50:g} and p95 <= C + {A2_LAT_P95:g} ms, kill p95 > C + {A2_LAT_KILL:g} ms, between: NOT RESOLVED + pilot check): '
                 + '; '.join(f'{n} p50 {f3(pctl(got[n]["lead"], 0.5), 1, False)} / p95 {f3(pctl(got[n]["lead"], 0.95), 1, False)} ms ({len(got[n]["lead"])} frames)'
                             for n in ('a2_c1', 'a2_b1', 'a2_b2', 'a2_c2')))
    sl = [v for n in ('a2_b1', 'a2_b2') for v in got[n]['slot_l']]
    notes.append(f'latency report: the slots controller\'s latency L (record 42 a=1) in B: p50 {f3(pctl(sl, 0.5), 1, False)} / p95 {f3(pctl(sl, 0.95), 1, False)} ms ({len(sl)} pairs)')
    if any(len(got[n]['lead']) < A2_LAT_MIN for n in ('a2_c1', 'a2_b1', 'a2_b2', 'a2_c2')):
        crit['latency'] = 'open'
        notes.append(f'latency guard: under {A2_LAT_MIN} told-lead frames in a start (no app_wait_frame / internal_wait_frame E records): not measured, no PASS')
    else:
        lv = []
        for lab, cn, bn in A2_PAIRS_C:
            d50 = pctl(got[bn]['lead'], 0.5) - pctl(got[cn]['lead'], 0.5)
            d95 = pctl(got[bn]['lead'], 0.95) - pctl(got[cn]['lead'], 0.95)
            lv.append('kill' if d95 > A2_LAT_KILL else 'pass' if d50 <= A2_LAT_P50 and d95 <= A2_LAT_P95 else 'open')
            notes.append(f'latency {lab}: B - C told lead p50 {d50:+.1f} ms, p95 {d95:+.1f} ms -> {lv[-1]}')
        crit['latency'] = agree(*lv)
        notes.append(f'latency => {crit["latency"].upper()}' + (' (PILOT CHECK: the added latency is between the limits)' if crit['latency'] == 'open' else ''))
    # sharpness (fg.md c1 problem 2): fine detail retained, B / C per adjacent pair, over every submission of the captures
    notes.append('fine detail (mean |luma step| to the right / lower neighbour, every submission of the a2 captures, left eye): '
                 + '; '.join(f'{n} {f3(got[n]["detail"], 2, False)} ({got[n]["ncap"]} captures, {got[n]["nframes"]} submissions)' for n in ('a2_c1', 'a2_b1', 'a2_b2', 'a2_c2')))
    if any(got[n]['ncap'] < A2_CAP_MIN or not got[n]['detail'] for n in ('a2_c1', 'a2_b1', 'a2_b2', 'a2_c2')):
        crit['sharpness'] = 'open'
        notes.append(f'sharpness: under {A2_CAP_MIN} complete captures in a start: detail retained not measured, no PASS')
    else:
        dv = []
        for lab, cn, bn in A2_PAIRS_C:
            r = got[bn]['detail'] / got[cn]['detail']
            dv.append('pass' if r >= A2_DETAIL_PASS else 'kill' if r < A2_DETAIL_KILL else 'open')
            notes.append(f'sharpness {lab}: detail retained B / C = {r:.3f} (pass >= {A2_DETAIL_PASS}, kill < {A2_DETAIL_KILL}) -> {dv[-1]}')
        notes.append(f'sharpness control (same arm, other start): C2 / C1 {got["a2_c2"]["detail"] / got["a2_c1"]["detail"]:.3f}, '
                     f'B2 / B1 {got["a2_b2"]["detail"] / got["a2_b1"]["detail"]:.3f}')
        crit['sharpness'] = agree(*dv)
        notes.append(f'sharpness => {crit["sharpness"].upper()}')
    # fall-backs (fg.md c1 problem 5): free cadence fell back (40 a=2); more than A2_FELL_PER_5MIN per 5 minutes in BOTH B starts
    # makes the result NOT RESOLVED (the windows after a fall-back are today's cadence inside arm B)
    if A2D:   # a2d: inside the clean windows only
        fr = {n: (got[n]['fell_clean'] / got[n]['clean_min'] * 5.0 if got[n]['clean_min'] else None) for n in ('a2_b1', 'a2_b2')}
        notes.append('fall-backs (40 a=2) inside the clean windows per 5 min (a2d): ' + ', '.join(f'{n} {got[n]["fell_clean"]} in {got[n]["clean_min"]:.1f} min = {f3(v, 2, False)} (all: {got[n]["fell"]})' for n, v in fr.items())
                     + f' (limit {A2_FELL_PER_5MIN:g} in both B starts)')
    else:
        fr = {n: (got[n]['fell'] / got[n]['span_min'] * 5.0 if got[n]['span_min'] else None) for n in ('a2_b1', 'a2_b2')}
        notes.append('fall-backs (40 a=2) per 5 min: ' + ', '.join(f'{n} {got[n]["fell"]} in {got[n]["span_min"]:.1f} min = {f3(v, 2, False)}' for n, v in fr.items())
                     + f' (limit {A2_FELL_PER_5MIN:g} in both B starts)')
    many = [n for n, v in fr.items() if v is not None and v > A2_FELL_PER_5MIN]
    if len(many) == 2:
        crit['fall-back'] = 'open'
        notes.append(f'fall-back => OPEN: both B starts fell back more than {A2_FELL_PER_5MIN:g} per 5 min (B was partly today\'s cadence)')
    else:
        crit['fall-back'] = 'pass'
        if many:
            notes.append(f'fall-back: only {many[0]} over the limit (report)')
    shares = [got[n]['share'] for n, _ in starts if got[n]['share']]
    pinned = bool(shares) and all(max(s) >= A2_PIN_SHARE for s in shares)
    if pinned:
        notes.append(f'every start sat at one cadence in >= {A2_PIN_SHARE:.0%} of its seconds: the scene does not exercise the free cadence')
    notes.append("PILOT CHECK (separate): the pilot's own judder verdict on B")
    if nod:
        k = [n for n, v in crit.items() if v == 'kill']
        return 'NO DATA', notes + ['missing: ' + '; '.join(nod)] + ([f'(both pairs would kill on: {", ".join(k)})'] if k else []), used
    if conf:
        return 'NOT RESOLVED', notes + ['starts not comparable (foreground differs): ' + '; '.join(conf)], used
    # a2c (pre-registered 2026-12-10, before any a2slots start flew): the lever must have changed the schedule
    ex, extxt = a2_exercised(got)
    notes.append(extxt)
    if not ex:
        k = [n for n, v in crit.items() if v in ('kill', 'pass')]
        return 'NOT RESOLVED', notes + ['free cadence did not change the schedule (the scene did not exercise the lever): no PASS, no KILL'
                                        + (f' (the criteria said: {", ".join(f"{n} {crit[n]}" for n in k)})' if k else '')], used
    if any(v == 'kill' for v in crit.values()):
        return 'KILL', notes + ['kill (both pairs agree): ' + ', '.join(n for n, v in crit.items() if v == 'kill')], used
    if any(v == 'disagree' for v in crit.values()):
        return 'NOT RESOLVED', notes + ['the two pairs disagree in direction on: ' + ', '.join(n for n, v in crit.items() if v == 'disagree')
                                        + ' (clock-time drift or noise larger than the effect)'], used
    if primary == 'pass' and all(v == 'pass' for v in crit.values()) and not pinned:
        return 'PASS (+ PILOT CHECK)', notes, used
    return 'NOT RESOLVED', notes + ([f'primary (step sd) {primary}'] if primary != 'pass' else []) + ([f'open: {", ".join(n for n, v in crit.items() if v == "open")}'] if any(v == 'open' for v in crit.values()) else []), used


# ---------------------------------------------------------------------------------------------------- A1 across starts
WD_RX = re.compile(r"the render thread's wait ended after ([\d.]+) ms \((?:worker idle|the worker finished its queued work)\)")
TID_RX = re.compile(r'\[T(\d+)\]')
WORKER_TID_RX = re.compile(r'DCS transport worker engaged: .*?runs on thread (\d+)')
STARTS_RX = re.compile(r'DLSS 5 warm-up over after [\d.]+ ms; DLSS 5 starts')
CREATE_RX = re.compile(r'feature create|feature \d+ created')
NR_CREATED_RX = re.compile(r'DLSS-NR feature \d+ created')
WD_CONTEXT_S = 1.0        # a create / DLSS 5 start this close before the wait's end explains it


def tid(l):
    m = TID_RX.search(l)
    return m.group(1) if m else None


def watchdog_waits(ck):
    """Watchdog waits >= A1_WATCHDOG_MS from timed Cheeky lines, split (Cheeky 01e798a5, 2026-12-08): a wait with a
    "DLSS 5 starts" line or a feature create by the worker in the WD_CONTEXT_S before its end is the first DLSS 5 frame /
    a feature create running on the worker (the render thread spends that time itself with the worker off): reported,
    not judged. Any other long wait is a defect. Both wordings of the end line are read ("worker idle" before 01e798a5,
    "the worker finished its queued work" after). -> (at_create [(t, ms, why)], defects [(t, ms)])"""
    wt = {m.group(1) for _, l in ck for m in [WORKER_TID_RX.search(l)] if m}
    at, bad = [], []
    for t, l in ck:
        m = WD_RX.search(l)
        if not m or float(m.group(1)) < A1_WATCHDOG_MS:
            continue
        ms = float(m.group(1))
        near = [x for s, x in ck if t - dt.timedelta(seconds=WD_CONTEXT_S) <= s <= t]
        why = 'DLSS 5 starts' if any(STARTS_RX.search(x) for x in near) else ''
        if any(CREATE_RX.search(x) and (not wt or tid(x) in wt) for x in near):
            why = (why + ' + ' if why else '') + 'feature create on the worker'
        (at.append((t, ms, why)) if why else bad.append((t, ms)))
    return at, bad


def render_thread_create_stalls(ck, exclude_tids=()):
    """The OFF-side equivalent of a worker wait at a create: from a "DLSS 5 starts" line to the next "DLSS-NR feature
    created" on the same (render) thread within 2 s, in ms. With the worker off the render thread does that work itself."""
    out = []
    for i, (t, l) in enumerate(ck):
        if not STARTS_RX.search(l) or tid(l) in exclude_tids:
            continue
        th = tid(l)
        nxt = next(((s, x) for s, x in ck[i + 1:] if NR_CREATED_RX.search(x) and tid(x) == th and (s - t).total_seconds() <= 2.0), None)
        if nxt:
            out.append((t, (nxt[0] - t).total_seconds() * 1000.0))
    return out


def a1_start(arm, word):
    """rb2.a1_arm with window 1 dropped for the render thread and the cadence, plus the watchdog waits."""
    x = rb2.a1_arm(arm, word)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    bl = rb.block_windows(rb.marks(arm), rf'^win \d+ a1 (?P<w>{word})$', SETTLE)
    if x.get('nr'):     # rev15: the windows from the DLSS 5 latch's window on are not read (rb2.a1_arm, block5 rule)
        bl = [b for b in bl if b[4] < x['nr']['cut']]
    wins = [(s, e) for lab, w, s, e, _ in bl if not re.match(r'^win 1 ', lab)]
    clean = [(s, e) for s, e in wins if not rb2.dirty(tl, s, e, arm)]
    rt_w = rt_f = 0.0
    for s, e in clean:
        r, f = rb2.rt_in(tl, s, e)
        if r is not None:
            rt_w += r * f; rt_f += f
    w1 = [rb2.rt_in(tl, s, e)[0] for lab, w, s, e, _ in bl if re.match(r'^win 1 ', lab)]
    x['rt_all'] = x['rt']; x['rt'] = rt_w / rt_f if rt_f else None; x['rt_w1'] = w1[0] if w1 else None
    x['cad'] = rb2.cadence_in(arm, clean)
    x['fg'] = rb.foreground(arm, clean) if clean else rb.foreground(arm, [])
    pf = rb.perf_p95(tl)
    x['hev'], _ = rb.hitch_events(pf, rb.leg_starts(arm), clean)
    x['mins'] = sum((e - s).total_seconds() for s, e in clean) / 60.0
    ck = cheeky_timed(arm)
    x['wd'] = [float(m.group(1)) for _, l in ck for m in [WD_RX.search(l)] if m]
    x['wd_create'], x['wd_defect'] = watchdog_waits(ck)
    x['stalls'] = render_thread_create_stalls(ck)
    return x


def create_wait_notes(got, isON):
    """Report lines: ON waits at a create (not judged) against the OFF side's render-thread time at the same event."""
    on = [(k, t, ms, why) for k, x in got.items() if isON(k) for t, ms, why in x['wd_create']]
    off = [(k, t, ms) for k, x in got.items() if not isON(k) for t, ms in x['stalls']]
    out = []
    if on:
        out.append('ON: render-thread waits at a feature create / the first DLSS 5 frame (reported, not judged): '
                   + ', '.join(f'{k} {t:%H:%M:%S} {ms:.0f} ms ({why})' for k, t, ms, why in on[:6]))
    if on or off:
        out.append('OFF, the same event on the render thread ("DLSS 5 starts" to its "DLSS-NR feature created"): '
                   + (', '.join(f'{k} {t:%H:%M:%S} {ms:.0f} ms' for k, t, ms in off[:6]) if off else
                      'no equivalent line in the OFF start(s): the ON waits have no OFF number to compare with'))
    return out


def find_arms(run, scenario, arm):
    rig = os.path.join(run, 'rig') if os.path.isdir(os.path.join(run, 'rig')) else run
    rx = re.compile(rf'^{re.escape(scenario)}_{re.escape(arm)}_\d{{4}}-\d{{4}}_(on|off)$')
    if not os.path.isdir(rig):
        return []
    return sorted((os.path.join(rig, d) for d in os.listdir(rig) if rx.match(d)), reverse=True)[:1]


def pooled(on, off):
    """(diff, half, sd used, sd measured, df) of ON - OFF start means, t interval, sd floored while starts are few."""
    n1, n0 = len(on), len(off)
    df = n1 + n0 - 2
    ss = (sum((x - statistics.fmean(on)) ** 2 for x in on) if n1 > 1 else 0.0) + (sum((x - statistics.fmean(off)) ** 2 for x in off) if n0 > 1 else 0.0)
    sm = math.sqrt(ss / df) if df > 0 and ss > 0 else None
    sd = max(sm or 0.0, A1_SD_FLOOR) if min(n1, n0) < A1_SD_MIN_STARTS else (sm or A1_SD_FLOOR)
    half = t975(max(1, df)) * sd * math.sqrt(1.0 / n1 + 1.0 / n0)
    return statistics.fmean(on) - statistics.fmean(off), half, sd, sm, df


def starts_needed(sd, target=A1_TARGET):
    return math.ceil(2.0 * (rb2.Z * sd / target) ** 2)


def r_a1(c, it):
    got, used, notes = {}, [], []
    for n in ('a1_on3', 'a1_off3'):
        arms = c.newest(it['name'], n)
        if arms:
            used += arms; got[n] = a1_start(arms[0], 'on' if '_on' in n else 'off')
    if c.a.block2_run:
        for n in ('a1_off1', 'a1_on1', 'a1_on2', 'a1_off2'):
            arms = find_arms(c.a.block2_run, 'a1worker', n)
            if arms:
                used += arms; got['b2:' + n] = a1_start(arms[0], 'on' if '_on' in n else 'off')
        notes.append(f'pooled with block 2 ({c.a.block2_run}): {sum(1 for k in got if k.startswith("b2:"))} start(s)')
    else:
        notes.append('block 2 not given (--block2-run): block 3\'s starts only')
    isON = lambda k: '_on' in k
    if not any(isON(k) for k in got) or not any(not isON(k) for k in got):
        return 'NO DATA', notes + [f'starts: {", ".join(got) or "none"} (an ON and an OFF start are needed)'], used
    for k, x in got.items():
        notes.append(f'{k}: key {x["key"] or "?"}, {x["clean"]}/{x["windows"]} clean windows, RT windows 2.. {f3(x["rt"], 3, False)} ms '
                     f'(window 1 {f3(x["rt_w1"], 3, False)}), GPU p90 {f3(x["gpu"], 2, False)} ms, cadence {f3(x["cad"], 3, False)}, '
                     f'perf spikes {f3(x["hitch"], 2, False)}/min' + (f', watchdog waits >= {A1_WATCHDOG_MS:.0f} ms: {len(x["wd_create"])} at a create / DLSS 5 start, '
                     f'{len(x["wd_defect"])} unexplained' if isON(k) else ''))
    notes += create_wait_notes(got, isON)
    kills = [f'{k}: {l}' for k, x in got.items() for l in x['stopped'] + x['gaveup']]
    wd = [(k, w) for k, x in got.items() if isON(k) for _, w in x['wd_defect']]
    bad = [f'{k}: flown ini DcsTransportWorker={x["key"]}' for k, x in got.items() if x['key'] not in (('1', 'true') if isON(k) else ('0', 'false'))]
    bad += [f'{k}: no "engaged" line' for k, x in got.items() if isON(k) and not x['engaged']]
    bad += [f'{k}: "engaged" in an OFF start' for k, x in got.items() if not isON(k) and x['engaged']]
    # M12: pool only starts of one build (preflight stamps + OFXR hash); the group of block 3's own starts, else the largest
    # (rev16: decided here so the DLSS 5 latch rule below reads only the starts that are compared)
    builds = {}
    for k, x in got.items():
        builds.setdefault(x.get('build'), []).append(k)
    keep_b = None
    if len(builds) > 1:
        own = [b for b, ks in builds.items() if any(not k.startswith('b2:') for k in ks)]
        keep_b = own[0] if own else max(builds, key=lambda b: len(builds[b]))
    compared = {k for k, x in got.items() if len(builds) == 1 or x.get('build') == keep_b}
    # rev15: block5's DLSS 5 latch rule per start (rb2.a1_arm cuts the windows from the latch's window on): a device-lost code
    # inside a start's windows is a KILL; any other latch leaves that start's windows before it.
    # rev16: the KILL only for an ON start that is compared (the lever was on there, its build pooled); an OFF start's (the lever
    # was off: DLSS 5 failed without it) or a start of another build: a note
    # rev19 (as block5 rev16): compared / lost_all / lost and c.nr_lost are set BEFORE the worker-KILL return, so a device-lost
    # latch keeps that KILL through the rig's errors (rb2.nr_kill_through) also when the worker failed (its "device removed" stop)
    lost_all = [(k, x['nr']) for k, x in got.items() if x.get('nr') and x['nr']['device_lost']]
    lost = [(k, n) for k, n in lost_all if isON(k) and k in compared]
    for k, n in lost_all:
        if (k, n) not in lost:
            notes.append(f'{k}: device-lost DLSS 5 (DLSS-NR) latch inside the windows at {n["t"]:%H:%M:%S} in {n["where"]} '
                         f'({", ".join(n["codes"])}): note only, not a KILL of the lever ('
                         + ('an OFF start: the worker was off' if not isON(k) else 'a start of another build: not pooled')
                         + f'; rev16)' + ('' if kills else '; its windows from the latch on are not read') + f': {n["line"]}')
    if lost:
        c.nr_lost = [(got[k].get('arm'), n) for k, n in lost if got[k].get('arm')]
    lost_notes = [f'{k}: {rb2.nr_kill_note(n)}' for k, n in lost]
    if kills:
        return 'KILL', notes + ['kill: ' + '; '.join(kills[:3])] + lost_notes, used
    if lost:
        return 'KILL', notes + lost_notes, used
    latched = [k for k, x in got.items() if x.get('nr')]
    notes += [f'{k}: {rb2.nr_cut_note(got[k]["nr"], got[k].get("nr_kept", 0))} (window 1, the warm-up, not counted)' for k in latched
              if not got[k]['nr']['device_lost']]
    if wd:
        return 'KILL (defect)', notes + [f'the render thread waited for the worker with no create or DLSS 5 start in the {WD_CONTEXT_S:.0f} s before: '
                                         f'{len(wd)} wait(s) >= {A1_WATCHDOG_MS:.0f} ms ({", ".join(f"{k} {w:.0f} ms" for k, w in wd[:4])}): a defect to fix before A1 ships'], used
    if bad:
        return 'NO DATA', notes + ['key not confirmed: ' + '; '.join(bad)], used
    # M12: pool only starts of one build (keep_b decided above, rev16)
    if len(builds) > 1:
        notes.append('builds: ' + '; '.join(f'{b or "unknown"}: {", ".join(ks)}' for b, ks in builds.items())
                     + f'. Starts of different builds are not pooled: only build {keep_b or "unknown"} is compared')
        got = {k: x for k, x in got.items() if x.get('build') == keep_b}
    else:
        notes.append(f'build: {next(iter(builds)) or "unknown (no preflight.md / run.json hash)"} for every start')
    # outcome: FG cadence per start and the ON - OFF shift (never a reason to leave a start out: it may be the effect)
    cad_on = [x['cad'] for k, x in got.items() if isON(k) and x.get('cad')]; cad_off = [x['cad'] for k, x in got.items() if not isON(k) and x.get('cad')]
    notes.append('outcome, FG cadence (submissions per app frame, clean windows 2..): ' + ', '.join(f'{k} {f3(x.get("cad"), 3, False)}' for k, x in got.items())
                 + (f'; ON - OFF {statistics.fmean(cad_on) - statistics.fmean(cad_off):+.3f} ({100 * (statistics.fmean(cad_on) / statistics.fmean(cad_off) - 1):+.1f} %)'
                    if cad_on and cad_off else ''))
    # left out only for an outside cause: no clean window (user / other GPU load / governor / DCS not in front), or a
    # foreground unlike the reference (the most common top process; DCS-in-front share off the median by > 20 points)
    use, out, cut = {}, {}, []
    for k, x in got.items():
        if x['rt'] is None and x.get('nr') and not x.get('nr_kept'):
            cut.append(k)       # rev16: the DLSS 5 latch left no window after the warm-up: cut by the latch, not an outside cause
        elif x['rt'] is None:
            out[k] = 'no clean window (' + ('; '.join(x.get('dropped', [])[:2]) or 'no small exact2 line') + ')'
        else:
            use[k] = x
    if cut:
        notes.append('left out (cut by the DLSS 5 latch: no window after the warm-up before it, not an outside cause): ' + ', '.join(cut))
    fgs = {k: x['fg'] for k, x in use.items() if x.get('fg') and x['fg']['n'] and not x['fg'].get('keep')}
    if fgs:
        tops = [f['top'] for f in fgs.values()]
        ref_top = max(set(tops), key=lambda t: (tops.count(t), -tops.index(t)))
        ref = dict(n=1, top=ref_top, dcs=statistics.median(f['dcs'] for f in fgs.values()), keep=False)
        for k, f in fgs.items():
            w = rb.fg_confound(ref, f)
            if w:
                out[k] = f'foreground unlike the other starts ({w.replace("top process " + ref_top + " vs ", "top process ")}; reference {ref_top}, DCS in front median {ref["dcs"]:.0f} %)'
                use.pop(k)
    unknown = [k for k, x in use.items() if not x.get('fg')]
    if unknown:
        notes.append('foreground unknown (no foreground.tsv): ' + ', '.join(unknown) + ' (not excluded)')
    if out:
        notes.append('left out (outside cause): ' + '; '.join(f'{k}: {w}' for k, w in out.items()))
    on = [x['rt'] for k, x in use.items() if isON(k)]; off = [x['rt'] for k, x in use.items() if not isON(k)]
    for k in out:     # M10: the left-out start's own difference, for information only
        x = got[k]
        other = off if isON(k) else on
        if x['rt'] is not None and other:
            d1 = (x['rt'] - statistics.fmean(other)) * (1 if isON(k) else -1)
            notes.append(f'left out, for information: {k} gives ON - OFF {d1:+.3f} ms against the kept {"OFF" if isON(k) else "ON"} start(s)')
    if not on or not off:
        return 'NOT RESOLVED', notes + ['no ON / OFF start left after the outside-cause exclusions'
                                        + (f' and the DLSS 5 latch cut ({", ".join(latched)}): NOT RESOLVED, the DLSS 5 latch cut the start(s)' if latched else '')], used
    d, half, sd, sm, df = pooled(on, off)
    notes.append(f'ON - OFF (primary; start means, windows 2..): {d:+.3f} ms, {len(on)} ON / {len(off)} OFF start(s), measured launch sd '
                 f'{f3(sm, 3, False)} ms (df {df}), used {sd:.3f} ms (floor {A1_SD_FLOOR} ms below {A1_SD_MIN_STARTS} starts per arm), 95 % +-{half:.3f} ms (t, df {max(1, df)})')
    notes.append(f'starts per arm for an MDE of {A1_TARGET} ms at sd {sd:.2f} ms: {starts_needed(sd)} (at the floor {A1_SD_FLOOR} ms: '
                 f'{starts_needed(A1_SD_FLOOR)}): across starts A1 cannot be decided; the in-start ABBA (a1live) decides')
    gp_on = [x['gpu'] for k, x in use.items() if isON(k) and x['gpu'] is not None]; gp_off = [x['gpu'] for k, x in use.items() if not isON(k) and x['gpu'] is not None]
    d_gpu = statistics.fmean(gp_on) - statistics.fmean(gp_off) if gp_on and gp_off else None
    notes.append(f'GPU p90 ON - OFF {f3(d_gpu, 3)} ms (report: across starts)')
    hk, htxt = rb.hitch_verdict([e for k, x in use.items() if isON(k) for e in x['hev']], sum(x['mins'] for k, x in use.items() if isON(k)),
                                [e for k, x in use.items() if not isON(k) for e in x['hev']], sum(x['mins'] for k, x in use.items() if not isON(k)))
    notes.append('guard: ' + htxt)
    if d - half > 0:
        return 'KILL', notes + ['ON slower than OFF (the interval above 0)'], used
    if hk:
        return 'KILL', notes + ['more hitches with the worker (guard)'], used
    if d + half < 0:
        return 'PASS (exact lever; a1live decides)', notes, used
    return 'NOT RESOLVED', notes, used


# ---------------------------------------------------------------------------------------------------- A1 live ABBA
WORKER_EVAL_RX = re.compile(r'DCS transport worker: (\d+) focus evaluations off the render thread')
RELOAD_RX = re.compile(r'DCS Control live reload: applied ([^;]*)')


def cheeky_timed(arm):
    """[(datetime, line)] of the arm's Cheeky lines with an HH:MM:SS stamp, cut to this DCS start by THE shared cut
    (rb2.cheeky_cut, review rev1 #10: at / after run.json "started"); [] without "started" (rb2.cheeky_problem says why)."""
    return [(t, l) for t, l in rb2.cheeky_cut(arm)[0] if rb2.CK_T.match(l)]


A1LIVE_RX = r'^block \d+ a1live (?P<w>on|off)$'


def r_a1live(c, it):
    arms = c.newest(it['name'], 'a1live')
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    arm = arms[0]; notes = []
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    ck = cheeky_timed(arm)
    bl = rb.block_windows(rb.marks(arm), A1LIVE_RX, SETTLE)
    if not bl:
        return 'NO DATA', ['no "block k a1live on/off" marks'], arms
    if rb2.cheeky_problem(arm):
        return 'INVALID', [rb2.cheeky_problem(arm)], arms
    # rev15: block5's DLSS 5 latch rule. A latch line with a device-lost code inside the blocks: KILL, read first (a worker
    # failure line keeps its own KILL below); any other latch: only the blocks before the latch's block are judged
    # rev16: on the shared spans (rb2.block_spans: the block a cut start ended in is read up to the watchdog / rig stop)
    nr = rb2.nr_latch_in(ck, rb2.arm_block_spans(arm, A1LIVE_RX)[0])
    if nr and nr['device_lost']:
        c.nr_lost = [(arm, nr)]         # rev16: main() keeps this KILL through the rig's errors under rb2.nr_keep_through
        wf = [l.strip()[:160] for _, l in ck if cl.worker_failure(l)]
        return 'KILL', [rb2.nr_kill_note(nr)] + (['kill: ' + wf[0]] if wf else []), arms
    if nr:
        bl = [x for x in bl if x[4] < nr['cut']]
        notes.append(rb2.nr_cut_note(nr, len(bl)))
        if not bl:
            wf = [l.strip()[:160] for _, l in ck if cl.worker_failure(l)]
            if wf:
                return 'KILL', notes + ['kill: ' + wf[0]], arms
            return 'NOT RESOLVED', notes + ['no block before the DLSS 5 latch: NOT RESOLVED, the DLSS 5 latch cut the start'], arms
    reloads = [(t, l) for t, l in ck if RELOAD_RX.search(l) and 'DcsTransportWorker' in RELOAD_RX.search(l).group(1)]
    staged = [l for _, l in ck if 'DCS Control live reload' in l and 'next start:' in l and 'DcsTransportWorker' in l.split('next start:')[1]]
    unconf = []
    prev = 'off'   # the start's key (cheekyIni DcsTransportWorker=0)
    for lab, w, s, e, mark in bl:
        if w != prev and not any(mark - dt.timedelta(seconds=3) <= t <= s for t, _ in reloads):
            unconf.append(f'{lab} at {mark:%H:%M:%S}')
        prev = w
    notes.append(f'Cheeky live reloads applying DcsTransportWorker: {len(reloads)}; switches in the schedule: '
                 f'{sum(1 for (a, b) in zip(["off"] + [x[1] for x in bl], [x[1] for x in bl]) if a != b)}')
    engaged = [t for t, l in ck if 'DCS transport worker engaged' in l]
    if staged:
        return 'NO DATA', notes + ['Cheeky staged DcsTransportWorker for the next start (not a live key in this build): ' + staged[0].strip()[:200]], arms
    if unconf:
        return 'NO DATA', notes + ['switch not confirmed by a "live reload: applied ... DcsTransportWorker" line within -3..+6 s: ' + ', '.join(unconf[:4])], arms
    if not engaged:
        return 'NO DATA', notes + ['no "DCS transport worker engaged" line: the worker never ran'], arms
    idle = [lab for lab, w, s, e, _ in bl if w == 'on' and not any(s <= t <= e and int(m.group(1)) > 0 for t, l in ck for m in [WORKER_EVAL_RX.search(l)] if m)]
    if idle:
        return 'NO DATA', notes + ['no focus evaluation off the render thread in ON block(s): ' + ', '.join(idle[:4])], arms
    lines_ = [l for _, l in ck]
    # rev12 2026-12-09: the worker's own failure lines only (same pattern as readout_block5.CK_WFAIL_RX); the old test
    # ('stopped for this session' anywhere) also matched Cheeky's DLSS 5 latch "DLSS-NR stopped for this session ...".
    # rev13: the one shared pattern (cheeky_lines.WORKER_FAIL_RX; place rule unchanged: the whole start)
    gaveup = [l.strip()[:160] for l in lines_ if cl.worker_failure(l)]
    wd_at, wd = watchdog_waits(ck)
    wtid = {m.group(1) for _, l in ck for m in [WORKER_TID_RX.search(l)] if m}
    offst = [(t, ms) for t, ms in render_thread_create_stalls(ck, exclude_tids=wtid)
             if any(s <= t <= e for lab, w, s, e, _ in bl if w == 'off') or t < bl[0][2]]
    recs = rb2.records(arm)
    blocks = []
    for lab, w, s, e, mark in bl:
        r, f = rb2.rt_in(tl, s, e)
        g = [b / 1000.0 for t, op, rr, a, b, c_ in recs if op == 'adaptive_throughput' and rr == 1 and b > 0 and s <= t <= e]
        blocks.append((w, dict(rt=r, gpu=statistics.fmean(g) if g else None, dirty=rb2.dirty(tl, s, e, arm, mark), s=s, e=e)))
    pairs = [(a, b) for a, b in rb2.ab_pairs(blocks, 'off', 'on') if not a[1]['dirty'] and not b[1]['dirty']]
    dropped = len(rb2.ab_pairs(blocks, 'off', 'on')) - len(pairs)
    pr = rb2.paired([b[1]['rt'] - a[1]['rt'] for a, b in pairs if a[1]['rt'] is not None and b[1]['rt'] is not None])
    pg = rb2.paired([b[1]['gpu'] - a[1]['gpu'] for a, b in pairs if a[1]['gpu'] is not None and b[1]['gpu'] is not None])
    pf = rb.perf_p95(tl)
    legs = rb.leg_starts(arm)
    # hitches (audit I6): merged events in the blocks of the clean pairs, exposure-weighted
    span = {w: [(b['s'], b['e']) for pr_ in pairs for ww, b in pr_ if ww == w] for w in ('on', 'off')}
    hev = {w: rb.hitch_events(pf, legs, span[w])[0] for w in span}
    hmin = {w: sum((e - s).total_seconds() for s, e in span[w]) / 60.0 for w in span}
    hkill, htxt = rb.hitch_verdict(hev['on'], hmin['on'], hev['off'], hmin['off'])
    fon, foff = rb.foreground(arm, span['on']), rb.foreground(arm, span['off'])
    fconf = rb.fg_confound(foff, fon)
    notes.append(f'render thread ON - OFF: ' + (f'{pr["mean"]:+.3f} ms [CI {pr["mean"] - pr["half"]:+.3f}..{pr["mean"] + pr["half"]:+.3f}], MDE {pr["mde"]:.3f}, '
                                                f'{pr["n"]} clean pairs ({dropped} dropped: user / other processes / governor / DCS not in front)' if pr else 'fewer than 2 clean pairs'))
    notes += [f'{a[1]["s"]:%H:%M:%S} pair dropped: ' + '; '.join(a[1]['dirty'] + b[1]['dirty']) for a, b in rb2.ab_pairs(blocks, 'off', 'on')
              if a[1]['dirty'] or b[1]['dirty']][:8]
    notes.append('GPU p90 ON - OFF: ' + (f'{pg["mean"]:+.3f} ms [CI {pg["mean"] - pg["half"]:+.3f}..{pg["mean"] + pg["half"]:+.3f}]' if pg else 'not measured'))
    notes.append('guard: ' + htxt)
    notes.append(f'ON blocks: {rb.fg_text(fon)}; OFF blocks: {rb.fg_text(foff)}')
    notes += create_wait_notes({'on': dict(wd_create=wd_at, stalls=[]), 'off': dict(wd_create=[], stalls=offst)}, lambda k: k == 'on')
    if gaveup:
        return 'KILL', notes + ['kill: ' + gaveup[0]], arms
    if wd:
        return 'KILL (defect)', notes + [f'the render thread waited for the worker with no create or DLSS 5 start in the {WD_CONTEXT_S:.0f} s before: '
                                         f'{len(wd)} wait(s) >= {A1_WATCHDOG_MS:.0f} ms (max {max(w for _, w in wd):.0f} ms at {wd[0][0]:%H:%M:%S}): '
                                         f'a defect to fix before A1 ships'], arms
    if not pr:
        if nr:      # rev15: too few pairs before the DLSS 5 latch: the latch is named (block5 rule)
            return 'NOT RESOLVED', notes + [f'fewer than 2 clean pairs before the DLSS 5 latch at {nr["t"]:%H:%M:%S} ({nr["where"]}): NOT RESOLVED, '
                                            'the DLSS 5 latch cut the start'], arms
        return 'NO DATA', notes + ['fewer than 2 clean pairs: nothing judged'], arms
    if fconf:
        return 'NOT RESOLVED', notes + [f'ON and OFF blocks not comparable (foreground differs: {fconf})'], arms
    lo, hi = pr['mean'] - pr['half'], pr['mean'] + pr['half']
    h1 = t95(pr['n'] - 1) * pr['sd'] / math.sqrt(pr['n']); up, dn = pr['mean'] + h1, pr['mean'] - h1   # one-sided 95 % t (review I6)
    notes.append(f'non-inferiority (margin +{NI_MARGIN} ms, stated before the flight): ON - OFF {pr["mean"]:+.3f} ms, one-sided 95 % {dn:+.3f}..{up:+.3f} ms, '
                 f'{pr["n"]} pairs, pair sd {pr["sd"]:.3f}')
    if dn > 0:
        return 'KILL', notes + ['the render thread is slower with the worker (one-sided 95 % lower bound above 0)'], arms
    if pg and pg['mean'] - pg['half'] > rb2.A1_GPU_MAX:
        return 'KILL', notes + [f'GPU p90 over +{rb2.A1_GPU_MAX} ms (CI above)'], arms
    if hkill:
        return 'KILL', notes + ['more hitches with the worker (guard)'], arms
    if up < NI_MARGIN:
        return 'PASS (+ PILOT CHECK: focus view, DLSS 5 toggle)', notes + [f'non-inferior: one-sided 95 % upper {up:+.3f} < +{NI_MARGIN} ms; '
                                                                          + (f'faster by {-pr["mean"]:.3f} ms (two-sided CI below 0)' if hi < 0 else 'faster not shown (the gain: cumulative A/B)')], arms
    return 'NOT RESOLVED', notes + [f'non-inferiority not shown: one-sided 95 % upper {up:+.3f} ms is not under +{NI_MARGIN} ms, lower {dn:+.3f} not above 0'], arms


# ---------------------------------------------------------------------------------------------------- far depth
def r_fardepth(c, it):
    st, notes, arms = rb.r_fardepth(c, it)
    if not arms:
        return st, notes, arms
    arm = arms[0]
    caps = []
    for k in (1, 2, 3):
        d = sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_hud{k}')))
        if not d:
            caps.append((k, None, False, 0)); continue
        done = os.path.exists(os.path.join(d[-1], 'done.txt'))
        mb = sum(os.path.getsize(p) for p in glob.glob(os.path.join(d[-1], '*'))) / 1048576.0
        caps.append((k, d[-1], done, mb))
    notes.append('| shot | window shot | headset capture (tap\\capNN_hudK) | complete | MB |')
    notes.append('|---|---|---|---|---|')
    for k, d, done, mb in caps:
        png = os.path.join(arm, f'hud{k}.png')
        notes.append(f'| hud{k} | {os.path.basename(png) if os.path.exists(png) else "none"} | {os.path.relpath(d, arm) if d else "none"} | '
                     f'{"yes: " + rb.lines(os.path.join(d, "done.txt"))[0][:60] if done else "NO"} | {mb:.0f} |')
    rj = rb.run_json(arm).get('captures') or []
    notes.append(f'run.json captures: {len(rj)} ({", ".join(str(x.get("name")) + (" complete" if x.get("complete") else " NOT complete") for x in rj) or "none"})')
    oc = sorted(glob.glob(os.path.join(arm, 'ofxr-captures', '*')))
    notes.append(f'ofxr-captures\\: {len(oc)} file(s) (OFXR\'s own cursor / HUD captures, not the shots\' headset images)')
    n_ok = sum(1 for _, _, done, _ in caps if done)
    if st != 'PILOT CHECK':
        return st, notes, arms
    if n_ok == 0:
        return 'NO DATA (no headset capture)', notes + ['no complete OpenXR capture: the pilot would judge desktop shots only'], arms
    # fg.md c3: without a wearer the Pimax pose is rotated 20-25 deg and the HUD can sit outside the focus views, where Far
    # depth's overlay mask does nothing: the captures then show nothing to judge. Quad Views' own 30 s line says how much of
    # the focus view the overlays (the HUD) drew; the HUD must be in a focus view in >= HUD_FOCUS_MIN captures.
    ins, why = hud_in_focus(arm, [(k, d) for k, d, done, _ in caps if done])
    notes += why
    if ins is None:
        return 'NO DATA (HUD focus not known)', notes + ['no Quad Views "overlay coverage ... of the focus view drawn by overlays" line: '
                                                         'whether the HUD fell in a focus view cannot be read'], arms
    if ins < HUD_FOCUS_MIN:
        return 'NO DATA (HUD not in focus)', notes + [f'the HUD was in a focus view in {ins} of {n_ok} capture(s) (need {HUD_FOCUS_MIN}, overlays >= '
                                                      f'{HUD_FOCUS_PCT} % of the focus view): the captures cannot show Far depth\'s mask on the HUD'], arms
    notes.append(f'HUD in a focus view in {ins} of {n_ok} captures; the pilot looks at the HUD in the headset captures (and the shots)')
    ref = getattr(getattr(c, 'a', None), 'fdref', '') or ''
    if ref:
        pst, pn = fd_pair(arm, ref)
        notes += pn
        if pst:     # rev14: a veto only (NO-GO); fdpair never returns a GO
            c.posthoc = 'fdpair'
            return pst, notes, arms
    return ('PILOT CHECK' if n_ok == 3 else f'PILOT CHECK ({n_ok}/3 captures)'), notes, arms


# fdpair (fable 2026-12-09 night, CHANGED AFTER SEEING DATA 20261209-1228 a2_scout / -1238 / -1708; rev14 2026-12-10 after the
# adversarial review: veto only, a real reference, the camera lists): the objective check next to the pilot's look. The mask
# ([Perception] FarDepthOverlayMask=1) only replaces HOW Quad Views learns which focus-view pixels the overlays drew; the shipped
# way is the HDR pair (mask 0), flown and accepted since 2026-10-13. Quad Views reports what it got, whichever way: "N.NN% of
# the focus view drawn by overlays" every 30 s (both focus views together: the line has no per-eye value, so no per-eye
# comparison is possible). --fdref <arm folder>: the reference start. rev14: it must be a start of the SAME plan (run.json
# scenario equal to the mask start's, e.g. fardepth; an a2scout start is not one), with [Perception] FarDepthOverlayMask=0 in
# its engine-ini-flown.ini (stated, not assumed from an absent key), no "overlay mask on" line, and the same mission; else no
# comparison (a note). Windows are compared only up to the first point where the two starts' camera-mark lists differ (the
# "orbit ..." marks, label and offset since the first mark within FD_PAIR_CAM_S): a line at or after that offset is not
# compared. A window is compared when its line is at the same offset (+- FD_PAIR_ALIGN_S) in both starts, no camera command of
# either start falls in its 30 s (+ FD_PAIR_SETTLE_S after one), both have >= FD_PAIR_SAMPLES samples and both show the HUD
# (>= HUD_FOCUS_PCT). VETO: NO-GO when any compared window differs by more than FD_PAIR_BAD points, or the HUD is in the
# reference's window and not (< HUD_FOCUS_PCT) in the mask's. Otherwise fdpair adds notes only (agreement within FD_PAIR_TOL is
# said); rev14: it never turns the PILOT CHECK into a GO (was: GO with >= FD_PAIR_MIN windows within FD_PAIR_TOL).
# Flown: 1228 a2scout (pair) 0.91 vs 1238 / 1708 mask 0.91 in the one common steady window; 1228 a2scout is not a valid
# reference under rev14 (another plan).
FD_PAIR_ALIGN_S = 3.0
FD_PAIR_SETTLE_S = 2.0
FD_PAIR_SAMPLES = 15
FD_PAIR_MIN = 2
FD_PAIR_TOL = 0.05
FD_PAIR_BAD = 0.15
FD_PAIR_CAM_S = 2.0


def cam_marks(arm):
    """[(offset s since the arm's first mark, label)] of the camera (orbit) marks."""
    mk = rb.marks(arm)
    if not mk:
        return []
    t0 = mk[0][0]
    return [((t - t0).total_seconds(), ' '.join(lab.split())) for t, lab in mk if lab.startswith('orbit')]


def cam_diverge(ca, cb):
    """(offset s where the two camera-mark lists first differ, or None, why)."""
    for (oa, la), (ob, lb) in zip(ca, cb):
        if la != lb or abs(oa - ob) > FD_PAIR_CAM_S:
            return min(oa, ob), f'"{la}" at +{oa:.1f} s vs "{lb}" at +{ob:.1f} s'
    if len(ca) != len(cb):
        x = (ca if len(ca) > len(cb) else cb)[min(len(ca), len(cb))]
        return x[0], f'"{x[1]}" at +{x[0]:.1f} s only in the {"mask" if len(ca) > len(cb) else "reference"} start'
    return None, ''


def fd_windows(arm):
    """[(offset s of the 30 s line since the arm's first mark, pct, samples, steady)]; steady: no camera (orbit) mark
    within the line's 30 s or FD_PAIR_SETTLE_S before them."""
    mk = rb.marks(arm)
    if not mk:
        return []
    t0 = mk[0][0]
    cam = [t for t, lab in mk if lab.startswith('orbit')]
    out = []
    for t, pct, n in qv_coverage(arm):
        lo = t - dt.timedelta(seconds=QV_STATS_S + FD_PAIR_SETTLE_S)
        out.append(((t - t0).total_seconds(), pct, n, not any(lo <= x <= t for x in cam)))
    return out


def flown_mask(arm):
    """The [Perception] FarDepthOverlayMask value of the arm's engine-ini-flown.ini, '' when the key is absent, None without the file.
    rev15: read with exitrule.ini_values (BOM-aware: the rig's engine ini copies are UTF-16 LE; the UTF-8-only read found no key
    in them, so every real reference read '(absent)'). rev16: the FIRST value when the key is repeated (as before rev15;
    ini_values keeps the last), the rev14 parse on the BOM-aware text (exitrule.ini_text)."""
    import exitrule as er
    p = os.path.join(arm, 'engine-ini-flown.ini')
    if not os.path.exists(p):
        return None
    sec = ''
    for l in (er.ini_text(p) or '').splitlines():
        s = l.strip()
        if s.startswith('['):
            sec = s.strip('[]').strip().lower(); continue
        if sec == 'perception' and '=' in s and not s.startswith(';'):
            k, v = s.split('=', 1)
            if k.strip().lower() == 'fardepthoverlaymask':
                return v.split(';')[0].strip()
    return ''


def fd_ref_problem(arm, ref):
    """'' when ref is a valid fdpair reference of the mask start arm (rev14), else why not."""
    name = os.path.basename(os.path.normpath(ref))
    if not os.path.isdir(ref):
        return f'reference start not found: {ref}'
    sa, sb = rb.run_json(arm).get('scenario'), rb.run_json(ref).get('scenario')
    if not sa or sa != sb:
        return f'{name} is not a start of the same plan (run.json scenario {sb!r}, the mask start {sa!r}): not a reference'
    fm = flown_mask(ref)
    if fm != '0':
        return (f'{name}: no engine-ini-flown.ini' if fm is None else
                f'{name}: [Perception] FarDepthOverlayMask={fm or "(absent)"} in its flown ini (need 0)') + ': not a reference'
    if any('overlay mask on (FarDepthOverlayMask=1)' in l for l in rb.lines(rb.qvlog(ref))):
        return f'the reference {name} has the mask on: not a reference'
    ma, mb = mission_of(arm), mission_of(ref)
    if not ma or ma != mb:
        return f'missions differ or not readable ({ma} vs {mb}): not compared'
    return ''


def fd_pair(arm, ref):
    """(veto verdict or None, notes) of the mask start against a mask-off start of the same plan (fdpair above). Veto only."""
    why = fd_ref_problem(arm, ref)
    if why:
        return None, [f'fdpair: {why}']
    dv, dwhy = cam_diverge(cam_marks(arm), cam_marks(ref))
    wa, wb = fd_windows(arm), fd_windows(ref)
    rows, skipped, lost, late = [], [], [], 0
    for oa, pa, na, sa in wa:
        hit = [x for x in wb if abs(x[0] - oa) <= FD_PAIR_ALIGN_S]
        if not hit:
            continue
        if dv is not None and oa >= dv:
            late += 1; continue
        ob, pb, nb, sb = hit[0]
        tag = f'+{oa:.0f} s: mask {pa:.2f} % vs pair {pb:.2f} %'
        if not (sa and sb):
            skipped.append(tag + ' (camera command in the window)')
        elif na < FD_PAIR_SAMPLES or nb < FD_PAIR_SAMPLES:
            skipped.append(tag + f' ({na} / {nb} samples)')
        elif pb >= HUD_FOCUS_PCT and pa < HUD_FOCUS_PCT:
            lost.append(tag)
        elif pa < HUD_FOCUS_PCT or pb < HUD_FOCUS_PCT:
            skipped.append(tag + ' (no HUD in the focus view)')
        else:
            rows.append((oa, pa, pb))
    name = os.path.basename(os.path.normpath(ref))
    notes = [f'fdpair (post-hoc, veto only): check against {name} (same plan, mask off = the HDR pair): windows compared '
             + (', '.join(f'+{o:.0f} s: mask {a:.2f} % vs pair {b:.2f} % ({a - b:+.2f})' for o, a, b in rows) or 'none')
             + (f'; not compared: {"; ".join(skipped)}' if skipped else '')
             + (f'; camera marks diverge at +{dv:.1f} s ({dwhy}): {late} later window(s) not compared' if dv is not None else '; camera marks identical')
             + '; per eye: not available (Quad Views logs both focus views together)']
    bad = [(o, a, b) for o, a, b in rows if abs(a - b) > FD_PAIR_BAD]
    if lost or bad:
        return 'NO-GO (mask coverage differs from the HDR pair)', notes + [
            'fdpair: ' + '; '.join(lost + [f'+{o:.0f} s: {a - b:+.2f} points' for o, a, b in bad]) + f' (limit {FD_PAIR_BAD} points; HUD in the pair but not in the mask counts)']
    agree = len(rows) >= FD_PAIR_MIN and all(abs(a - b) <= FD_PAIR_TOL for _, a, b in rows)
    return None, notes + [f'fdpair: no veto ({len(rows)} window(s) compared' + (f', all within {FD_PAIR_TOL} points' if agree else '')
                          + '): a note only, the pilot check stands (fdpair never makes a GO)']


def mission_of(arm):
    for l in rb.lines(rb.first(os.path.join(arm, 'dcs.log'))):
        if 'loadMission ' in l and '.miz' in l:
            return os.path.basename(l.strip().split('loadMission ', 1)[1].replace('\\', '/'))
    return None


QV_COV_RX = re.compile(r'DCSVR Far depth: \d+ frames, .*?overlay coverage (\d+) frames, ([\d.]+)% of the focus view drawn by overlays \((\d+) samples')
HUD_FOCUS_PCT = 0.25      # % of the focus view drawn by the overlays: the HUD is in it (flown 12-08: 0.6-0.9 % with the F-16 HUD in view, 0.00-0.03 % without)
HUD_FOCUS_MIN = 2         # captures of 3 with the HUD in a focus view (fg.md c3)
QV_STATS_S = 30.0         # Quad Views writes the Far depth line every 30 s, covering the 30 s before it


def qv_log(arm):
    return rb.first(os.path.join(arm, 'qv_Quad-Views-Foveated.log'), *sorted(glob.glob(os.path.join(arm, '**', '*Quad-Views-Foveated*.log'), recursive=True)))


def qv_coverage(arm):
    """[(t, overlay pct, samples)] of Quad Views' 30 s Far depth lines ('2026-12-08 09:08:59 +0100: DCSVR Far depth: ...')."""
    out = []
    for l in rb.lines(qv_log(arm)):
        m = QV_COV_RX.search(l)
        if not m:
            continue
        try:
            t = dt.datetime.strptime(l[:25], '%Y-%m-%d %H:%M:%S %z').astimezone().replace(tzinfo=None)
        except ValueError:
            try:
                t = dt.datetime.strptime(l[:19], '%Y-%m-%d %H:%M:%S')
            except ValueError:
                continue
        out.append((t, float(m.group(2)), int(m.group(3))))
    return out


def hud_in_focus(arm, caps):
    """(captures with the HUD in a focus view or None when not readable, notes). A capture's moment is its done.txt (the rig
    writes it when the capture completes); its coverage is Quad Views' first 30 s line at or after that moment."""
    cov = qv_coverage(arm)
    if not cov:
        return None, ['Quad Views log: ' + (os.path.basename(qv_log(arm)) if qv_log(arm) else 'none in the arm folder')]
    n, rows = 0, []
    for k, d in caps:
        p = os.path.join(d, 'done.txt')
        at = dt.datetime.fromtimestamp(os.path.getmtime(p))
        line = next(((t, pct, s) for t, pct, s in cov if at <= t <= at + dt.timedelta(seconds=QV_STATS_S + 5)), None)
        if line is None:
            rows.append(f'hud{k} at {at:%H:%M:%S}: no Quad Views coverage line within {QV_STATS_S:.0f} s'); continue
        ok = line[2] > 0 and line[1] >= HUD_FOCUS_PCT
        n += ok
        rows.append(f'hud{k} at {at:%H:%M:%S}: overlays drew {line[1]:.2f} % of the focus view ({line[2]} samples, line {line[0]:%H:%M:%S}) -> HUD {"in" if ok else "NOT in"} a focus view')
    return n, ['HUD in a focus view (Quad Views overlay coverage, >= %.2f %%): ' % HUD_FOCUS_PCT + '; '.join(rows)]


# ---------------------------------------------------------------------------------------------------- trim2
VRAM_RX = re.compile(r' vram: DCS uses (\d+) of (\d+) MB local budget')
FIRE_RX = re.compile(r'dxgi trim: #\d+ at flight \+(\d+) s: local usage (\d+) MB')
TRIM2_RX = re.compile(r'dxgi trim: #\d+ \+2 s: local usage [\d.]+ MB \(([+-]?[\d.]+) MB vs before')


def vram_at(tl, t, after=False):
    v = [(s, int(m.group(1))) for s, l in tl for m in [VRAM_RX.search(l)] if m]
    if after:
        x = [p for p in v if p[0] >= t]
        return x[0] if x else None
    x = [p for p in v if p[0] <= t]
    return x[-1] if x else None


def vram_interp(tl, t):
    """DCS's local VRAM use at t, linearly interpolated between the vram lines around it (audit M7: the control's window
    must be the treatment's n..n+10 s exactly). None outside the lines."""
    v = sorted((s, int(m.group(1))) for s, l in tl for m in [VRAM_RX.search(l)] if m)
    for (s0, v0), (s1, v1) in zip(v, v[1:]):
        if s0 <= t <= s1:
            f = (t - s0).total_seconds() / max(1e-9, (s1 - s0).total_seconds())
            return v0 + f * (v1 - v0)
    return None


def r_trim2(c, it):
    on = c.newest(it['name'], 'trim2_on'); ctl = c.newest(it['name'], 'trim2_ctl')
    used = on + ctl
    if not on:
        return 'NO DATA', ['trim2_on not flown'], used
    arm = on[0]
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    tr = [(t, l) for t, l in tl if 'dxgi trim:' in l]
    notes = [l.strip() for _, l in tr[-6:]]
    fire = next(((t, int(m.group(1))) for t, l in tr for m in [FIRE_RX.search(l)] if m), None)
    if not fire:
        return 'NO DATA', notes + ['no "dxgi trim: #k at flight +N s" line ([Dev] TrimAfterFlySec not applied?)'], used
    ft, n = fire
    if n < TRIM_AT_MIN:
        return 'NO DATA', notes + [f'the trim fired at FLY +{n} s, before +{TRIM_AT_MIN} s (DCS\'s own release window): not this design'], used
    d2 = next((float(m.group(1)) for _, l in tr for m in [TRIM2_RX.search(l)] if m), None)
    d10 = next((float(m.group(1)) for _, l in tr for m in [rb.TRIM10.search(l)] if m), None)
    legs = rb.leg_starts(arm)
    pf = rb.perf_p95(tl)
    h, mx, base = rb.hitch_at(pf, ft, legs) if pf else (False, None, None)
    if pf:
        notes.append(f'frame-time p95 within -{rb.HITCH_BEFORE}..+{rb.HITCH_AFTER} s of the trim: max {f3(mx, 1, False)} ms vs median {f3(base, 1, False)} '
                     f'(legs from {len(legs)} FLY time(s); an unmarked perf gap counts as a hitch)')
    # the control: the same FLY offset in the no-trim start
    dctl = None
    if ctl:
        cl = rb.timed(ctl[0], rb.lines(rb.qvlog(ctl[0])))
        cf = rb.leg_starts(ctl[0])
        if any('dxgi trim:' in l for _, l in cl):
            notes.append('control: has "dxgi trim:" lines (TrimAfterFlySec not 0 in the control?)')
        if cf:
            b = vram_interp(cl, cf[0] + dt.timedelta(seconds=n)); a = vram_interp(cl, cf[0] + dt.timedelta(seconds=n + 10))
            if a is not None and b is not None:
                dctl = round(a - b)
                a, b = (None, round(a)), (None, round(b))
                near = [int(m.group(1)) for s, l in cl for m in [VRAM_RX.search(l)] if m and cf[0] + dt.timedelta(seconds=n - 30) <= s <= cf[0] + dt.timedelta(seconds=n + 30)]
                notes.append(f'control at FLY +{n}..+{n + 10} s: {b[1]} -> {a[1]} MB ({dctl:+d} MB); range FLY +{n - 30}..+{n + 30} s: '
                             f'{min(near) if near else "-"}..{max(near) if near else "-"} MB')
        if dctl is None:
            notes.append('control: no FLY time or no vram lines around the matched window')
    else:
        notes.append('control start trim2_ctl not flown')
    fl = legs[0] if legs else None
    if fl:
        b = vram_at(tl, ft); a = vram_at(tl, ft + dt.timedelta(seconds=10), after=True)
        if a and b:
            notes.append(f'trim start, vram lines around the call: {b[1]} -> {a[1]} MB ({a[1] - b[1]:+d})')
    if h:
        return 'KILL', notes + ['a hitch at the trim'], used
    if d2 is None or d10 is None:
        return 'NO DATA', notes + ['no "+2 s" or "+10 s: local usage" line'], used
    if mx is None:
        return 'NO DATA', notes + ['no perf line around the trim: no hitch is not shown'], used
    if dctl is None:
        return 'NO DATA', notes + [f'+2 s {d2:+.0f} MB, +10 s {d10:+.0f} MB, but no matched control window'], used
    net = d10 - dctl
    notes.append(f'+2 s {d2:+.0f} MB; +10 s {d10:+.0f} MB; control {dctl:+d} MB; net {net:+.0f} MB (pass: +2 s and net <= {TRIM_PASS:.0f} MB)')
    if d2 <= TRIM_PASS and net <= TRIM_PASS:
        return 'PASS', notes, used
    if d2 > TRIM_KILL and net > TRIM_KILL:
        return 'KILL', notes + ['the trim frees nothing beyond what DCS does itself'], used
    return 'NOT RESOLVED', notes + [f'between PASS (<= {TRIM_PASS:.0f} MB) and KILL (> {TRIM_KILL:.0f} MB) (live-ready 2026-12-08: was REPORT)'], used


# ---------------------------------------------------------------------------------------------------- exits
def arm_end(arm):
    mk = rb.marks(arm)
    p = os.path.join(arm, 'dcs.log')
    t = [mk[-1][0]] if mk else []
    if os.path.exists(p):
        t.append(dt.datetime.fromtimestamp(os.path.getmtime(p)))
    return max(t) if t else None


def steps_notes(c, arm):
    p = os.path.join(c.rig, 'steps.log')
    name = os.path.basename(arm)
    keys = ('DCS did not close in 90 s: killed', 'DCS closed normally', 'DCS EXIT NOT CLEAN', 'DCS exit clean', 'DCS exit code', 'DCS CRASH file')
    return [l.strip() for l in rb.lines(p) if f' {name} ' in l and any(k in l for k in keys)]


def exit_state(c, arm):
    """dict: clean (dcs.log ends with '=== Log closed.'), last line, crash files in the window, killed, run.json flags,
    the Cheeky crash-log section of this process."""
    ls = [l for l in rb.lines(os.path.join(arm, 'dcs.log')) if l.strip()]
    rj = rb.run_json(arm)
    st = rj.get('started'); start = rb.naive(st) if st else None
    end = arm_end(arm)
    crash = []
    for d in (arm, c.a.dcs_logs):
        for pat in ('dcs*.crash', '*.dmp'):
            for p in glob.glob(os.path.join(d, pat)) + (glob.glob(os.path.join(d, '**', pat), recursive=True) if d == arm else []):
                m = dt.datetime.fromtimestamp(os.path.getmtime(p))
                if d == arm or (start and end and start <= m <= end + dt.timedelta(seconds=EXIT_GRACE_S)):
                    crash.append(f'{os.path.basename(p)} {m:%H:%M:%S}')
    crash = sorted(set(crash))
    sn = steps_notes(c, arm)
    killed = any('did not close in 90 s: killed' in l for l in sn) or rj.get('exitKilled') is True
    ck, other = None, []
    pid = rj.get('pid')
    for p in glob.glob(os.path.join(arm, 'cheeky', 'CheekyFoveatedDLSS_crash*.log')):
        sec, keep = [], False
        for l in rb.lines(p):
            if l.startswith('=== '):
                keep = pid is not None and f'process {pid} ' in l
                if keep:
                    sec = [l]
                continue
            if keep:
                sec.append(l)
        if sec:
            kinds = [l for l in sec[1:] if 'EXCEPTION' in l and ('first_chance' in l or 'second_chance' in l or 'unhandled' in l.lower())]
            other = [l for l in sec[1:] if re.search(r'second_chance|unhandled|crash', l, re.I)]
            ck = f'{sec[0].strip("= ")}: {sum(1 for l in kinds if "first_chance" in l)} first-chance exception(s)' + (f', {len(other)} other' if other else '')
    forgot = [l.strip()[:200] for l in rb2.cheeky_lines(arm) if 'DCS deferred DX11 DLSS shutdown1: forgot' in l]
    return dict(has_log=bool(ls), clean=bool(ls) and '=== Log closed' in ls[-1], last=(ls[-1].strip()[:160] if ls else ''), crash=crash, killed=killed,
                steps=sn, rj={k: rj.get(k) for k in ('exitCrash', 'exitKilled', 'exitCode', 'crash') if k in rj}, cheeky=ck, cheeky_bad=other,
                forgot=forgot)


def r_exit(c, it):
    """exit_1 .. exit_3 (block 3 rig): PASS needs every exit clean; any FAIL fails; a missing one: NO DATA. Older plans:
    the single arm 'exitcheck'."""
    names = [x['name'] for x in it.get('arms', [])] or ['exitcheck']
    arms = [y for n in names for y in c.newest(it['name'], n)]
    notes = []
    # every arm of the round, for the record
    if os.path.isdir(c.rig):
        notes += ['| arm | dcs.log end | rig | crash files |', '|---|---|---|---|']
        for d in sorted(x for x in os.listdir(c.rig) if os.path.isdir(os.path.join(c.rig, x)) and re.search(r'_\d{4}-\d{4}_(on|off)$', x)):
            x = exit_state(c, os.path.join(c.rig, d))
            notes.append(f'| {d} | {"closed" if x["clean"] else "NOT CLOSED: " + x["last"][-90:] if x["has_log"] else "no dcs.log"} | '
                         f'{"killed after 90 s" if x["killed"] else "closed" if x["steps"] else "-"} | {", ".join(x["crash"]) or "-"} |')
    if not arms:
        return 'NO DATA', ['no exitcheck arm folder'] + notes, []
    if len(arms) > 1 or len(it.get('arms', [])) > 1:
        res = [(a_, r_exit_one(c, a_)) for a_ in arms]
        out = []
        for a_, (st, hd) in res:
            out.append(f'**{os.path.basename(a_)}: {st}**'); out += hd
        want = len(it.get('arms', [])) or len(arms)
        if any(st == 'FAIL' for _, (st, _) in res):
            return 'FAIL', out + [f'not clean: {", ".join(os.path.basename(a_) for a_, (st, _) in res if st == "FAIL")}'] + notes, arms
        nr = [a_ for a_, (st, _) in res if st == 'NOT RESOLVED']
        if nr and len(res) >= want and all(st in ('PASS', 'NOT RESOLVED') for _, (st, _) in res):
            return 'NOT RESOLVED', out + [f'exit not proven clean: {", ".join(os.path.basename(a_) for a_ in nr)} (rev2: PASS needs all {want} exits '
                                          f'shown clean)'] + notes, arms
        if len(res) < want or any(st != 'PASS' for _, (st, _) in res):
            return 'NO DATA', out + [f'{sum(1 for _, (st, _) in res if st == "PASS")} of {want} exits clean and read: PASS needs all {want}'] + notes, arms
        return 'PASS', out + [f'all {want} exits clean'] + notes, arms
    st, hd = r_exit_one(c, arms[0])
    return st, hd + notes, arms


def r_exit_one(c, arm):
    """(PASS / FAIL / NOT RESOLVED / NO DATA, notes) of one exit. rev2: exitrule 'unresolved' -> NOT RESOLVED, never PASS."""
    notes = []
    x = exit_state(c, arm)
    head = [f'dcs.log last line: {x["last"] or "none"}', f'crash files ({os.path.basename(c.a.dcs_logs)} between the start and the end + {EXIT_GRACE_S // 60} min, '
            f'and the arm folder): {", ".join(x["crash"]) or "none"} (dcs.log-*.zip is written on every exit: not evidence)',
            f'rig notes: {" | ".join(x["steps"]) or "none"}', f'run.json: {x["rj"] or "no exit fields (runner before the block 3 edit)"}',
            f'Cheeky crash log, this process: {x["cheeky"] or "no section"} (a first-chance exception at exit is in every block 2 flight, clean exits too: '
            f'not crash evidence)']
    head.append('positive sign (not required): Cheeky forgot the DLSS features at shutdown1: ' + x['forgot'][-1] if x['forgot'] else
                'no "DCS deferred DX11 DLSS shutdown1: forgot" line in the Cheeky log of this start (not required)')
    if x['rj'].get('exitCrash') is not None and bool(x['rj']['exitCrash']) == x['clean']:
        head.append('CROSS-CHECK MISMATCH: run.json exitCrash disagrees with the dcs.log tail')
    if not x['has_log']:
        return 'NO DATA', head + ['no dcs.log in the arm folder'] + notes
    # exit1 (2026-12-09, changed after seeing data): the shared rule (exitrule.judge): evidence (crash file / dump / WER,
    # killed, exit hang incl. "rendering thread is stopping unexpectedly long time") or an open dcs.log while the same-mission
    # control arms close theirs (an exit arm counts as engaged: the whole profile is the lever); an open log alone is reported.
    import exitrule as er
    j = er.judge(arm, c.rig, c.a.dcs_logs, run=c.a.run)
    head += j['notes']
    why = list(j['kill'])
    if x['cheeky_bad']:
        why.append('Cheeky crash log: ' + x['cheeky_bad'][0][:120])
    if why:
        return 'FAIL', head + ['not clean: ' + '; '.join(why)] + notes
    if j['verdict'] == 'unresolved':     # rev2: no evidence, but its absence is not shown -> not a clean PASS
        return 'NOT RESOLVED', head + [f'exit not proven clean ({"; ".join(j.get("unresolved") or ["exitrule: unresolved"])}): NOT RESOLVED, '
                                       'not PASS (exitrule rev1: a clean exit needs the "DCS closed normally" note of the rig, a readable WER log '
                                       'and the start time)'] + notes
    return 'PASS', head + notes


# ---------------------------------------------------------------------------------------------------- main
LABEL = {'vbpin': 'VB pin at creation (2 starts, 8 pairs each)', 'a2scout': 'A2 scout: arm C 3 min, the cadence mix (gates a2slots)', 'a2slots': 'A2 free cadence slots (C B B C)', 'a2c': 'A2 C reference (old plans only)',
         'a1worker': 'A1 transport worker across starts (pooled)', 'a1live': 'A1 transport worker, live ABBA (1 start)',
         'emptyskip2': 'EmptySkip v2 after the watch fix (optional)', 'fardepth': 'D Far depth mask + OpenXR captures',
         'trim2': 'H Trim at FLY +180 s vs control', 'exitcheck': 'DCS exit (Shutdown1 fix), 3 exits'}
ON_HEAVY = ('vbpin', 'emptyskip2', 'a1worker', 'a1live')


def r_a2c(c, it):
    arms = c.newest(it['name'], 'a2_c')
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    return 'REPORT', ['the C reference start: read inside a2slots (step sd)'], arms


FD_CAP_S = 60.0     # a fardepth window shot older than this at the snapshot must have its complete OpenXR capture


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py). --arm-name names the arm.
      a2scout     FLY, marks, perf fresh, fps >= 16; OFXR flight log records; cadence seconds (adaptive_throughput result=6)
                  in the closed "win k a2 scout" windows (else the scene mix cannot be read).
      a2slots     as a2scout for "win k a2 <b|c>", plus the configured records of the arm (B: 40 and 42 present; C: both
                  absent; 41 a=0 present), as the final read's key check.
      fardepth    FLY, marks, perf fresh, fps >= 16; "far depth: overlay mask on (FarDepthOverlayMask=1)" seen; once a
                  "far depth: frames" line exists its frames > 0; every window shot hudK.png older than FD_CAP_S has its
                  complete headset capture tap\\capNN_hudK\\done.txt.
      trim2       FLY, marks, perf fresh, fps >= 16; vram lines present; trim2_ctl: no "dxgi trim:" line; trim2_on (watchdog
                  after FLY + 230 s): the "dxgi trim: #k at flight +N s" line with N >= TRIM_AT_MIN."""
    import early
    a = early.args(argv)
    arm, name, item = a.arm, a.arm_name, a.item
    probs, info = early.common(arm, a.min_fps)
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    if item in ('a2scout', 'a2slots'):
        word = 'scout' if item == 'a2scout' else (name[3:4] if name.startswith('a2_') else '')
        if word not in ('scout', 'a', 'b', 'c'):
            return early.finish(probs + [f'arm name {name!r}: not an a2 start'], info)
        recs = rb2.records(arm)
        if not recs:
            probs.append('no OFXR flight log records: the cadence and the configured keys cannot be read')
            return early.finish(probs, info)
        wins = [(s, e) for _, s, e, _ in early.blocks_so_far(arm, rf'^win \d+ a2 (?P<w>{word})$', SETTLE)]
        cs = [t for t, f in rb.cadence_seconds(arm) if any(s <= t <= e for s, e in wins)]
        if wins and not cs:
            probs.append(f'no cadence second (OFXR adaptive_throughput result=6) in {len(wins)} closed window(s)')
        elif wins:
            info.append(f'{len(cs)} cadence seconds in {len(wins)} closed window(s)')
        if word in ('a', 'b', 'c'):
            want = {'a': {40: True, 42: False}, 'b': {40: True, 42: True}, 'c': {40: False, 42: False}}[word]
            conf = {k: any(op == 'adaptive_switch' and r == k and x == 0 for _, op, r, x, _, _ in recs) for k in (40, 41, 42)}
            bad = [f'{k}={"present" if conf[k] else "absent"}' for k, v in want.items() if conf[k] != v]
            if not conf[41]:
                bad.append('41 a=0 absent (frame_contract)')
            if bad:
                probs.append(f'OFXR configured records do not match arm {word.upper()} (record {", ".join(bad)}): keys not confirmed')
    elif item == 'fardepth':
        ls = [l for _, l in tl if 'far depth:' in l]
        if not any('far depth: overlay mask on (FarDepthOverlayMask=1)' in l for l in ls):
            probs.append('no "far depth: overlay mask on (FarDepthOverlayMask=1)" line: the mask is not on')
        fr = [int(m.group(1)) for l in ls for m in [re.search(r'far depth: frames (\d+)', l)] if m]
        if fr and max(fr) == 0:
            probs.append('Far depth idle (frames 0): the mask is not exercised')
        run, now = early.run_dir(arm), early.now_of(arm)
        for png in sorted(glob.glob(os.path.join(run, 'hud*.png'))):
            k = re.sub(r'\D', '', os.path.basename(png))
            age = (now - dt.datetime.fromtimestamp(os.path.getmtime(png))).total_seconds() if now else 0
            if age < FD_CAP_S:
                continue
            if not any(os.path.exists(os.path.join(c, 'done.txt')) for c in glob.glob(os.path.join(run, 'tap', f'cap*_hud{k}'))):
                probs.append(f'hud{k}: window shot {age:.0f} s old, no complete headset capture (tap\\capNN_hud{k}\\done.txt)')
    elif item == 'trim2':
        if not any(VRAM_RX.search(l) for _, l in tl):
            probs.append('no " vram: DCS uses" line: the VRAM cannot be read')
        tr = [l for _, l in tl if 'dxgi trim:' in l]
        if name == 'trim2_ctl' and tr:
            probs.append(f'{len(tr)} "dxgi trim:" line(s) in the control start: TrimAfterFlySec is not 0')
        if name == 'trim2_on':
            fire = next((int(m.group(1)) for l in tr for m in [FIRE_RX.search(l)] if m), None)
            if fire is None:
                probs.append('no "dxgi trim: #k at flight +N s" line by the watchdog ([Dev] TrimAfterFlySec not applied?)')
            elif fire < TRIM_AT_MIN:
                probs.append(f'the trim fired at FLY +{fire} s, before +{TRIM_AT_MIN} s: not this design')
            else:
                info.append(f'trim fired at FLY +{fire} s')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan3.json'))
    ap.add_argument('--block1-run', default='')
    ap.add_argument('--block2-run', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--step0', default='')     # scout2: tools\fgpace\step0.py (default: next to --judder, then --repo)
    ap.add_argument('--scout-run', default='')  # rev14: a2slots' model check, the round of the a2scout start when not in --run
    ap.add_argument('--dcs-logs', default=DCS_LOGS)
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-block3.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = rb2.Ctx2(a)
    fn = {'vbpin': r_vbpin, 'a2scout': r_a2scout, 'a2slots': r_a2, 'a2c': r_a2c, 'a1worker': r_a1, 'a1live': r_a1live, 'emptyskip2': r_es2,
          'fardepth': r_fardepth, 'trim2': r_trim2, 'exitcheck': r_exit}
    rows, body = [], []
    for it in plan['blocks']['block3']['items']:
        c.older = []
        c.posthoc = None
        own = [y for x in it.get('arms', []) for y in c.newest(it['name'], x['name'])] if not a.substitute else []
        if it.get('optional') and not own and not a.substitute:
            rows.append(f'| {it["name"]} | {LABEL.get(it["name"], "")} | NOT FLOWN (optional) | 0 |')
            continue
        st_rule = None
        c.nr_lost = []          # rev16: [(arm, latch)] of a device-lost DLSS 5 latch KILL (r_a1live, r_a1)
        try:
            st, notes, arms = fn[it['name']](c, it)
            st_rule = st                # rev15 (as readout_refly): the post-hoc rule is named only while its verdict stands
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes, arms = 'ERROR', [f'{type(e).__name__}: {e}'], []
            c.posthoc = None
        errs = rb.arm_errors(sorted(set(arms) | set(own)))
        for arm, e in errs:
            notes.insert(0, f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        # rev16: a device-lost DLSS 5 latch KILL stands through the rig's errors only under the shared rule (rb2.nr_keep_through)
        if not rb2.nr_kill_through(st, errs, notes, c.nr_lost, c.a.dcs_logs):      # rev18: the reader's --dcs-logs
            st = rb.aborted_status(st, errs, notes, judges_exit=(it['name'] == 'exitcheck'))
        notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
        if a.heavy_mission and it['name'] in ON_HEAVY:
            for arm in sorted(set(own)):
                flown = next((m.group(1).strip() for l in rb.lines(os.path.join(arm, 'dcs.log')) for m in [re.search(r'Dispatcher \(Main\): loadMission (.+)$', l)] if m), '')
                if flown and os.path.basename(flown).lower() != os.path.basename(a.heavy_mission).lower():
                    notes.insert(0, f'{os.path.basename(arm)} flew {os.path.basename(flown)}, not the heavy mission'); st = 'NO DATA'
        notes += list(dict.fromkeys(c.older))
        if c.posthoc and st != st_rule:
            notes.append(f'post-hoc rule {c.posthoc} gave {st_rule}; the final verdict {st} comes from the rules after it')
            c.posthoc = None
        rows.append(f'| {it["name"]} | {LABEL.get(it["name"], "")} | **{st}** | {len(set(arms))} |')
        body.append(f'### {it["name"]}: {LABEL.get(it["name"], "")} -> {st}\n')
        if c.posthoc:       # rev14: the post-hoc rule that decided the verdict is named at the head of the item
            body.append(f'post-hoc rule: {c.posthoc}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out block3: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block3.py; tools of {a.repo}.' +
          (f' DRY RUN: every arm read from {a.substitute}.' if a.substitute else ''), '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body + \
         ['## Commands run', ''] + ['- ' + x for x in c.cmds] + ['']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
