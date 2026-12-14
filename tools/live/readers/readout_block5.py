"""Read-out of block 5 (2026-12-09, method audit): in-start ABBA items on live keys (gen-block5.ps1): submit (L2, the d3d11
submission thread), mtlock (L1), k2trees (L3), srvspan (L4), cum_ramp / cum_move (L5, the cumulative A/B in the pilot
regime; cum_heavy, 2026-12-10: the same set FG off in the CPU-bound heavy scene, the gain verdict), g13b (L6). Read only; standard library; the helpers of readout_block1.py (rb), readout_block2.py (rb2),
readout_block3.py (rb3) and readout_block4.py (r4).

  py -3 -I readout_block5.py --run <go-fgdiag runs\\<stamp> folder> [--repo <checkout>] [--plan plan5.json] [--out <file.md>]

Per start: marks "aa 1" "aa 2" (the A/A preamble, no key change) and "block k off|on" (A = lever off, B = on, in the order
off on on off on off off on ...). Endpoints per block (both printed, the verdict names which one it stands on):
  frame interval   mean of 1000 / fps over the "perf:" lines of the block (settle SETTLE s dropped), the endpoint of the
                   levers that move work to another thread (the render thread's own CPU time falls by construction);
  render thread    RT_LABEL: rt_us/f of the payload's "small exact2" lines = QueryThreadCycleTime of the render thread
                   (native/dcsqvcull small_exact.h:105): every cycle the thread burns, INCLUDING its spin in the logic /
                   render barrier (Visualizer FUN_1800babc0, ~19 % of its samples). Not "own work", not a bound test.
Bound: the frame interval is the endpoint: a gain in it means the render thread bounded the frame in this scene (the verdict
holds under a render bound); no gain is read as "no effect or logic / GPU bound" and the WPR capture (barrier share,
wpr-readout.ps1 with the barrier spin excluded) tells which. Cycles lower with the interval not following is CYCLES_ONLY with the
NOT_A_WIN wording (readout_factorial.py uses the same three constants). GPU use >= GPU_BOUND (90 %) is printed as a GPU bound.
DCS's own "render waits for logic" timer (Visualizer sync +0x47c / +0x480) cannot be read without a new hook: follow-up for the
dev agent (named in every start's notes).
A/A pool: every start's "aa 1" / "aa 2" windows of this run are pooled into the G11-style instrument table (readout_aa_pool.py:
launch means, within- and between-launch sd, MDE; DCS in front by the dirty rule), appended to the summary.
Rules (LIVE_READY.md / RUNNER_PLAN.md have the reasons; every threshold is written before the flight):
  every item  NO DATA: no arm, no marks, fewer than MIN_PAIRS clean ABBA pairs. INVALID: the A/A windows differ by more than
              the PRIMARY metric's limit (frame interval AA_FT_MS 0.50; k2trees, whose endpoint is the render-thread cycles
              under a 30 fps cap: AA_RT_MS 0.30 on rt_us/f), or one is dirty (user active, other processes, governor, DCS not
              in front: rb2.dirty) -- the start drifted, nothing is judged; INVALID too when the primary metric is missing in an
              A/A window (review rev1 #19: no rt_us/f line is not a 0.0 drift). aa1 (2026-12-09, as readout_factorial.py fact2):
              the SECONDARY metric's A/A drift is reported and only labels it "noisy, not judged" (no CYCLES ONLY verdict, no
              rt condition in the cum GO), it never makes a start INVALID. A pair with a dirty
              block is dropped; drops are counted per cause and per state; drops of one cause that differ by 2 or more between
              the states make the item NOT RESOLVED (the lever causes them). The quad contrast (mean of the 2 B blocks - mean of
              the 2 A blocks of 4 consecutive blocks) is printed next to the pair contrast; they must agree in sign for a verdict.
              Exit: every start's exit state is read with the shared exit1 rule (exitrule.py, 2026-12-09, changed after
              seeing data): a bad exit (crash / dump / WER evidence, killed, exit hang, or an open dcs.log with the lever
              engaged at exit while same-mission controls close theirs) is a KILL for a lever item; an open dcs.log alone is
              reported with its baseline.
              rev2 (2026-12-09 evening, follows exitrule rev1; not changed after seeing a block 5 exit): an exit exitrule reads
              'unresolved' (no evidence, but its absence is not shown: no rig "DCS closed normally" note, WER not readable, no
              run.json start time) is printed as "exit not proven clean (reason)" in every item. Where the pre-registered
              rule makes the exit part of the verdict - submit (GO needs "a good exit") and cum_* (KILL on a bad exit; both
              GO forms) - a GO it would give is capped at NOT RESOLVED. mtlock, srvspan, g13b (REPORT items): the note
              only, no verdict change. NO-GO / KILL / INVALID / NOT RESOLVED / RENDER-THREAD CYCLES ONLY are not clean passes
              and are left as they are.
              rev3 (2026-12-09 night, review 2; not changed after seeing a block 5 exit): the exit is read FIRST, for every
              item, and its evidence is always printed. A bad exit (exitrule 'kill') of a LEVER item is its verdict whatever
              the statistics say (also over a foreground confound, a drop skew, missing data, too few pairs or an invalid
              A/A: a crash is never hidden as NOT RESOLVED / NO DATA / INVALID): submit -> NO-GO (its rule: "or a bad exit"),
              k2trees -> KILL (the every-item rule; it was ignored there before), cum_* -> KILL. The verdict the read-out
              alone would give is printed next to it. As k2trees now reads the exit, its GO is capped at NOT RESOLVED on an
              'unresolved' exit like submit's and cum_*'s (EXIT_GATED). An arm without dcs.log reads 'unresolved' in exitrule rev3 (was
              'nolog', which passed silently here): "exit not proven clean (no dcs.log ...)", a GO capped as above.
              rev4 (2026-12-09 night, review 3; not changed after seeing a block 5 exit): a lever item whose exit is a KILL
              keeps its bad-exit verdict when the rig's only errors are "DCS crashed during the flight", "DCS exited during the
              mission load" or "not running at stop" (exitrule.split_rig_errors; was: NO DATA (aborted)), and a missing or
              other mission line does not override it (a crash before loadMission has none); the note is printed. Other rig
              errors (VRAM gate, watchdog, ...) stay NO DATA. A read-out that raises on such an arm gives the bad-exit verdict
              with the exception in the notes.
              rev5 (2026-12-09 night, exitrule REVIEW 4; not changed after seeing a block 5 exit): the rig's errors are split by
              exitrule.split_rig_errors(errs, dcs_logs) (+ "DCS is gone ..."; frozen / awake / VR start failed only with hard
              evidence). Before the lever (exitrule rev8 rule, crashed_before_lever; the item's keys from plan5.json "keys" +
              START_KEYS, module defaults KEY_DEFAULTS): ONLY a KILL of a lever item whose run.json error is "DCS exited during
              the mission load", with every lever key off in the flown ini and no live-writes.tsv line for the lever's ini, is
              NO DATA "crashed before the lever was switched" with the evidence printed; any other KILL stands (not NO DATA,
              not hidden). A read-out exception still collects the item's arms, so the
              rig error and the exit notes are not lost.
              Mission: the census items (k2trees, cum_*, g13b) must have flown MISSION[name] (dcs.log loadMission, else NO
              DATA); the heavy items (submit, mtlock, srvspan) get NO mission check: --heavy-mission is accepted (the runner
              passes it) and not used.
  submit      GO: one-sided 95 % upper bound of B - A frame interval < 0 AND mean <= SUBMIT_GAIN_MS (-0.5), the render thread
              bounds the frame, "d3d submit: ENGAGED" printed, no "KILLED" / "not installed", images A vs B the same within
              the noise (3 ... per state: 1 capture of 2 frames per state, frame 0 vs 1 is the A/A control), a good exit.
              NO-GO: the two-sided 95 % interval entirely above SUBMIT_NOGO_MS (-0.2), or "KILLED", or an image difference, or a
              bad exit. INVALID: "not installed" (the lever was inert). Else NOT RESOLVED. Also printed: the worker's own line
              "render thread X ms/frame, worker Y ms/frame" and fps (must not fall: B fps >= A fps - 1 %).
              Engagement (r9c, key SubmitThreadPause, INVERTED: 0 = engaged): the "d3d submit: SWITCH seq=n state=ENGAGED|PAUSED"
              lines give the window's state; every clean B block must be ENGAGED and every clean A block PAUSED, from its
              settled start to the state-check end (audit1: rb.state_end, 2 s before the next mark and before the next key
              write); no SWITCH line at all or a block in the wrong state = INVALID (the key did not act).
              Reported: the "d3d submit: mtlock probe:" lines (MtLockBench=1, L1 measure only: the lock pair's cold median).
  k2trees     cpu.md L3 (r9c: "Faster distant trees" BillboardVbSpread 256 + BillboardPack 272 vs both 0, hot-switched; it was
              TreesByLimit 0 / 2 = observe, which changed nothing). INVALID when the lever was inert: a clean B block without
              a "vb spread:" window line with stride > 0, spread draws > 0 and packed > 0, a clean A block with a stride > 0
              line, or a "vb spread: OFF for this session" / refused / not applied line. GO (TreesByLimit default on): render
              thread B - A mean >= K2_GO_RT_MS (+0.5) with the one-sided lower bound above 0. NO-GO (close N4): one-sided upper
              bound <= K2_CLOSE_RT_MS (+0.2). KILL: a bad exit (the every-item rule, rev3). Else NOT RESOLVED. >= 8 clean
              pairs.
  cum_*       GO (the set): upper bounds of frame interval AND render thread < 0 and the FG cadence not lower (subs per app
              frame B >= A - 3 %). KILL: the interval's one-sided lower bound above 0. RENDER-THREAD CYCLES ONLY when only the
              render thread's bound is below 0 (not a win). Else NOT RESOLVED. The GPU p95 frame time (perf ft p95) is printed.
              cap1 (2026-12-09): these rules hold for an UNCAPPED start only. cum_* fly the pilot FG regime (adaptive cadence):
              k2trees on the same ramp was capped in 519 of 520 perf lines ("capped 30.0 fps = 90/3"), the 1208 low flight at
              90/2 in 96 of 116: under the cap the frame interval is the cadence, so "interval upper bound < 0" is unreachable
              by construction. When the A/A is capped (capcheck.cap_check: > 50 % of its perf lines capped, render thread under
              90 % busy) the item is read on the HEADROOM the cap leaves (the k2trees precedent), written before any cum flight:
                validity   A/A on the render-thread cycles (AA_RT_MS 0.30), the primary metric under the cap;
                GO (headroom under the FG cap)  render-thread cycles B - A one-sided upper bound < 0 AND DCS GPU busy per app
                           frame (GPU use x interval) B - A one-sided upper bound < CUM_GPU_NI_MS (+0.25: the set must not
                           buy CPU with GPU) AND the adaptive 3X share not higher (B - A <= CUM_3X_GUARD, 3 points) AND the
                           FG cadence (subs per app frame) not lower AND the frame interval not slower (lower bound <= 0)
                           AND pair / quad agree on the render-thread cycles (review rev1 #17: not on the ~0 frame interval).
                           A guard without data (no OFXR cadence records, no present events) is not passed: NOT RESOLVED
                           (review rev1 #17; uncapped too). The levers then ship as "headroom"; a frame-interval gain under
                           adaptive FG shows as a lower 3X share (printed).
                KILL       the frame interval's or the render-thread cycles' one-sided lower bound above 0 (slower), or a bad exit.
                else NOT RESOLVED (the levers stay "exact, not slower").
              The headroom table (rt busy %, DCS GPU busy ms, ft p95, capped share, 1X / 2X / 3X share) is printed in both cases.
              rev10 (review 9): INVALID, before the pairs, when the set's engagement is missing over the whole start
              (cum_engagement: the --early checks again): "d3d submit: ENGAGED" and no "not installed"; every clean block in its
              SWITCH state; Cheeky lines cut to this start (rb2.cheeky_cut) with "DCS Control live reload: applied
              DcsTransportWorker=<v>" putting every clean block in its state. The note names the lever that did not act.
              rev11 (review 10): "applied" only says the key was read; the worker must also RUN: per clean block the last
              "DCS transport worker engaged" / "not used: <reason>" line at or before its start (B engaged, A "not used: key
              off" or no engaged since), focus-evaluation lines inside every B window and none inside A; any "stopped for this
              session" / "deferred done waiter gave up" line -> INVALID. On / off values from plan5.json keys, the start value
              from cheeky-ini-flown.ini.
              rev12 (2026-12-09 night, review 11; RULE CHANGE written before any cum flight: no cum_* start has flown with the
              worker lever). Two faults of rev11: its failure pattern ("stopped for this session" anywhere in the line) also
              matched Cheeky's DLSS 5 latch ("DLSS-NR stopped for this session ..."), which is not the worker; and a worker that
              failed was INVALID ("the lever did not act"), so a lever that breaks while it runs read as "no result" instead of
              as a failed lever. Now, aligned with a1live (readout_block3.r_a1live: a give-up / stop line is a KILL, worded
              "kill: <line>"):
                worker failure lines = the worker's OWN strings only (CK_WFAIL_RX, from Cheeky's source: "DCS transport worker
                  stopped for this session: ...", "DCS transport worker: a deferred done waiter gave up after ...", "DCS
                  transport worker not used: stopped after a failure on the worker; ...");
                inside the blocks (from the first "block k" mark to the end of the last block: the mark after it, or the end
                  of the log when the start was cut there) -> KILL "kill: <line>", read before the A/A and engagement gates
                  (a failure is never hidden as INVALID / NO DATA), the block named (the worker logs these lines only while it
                  is used, so a line in an A block is the preceding B block's work, or the worker running where it must not);
                outside the blocks (A/A, settle, post, exit) -> a note only;
                a DLSS 5 / DLSS-NR latch line ("DLSS-NR stopped for this session ...", Cheeky's DLSS 5 failure latch) -> a note
                  under its own name, where it fell (it is not the worker; A and B blocks after it both run without DLSS 5).
              A start the in-flight watchdog aborted on such a failure keeps the KILL (main(): the watchdog error alone does not
              turn it into INVALID (watchdog)).
              rev13 (2026-12-09 night, review 12; RULE CHANGE written before any cum flight). The patterns are the shared ones
              (cheeky_lines.py, also used by readout_block2 / readout_block3 / readout_factorial):
                the last block's end: a block whose mark is the arm's last mark (the start was cut inside it, e.g. a watchdog
                  abort) ends at the earliest of the watchdog snapshot's "early-now" (<arm>\\early\\marks.tsv), run.json
                  "watchdog" "at" of an abort (exit 3) and the rig's "FAILED:" line of the arm in steps.log, when one lies
                  after the block's mark (was: open to the end of the Cheeky cut, the last mark + 180 s, so DCS's shutdown
                  lines fell inside the blocks); none -> open as before;
                a watchdog abort keeps the KILL only when the watchdog's error names the worker failure ("Cheeky transport
                  worker failed inside the blocks" or a worker failure line); any other watchdog reason -> INVALID (watchdog);
                a "deferred done waiter gave up after N s" line is logged by the worker's ~1 s line once the waiter ran N s:
                  one outside the blocks up to N + 5 s (N = 60 in the build) after the end of a B block is a KILL attributed
                  to that B block; one inside an A block names the B block it may come from;
                  rev15 (wording only, verdicts unchanged): the worker's ~1 s line runs only while the worker is used, so the
                  give-up line is logged at the next key-on period (a B block, "post on"), never inside an A block in a real
                  log; the KILL names "a B block up to N s before" as the waiter's possible source, not one block;
                a DLSS 5 (DLSS-NR) latch line inside the blocks: only the blocks fully before the latch's block are judged
                  (A and B after it run without DLSS 5); fewer clean pairs than the item's minimum then -> NOT RESOLVED naming
                  the latch, KILL when the latch line's result or deviceRemovedReason is a device-lost code (dcs_nr_device_lost:
                  0x887A0005 / 06 / 07 / 20); enough pairs -> judged on them, the latch named;
                  rev14 (2026-12-10, the user's decision on the last fix round): a latch line with a device-lost code inside
                  the blocks is a KILL in EVERY case, read before the A/A and the pairs, whatever the blocks before it show
                  (was: KILL only when too few pairs were left); a latch without a device-lost code keeps the rule above;
                  rev15 (2026-12-10): that device-lost KILL stands through the rig's / watchdog's errors (main(), flag
                  c.nr_kill), as the worker KILL does (was: the rig's errors turned it into NO DATA / INVALID (watchdog));
                  rev16 (2026-12-10, the user's decisions on review 14): ONE rule with block3 a1live / a1worker and refly
                  (rb2.nr_latch_in on rb2.block_spans, rb2.nr_keep_through): the latch is read before the worker-KILL return
                  (a worker KILL with a device-lost latch keeps both flags); the device-lost KILL survives an error only when
                  the latch came before the error time (the earliest of the rig's FAILED line, watchdog "at" / "early-now" of
                  an abort, a crash file, the rig's "closing DCS" note; else run.json closeStarted); a VRAM gate / guard
                  error is never overridden (NO DATA (VRAM) stands, the latch named in a note);
                the KILL note: "KILL for the set: the worker's own failure line '<line>' in <block>; the cause may be the worker
                  or its interaction with another lever of the set (e.g. SubmitThreadPause)", with the engagement problems the
                  early return skips printed (not judged).
              cumv2 (2026-12-10, PRE-REGISTERED before the cum2 flight (fly-r10-cum2.ps1); no cum v2 start has flown; written
              after the 20261210-0810 cum round, whose findings it answers). The set is now the plan's: plan5.json item "keys"
              (gen-block5.ps1 cumKeys), cum v2 = bpack, prefilter, worker (BillboardPack 272, BillboardPrefilterCache 1,
              DcsTransportWorker 1 vs all 0), with [D3D] SubmitThread=0 and [RtMeasure] EmptySkip2=0 held at start (submit:
              NO-GO 2026-12-09, its r10 drain batching not done, 1244 drains/frame vs the < 100 target, and in 0810 cum_ramp
              KILLED before FLY by our own cockpit mask's xrEndFrame hook; EmptySkip2: never engaged, asked=0 skipped=0), 12 pairs
              per start (A/A 90 s + 24 x 45 s ABBA), BillboardVbSpreadLogSec 5 (the per-block evidence lines, as refly /
              factorial). Reading:
                engagement (cum_engagement, final read and --early): required ONLY for the levers of the set, each with the
                  evidence the readers already use, per clean block over [s, rb.state_end]:
                    bpack      B: a "vb spread:" window line with packed > 0 and the spread per-draw hook not "out" (the
                               k2trees / refly vbpin_u lines); A: no window line with packed > 0 (BillboardPack 0 with
                               PinAtCreation 1 = the hook out, readout_factorial.eng_vbpin, printed);
                    prefilter  B: readout_factorial.eng_prefilter (size cache 4-way, a "passed on ... 4-way" line and size-cache
                               hits in the window, as refly prefilter / the factorial); A: the same proof false;
                    esk        (not in v2) readout_factorial.eng_emptyskip2 in B, false in A;
                    worker     unchanged (rev10-rev13 checks);
                    submit_pause  unchanged SWITCH / ENGAGED checks; a "d3d submit: KILLED" line is a problem of its own,
                               printed "KILLED at hh:mm:ss: lever inert (<reason>)" (INVALID: the lever did not act from then on),
                               read first; the --early watchdog ABORTs on it at its first (and only) run.
                  A lever NOT in the set is not required. A submission thread seen although submit_pause is not in the set
                  (ENGAGED / SWITCH / KILLED with SubmitThread=0) is printed as a note, never a verdict.
                handoffs REPORT (only when submit_pause is in the set): built from the lines inside B block windows only
                  ([s, rb.state_end] of each B block); lines elsewhere (A windows, A/A, settle, post, before FLY: the 0810
                  cum_ramp's single line came before FLY and printed "met, median of all lines") are counted, never used; no
                  line inside a B window -> "target not evaluated" (was: the median of all lines).
                read mode: the cap1 rule decides as before (the A/A cap share). Expected (2.9.33, 0810 round): cum_ramp
                  UNCAPPED (26 % of its A/A perf lines capped) -> read on the frame interval; cum_move CAPPED (95 %, 90/2) ->
                  the headroom rule. A start whose A/A cap state differs from that expectation (CUM_EXPECT) is read by the
                  cap1 rule and the difference is printed (no verdict change).
                verdicts, thresholds, exit and KILL rules: unchanged (cap1, rev2-rev16).
  cum_heavy   cumheavy (2026-12-10, PRE-REGISTERED before any cum_heavy flight (fly-r10-cumheavy.ps1); the pilot's decision
              2026-12-10: the GAIN verdict of the cum set comes from this FG-off start, FG only turns a gain into margin; the
              FG-on cum_ramp / cum_move are not needed for a verdict). One start on heavy_germany_f4.miz in the CPU-bound scene of
              vbgate vg_cpu (runs\\20261210-0900: CPU share 1.00 of its A/A): FG OFF, DLSS 5 OFF (neuralRendering false, no
              foveated DLSS), the same developer keys (BillboardVbSpread 256, PinAtCreation 1, VbSpreadTiming 0, VbSpreadLogSec 5,
              TreesByLimit 0 with vg_cpu's pinned cost keys, [RtMeasure] LogSec 5), HoldPose, the F2 15 s / F1 cockpit lead.
              The set = bpack, prefilter (BillboardPack 272, BillboardPrefilterCache 1 vs 0), [D3D] SubmitThread=0 and
              [RtMeasure] EmptySkip2=0 at start. The Cheeky DcsTransportWorker is NOT in this set: Cheeky is deployed and loaded
              only with DLSS 5 / foveated DLSS on (run-block1 Get-CheekyFiles; r9c: neuralRendering=false left it inert), and the
              vg_cpu profile has both off, so the worker cannot act here (its pre-flight would FAIL "no deployed Cheeky DLL");
              with DLSS 5 on (vbgate vg_dlss, same mission, FG off) the A/A CPU share was 0.50 (55 of 110 s, the rest mixed):
              under this item's gate. Schedule: settle 20 s, the set switched ON, A/A 90 s (2 x 45 s) in the shipped state (the
              sfilt lesson: the A/A runs in the state that keeps the scene CPU-bound), then 24 x 45 s ABBA (off on on off ...,
              12 pairs), post off / on with the WPR captures. Reading:
                A/A validity  |aa2 - aa1| frame interval <= 0.50 ms (AA_FT_MS), else INVALID; a capped A/A (capcheck) INVALID
                              (CAP_FT_ITEMS: FG off, the interval is the endpoint); --early ABORTs on both.
                CPU-bound gate (heavy_aa_checks)  CPU share of the A/A perf verdict seconds >= 0.60 over 20 s or more, else
                              INVALID "not CPU-bound" (--early: ABORT once the A/A closed).
                shipped state (heavy_aa_checks)  both levers acting in every A/A window (eng_bpack_on; eng_prefilter), else
                              INVALID; every switch confirmed by the cum v2 per-block evidence (cum_engagement / lever_proofs:
                              B acting, A not), else INVALID.
                primary       frame interval B - A over the clean pairs (>= 6): GO when the one-sided 95 % upper bound < 0,
                              KILL when the one-sided 95 % lower bound > 0, else NOT RESOLVED. A bad exit is a KILL (EXIT_GATED /
                              BAD_EXIT_VERDICT); an unproven clean exit caps a GO at NOT RESOLVED (exit_cap), as cum_*.
                REPORT        render thread ms/frame B - A, DCS GPU use % B - A, DCS GPU busy ms per frame B - A, CPU share of
                              the A and B blocks (no criterion).
  submit, srvspan  (frame-interval endpoint) cap1: a capped A/A is INVALID "capped: frame interval cannot move" (and the
              --early watchdog ABORTs); both fly FG off, where the 1038 submit start read 0 % capped.
  mtlock, srvspan, g13b   REPORT with the bounds (g13b: per block, the 2 -> 3 pairs must agree in sign, the cadence-3 share
              confirms the live switch).
Every item also: the WPR captures (etw-wpr-off / etw-wpr-on) are named when present (read by wpr-readout.ps1, symbols).
Exit 0 when the summary was written.

AMENDMENT 2026-12-14 evening (test audit; labelled; no limit changed): k2trees' GO reads the pair / quad agreement on its own
endpoint, the render thread (it read the frame interval's).
"""
import argparse, datetime as dt, glob, json, math, os, re, statistics, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import readout_block1 as rb  # noqa: E402
import readout_block2 as rb2  # noqa: E402
import readout_block3 as rb3  # noqa: E402
import readout_block4 as r4  # noqa: E402
import capcheck as cc  # noqa: E402
import cheeky_lines as cl  # noqa: E402     rev13: the shared worker-failure / DLSS 5 latch patterns

SETTLE = 6.0
MIN_PAIRS = 6
GATE_PAIRS = {'k2trees': 8}
AA_RT_MS, AA_FT_MS = 0.30, 0.50
PRIMARY_RT = {'k2trees'}     # aa1: items whose primary endpoint is the render-thread cycles (A/A validity on rt there)
SUBMIT_GAIN_MS, SUBMIT_NOGO_MS = -0.5, -0.2
K2_GO_RT_MS, K2_CLOSE_RT_MS = 0.5, 0.2
CAD_GUARD = 0.03
CUM_GPU_NI_MS = 0.25         # cap1: headroom GO, DCS GPU busy per app frame B - A one-sided upper bound below this
CUM_3X_GUARD = 0.03          # cap1: headroom GO, the adaptive 3X share must not rise by more than 3 points
HEADROOM_ITEMS = {'cum_ramp', 'cum_move'}   # cap1: read on the headroom when the A/A is capped
CAP_FT_ITEMS = {'submit', 'srvspan', 'cum_heavy'}   # cap1: frame-interval endpoint, a capped A/A is INVALID (cumheavy: FG off)
CUM_ITEMS = ('cum_ramp', 'cum_move', 'cum_heavy')   # cumheavy (2026-12-10): the cum items (engagement, worker / latch reads)
CPU_SHARE_MIN = 0.60         # cumheavy: the CPU-bound gate (as readout_refly / vbgate vg_cpu)
GPU_BOUND = 90
DROP_DIFF = 2

BLOCK_RX = r'^block \d+ (?P<w>on|off)$'
AA_RX = r'^aa (?P<w>\d)$'
LABEL = {'submit': 'L2 d3d11 submission thread (in-start ABBA, frame interval)', 'mtlock': 'L1 d3d11 multithread protection cost (report)',
         'k2trees': 'L3 K2: render-thread cost of Faster distant trees (spread + pack hot-switched)', 'srvspan': 'L4 SRV span (report)',
         'cum_ramp': 'L5 cumulative A/B, pilot regime, ramp', 'cum_move': 'L5 cumulative A/B, pilot regime, moving (low flight)', 'cum_heavy': 'L5 cumulative A/B, CPU-bound heavy (FG off, DLSS 5 off): the gain verdict',
         'g13b': 'L6 G13 redo: triple_frame_gen 2X / 3X live, DCS in front'}
MISSION = {'submit': 'heavy', 'mtlock': 'heavy', 'k2trees': 'census_f4_germany_f2.miz', 'srvspan': 'heavy', 'cum_ramp': 'census_f4_germany_f2.miz',
           'cum_move': 'census_germany_low.miz', 'cum_heavy': 'heavy', 'g13b': 'census_f4_germany_f2.miz'}
SUBMIT_RX = re.compile(r'd3d submit: (ENGAGED|KILLED|not installed)(.*)')
SWITCH_RX = re.compile(r'd3d submit: SWITCH seq=(\d+) state=(PAUSED|ENGAGED)')
MTPROBE_RX = re.compile(r'd3d submit: mtlock probe: (\d+) probes in [\d.]+ s .*?cold median ([\d.]+) ns')
VB_RX = re.compile(r'vb spread: [\d.]+ s(?: \(partial[^)]*\))? block=-?\d+ stride=(\d+) .*?\bspread=(\d+) .*?\| pack K=(\d+) packed=(\d+)')
# The lever's own refusal / fault lines (vb_spread.h Configure / WorkerLog, bb_pack.h scan / LatchOff / FlatAllowed), named one by one
# (smoke 2026-12-09: the old "bb pack: .*refused" matched the cache scan's COUNT "79 patchable, 9 refused" = 9 cache vertex shaders
# without SV_InstanceID at v1, not a refusal of the lever: a false fault). Every real refusal / latch is still caught, and more than
# before ("bb pack: OFF for this session", "fault in the build thread", the status lines' "off").
VB_BAD_RX = re.compile(r'vb spread: OFF for this session|BillboardVbSpread=-?\d+ refused|BillboardPack=-?\d+ (?:refused|not applied)'
                       r'|BillboardPack \+ 256 refused|packing refused for this session|bb pack(?: flat)?: (?:OFF for this session|fault in )'
                       r'|billboard (?:spread|pack) status: off')
SUBMIT_STAT_RX = re.compile(r'd3d submit: ([\d.]+) s, (\d+) frames: render thread ([\d.]+) ms/frame \(cpu\), worker ([\d.]+) ms/frame')
# r10 (cac9e778, d3d11_submit_wire.h LogHandoffs): one line after each period line while the window was open for some of it:
#   "d3d submit: handoffs: drains %.1f/frame, worker wakes %.1f/frame; read back most: %s /frame; input binds made unknown:
#    outputs unknown %.1f, tainted %.1f, overlap %.1f /frame; Map kinds drained: %s /frame"
# REPORT only (2026-12-10): RUNNER_PLAN sec 11 r10 item 2 names "drains under about 100 per frame" as a PRODUCT target, not a
# pre-registered criterion of the submit / cum_* verdicts; handoff_report prints it and never changes a verdict.
HANDOFF_RX = re.compile(r'd3d submit: handoffs: drains ([\d.]+)/frame, worker wakes ([\d.]+)/frame(?:; read back most: (.*?) /frame)?'
                        r'(?:; input binds made unknown: outputs unknown ([\d.]+), tainted ([\d.]+), overlap ([\d.]+) /frame)?'
                        r'(?:; Map kinds drained: (.*?) /frame)?\s*$')
HANDOFF_TARGET = 100.0      # drains per frame: the product target (RUNNER_PLAN sec 11, r10 item 2), REPORT only
# cumv2 (2026-12-10, pre-registered): the cum set before v2 (an item without "keys" in its plan entry reads as this set);
# the expected read mode per item on 2.9.33 (printed when the A/A cap state differs; the cap1 rule still decides)
CUM_LEGACY_KEYS = ('bpack', 'esk', 'worker', 'prefilter', 'submit_pause')
CUM_EXPECT = {'cum_ramp': 'interval', 'cum_move': 'headroom', 'cum_heavy': 'interval'}
# One wording for "the render thread's cycles fell, the frame did not" (readout_factorial.py imports these three).
RT_LABEL = 'render-thread cycles incl. barrier spin'
CYCLES_ONLY = 'RENDER-THREAD CYCLES ONLY'
NOT_A_WIN = ('the frame interval does not follow: no effect on the frame, or the frame is logic / GPU bound '
             '(the WPR barrier share tells which); not a win')
FOLLOWUP = ("follow-up for the dev agent: DCS's own 'render waits for logic' timer (Visualizer sync +0x47c / +0x480, pointer at "
            "Visualizer +0x2ef508) is not read by any hook; until then the bound is inferred from the render-thread busy share and the GPU use.")


def f3(v, p=3, sign=True):
    return rb2.f3(v, p, sign)


def bounds(d):
    """One-sided 95 % (mean, lower, upper, two-sided 95 % lower, upper, n, sd) of paired differences; None below 2."""
    d = [x for x in d if x is not None]
    n = len(d)
    if n < 2:
        return None
    m, sd = statistics.fmean(d), statistics.stdev(d)
    h1 = rb3.t95(n - 1) * sd / math.sqrt(n)
    h2 = rb2.t975(n - 1) * sd / math.sqrt(n)        # review rev1 #18: exact to 30 df (was 2.042 for 11-29 df)
    return dict(mean=m, lo=m - h1, up=m + h1, lo2=m - h2, up2=m + h2, n=n, sd=sd)


def btxt(b):
    return (f'{b["mean"]:+.3f} ms, one-sided 95 % {b["lo"]:+.3f}..{b["up"]:+.3f}, two-sided {b["lo2"]:+.3f}..{b["up2"]:+.3f}, {b["n"]} pairs, pair sd {b["sd"]:.3f}'
            if b else 'fewer than 2 pairs')


def block_stats(arm, tl, ev, s, e, mark):
    """One window: frame interval (mean 1000 / fps), render-thread ms/frame, DCS GPU use, ft p95, FG cadence, dirty reasons."""
    p = rb2.perf_in(tl, s, e)
    rt, fr = rb2.rt_in(tl, s, e)
    ft = statistics.fmean(1000.0 / x['fps'] for x in p if x['fps'] > 0) if any(x['fps'] > 0 for x in p) else None
    fps = statistics.fmean(x['fps'] for x in p) if p else None
    dcs = [x['dcs'] for x in p if x['dcs'] is not None]
    cad = rb.subs_per_app(ev, [(s, e)]) if ev else None
    h = cc.block_headroom(tl, s, e)
    return dict(ft=ft, fps=fps, rt=rt, frames=fr, gpu=(statistics.fmean(dcs) if dcs else None), p95=(statistics.fmean(x['p95'] for x in p) if p else None),
                cad=cad, dirty=rb2.dirty(tl, s, e, arm, mark), s=s, e=e, n=len(p), busy=h['busy'], gbusy=h['gbusy'], capped=h['capped'])


def cause(why):
    return re.sub(r'\d+', 'N', why.split(' at ')[0].split('(')[0]).strip()[:40]


def read_start(arm, tl):
    ev = rb.present_events(arm)
    mk = rb.marks(arm)
    aa = [(w, s, e, m) for _, w, s, e, m in rb.block_windows(mk, AA_RX, SETTLE)]
    bl = [(w, s, e, m) for _, w, s, e, m in rb.block_windows(mk, BLOCK_RX, SETTLE)]
    return ([(w, block_stats(arm, tl, ev, s, e, m)) for w, s, e, m in aa], [(w, block_stats(arm, tl, ev, s, e, m)) for w, s, e, m in bl])


def ab_series(blocks):
    """(pairs [(a, b)] in order of appearance, quads [(mean B - mean A)] over 4 consecutive blocks with 2 A + 2 B, all clean)."""
    pairs = [(a[1], b[1]) for a, b in rb2.ab_pairs(blocks, 'off', 'on')]
    quads = []
    for i in range(0, len(blocks) - 3, 4):
        q = blocks[i:i + 4]
        A = [x[1] for x in q if x[0] == 'off']; B = [x[1] for x in q if x[0] == 'on']
        if len(A) == 2 and len(B) == 2 and not any(x['dirty'] for x in A + B):
            quads.append((A, B))
    return pairs, quads


def diffs(pairs, key):
    return [b[key] - a[key] for a, b in pairs if a[key] is not None and b[key] is not None]


def quad_diffs(quads, key):
    out = []
    for A, B in quads:
        a = [x[key] for x in A if x[key] is not None]; b = [x[key] for x in B if x[key] is not None]
        if len(a) == 2 and len(b) == 2:
            out.append(statistics.fmean(b) - statistics.fmean(a))
    return out


def bound_text(a, b):
    """What the data can say about the thread that bounds the frame. rt_us/f is QueryThreadCycleTime of the render thread: it
    counts every cycle the thread burns, INCLUDING its spin in the logic / render barrier (Visualizer FUN_1800babc0, ~19 % of the
    thread's samples), so rt / interval near 1 does NOT prove a render bound. What can be said: a frame-interval gain means the
    render thread bounded the frame in this scene; DCS's GPU use >= GPU_BOUND % says GPU-bound; the barrier share comes from the WPR
    capture (wpr-readout.ps1) or DCS's own wait timer (follow-up)."""
    g = [x['gpu'] for x in a + b if x['gpu'] is not None]
    gm = statistics.fmean(g) if g else None
    pts = [x['rt'] / x['ft'] for x in a + b if x['rt'] is not None and x['ft']]
    share = statistics.fmean(pts) if pts else None
    which = 'GPU' if gm is not None and gm >= GPU_BOUND else 'render or logic (not separable here)'
    return (f'render-thread CYCLES are {f3(100 * share if share is not None else None, 0, False)} % of the frame interval (cycles include the barrier spin: not a bound test), '
            f'DCS GPU use {f3(gm, 0, False)} %: {which}'), which


# rev5: the module defaults of the block5 lever keys when the flown ini does not name them (DcsQvCull src\main\config.inc,
# f7-integ / f9-integ: billboardVbSpread 0, billboardPack 0, submitThreadPause 0 = ENGAGED (inverted key: off is 1),
# rtmEmptySkip2 false, billboardPrefilterCache 0; Cheeky DcsTransportWorker 0 as readout_refly)
KEY_DEFAULTS = {'D3D.BillboardVbSpread': '0', 'D3D.BillboardPack': '0', 'D3D.SubmitThreadPause': '0', 'RtMeasure.EmptySkip2': '0',
                'D3D.BillboardPrefilterCache': '0', 'CheekyFoveatedDLSS.DcsTransportWorker': '0'}


def item_lever(c, it):
    """rev5: {'Section.Key': exitrule lever spec} of a block5 item from plan5.json "keys" (engine / Cheeky kinds; an OFXR key is
    not in an ini the exit rule reads), or None."""
    keys = getattr(c, 'plan_keys', None) or {}
    out = {}
    for k in it.get('keys', []) or []:
        d = keys.get(k) or {}
        if d.get('kind') not in ('engine', 'cheeky') or not d.get('key'):
            continue
        sk = f'{"CheekyFoveatedDLSS" if d["kind"] == "cheeky" else d.get("section")}.{d["key"]}'
        out[sk] = dict(off=None if d.get('off') is None else str(d['off']), on=None if d.get('on') is None else str(d['on']),   # rev9: no 'None' strings
                       ini=d['kind'], absent=KEY_DEFAULTS.get(sk))
        out.update(START_KEYS.get(k, {}))
    return out or None


# rev6 (exitrule REVIEW 5): start-only keys that come with a plan key in the before-lever check. [D3D] SubmitThread=1 installs the
# submission thread's hooks at the DCS start whatever SubmitThreadPause says, so the lever is not "off at the start" unless
# SubmitThread is 0 too (off '0'; absent = module default 0, DcsQvCull config.inc submitThread = 0, "default 0 = nothing installed; read at start"). The rig never writes it live.
START_KEYS = {'submit_pause': {'D3D.SubmitThread': dict(off='0', on='1', ini='engine', absent='0')}}


def exit_notes(c, arm, lever=None):
    """exit1 (2026-12-09): -> (kill reasons, report notes) of the shared exit rule (exitrule.judge; the lever = every key
    the rig wrote, off = its value at the first "block k off" mark). rev5: lever = the item's keys (item_lever) for the
    before-lever check: a KILL whose crash came before the lever was switched on is no KILL; c.exit_before = its evidence."""
    import exitrule as er
    j = er.judge(arm, c.rig, c.a.dcs_logs, run=c.a.run, lever=lever)
    if j['verdict'] == 'kill' and lever and j.get('before', (False,))[0]:
        c.exit_before = j['before'][1]
        return [], j['notes'], []
    return j['kill'], j['notes'], (j.get('unresolved') or ['exitrule: unresolved']) if j['verdict'] == 'unresolved' else []


EXIT_GATED = {'submit', 'cum_ramp', 'cum_move', 'cum_heavy', 'k2trees'}   # rev2: items whose rule makes the exit part of the verdict (rev3: + k2trees)


def exit_cap(st, notes, unres):
    """rev2: a GO of an exit-gated item whose exit is 'unresolved' -> NOT RESOLVED, with the reason."""
    if unres and st.startswith('GO'):
        return 'NOT RESOLVED', notes + [f'exit not proven clean ({"; ".join(unres)}): the statistics alone said {st}; capped at NOT RESOLVED '
                                        '(rev2: the verdict needs a clean exit; exitrule rev1: the "DCS closed normally" note of the rig, a '
                                        'readable WER log and the start time)']
    return st, notes


def image_state(arm):
    """{'off': dict, 'on': dict} -> one image per state for r4.image_verdict (capture tap\\capNN_img_<state>)."""
    out = {}
    for w in ('off', 'on'):
        for d in sorted(glob.glob(os.path.join(arm, 'tap', f'cap*_img_{w}'))):
            fr = r4.capture_frames(d)
            if fr:
                out[w] = {1: dict(g0=r4.sample(fr[0]), g1=(r4.sample(fr[1]) if len(fr) > 1 and fr[1][:2] == fr[0][:2] else None), src='capture', size=fr[0][:2])}
                break
    return out


BAD_EXIT_VERDICT = {'submit': 'NO-GO', 'k2trees': 'KILL', 'cum_ramp': 'KILL', 'cum_move': 'KILL', 'cum_heavy': 'KILL'}   # rev3: lever items


def read_item(c, it):
    """-> (status, notes, arms). One start per item. rev3 (review 2 items 2, 4): the exit is read first; a bad exit of a lever
    item (BAD_EXIT_VERDICT) is its verdict over any other outcome but KILL / NO-GO, with the evidence printed. rev4 (review 3):
    c.exit_kill = the exit verdict is a KILL (main() then lets a crash / not-running rig error through and skips the mission
    override for a lever item); a read-out that raises on a bad-exit lever item gives BAD_EXIT_VERDICT with the exception noted."""
    name = it['name']
    arms = c.newest(name, name)
    if not arms:
        return 'NO DATA', ['no arm folder'], []
    import exitrule as er
    ex = exit_notes(c, arms[0], item_lever(c, it) if name in BAD_EXIT_VERDICT else None)
    bad_exit, exit_rep, exit_unres = ex
    c.exit_kill = bool(bad_exit)
    if getattr(c, 'exit_before', None):     # rev5: the crash came before the lever was switched on: nothing to judge
        return er.BEFORE_STATUS, [er.before_note(c.exit_before)] + list(exit_rep), arms
    try:
        st, notes, arms = _read_item(c, it, arms, ex)
    except Exception as e:      # rev4 (review 3 item 2): a half-flown arm may break the read-out; the bad exit is still the verdict
        if not (bad_exit and name in BAD_EXIT_VERDICT):
            raise
        st, notes = BAD_EXIT_VERDICT[name], [f'the read-out broke on this arm ({type(e).__name__}: {e}); the bad exit decides (rev4)']
    notes = list(notes) + exit_rep
    if bad_exit:
        notes.append('exit evidence (exit1 rule): ' + '; '.join(bad_exit))
    elif exit_unres:
        notes.append(f'exit not proven clean ({"; ".join(exit_unres)})' + (': a GO is capped at NOT RESOLVED (rev2)' if name in EXIT_GATED else
                                                                         ': reported only, the rule of this item does not read the exit (rev2)'))
    if bad_exit and name in BAD_EXIT_VERDICT and not (st.startswith('KILL') or st.startswith('NO-GO')):
        v = BAD_EXIT_VERDICT[name]
        notes.append(f'bad exit: a crash, a kill or a hang at the exit is a {v} for this lever item (rev3: read before the statistics); '
                     f'the read-out alone said {st}')
        st = v
    elif bad_exit and name not in BAD_EXIT_VERDICT:
        notes.append(f'bad exit printed only: {name} is a REPORT item (no lever verdict)')
    return st, notes, arms


def _read_item(c, it, arms, ex):
    """The read-out without the exit verdict (read_item applies it). ex = exit_notes(c, arm)."""
    name = it['name']
    arm = arms[0]
    notes = [f'bound caveat: {FOLLOWUP}']
    tl = rb.timed(arm, rb.lines(rb.qvlog(arm)))
    aa, blocks = read_start(arm, tl)
    nr_cut = None       # rev13: the DLSS 5 latch inside the blocks (only the blocks fully before it are judged)
    if name in CUM_ITEMS:     # rev12 (review 11): a worker failure inside the blocks is a KILL, read first
        # rev16: the latch is read BEFORE the worker-KILL return, so a device loss sets its flag also when the worker failed
        nr_cut = cum_nr_latch(arm)
        lost_note = []
        if nr_cut and nr_cut['device_lost']:    # rev14 (the user's decision 2026-12-10): a device loss inside the blocks is a KILL in every case
            c.nr_kill = True                    # rev15/rev16: main() keeps this KILL through the rig's / watchdog's errors under rb2.nr_keep_through
            c.nr_lost = [(arm, nr_cut)]
            lost_note = [f'DLSS 5 (DLSS-NR) latch inside the blocks at {nr_cut["t"]:%H:%M:%S} in {nr_cut["where"]} (device lost: '
                         f'{", ".join(nr_cut["codes"])}): KILL, the latch says the device was lost while the set was measured; '
                         f'a KILL whatever the blocks before it show (rev14): {nr_cut["line"]}']
        wkill, wnotes = cum_worker_kill(arm)
        notes += wnotes
        if wkill:
            c.worker_kill = True
            # rev13 (review 12 #4): the engagement problems the early return skips are printed, not judged
            try:
                eprobs, _ei = cum_engagement(arm, tl, blocks, getattr(c, 'plan_keys', None), cum_set(it))
            except Exception as e:      # the KILL must not be lost to a broken print
                eprobs = [f'not read ({type(e).__name__}: {e})']
            if eprobs:
                wkill.append('engagement problems of the start (printed only, the KILL is read first): ' + ' | '.join(eprobs))
            return 'KILL', notes + wkill + lost_note, arms
        if lost_note:
            return 'KILL', notes + lost_note, arms
        if nr_cut:
            kept = [(w, st) for w, st in blocks if st['s'] < nr_cut['block_start']]
            notes.append(f'DLSS 5 (DLSS-NR) latch inside the blocks at {nr_cut["t"]:%H:%M:%S} in {nr_cut["where"]}'
                         + (' (device lost: ' + ', '.join(nr_cut['codes']) + ')' if nr_cut['device_lost'] else '')
                         + f': the blocks from its block on run without DLSS 5, A and B alike; only the {len(kept)} block(s) fully '
                         f'before it are judged (rev13): {nr_cut["line"]}')
            blocks = kept
    if nr_cut and not blocks:
        v = nr_verdict(nr_cut, 0, max(MIN_PAIRS, GATE_PAIRS.get(name, 0)))
        return v, notes + ['no block before the DLSS 5 latch: ' + ('KILL, the latch says the device was lost' if v == 'KILL' else
                                                                  'NOT RESOLVED, the DLSS 5 latch cut the start')], arms
    if len(aa) < 2 or not blocks:
        return 'NO DATA', notes + ['no "aa k" / "block k on|off" marks in marks.tsv'], arms
    # ---- A/A preamble
    a1, a2 = aa[0][1], aa[1][1]
    if a1['dirty'] or a2['dirty'] or a1['ft'] is None or a2['ft'] is None:
        return 'INVALID', notes + ['A/A preamble unusable: ' + '; '.join(a1['dirty'] + a2['dirty'] or ['no perf lines'])], arms
    # review rev1 #19: a missing render-thread value is missing, not 0.0 (0.0 passed the A/A gate when rt is the primary metric)
    d_ft = a2['ft'] - a1['ft']; d_rt = (a2['rt'] - a1['rt']) if a1['rt'] is not None and a2['rt'] is not None else None
    notes.append(f'A/A preamble (90 s, no key change): frame interval {a1["ft"]:.3f} vs {a2["ft"]:.3f} ms ({d_ft:+.3f}), render thread {f3(a1["rt"], 3, False)} vs {f3(a2["rt"], 3, False)} ms ({f3(d_rt)}); limits {AA_FT_MS} / {AA_RT_MS}')
    capped = False
    if name != 'g13b':      # cap1: g13b is a 2X / 3X report, capped by design
        cap_p, cap_i = cc.cap_check(arm, tl, AA_RX, SETTLE)
        notes.append(cap_i)
        capped = cap_p is not None
        if capped and name in CAP_FT_ITEMS:
            return 'INVALID', notes + [cap_p], arms
        if capped and name in HEADROOM_ITEMS:
            notes.append('cap1: the A/A is capped (the pilot FG regime paces the app at refresh / N): the frame interval cannot move, the set is read on '
                         f'the HEADROOM (primary: {RT_LABEL}; DCS GPU busy per frame, 3X share, cadence as guards)')
        exp = CUM_EXPECT.get(name)
        if exp and (exp == 'headroom') != capped:      # cumv2: the expected read mode differs (printed; the cap1 rule decides)
            notes.append(f'cumv2: expected {"capped (the headroom rule)" if exp == "headroom" else "uncapped (read on the frame interval)"} on 2.9.33, '
                         f'the A/A says {"capped" if capped else "uncapped"}: read by the cap1 rule ({"headroom" if capped else "frame interval"}), the difference noted')
    prim_rt = name in PRIMARY_RT or (capped and name in HEADROOM_ITEMS)
    if prim_rt and d_rt is None:
        return 'INVALID', notes + [f'no {RT_LABEL} in ' + ' and '.join(f'aa {k}' for k, x in ((1, a1), (2, a2)) if x['rt'] is None)
                                   + ' (no "small exact2" rt_us/f line): the A/A cannot be judged on the primary metric, nothing is judged'], arms
    ft_bad, rt_bad = abs(d_ft) > AA_FT_MS, (d_rt is not None and abs(d_rt) > AA_RT_MS)
    if (rt_bad if prim_rt else ft_bad):
        pm = f'{RT_LABEL} {d_rt:+.3f} > {AA_RT_MS}' if prim_rt else f'frame interval {d_ft:+.3f} > {AA_FT_MS}'
        return 'INVALID', notes + [f'the A/A windows differ on the primary metric ({pm} ms): the start drifted before any switch, nothing is judged'], arms
    rt_noisy = rt_bad and not prim_rt
    if rt_noisy:
        notes.append(f'{RT_LABEL} (secondary) NOISY, not judged: A/A drift {d_rt:+.3f} ms > {AA_RT_MS} (aa1: validity on the frame interval only, it is inside its limit)')
    if ft_bad and prim_rt:
        notes.append(f'frame interval (secondary here) NOISY, not judged: A/A drift {d_ft:+.3f} ms > {AA_FT_MS} (aa1: validity on the primary {RT_LABEL})')
    if name == 'cum_heavy':   # cumheavy (2026-12-10, pre-registered): the CPU-bound gate and the A/A in the shipped state
        hp, hi = heavy_aa_checks(tl, aa)
        notes += hi
        if hp:
            return 'INVALID', notes + hp + ['nothing is judged'], arms
    if name in CUM_ITEMS:     # rev10 (review 9): the watchdog's engagement checks, again on the whole start
        cset = cum_set(it)
        eprobs, einfo = cum_engagement(arm, tl, blocks, getattr(c, 'plan_keys', None), cset)
        notes.append('the set (plan5.json keys): ' + ', '.join(cset) + ('' if 'submit_pause' in cset else
                     '; submission thread not in the set (SubmitThread=0 at start, cumv2)') + ('' if 'esk' in cset else '; EmptySkip2 not in the set'))
        notes += einfo
        if 'submit_pause' in cset:      # cumv2: the handoffs REPORT only when the submission window is a lever of the set
            notes += handoff_report(tl, blocks, rb.live_writes(arm))     # r10: REPORT only
        if eprobs:
            return 'INVALID', notes + ['engagement missing (a lever of the set did not act): ' + ' | '.join(eprobs) + ': nothing is judged'], arms
    # ---- pairs
    if name == 'g13b':
        sw = []
        for (w, s_), nxt in zip(blocks, blocks[1:]):
            sw.append((w, s_, nxt[0], nxt[1]))
        notes.append('| block | state | frame interval | render thread | FG cadence | dirty |')
        notes.append('|---|---|---|---|---|---|')
        for i, (w, x) in enumerate(blocks, 1):
            notes.append(f'| {i} | {"3X" if w == "on" else "2X"} | {f3(x["ft"], 3, False)} | {f3(x["rt"], 3, False)} | {f3(x["cad"], 3, False)} | {"; ".join(x["dirty"]) or "-"} |')
        x2 = [x for w, x in blocks if w == 'off' and not x['dirty']]; x3 = [x for w, x in blocks if w == 'on' and not x['dirty']]
        if len(x2) < 2 or len(x3) < 2:
            return 'NO DATA', notes + ['fewer than 2 clean blocks per state'], arms
        c2 = statistics.fmean(x['cad'] for x in x2 if x['cad']) if any(x['cad'] for x in x2) else None
        c3 = statistics.fmean(x['cad'] for x in x3 if x['cad']) if any(x['cad'] for x in x3) else None
        notes.append(f'cadence 2X {f3(c2, 3, False)}, 3X {f3(c3, 3, False)}: the live switch ' + ('confirmed' if c2 and c3 and c3 / c2 > 1.2 else 'NOT confirmed'))
        if not (c2 and c3 and c3 / c2 > 1.2):
            return 'NO DATA', notes + ['the live switch is not visible in the cadence'], arms
        d1 = [(x['rt'] - y['rt']) for y, x in ((blocks[0][1], blocks[1][1]), (blocks[3][1], blocks[2][1])) if x['rt'] is not None and y['rt'] is not None and not x['dirty'] and not y['dirty']]
        notes.append('3X - 2X render thread per pair: ' + ', '.join(f'{v:+.3f}' for v in d1) + ' ms (2 pairs: 2X,3X and 2X,3X from the order 2 3 3 2)')
        agree3 = len(d1) == 2 and (d1[0] > 0) == (d1[1] > 0)
        return 'REPORT' + (' (the two pairs agree)' if agree3 else ' (the pairs disagree: no number)'), notes + ['the per-pass table of each block comes from the suite phase (GpuPassTiming) read by the pass-table tool'], arms

    pairs_all, _ = ab_series(blocks)
    clean_pairs = [(a, b) for a, b in pairs_all if not a['dirty'] and not b['dirty']]
    drop = {'off': {}, 'on': {}}
    for w, st in blocks:
        for why in st['dirty']:
            drop[w][cause(why)] = drop[w].get(cause(why), 0) + 1
    notes.append(f'{len(clean_pairs)} clean pairs of {len(pairs_all)}; dropped blocks per cause: off {drop["off"] or "none"}, on {drop["on"] or "none"}')
    skew = [k for k in set(drop['off']) | set(drop['on']) if abs(drop['off'].get(k, 0) - drop['on'].get(k, 0)) >= DROP_DIFF]
    _, quads = ab_series(blocks)
    need = max(MIN_PAIRS, GATE_PAIRS.get(name, 0))
    if len(clean_pairs) < need:
        if nr_cut:      # rev13: too few pairs before the DLSS 5 latch: the latch is named (KILL on a device loss)
            v = nr_verdict(nr_cut, len(clean_pairs), need)
            return v, notes + [f'{len(clean_pairs)} clean pairs before the DLSS 5 latch at {nr_cut["t"]:%H:%M:%S} ({nr_cut["where"]}): under the '
                               f'minimum {need}: ' + ('KILL, the latch says the device was lost (' + ', '.join(nr_cut['codes']) + ')'
                                                      if v == 'KILL' else 'NOT RESOLVED, the DLSS 5 latch cut the start')], arms
        return 'NO DATA', notes + [f'{len(clean_pairs)} clean pairs: under the minimum {need}'], arms
    bf, br = bounds(diffs(clean_pairs, 'ft')), bounds(diffs(clean_pairs, 'rt'))
    qf, qr = bounds(quad_diffs(quads, 'ft')), bounds(quad_diffs(quads, 'rt'))
    notes.append('B - A frame interval: ' + btxt(bf))
    notes.append(f'B - A {RT_LABEL} (secondary): ' + btxt(br))
    notes.append('quad contrast (4 consecutive blocks, drift-free): frame interval ' + (f'{qf["mean"]:+.3f} ms ({qf["n"]} quads)' if qf else 'n/a') + ', render thread ' + (f'{qr["mean"]:+.3f} ms' if qr else 'n/a'))
    A = [a for a, _ in clean_pairs]; B = [b for _, b in clean_pairs]
    btext, bound = bound_text(A, B)
    notes.append('bound: ' + btext)
    fa = statistics.fmean(x['fps'] for x in A if x['fps']); fb = statistics.fmean(x['fps'] for x in B if x['fps'])
    notes.append(f'fps A {fa:.2f}, B {fb:.2f} ({100 * (fb / fa - 1):+.2f} %); GPU p95 frame time A {f3(statistics.fmean(x["p95"] for x in A if x["p95"]), 2, False)} ms, B {f3(statistics.fmean(x["p95"] for x in B if x["p95"]), 2, False)} ms')
    ca = [x['cad'] for x in A if x['cad']]; cb = [x['cad'] for x in B if x['cad']]
    cad_ratio = (statistics.fmean(cb) / statistics.fmean(ca)) if ca and cb else None
    notes.append(f'FG cadence (subs per app frame) B / A: {f3(cad_ratio, 3, False)}')
    fga, fgb = rb.foreground(arm, [(x['s'], x['e']) for x in A]), rb.foreground(arm, [(x['s'], x['e']) for x in B])
    notes.append(f'A blocks: {rb.fg_text(fga)}; B blocks: {rb.fg_text(fgb)}')
    conf = rb.fg_confound(fga, fgb)
    if conf:
        return 'NOT RESOLVED', notes + [f'A and B blocks not comparable (foreground differs: {conf})'], arms
    wpr = [os.path.basename(p) for p in sorted(glob.glob(os.path.join(arm, 'etw-wpr-*')))]
    notes.append('WPR captures: ' + (', '.join(wpr) if wpr else 'none (the item is read without the independent stack check)') + ' -> wpr-readout.ps1 (stacks_xb.py --exclude-barrier: the render-thread shares without the barrier spin; its "barrier spin excluded" share is the wait for the logic thread)')
    bad_exit, exit_rep, exit_unres = ex          # rev3: read once in read_item (notes printed there)
    if skew:
        return 'NOT RESOLVED', notes + [f'drops of "{", ".join(skew)}" differ by {DROP_DIFF} or more between the states: the lever causes them (a lever that causes its own stalls must not have them removed)'], arms
    if not bf:
        return 'NO DATA', notes + ['no frame interval data'], arms
    agree = (qf is None) or (bf['mean'] > 0) == (qf['mean'] > 0) or abs(bf['mean']) < 0.05
    if not agree:
        notes.append('the pair and quad contrasts disagree in sign: drift inside the start')
    # review rev1 #17: under the FG cap the frame interval is the cadence (~0 difference): pair / quad agreement is read on the
    # primary there, the render-thread cycles
    agree_rt = (qr is None) or (br is None) or (br['mean'] > 0) == (qr['mean'] > 0) or abs(br['mean']) < 0.05

    kind = name
    if kind == 'submit':
        sub = [(t, m) for t, l in tl for m in [SUBMIT_RX.search(l)] if m]
        stat = [m for _, l in tl for m in [SUBMIT_STAT_RX.search(l)] if m]
        eng = [m for _, m in sub if m.group(1) == 'ENGAGED']; kil = [m for _, m in sub if m.group(1) == 'KILLED']; ni = [m for _, m in sub if m.group(1) == 'not installed']
        notes.append(f'submit lines: ENGAGED {len(eng)}, KILLED {len(kil)}, not installed {len(ni)}' + (f' ({kil[0].group(2).strip(": ")[:120]})' if kil else '') + (f' ({ni[0].group(2).strip(": ")[:120]})' if ni else ''))
        if stat:
            notes.append(f'the thread\'s own lines: render thread {statistics.fmean(float(m.group(3)) for m in stat):.2f} ms/frame (cpu), worker {statistics.fmean(float(m.group(4)) for m in stat):.2f} ms/frame (cpu), {len(stat)} line(s)')
        notes += handoff_report(tl, blocks, rb.live_writes(arm))     # r10: REPORT only
        if ni or not eng:
            return 'INVALID', notes + ['the submission thread was not installed / never engaged: the lever was inert, nothing is judged'], arms
        sw, wrong = submit_states(tl, blocks, rb.live_writes(arm))
        notes.append(f'SubmitThreadPause SWITCH lines: {len(sw)} (ENGAGED {sum(1 for _, x in sw if x == "ENGAGED")}, PAUSED {sum(1 for _, x in sw if x == "PAUSED")})')
        probes = [m for _, l in tl for m in [MTPROBE_RX.search(l)] if m]
        if probes:
            notes.append(f'L1 (MtLockBench, measure only): {len(probes)} mtlock probe line(s), d3d11 lock enter+leave pair cold median {statistics.median(float(m.group(2)) for m in probes):.1f} ns (per protected call about one pair)')
        else:
            notes.append('L1 (MtLockBench): no "mtlock probe:" line (the probe runs only with the window paused): not reported')
        if not sw:
            return 'INVALID', notes + ['no "d3d submit: SWITCH" line: the live pause key never acted (key name or build wrong), A and B were the same, nothing is judged'], arms
        if wrong:
            return 'INVALID', notes + ['the window was not in the block\'s state: ' + '; '.join(wrong[:6]) + (f' (+{len(wrong) - 6})' if len(wrong) > 6 else '')], arms
        imgs = image_state(arm)
        if len(imgs) == 2:
            iv, inn = r4.image_verdict(imgs['on'], imgs['off'])
            notes += [f'image A vs B: {iv}'] + inn
        else:
            iv = 'NO DATA'; notes.append(f'images: states captured {sorted(imgs)}: no A vs B comparison')
        if kil:
            return 'NO-GO', notes + [f'the thread KILLED itself during the start ({killed_text(submit_killed(tl))})'], arms
        if bad_exit:
            return 'NO-GO', notes + ['bad exit (a crash or a hang at the exit is a KILL for this lever)'], arms
        if iv == 'NO-GO':
            return 'NO-GO', notes + ['image difference between A and B'], arms
        if bf['lo2'] > SUBMIT_NOGO_MS:
            return 'NO-GO', notes + [f'the two-sided 95 % interval {bf["lo2"]:+.3f}..{bf["up2"]:+.3f} ms lies above {SUBMIT_NOGO_MS}: no gain of {-SUBMIT_NOGO_MS} ms or more (the lever does nothing here, or logic / GPU bound the frame: the WPR barrier share tells)'], arms
        if bf['up'] < 0 and bf['mean'] <= SUBMIT_GAIN_MS and agree and fb >= fa * 0.99 and iv == 'GO':
            return (*exit_cap('GO', notes + [f'frame interval lower by {-bf["mean"]:.3f} ms (one-sided upper bound {bf["up"]:+.3f} < 0): the render thread bounded the frame in this scene, fps not lower, images the same, engaged, clean exit',
                                  'the WPR share of d3d11 in the render thread (under a third of the off arm\'s) is read by wpr-readout.ps1 (report)'], exit_unres), arms)
        why = []
        if not (bf['up'] < 0 and bf['mean'] <= SUBMIT_GAIN_MS):
            why.append(f'gain not shown (mean {bf["mean"]:+.3f}, upper bound {bf["up"]:+.3f}; needs mean <= {SUBMIT_GAIN_MS} and bound < 0)')
        if bf['up'] >= 0 and bound == 'GPU':
            why.append('DCS GPU use is high: the frame may be GPU bound, where a render-thread lever shows no gain')
        if not agree:
            why.append('pair and quad contrasts disagree')
        if fb < fa * 0.99:
            why.append('fps fell')
        if iv != 'GO':
            why.append(f'image check {iv}')
        return 'NOT RESOLVED', notes + ['; '.join(why)], arms
    if kind == 'k2trees':
        vb, faults, inert, leak = trees_engagement(tl, blocks, rb.live_writes(arm))
        notes.append(f'"vb spread:" window lines: {len(vb)}; B blocks without spread + pack at work: {inert or "none"}; A blocks with the spread on: {leak or "none"}')
        if faults:
            return 'INVALID', notes + ['the spread / packing faulted or was refused: ' + '; '.join(faults[:3])], arms
        if inert or leak:
            return 'INVALID', notes + ['the lever was inert or not switched (' + (f'B blocks {inert} without packed spread draws' if inert else '') + ('; ' if inert and leak else '') + (f'A blocks {leak} with the spread on' if leak else '') + '): nothing is judged'], arms
        if bad_exit:
            return 'KILL', notes + ['bad exit (the every-item rule: a crash or a hang at the exit is a KILL for a lever item)'], arms
        if not br:
            return 'NO DATA', notes + ['no render-thread data'], arms
        notes.append(f'render-thread cost of the trees (B - A): {btxt(br)}; frame interval B - A {btxt(bf)} (report)')
        if br['mean'] >= K2_GO_RT_MS and br['lo'] > 0 and agree_rt:
            return (*exit_cap('GO (TreesByLimit default on)', notes + [f'the hook costs the render thread {br["mean"]:+.3f} ms (>= {K2_GO_RT_MS}, one-sided lower bound {br["lo"]:+.3f} > 0): letting TreesByLimit stock the trees where the render thread limits pays; bound = {bound}'], exit_unres), arms)
        if br['up'] <= K2_CLOSE_RT_MS:
            return 'NO-GO (close N4)', notes + [f'the hook costs at most {br["up"]:+.3f} ms of render thread (one-sided upper bound <= {K2_CLOSE_RT_MS}): N4 has nothing to win'], arms
        return 'NOT RESOLVED', notes + [f'render-thread cost {br["mean"]:+.3f} ms between the limits (GO needs >= {K2_GO_RT_MS} with the lower bound > 0, close needs the upper bound <= {K2_CLOSE_RT_MS})'], arms
    if kind == 'cum_heavy':   # cumheavy (2026-12-10, pre-registered): the frame interval decides; rt / GPU reported
        bgu, bg = bounds(diffs(clean_pairs, 'gpu')), bounds(diffs(clean_pairs, 'gbusy'))
        sha = cpu_share_of(tl, [(x['s'], x['e']) for x in A]); shb = cpu_share_of(tl, [(x['s'], x['e']) for x in B])
        notes.append(f'REPORT (no criterion): render thread ms/frame B - A {btxt(br)}; DCS GPU use % B - A '
                     + (btxt(bgu).replace(' ms', ' points') if bgu else 'not measured')
                     + f'; DCS GPU busy ms per frame B - A {btxt(bg)}; CPU share of the perf verdict seconds A {f3(sha[0], 2, False)} '
                     f'({sha[1]} s), B {f3(shb[0], 2, False)} ({shb[1]} s)')
        if bad_exit:
            return 'KILL', notes + ['bad exit (a crash or a hang at the exit is a KILL for this lever item)'], arms
        if bf['lo'] > 0:
            return 'KILL', notes + [f'the set is slower in the CPU-bound scene: frame interval B - A one-sided 95 % lower bound {bf["lo"]:+.3f} > 0'], arms
        if bf['up'] < 0:
            return (*exit_cap('GO', notes + [f'the set is faster in the CPU-bound scene: frame interval B - A {bf["mean"]:+.3f} ms, one-sided 95 % upper bound '
                                              f'{bf["up"]:+.3f} < 0 (FG off: the gain the pilot\'s FG turns into margin); bound = {bound}'], exit_unres), arms)
        return 'NOT RESOLVED', notes + [f'frame interval B - A {bf["mean"]:+.3f} ms, one-sided 95 % {bf["lo"]:+.3f}..{bf["up"]:+.3f}: '
                                        'neither bound clears 0; the levers stay "exact, not slower"'], arms
    if kind in ('cum_ramp', 'cum_move'):
        if not br:
            return 'NO DATA', notes + ['no render-thread data'], arms
        # review rev1 #17: a guard without data cannot pass (it was True with no cadence records): missing -> NOT RESOLVED below
        cad_ok = cad_ratio is not None and cad_ratio >= 1.0 - CAD_GUARD
        notes.append(f'sum of the levers (all on - all off): frame interval {bf["mean"]:+.3f} ms [CI {bf["lo2"]:+.3f}..{bf["up2"]:+.3f}], render thread {br["mean"]:+.3f} ms [CI {br["lo2"]:+.3f}..{br["up2"]:+.3f}]')
        # cap1: the headroom table (it moves under a cap), printed in both regimes
        bg = bounds(diffs(clean_pairs, 'gbusy')); bb = bounds(diffs(clean_pairs, 'busy'))
        secs = rb.cadence_seconds(arm)
        sa, sb = cc.cadence_share(arm, [(x['s'], x['e']) for x in A], secs), cc.cadence_share(arm, [(x['s'], x['e']) for x in B], secs)
        d3 = (sb['3X'] - sa['3X']) if sa and sb else None
        shf = lambda c_: (f'1X {100 * c_["1X"]:.0f} / 2X {100 * c_["2X"]:.0f} / 3X {100 * c_["3X"]:.0f} %' if c_ else 'no OFXR cadence records')
        notes.append(f'headroom: DCS GPU busy per app frame (GPU use x interval) B - A {btxt(bg)}; render-thread busy % B - A {btxt(bb).replace(" ms", "")}; '
                     f'capped share A {f3(statistics.fmean(x["capped"] for x in A if x["capped"] is not None) if any(x["capped"] is not None for x in A) else None, 2, False)}, '
                     f'B {f3(statistics.fmean(x["capped"] for x in B if x["capped"] is not None) if any(x["capped"] is not None for x in B) else None, 2, False)}; '
                     f'adaptive cadence A {shf(sa)}, B {shf(sb)}' + (f' (3X share B - A {100 * d3:+.1f} points)' if d3 is not None else ''))
        if bad_exit:
            return 'KILL', notes + ['bad exit'], arms
        if capped:
            if bf['lo'] > 0 or br['lo'] > 0:
                return 'KILL', notes + ['the set is slower under the cap: ' + ('the frame interval\'s one-sided lower bound is above 0 (more missed slots / 3X time)' if bf['lo'] > 0 else f'{RT_LABEL} one-sided lower bound above 0 (more render work)')], arms
            gpu_ok = bg is not None and bg['up'] < CUM_GPU_NI_MS
            s3_ok = d3 is not None and d3 <= CUM_3X_GUARD
            if not agree_rt:
                notes.append(f'the pair and quad contrasts of the {RT_LABEL} disagree in sign (the primary under the cap): drift inside the start')
            if br['up'] < 0 and gpu_ok and s3_ok and cad_ok and agree_rt:
                return (*exit_cap('GO (headroom under the FG cap)', notes + [f'under the FG cap the set frees render-thread time (upper bound {br["up"]:+.3f} < 0) without buying it with GPU (DCS GPU busy upper bound {bg["up"]:+.3f} < {CUM_GPU_NI_MS}), 3X share not higher, cadence not lower, interval not slower: the levers ship (headroom; a frame-interval gain under adaptive FG would show as a lower 3X share)'], exit_unres), arms)
            why = []
            if not br['up'] < 0:
                why.append(f'{RT_LABEL} upper bound {br["up"]:+.3f} not below 0')
            if not gpu_ok:
                why.append('DCS GPU busy per frame ' + (f'upper bound {bg["up"]:+.3f} not below {CUM_GPU_NI_MS}' if bg else 'not measured'))
            if not s3_ok:
                why.append(f'3X share higher by {100 * d3:.1f} points' if d3 is not None else 'no OFXR cadence records (3X share not measured: the guard cannot pass)')
            if not cad_ok:
                why.append('FG cadence lower' if cad_ratio is not None else 'FG cadence (subs per app frame) not measured: the guard cannot pass')
            if not agree_rt:
                why.append(f'pair and quad contrasts of the {RT_LABEL} disagree')
            return 'NOT RESOLVED', notes + ['headroom not shown under the cap (' + '; '.join(why) + '): the levers stay "exact, not slower"'], arms
        if bf['lo'] > 0:
            return 'KILL', notes + ['the set is slower: the frame interval\'s one-sided lower bound is above 0 (fly the factorial with FG on to find the lever)'], arms
        if bf['up'] < 0 and cad_ratio is None:
            return 'NOT RESOLVED', notes + ['FG cadence (subs per app frame) not measured: the "cadence not lower" GO guard cannot pass (review rev1 #17)'], arms
        if bf['up'] < 0 and rt_noisy and cad_ok and agree:
            return (*exit_cap('GO', notes + [f'the set is faster on the frame interval (upper bound {bf["up"]:+.3f} < 0; {RT_LABEL} noisy, not judged), FG cadence not lower; bound = {bound}: the levers ship'], exit_unres), arms)
        if bf['up'] < 0 and br['up'] < 0 and cad_ok and agree:
            return (*exit_cap('GO', notes + [f'the set is faster on both endpoints (upper bounds {bf["up"]:+.3f} / {br["up"]:+.3f} < 0), FG cadence not lower; bound = {bound}: the levers ship'], exit_unres), arms)
        if br['up'] < 0 and not bf['up'] < 0 and not rt_noisy:
            return CYCLES_ONLY, notes + [f'{RT_LABEL} lower, {NOT_A_WIN} (bound = {bound}); the levers stay "exact, not slower"'], arms
        return 'NOT RESOLVED', notes + ['superiority not shown: the levers stay "exact, not slower"'], arms
    # mtlock, srvspan: report
    return 'REPORT', notes + [f'{name}: B - A frame interval {btxt(bf)}; render thread {btxt(br)}{" (noisy, not judged)" if rt_noisy else ""}; valid ({len(clean_pairs)} clean pairs, A/A agrees on the frame interval)'], arms


def handoff_report(tl, blocks, writes=()):
    """REPORT lines of the r10 "d3d submit: handoffs:" counters (never a verdict). cumv2 (2026-12-10, pre-registered before
    the cum2 flight): built from the lines inside B block windows ONLY ([s, rb.state_end] of each B block, a line covers the
    period before it; B = the window open). Lines anywhere else (A windows, the A/A, settle, post, before FLY) are counted and
    never used: the 0810 cum_ramp start's one line came before FLY and printed "met (median of all lines)". No line inside a
    B window -> the target is not evaluated."""
    hs = [(t, m) for t, l in tl for m in [HANDOFF_RX.search(l)] if m]
    if not hs:
        return ['d3d submit handoffs (r10 counters, REPORT): no "d3d submit: handoffs:" line (a build before cac9e778, or the window never open)']
    rows, b_dr, b_wk, b_lines, a_n = [], [], [], [], 0
    for i, (w, st) in enumerate(blocks, 1):
        end = rb.state_end(st['s'], st['e'], writes)
        ins = [(t, m) for t, m in hs if st['s'] < t <= end]
        if w != 'on':
            a_n += len(ins)
            continue
        if not ins:
            continue
        dr = statistics.fmean(float(m.group(1)) for _, m in ins)
        wk = statistics.fmean(float(m.group(2)) for _, m in ins)
        b_dr.append(dr); b_wk.append(wk); b_lines += ins
        rows.append(f'block {i} on: drains {dr:.1f}/frame, wakes {wk:.1f}/frame ({len(ins)} line(s)){" [dirty]" if st["dirty"] else ""}')
    outside = len(hs) - len(b_lines)
    where = (f'{outside} line(s) outside the B windows not used' + (f' ({a_n} inside A (paused) windows, {outside - a_n} in the A/A, settle, post '
             'or before FLY)' if outside else '')) if outside else 'no line outside the B windows'
    if not b_dr:
        return [f'd3d submit handoffs (r10 counters, REPORT; not a criterion): {len(hs)} line(s), none inside a B block window; {where}',
                f'product target "drains under about {HANDOFF_TARGET:.0f} per frame" (RUNNER_PLAN r10 item 2, REPORT): not evaluated '
                '(no line inside a B block window; cumv2: lines outside the B windows are never used)']
    bv = [float(m.group(1)) for _, m in b_lines]
    out = [f'd3d submit handoffs (r10 counters, REPORT; not a criterion; B windows only): {len(b_lines)} line(s) inside {len(b_dr)} B block window(s) '
           f'(window open): mean drains {statistics.fmean(b_dr):.1f}/frame (per-line median {statistics.median(bv):.1f}, max {max(bv):.1f}), '
           f'worker wakes {statistics.fmean(b_wk):.1f}/frame; {where}']
    tv = statistics.fmean(b_dr)
    out.append(f'product target "drains under about {HANDOFF_TARGET:.0f} per frame" (RUNNER_PLAN r10 item 2, REPORT): '
               + ('met' if tv < HANDOFF_TARGET else 'NOT met') + f' ({tv:.1f}/frame, B-block mean)')
    last = b_lines[-1][1]
    if last.group(3) or last.group(7):
        out.append(f'last handoffs line inside a B window: read back most {(last.group(3) or "-")[:120]}; Map kinds drained {(last.group(7) or "-")[:120]}'
                   + (f'; input binds unknown: outputs {last.group(4)}, tainted {last.group(5)}, overlap {last.group(6)} /frame' if last.group(4) else ''))
    out.append('handoffs per B block: ' + '; '.join(rows[:24]) + (f' (+{len(rows) - 24})' if len(rows) > 24 else ''))
    return out


def submit_states(tl, blocks, writes=()):
    """-> (switch lines, [why] per clean block in the wrong window state). B (on) = ENGAGED, A (off) = PAUSED.
    audit1: the state is judged over the measured window [s, rb.state_end] only (the next block's key is written, and may
    switch, just before its mark); a SWITCH to the wrong state inside that window still fails."""
    sw = sorted((t, m.group(2)) for t, l in tl for m in [SWITCH_RX.search(l)] if m)
    bad = []
    for i, (w, st) in enumerate(blocks, 1):
        if st['dirty']:
            continue
        want = 'ENGAGED' if w == 'on' else 'PAUSED'
        end = rb.state_end(st['s'], st['e'], writes)
        before = [x for t, x in sw if t <= st['s']]
        inside = [x for t, x in sw if st['s'] < t <= end]
        state = before[-1] if before else None
        if state != want or any(x != want for x in inside):
            bad.append(f'block {i} {w}: window {state or "never switched"}{" then " + "/".join(inside) if inside else ""} (wanted {want})')
    return sw, bad


CK_APPLIED_RX = re.compile(r'DCS Control live reload: applied ([^;]*)')
CK_WORKER_RX = re.compile(r'\bDcsTransportWorker=(\w+)')
# rev11 (review 10, silent pass): the "applied" line only says the key was READ. Whether the worker runs is Cheeky's own
# render-thread line (readout_block3.r_a1live reads the same lines; formats as the a1v start 20261209-1528):
#   "DCS transport worker engaged: focus DLSS (...) runs on thread N; ..."      the worker took over (rb3.WORKER_TID_RX)
#   "DCS transport worker not used: key off; DLSS evaluation on the render thread"   (or another reason before the ';')
#   "DCS transport worker: N focus evaluations off the render thread in 1.00 s (inline ..."   per second while it runs (rb2.CK_EVAL)
#   the worker failed: its own lines only (rev12, below; rev11 matched any "stopped for this session", the DLSS 5 latch too)
CK_ENGAGED = 'DCS transport worker engaged'
CK_NOTUSED_RX = re.compile(r'DCS transport worker not used: ([^;]*)')
CK_EVAL_RX = rb2.CK_EVAL
# rev12 (review 11): the worker's failure lines, verbatim from Cheeky's source (patches/cheeky, f9-integ / f7-integ, the
# trial-r9 cheeky-focus CheekyFoveatedDLSSRuntime.dll has all three strings):
#   dcs_transport_worker.inc dcs_worker_latch       "DCS transport worker stopped for this session: %s (0x%llX); DLSS evaluation is back on the render thread"
#   dcs_transport_worker.inc dcs_worker_log_deferred_done  "DCS transport worker: a deferred done waiter gave up after %lu s: DCS's ready value never came (%llu)"
#   dcs_transport_worker.hpp dcs_worker_route_name(latched_off) via dcs_worker_note_route
#                                                   "DCS transport worker not used: stopped after a failure on the worker; DLSS evaluation on the render thread"
# NOT the worker: Cheeky's DLSS 5 failure latch, external/cheeky/src/dlss_nr.cpp "DLSS-NR stopped for this session after %u
# consecutive failed evaluations ..." (and its skip reason / hotkey text "DLSS 5 stopped for this session ...", dcs_nr_failure_latch.hpp,
# dcs_nr_hotkey.hpp): reported under its own name (CK_NRLATCH_RX), never a worker failure.
CK_WFAIL_RX = cl.WORKER_FAIL_RX      # rev13: the shared pattern (cheeky_lines.py; the give-up line's "a " optional there)
CK_PREFIX_RX = re.compile(r'^\d\d:\d\d:\d\d(?:\.\d+)? \[T\d+\] ')
CK_NRLATCH_RX = cl.NR_LATCH_RX       # rev13: shared (cheeky_lines.nr_latch also reads the device-lost codes)
KEY_OFF_REASON = 'key off'
WORKER_KEY = 'DcsTransportWorker'


def norm(v):
    return None if v is None else str(v).strip().lower()


def worker_values(keys):
    """rev11 (review 10 #3): -> ((on, off), problem or None): the Cheeky DcsTransportWorker values of the plan's "keys" (kind
    cheeky), normalised; never hard-coded. Several plan entries with different values -> a problem."""
    ent = [d for d in (keys or {}).values() if isinstance(d, dict) and d.get('kind') == 'cheeky' and d.get('key') == WORKER_KEY]
    vals = {(norm(d.get('on')), norm(d.get('off'))) for d in ent}
    if not vals:
        return (None, None), f'the plan has no Cheeky {WORKER_KEY} key (plan5.json "keys", kind cheeky): its on / off values are unknown'
    if len(vals) > 1:
        return (None, None), f'the plan names Cheeky {WORKER_KEY} with different on / off values: {sorted(vals)}'
    on, off = next(iter(vals))
    if on is None or off is None or on == off:
        return (None, None), f'the plan\'s Cheeky {WORKER_KEY} on / off values are not usable (on {on}, off {off})'
    return (on, off), None


def worker_start(arm, kv):
    """rev11 (review 10 #3): -> ('on' | 'off', note, problem or None): the worker key's value at the DCS start, from the arm's
    cheeky-ini-flown.ini when present (absent key = the module default KEY_DEFAULTS), else the plan's off (the rig's cheekyIni
    holds every Cheeky key at its off value)."""
    on, off = kv
    ini = r4.flown_cheeky_ini(arm)
    if ini is None:
        return 'off', f'start value: no cheeky-ini-flown.ini, taken as the plan\'s off ({off})', None
    v = norm(ini.get(WORKER_KEY, KEY_DEFAULTS.get(f'CheekyFoveatedDLSS.{WORKER_KEY}')))
    src = 'cheeky-ini-flown.ini' + ('' if WORKER_KEY in ini else ' (key absent: the module default)')
    if v == on:
        return 'on', f'start value {WORKER_KEY}={v} (on) from {src}', None
    if v == off:
        return 'off', f'start value {WORKER_KEY}={v} (off) from {src}', None
    return 'off', '', f'the flown {WORKER_KEY}={v} in {src} is neither the plan\'s on ({on}) nor off ({off})'


def cheeky_worker_states(ck, blocks, writes=(), kv=('1', '0'), start='off'):
    """rev10 (review 9): -> (applied [(t, 'on'|'off'|'other <v>')], [why] per clean block whose Cheeky key was not applied in
    the block's state). ck = this start's Cheeky lines (rb3.cheeky_timed: rb2.cheeky_cut). The state at a block's measured
    start s is the value of the last "DCS Control live reload: applied ... DcsTransportWorker=<v>" line at / before s (`start`
    before any); a line applying the other value inside [s, rb.state_end] fails too (as submit_states). rev11: kv = the plan's
    (on, off) values (worker_values), start = worker_start. The applied line says the key was READ only: worker_runs says
    whether the worker ran."""
    on, off = kv
    ap = []
    for t, l in ck:
        m = CK_APPLIED_RX.search(l)
        w = m and CK_WORKER_RX.search(m.group(1))
        if w:
            v = norm(w.group(1))
            ap.append((t, 'on' if v == on else 'off' if v == off else f'other {v}'))
    ap.sort(key=lambda x: x[0])
    bad = []
    for i, (w, st) in enumerate(blocks, 1):
        if st['dirty']:
            continue
        end = rb.state_end(st['s'], st['e'], writes)
        before = [x for t, x in ap if t <= st['s']]
        state = before[-1] if before else start
        inside = [x for t, x in ap if st['s'] < t <= end]
        if state != w or any(x != w for x in inside):
            bad.append(f'block {i} {w}: worker {state}' + (' (no applied line yet: the start value)' if not before else '')
                       + (' then ' + '/'.join(inside) if inside else ''))
    return ap, bad


def worker_runs(ck, blocks, writes=(), start='off'):
    """rev11 (review 10 #1): whether Cheeky's transport worker RAN in each clean block, from its own lines (CK_* above).
    -> (state lines [(t, 'engaged' | <not-used reason>)], [why] per clean block, failure lines (CK_WFAIL_RX, the worker's own
    strings, whole start: rev12 judges them by place in worker_failures), eval lines [(t, N)]).
    At the block's measured start s (window [s, rb.state_end]):
      B (on)  the last engaged / not-used line at or before s is "engaged" (a "not used: <reason>" fails, the reason named);
              no "not used" line inside; N > 0 focus evaluations off the render thread inside.
      A (off) no "engaged" since the last "not used: key off" (before any line: the start value must be off); no "engaged"
              and no focus evaluations off the render thread inside."""
    st = []
    for t, l in ck:
        if CK_ENGAGED in l:
            st.append((t, 'engaged'))
        else:
            m = CK_NOTUSED_RX.search(l)
            if m:
                st.append((t, m.group(1).strip()))
    st.sort(key=lambda x: x[0])
    ev = sorted(((t, int(m.group(1))) for t, l in ck for m in [CK_EVAL_RX.search(l)] if m), key=lambda x: x[0])
    fails = [l.strip()[:160] for _, l in ck if CK_WFAIL_RX.search(l)]
    bad = []
    for i, (w, b) in enumerate(blocks, 1):
        if b['dirty']:
            continue
        s = b['s']; end = rb.state_end(s, b['e'], writes)
        before = [x for t, x in st if t <= s]
        inside = [x for t, x in st if s < t <= end]
        n = sum(k for t, k in ev if s < t <= end)
        nl = sum(1 for t, k in ev if s < t <= end and k > 0)
        why = []
        if w == 'on':
            last = before[-1] if before else None
            if last is None:
                why.append('no "engaged" line at or before its start')
            elif last != 'engaged':
                why.append(f'last line "not used: {last}"' + ('' if last == KEY_OFF_REASON else ' (not the key: the worker could not run)'))
            nu = [x for x in inside if x != 'engaged']
            if nu:
                why.append('"not used: ' + '" / "not used: '.join(nu) + '" inside')
            if n <= 0:
                why.append('0 focus evaluations off the render thread inside')
        else:
            ie = max((j for j, x in enumerate(before) if x == 'engaged'), default=-1)
            ik = max((j for j, x in enumerate(before) if x == KEY_OFF_REASON), default=-1)
            if ie > ik:
                why.append('engaged with no "not used: key off" since' + (f' (last line "not used: {before[-1]}")' if before[-1] != 'engaged' else ''))
            elif ie < 0 and ik < 0 and start == 'on':
                why.append('the start value is on and no "not used: key off" line yet')
            if 'engaged' in inside:
                why.append('"engaged" inside')
            if nl:
                why.append(f'{n} focus evaluations off the render thread inside ({nl} line(s))')
        if why:
            bad.append(f'block {i} {w}: ' + ', '.join(why))
    return st, bad, fails, ev


STEPS_FAILED_RX = rb2.STEPS_FAILED_RX     # rev16: shared (rb2)
GAVEUP_GRACE_S = 5              # rev13: a give-up line counts up to N + 5 s after the end of a B block (N from the line, 60)
WD_WORKER_TAG = 'Cheeky transport worker failed inside the blocks'   # rev13: the early check's own words (main reads them back)


def open_block_stop(arm, mk=None):
    """rev13 (review 12 #1) -> (time, source) where an OPEN last block ends, or (None, ''). rev16: moved to rb2.open_block_stop
    (every DLSS 5 latch reader uses it); this is it with this reader's BLOCK_RX."""
    return rb2.open_block_stop(arm, mk, BLOCK_RX)


def block_spans(mk, stop=None):
    """rev12: [(label, start mark, end or None)] of the "block k on|off" marks (BLOCK_RX). rev16: moved to rb2.block_spans
    (shared); this is it with this reader's BLOCK_RX."""
    return rb2.block_spans(mk, stop, BLOCK_RX)


def _where(spans, t):
    """The block label of time t in spans (block_spans), 'between the blocks', or None outside [first mark, last end)."""
    if not spans:
        return None
    if t < spans[0][1] or (spans[-1][2] is not None and t >= spans[-1][2]):
        return None
    for lab, s, e in spans:
        if s <= t and (e is None or t < e):
            return lab
    return 'between the blocks'


def _gaveup_from(spans, t, after_s):
    """rev13 (review 12 #2): the B block a give-up line at t may come from: the latest B block (label "... on") that ended at
    or before t, no more than after_s + GAVEUP_GRACE_S s before it -> (label, seconds after its end) or None."""
    best = None
    for lab, s, e in spans:
        if lab.endswith(' on') and e is not None and e <= t and (t - e).total_seconds() <= after_s + GAVEUP_GRACE_S:
            if best is None or e > best[1]:
                best = (lab, e)
    return (best[0], (t - best[1]).total_seconds()) if best else None


def worker_failures(ck, spans):
    """rev12 (review 11) -> (kills [(t, line, block label)], notes): the worker's failure lines (cheeky_lines.WORKER_FAIL_RX)
    of this start's Cheeky lines ck. Inside the blocks ([first block mark, end of the last block], spans = block_spans) a line
    is a KILL, named with its block; outside (A/A, settle, post, exit) it is a note only. rev13: a "deferred done waiter gave
    up after N s" line comes N s or more after its waiter started, so one outside the blocks up to N + GAVEUP_GRACE_S s after
    the end of a B block is a KILL. rev15 (wording): the line is logged at the next key-on period (the worker's ~1 s line runs
    only while the worker is used): its KILL names "a B block up to N s before" as the waiter's possible source. DLSS 5 /
    DLSS-NR latch lines (cheeky_lines.nr_latch, not the worker) are notes under their own name, with where they fell."""
    kills, notes, before, after, nr = [], [], [], [], []
    for t, l0 in ck:
        l = CK_PREFIX_RX.sub('', l0.strip())[:200]      # the line's own text, without Cheeky's "HH:MM:SS.mmm [Tn] " prefix
        if cl.worker_failure(l):
            w = _where(spans, t)
            g = cl.gaveup_after_s(l)
            src = _gaveup_from(spans, t, g) if g is not None else None
            # rev15: the give-up line comes from the worker's ~1 s line, which runs only while the worker is used: it is logged
            # at the next key-on period after the waiter's N s ran out, so the line names "a B block up to N s before" as its
            # possible source, not one block (rev13 named the latest B block)
            why = (f'a give-up is logged at the next key-on period after its waiter ran {g} s: the waiter may have started in a B block '
                   f'up to {g} s before') if g is not None else ''
            if w and g is not None and (w.endswith(' on') or (src and w != src[0])):
                w = f'{w} ({why})'
            elif not w and src:
                w = f'a B block up to {g} s before (logged {src[1]:.0f} s after {src[0]} ended, past the blocks; {why})'
            if w:
                kills.append((t, l, w))
            else:
                (before if spans and t < spans[0][1] else after).append((t, l))
        elif cl.nr_latch(l):
            nr.append((t, l, _where(spans, t)))
    if before:
        notes.append(f'Cheeky transport worker failure line(s) BEFORE the first block ({len(before)}; note only: the blocks after it ran '
                     f'with the worker in that state, the engagement checks read whether it still ran): first at {before[0][0]:%H:%M:%S}: {before[0][1]}')
    if after:
        notes.append(f'Cheeky transport worker failure line(s) AFTER the last block ({len(after)}; note only: no block was measured '
                     f'with it): first at {after[0][0]:%H:%M:%S}: {after[0][1]}')
    if nr:
        t, l, w = nr[0]
        notes.append(f'DLSS 5 (DLSS-NR) failure latch, Cheeky\'s DLSS 5, not the transport worker ({len(nr)} line(s)): at {t:%H:%M:%S} '
                     + (f'in {w}: the blocks from it on run without DLSS 5, A and B alike (rev13: only the blocks fully before it are judged)'
                        if w else 'outside the blocks')
                     + f' (reported, not a worker failure): {l}')
    return kills, notes


def arm_spans(arm, mk=None):
    """rev13: block_spans of the arm's marks with an open last block ended at open_block_stop -> (spans, note or '')."""
    mk = rb.marks(arm) if mk is None else mk
    stop, src = open_block_stop(arm, mk)
    sp = block_spans(mk, stop)
    note = (f'the last block ({sp[-1][0]}) had no closing mark: it ends at {stop:%H:%M:%S}, {src} (rev13; DCS\'s shutdown lines after '
            'it are outside the blocks)') if stop is not None and sp else ''
    return sp, note


def cum_worker_kill(arm, mk=None):
    """rev12: -> (kill note list or [], notes) for a cum_* start: a worker failure line inside the blocks is a KILL (as
    readout_block3.r_a1live: 'kill: <line>'). No Cheeky lines (cut to this start) = nothing to read here (the engagement
    check names that). rev13: the spans end an open last block at the watchdog / rig stop (arm_spans); the KILL wording
    names the line and its block and the set's other levers as a possible cause."""
    if rb2.cheeky_problem(arm):
        return [], []
    ck = rb3.cheeky_timed(arm)
    sp, snote = arm_spans(arm, mk)
    kills, notes = worker_failures(ck, sp)
    notes = ([snote] if snote else []) + notes
    if not kills:
        return [], notes
    t, l, w = kills[0]
    return ([f'KILL for the set: the worker\'s own failure line \'{l}\' in {w} at {t:%H:%M:%S}'
             + (f' (+{len(kills) - 1} more failure line(s))' if len(kills) > 1 else '')
             + '; the cause may be the worker or its interaction with another lever of the set (e.g. SubmitThreadPause) '
             '(rev12/rev13: a failure while the set ran is a failed lever, not "did not act")',
             f'kill: {l}'], notes)


def cum_nr_latch(arm, mk=None):
    """rev13 (review 12 #3) -> None or dict(t, line, where, block_start, device_lost, codes): the first DLSS 5 (DLSS-NR) latch
    line inside the blocks (arm_spans). block_start = the mark of the block it fell in (blocks from it on are not judged).
    rev16: read by the shared rb2.nr_latch_in on the same spans (line = the line without Cheeky's prefix, as before)."""
    if rb2.cheeky_problem(arm):
        return None
    sp, _ = arm_spans(arm, mk)
    nr = rb2.nr_latch_in(rb3.cheeky_timed(arm), sp)
    return dict(nr, line=nr['text'], block_start=nr['cut']) if nr else None


def nr_verdict(nr, pairs, need):
    """rev13: the verdict when the DLSS 5 latch leaves fewer clean pairs than the minimum: KILL on a device-lost code, else
    NOT RESOLVED (both name the latch in the notes)."""
    return 'KILL' if nr['device_lost'] else 'NOT RESOLVED'


def cum_set(it):
    """cumv2: the levers of a cum_* item = its plan5.json "keys" (gen-block5.ps1 cumKeys); an entry without keys reads as the
    set before v2 (CUM_LEGACY_KEYS)."""
    k = (it or {}).get('keys') if isinstance(it, dict) else None
    return tuple(k) if k else CUM_LEGACY_KEYS


def early_item_keys(plan, name):
    """cumv2: the item's keys from plan5.json (--plan, else the one next to this script) for the in-flight checks; the set
    before v2 when the plan or the item cannot be read."""
    try:
        p = json.load(open(plan or os.path.join(HERE, 'plan5.json'), encoding='utf-8-sig'))
        for it in p['blocks']['block5']['items']:
            if it.get('name') == name:
                return cum_set(it)
    except (OSError, ValueError, KeyError, TypeError):
        pass
    return CUM_LEGACY_KEYS


def submit_killed(tl):
    """cumv2: (time, reason) of the first "d3d submit: KILLED" line, or None."""
    for t, l in tl:
        m = SUBMIT_RX.search(l)
        if m and m.group(1) == 'KILLED':
            return t, m.group(2).strip(' :;')[:160]
    return None


def killed_text(k):
    """cumv2: the pre-registered wording of a KILLED submission window."""
    return f'KILLED at {k[0]:%H:%M:%S}: lever inert' + (f' ({k[1]})' if k and k[1] else '') if k else ''


def _rf():
    import readout_factorial as rf      # lazy: readout_factorial imports this module
    return rf


def eng_bpack_on(tl, s, e):
    """cumv2 bpack B (BillboardPack 272 with PinAtCreation 1 + spread 256): the spread per-draw hook not "out" and a
    "vb spread:" window line with packed > 0 in [s, e] (the k2trees / refly lines)."""
    rf = _rf()
    st = rf._last_state(tl, rf.VBPIN_STATE_RX, e)
    win = [(int(m.group(1)), int(p.group(1)) if p else 0) for t, l in tl if s <= t <= e for m in [rf.SPREAD_WIN_RX.search(l)] if m
           for p in [rf.PACKED_RX.search(l)]]
    packed = sum(x[1] for x in win)
    if st is not None and st[1] == 'out':
        return False, f'spread per-draw hook "out" since {st[0]:%H:%M:%S} (every billboard VB pinned: nothing can be packed)'
    if packed > 0:
        return True, f'{len(win)} spread window(s), {packed} draws packed'
    return False, (f'{len(win)} spread window(s), 0 draws packed' if win else 'no "vb spread:" window line in the window')


def eng_bpack_leak(tl, s, e):
    """cumv2 bpack A (BillboardPack 0): True (a leak) when a "vb spread:" window line in [s, e] packed draws."""
    rf = _rf()
    packed = sum(int(p.group(1)) for t, l in tl if s <= t <= e and rf.SPREAD_WIN_RX.search(l) for p in [rf.PACKED_RX.search(l)] if p)
    return (True, f'{packed} draws packed') if packed > 0 else (False, '')


def _lever_blocks(tl, ck, blocks, writes, on_fn, off_fn):
    """cumv2: [(block, state, why)] of the clean blocks whose lever evidence is wrong: B not engaged by on_fn, A engaged by off_fn;
    and the count of B blocks with evidence."""
    bad, ok = [], 0
    for i, (w, st) in enumerate(blocks, 1):
        if st['dirty']:
            continue
        s, e = st['s'], rb.state_end(st['s'], st['e'], writes)
        if w == 'on':
            act, ev = on_fn(tl, ck, s, e)
            if act:
                ok += 1
            else:
                bad.append(f'block {i} on: {ev}')
        else:
            act, ev = off_fn(tl, ck, s, e)
            if act:
                bad.append(f'block {i} off: {ev}')
    return bad, ok


def _short(bad, n=4):
    return '; '.join(bad[:n]) + (f' (+{len(bad) - n})' if len(bad) > n else '')


def cum_engagement(arm, tl, blocks, keys=None, set_keys=None):
    """rev10 (review 9): the early watchdog's cum_* engagement checks repeated in the final read -> (problems, info).
    cumv2 (2026-12-10, pre-registered before the cum2 flight): only the levers of the set (set_keys = the item's plan5.json
    keys; None = the set before v2, CUM_LEGACY_KEYS) are required, each with the evidence the readers already use:
      submit_pause  a "d3d submit: KILLED" line -> "submission thread: KILLED at hh:mm:ss: lever inert (<reason>)", read first;
                    else "d3d submit: ENGAGED" seen, no "not installed", every clean block in its SWITCH state (submit_states).
                    Not in the set: any ENGAGED / SWITCH / KILLED line is a note (SubmitThread=0 should leave it uninstalled).
      worker        Cheeky lines cut to this start (rb2.cheeky_cut via rb3.cheeky_timed), every clean block in its
                    DcsTransportWorker state by "DCS Control live reload: applied DcsTransportWorker=<v>" (cheeky_worker_states);
                    rev11: the worker RAN in every clean B block and not in any clean A block (worker_runs); on / off from the
                    plan's keys (worker_values), the start value from cheeky-ini-flown.ini (worker_start). rev12: failure lines
                    are read by cum_worker_kill (KILL inside the blocks), not here.
      bpack         B: eng_bpack_on (packed > 0, hook not out); A: no window packed draws (eng_bpack_leak).
      prefilter     readout_factorial.eng_prefilter: true in every clean B block, false in every clean A block.
      esk           readout_factorial.eng_emptyskip2: true in every clean B block, false in every clean A block.
    A failing check = the named lever did not act in that block: the set was not the set, nothing is judged."""
    probs, info = [], []
    cset = tuple(set_keys) if set_keys else CUM_LEGACY_KEYS
    writes = rb.live_writes(arm)
    sub = [m.group(1) for _, l in tl for m in [SUBMIT_RX.search(l)] if m]
    kil = submit_killed(tl)
    if 'submit_pause' in cset:
        sw, wrong = submit_states(tl, blocks, writes)
        if kil:
            probs.append(f'submission thread: {killed_text(kil)}')
        elif 'not installed' in sub:
            probs.append('submission thread: "d3d submit: not installed" (the thread is inert)')
        elif 'ENGAGED' not in sub:
            probs.append('submission thread: no "d3d submit: ENGAGED" line (SubmitThread=1 did not install the thread)')
        if not sw:
            probs.append('submission thread: no "d3d submit: SWITCH" line (SubmitThreadPause never acted)')
        elif wrong:
            probs.append('submission thread: window not in the block\'s state: ' + _short(wrong))
        elif not kil:
            info.append(f'submission thread: {len(sw)} SWITCH line(s), every clean block in its state')
    else:
        nsw = sum(1 for _, l in tl if SWITCH_RX.search(l))
        if kil or nsw or 'ENGAGED' in sub:
            info.append('submission thread NOT in the set but seen (SubmitThread=0 should leave it uninstalled; reported only): '
                        + ', '.join(x for x in ((f'{sub.count("ENGAGED")} ENGAGED' if 'ENGAGED' in sub else ''), (f'{nsw} SWITCH' if nsw else ''),
                                                (killed_text(kil) if kil else '')) if x))
    if 'worker' in cset:
        cp = rb2.cheeky_problem(arm)
        if cp:
            probs.append(f'Cheeky DcsTransportWorker: {cp}')
        else:
            ck = rb3.cheeky_timed(arm)
            kv, kp = worker_values(keys)
            if kp:
                probs.append(f'Cheeky DcsTransportWorker: {kp}')
            elif not ck:
                probs.append('Cheeky DcsTransportWorker: no Cheeky log lines in this start (Cheeky not loaded, DLSS 5 off?): the worker lever was inert')
            else:
                start, snote, sp = worker_start(arm, kv)
                if sp:
                    probs.append(f'Cheeky DcsTransportWorker: {sp}')
                elif snote:
                    info.append(f'Cheeky DcsTransportWorker: {snote}')
                ap, bad = cheeky_worker_states(ck, blocks, writes, kv, start)
                if not any(x == 'on' for _, x in ap):
                    probs.append(f'Cheeky DcsTransportWorker: no "DCS Control live reload: applied DcsTransportWorker={kv[0]}" line in this start: the worker never switched on')
                elif bad:
                    probs.append('Cheeky DcsTransportWorker: not in the block\'s state: ' + _short(bad))
                else:
                    info.append(f'Cheeky DcsTransportWorker: {len(ap)} applied line(s), every clean block in its state')
                # rev12: failure lines are not an engagement problem any more: inside the blocks they are the KILL read before
                # this check (cum_worker_kill), outside the blocks a note (worker_failures)
                wst, wbad, _wfail, wev = worker_runs(ck, blocks, writes, start)
                if not any(x == 'engaged' for _, x in wst):
                    probs.append(f'Cheeky transport worker: no "{CK_ENGAGED}" line in this start: the key was read, the worker never ran')
                elif wbad:
                    probs.append('Cheeky transport worker: did not run as the block\'s state wants: ' + _short(wbad))
                if not wbad and any(x == 'engaged' for _, x in wst):
                    info.append(f'Cheeky transport worker: {sum(1 for _, x in wst if x == "engaged")} "engaged" / {sum(1 for _, x in wst if x != "engaged")} "not used" line(s), '
                                f'{len(wev)} focus-evaluation line(s); ran in every clean B block, not in any clean A block')
    p2, i2 = lever_proofs(tl, blocks, writes, cset)
    return probs + p2, info + i2


def lever_proofs(tl, blocks, writes, cset):
    """cumv2: the engine levers' per-block evidence (bpack, prefilter, esk) for the levers of the set -> (problems, info).
    Used by the final read (cum_engagement) and the --early watchdog (on the blocks closed so far)."""
    probs, info, proofs = [], [], []
    if 'bpack' in cset:
        proofs.append(('BillboardPack (bpack)', lambda t, c, s, e: eng_bpack_on(t, s, e), lambda t, c, s, e: eng_bpack_leak(t, s, e),
                       'packed draws in every clean B block (hook in), none in any clean A block'))
    if 'prefilter' in cset:
        proofs.append(('BillboardPrefilterCache (prefilter)', lambda t, c, s, e: _rf().eng_prefilter(t, c, s, e),
                       lambda t, c, s, e: _rf().eng_prefilter(t, c, s, e), 'size cache 4-way with size-cache hits in every clean B block, in no clean A block'))
    if 'esk' in cset:
        proofs.append(('EmptySkip2 (esk)', lambda t, c, s, e: _rf().eng_emptyskip2(t, c, s, e),
                       lambda t, c, s, e: _rf().eng_emptyskip2(t, c, s, e), 'draws skipped in every clean B block, in no clean A block'))
    for nm, on_fn, off_fn, okw in proofs:
        bad, ok = _lever_blocks(tl, [], blocks, writes, on_fn, off_fn)
        if bad:
            probs.append(f'{nm}: not in the block\'s state: ' + _short(bad))
        elif not ok:
            probs.append(f'{nm}: no clean B block to show it acted')
        else:
            info.append(f'{nm}: {okw} ({ok} B block(s))')
    return probs, info


def cpu_share_of(tl, spans):
    """cumheavy: (CPU share of the perf verdict seconds inside the spans or None, seconds counted), as readout_refly.cpu_share
    (the vbgate vg_cpu gate): the perf line's "(g s GPU, c CPU, k capped, m mixed of n)" counts, CPU / n summed."""
    cpu = n = 0
    for t, l in tl:
        if 'perf: fps=' not in l or not any(s <= t <= e for s, e in spans):
            continue
        m = cc.VERDICT_RX.search(l)
        if m and m.group(9):
            cpu += int(m.group(6)); n += int(m.group(9))
    return (cpu / n if n else None), n


def heavy_aa_checks(tl, aa):
    """cumheavy (2026-12-10, pre-registered before any cum_heavy flight) -> (problems, info) on the A/A preamble, which runs with
    the set ON as shipped (BillboardPack 272, BillboardPrefilterCache 1: the sfilt lesson, the A/A must be in the state that keeps
    the scene CPU-bound):
      CPU-bound gate  CPU share of the A/A perf verdict seconds >= CPU_SHARE_MIN (0.60); fewer than 20 seconds counted or a lower
                      share -> INVALID (the scene is not the CPU-bound scene the item asks for)
      shipped state   every A/A window shows both levers acting (eng_bpack_on, readout_factorial.eng_prefilter), else INVALID
                      (the A/A was not in the shipped state)"""
    probs, info = [], []
    spans = [(x['s'], x['e']) for _, x in aa]
    sh, n = cpu_share_of(tl, spans)
    info.append(f'CPU-bound gate: CPU share {f3(sh, 2, False)} of {n} A/A perf verdict seconds (need >= {CPU_SHARE_MIN:.2f}, A/A with the set ON as shipped)')
    if sh is None or n < 20 or sh < CPU_SHARE_MIN:
        probs.append(f'not CPU-bound: CPU share {f3(sh, 2, False)} of {n} A/A perf verdict seconds (need >= {CPU_SHARE_MIN:.2f} over 20 s or more)')
    bad = []
    for k, (_, x) in enumerate(aa, 1):
        okp, evp = eng_bpack_on(tl, x['s'], x['e'])
        okf, evf = _rf().eng_prefilter(tl, [], x['s'], x['e'])
        if not okp:
            bad.append(f'aa {k}: BillboardPack: {evp}')
        if not okf:
            bad.append(f'aa {k}: BillboardPrefilterCache: {evf}')
    if bad:
        probs.append('the A/A was not in the shipped state (both levers ON): ' + _short(bad))
    else:
        info.append(f'A/A in the shipped state: both levers acting in {len(aa)} A/A window(s) (packed draws; size cache 4-way with hits)')
    return probs, info


def trees_engagement(tl, blocks, writes=()):
    """-> (window lines, fault lines, inert B blocks, A blocks with the spread on); per block over [s, rb.state_end] (audit1)."""
    vb = [(t, int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4))) for t, l in tl for m in [VB_RX.search(l)] if m]
    faults = [l.strip()[:160] for _, l in tl if VB_BAD_RX.search(l)]
    inert, leak = [], []
    for i, (w, st) in enumerate(blocks, 1):
        if st['dirty']:
            continue
        end = rb.state_end(st['s'], st['e'], writes)
        inn = [x for x in vb if st['s'] < x[0] <= end]
        if w == 'on' and not any(x[1] > 0 and x[2] > 0 and x[4] > 0 for x in inn):
            inert.append(i)
        if w == 'off' and any(x[1] > 0 for x in inn):
            leak.append(i)
    return vb, faults, inert, leak


def mission_check(arm, mis):
    if mis == 'heavy':
        return ''
    return r4.mission_check(arm, mis)


# ---------------------------------------------------------------------------------------------------- early (in flight)
CK_RELOAD_RX = re.compile(r'live reload: applied [^;]*\bDcsTransportWorker\b')


def early_plan_keys(plan=''):
    """rev12: plan5.json "keys" for the in-flight worker checks (--plan when the rig passes one, else plan5.json next to this
    script, the plan the runner flies); {} when unreadable (worker_values then names the problem)."""
    try:
        return json.load(open(plan or os.path.join(HERE, 'plan5.json'), encoding='utf-8-sig')).get('keys', {})
    except (OSError, ValueError):
        return {}


def early_check(argv):
    """--early (r9c): OK / ABORT from the start so far (early.py). Per item:
      every item  FLY reached, measurement marks, perf lines fresh, fps median >= 16 (early.MIN_FPS_DEFAULT) since the first mark.
      submit      "d3d submit: ENGAGED" seen, no "not installed"; every closed block in its window state by the SWITCH lines
                  (B ENGAGED, A PAUSED; none at all = the pause key never acted).
      k2trees     every closed B block has a "vb spread:" line with stride > 0, spread > 0 and packed > 0; no A block has
                  stride > 0; no spread fault / refused line.
      cum_*       the SWITCH states as submit (submit_pause is in the set) and, once a B block closed, a Cheeky
                  "live reload: applied ... DcsTransportWorker" line (the Cheeky lever acts: DLSS 5 on); rev11: and a
                  "DCS transport worker engaged" line (the worker ran, not only the key read), no "stopped for this
                  session" / "deferred done waiter gave up" line.
                  rev12 (review 11): on the blocks closed so far, the final read's per-block checks (cheeky_worker_states:
                  the applied value per block; worker_runs: engaged / "not used: key off" / focus evaluations per block),
                  on / off from plan5.json keys (--plan, else the one next to this script); any failing -> ABORT. A worker
                  failure line (the worker's own strings) inside the blocks -> ABORT too: it is a KILL, not an INVALID-class
                  cause, but nothing more is learnt by flying on; the final read keeps the KILL through the watchdog error
                  (main: only when that error names the worker failure, WD_WORKER_TAG). Outside the blocks, and a DLSS 5
                  latch line: info only.
                  rev13 (review 12 #8): the rig runs this watchdog ONCE (~2-3 min into the start, after the first ABBA): it
                  sees only the blocks closed by its snapshot ("early-now" closes the running one). A failure later in the
                  start is not caught in flight; the final read judges it.
                  cumv2 (2026-12-10, pre-registered before the cum2 flight): only the levers of the item's set (plan5.json
                  keys, --plan else the plan next to this script) are checked: the SWITCH / ENGAGED checks only with
                  submit_pause in the set, the Cheeky checks only with worker, and bpack / prefilter / esk on the closed
                  blocks by lever_proofs (the final read's evidence). With submit_pause in the set a "d3d submit: KILLED"
                  line ABORTs at this (first) run: "d3d submit: KILLED at hh:mm:ss: lever inert (<reason>)". Without it, a
                  submission thread seen is info only.
      g13b       the OFXR flight log is there; once a 2X and a 3X block are closed, the 3X block's subs per app frame is
                  > 1.2 x the 2X block's (the live switch); else ABORT.
      srvspan     the common checks only.
      cum_heavy   (cumheavy 2026-12-10) once both A/A windows closed: the CPU-bound gate and both levers acting in the A/A
                  (heavy_aa_checks) -> ABORT on a problem; then the cum v2 engagement of the closed blocks (bpack, prefilter).
      cap (cap1)  submit, srvspan (frame-interval endpoint): more than 50 % of the A/A perf lines capped -> ABORT "capped:
                  frame interval cannot move". cum_*: the cap share is reported (capped = read on the headroom, no abort).
    """
    import early
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps)
    tl = rb.timed(a.arm, rb.lines(rb.qvlog(a.arm)))
    bl = early.blocks_so_far(a.arm, BLOCK_RX, SETTLE)
    blocks = [(w, dict(s=s, e=e, dirty=[])) for w, s, e, m in bl]
    info.append(f'{len(blocks)} block(s) closed ({"".join("B" if w == "on" else "A" for w, _ in blocks)})')
    name = a.item
    if name in CAP_FT_ITEMS or name in HEADROOM_ITEMS:
        cap_p, cap_i = cc.cap_check(a.arm, tl, AA_RX, SETTLE)
        info.append(cap_i + (' (capped: read on the headroom)' if cap_p and name in HEADROOM_ITEMS else ''))
        if cap_p and name in CAP_FT_ITEMS:
            probs.append(cap_p)
    # cumv2 (2026-12-10, pre-registered before the cum2 flight): a cum item checks only the levers of its set (plan5.json keys)
    if name == 'cum_heavy':     # cumheavy (2026-12-10, pre-registered): the CPU-bound gate and the shipped-state A/A, once the A/A closed
        aaw = [(w, dict(s=s, e=e)) for w, s, e, m in early.blocks_so_far(a.arm, AA_RX, SETTLE)]
        if len(aaw) >= 2:
            hp, hi = heavy_aa_checks(tl, aaw)
            probs += hp; info += hi
    ikeys = early_item_keys(a.plan, name) if name in CUM_ITEMS else None
    sub_on = name == 'submit' or (ikeys is not None and 'submit_pause' in ikeys)
    if name in ('submit',) + CUM_ITEMS:
        sub = [m.group(1) for _, l in tl for m in [SUBMIT_RX.search(l)] if m]
        kil = submit_killed(tl)
        if not sub_on:
            if kil or 'ENGAGED' in sub:
                info.append('submission thread not in the set but seen (SubmitThread=0 should leave it uninstalled; reported only)'
                            + (f': {killed_text(kil)}' if kil else ''))
        elif kil and name != 'submit':
            # cumv2: the window KILLED itself (0810 cum_ramp: our own cockpit mask hooked xrEndFrame on top of the wrapper during
            # the mission load, before FLY): the lever is inert for the rest of the start; the watchdog stops it at its first run
            probs.append(f'd3d submit: {killed_text(kil)}: the submission window does not act for the rest of the start')
        else:
            if kil:      # submit: its pre-registered rule makes a KILLED line a NO-GO in the final read; no abort here
                info.append(f'd3d submit: {killed_text(kil)} (the final read judges it: NO-GO by the submit rule)')
            if 'not installed' in sub:
                probs.append('"d3d submit: not installed": the submission thread is inert')
            elif 'ENGAGED' not in sub:
                probs.append('no "d3d submit: ENGAGED" line: SubmitThread=1 did not install the thread')
            if blocks:
                sw, wrong = submit_states(tl, blocks, rb.live_writes(a.arm))
                if not sw:
                    probs.append('no "d3d submit: SWITCH" line after the key changes: SubmitThreadPause did not act (key name or build)')
                elif wrong:
                    probs.append('the submit window is not in the block\'s state: ' + '; '.join(wrong[:3]))
                else:
                    info.append(f'SubmitThreadPause: {len(sw)} SWITCH line(s), every closed block in its state')
    if name in CUM_ITEMS and any(w == 'on' for w, _ in blocks):
        lp, li = lever_proofs(tl, blocks, rb.live_writes(a.arm), ikeys)
        probs += lp; info += li
    if name in CUM_ITEMS and 'worker' in ikeys and any(w == 'on' for w, _ in blocks):
        import readout_block3 as rb3
        ck = rb3.cheeky_timed(a.arm)
        if rb2.cheeky_problem(a.arm):
            probs.append(rb2.cheeky_problem(a.arm))
        elif not ck:
            probs.append('no Cheeky log lines: Cheeky is not loaded (DLSS 5 off?), its DcsTransportWorker lever is inert')
        elif not any(CK_RELOAD_RX.search(l) for _, l in ck):
            probs.append('no Cheeky "live reload: applied ... DcsTransportWorker" line after a B block: the Cheeky lever did not switch')
        else:
            # rev11 (review 10 #2): the applied line says the key was read only; the worker must also have run, and not failed
            eng = any(CK_ENGAGED in l for _, l in ck)
            if not eng:
                probs.append(f'no Cheeky "{CK_ENGAGED}" line after a B block: the key was read, the worker never ran')
            # rev12 (review 11 #3): the final read's per-block checks on the blocks closed so far (the snapshot's "early-now"
            # closes the running one). rev13 (review 12 #8): the rig runs the watchdog ONCE, ~2-3 min in: it sees only the
            # blocks closed by then; a worker that stops running later is judged by the final read, not caught in flight
            keys = early_plan_keys(a.plan)
            kv, kp = worker_values(keys)
            if kp:
                probs.append(f'Cheeky DcsTransportWorker: {kp}')
            elif blocks:
                wr = rb.live_writes(a.arm)
                start, _sn, sp = worker_start(a.arm, kv)
                if sp:
                    probs.append(f'Cheeky DcsTransportWorker: {sp}')
                else:
                    _ap, bad = cheeky_worker_states(ck, blocks, wr, kv, start)
                    if bad:
                        probs.append('Cheeky DcsTransportWorker not in the block\'s state: ' + '; '.join(bad[:3]))
                    if eng:
                        _wst, wbad, _wf, _wev = worker_runs(ck, blocks, wr, start)
                        if wbad:
                            probs.append('Cheeky transport worker did not run as the block\'s state wants: ' + '; '.join(wbad[:3]))
                        elif not bad:
                            info.append(f'Cheeky transport worker: ran in every closed B block, not in any closed A block ({len(blocks)} block(s))')
            # rev12: a worker failure inside the blocks is the item's KILL (the final read keeps it through this abort)
            wk, wn = worker_failures(ck, block_spans(rb.marks(a.arm)))
            info += wn
            if wk:
                probs.append(f'{WD_WORKER_TAG} ({wk[0][2]} at {wk[0][0]:%H:%M:%S}): KILL for the set, '
                             f'the flight stops here (the read-out keeps the KILL): {wk[0][1]}')
            elif eng and not probs:
                info.append('Cheeky transport worker: "engaged" seen after the key was applied, no failure line inside the blocks')
    if name == 'k2trees':
        vb, faults, inert, leak = trees_engagement(tl, blocks, rb.live_writes(a.arm))
        if faults:
            probs.append('spread / packing fault: ' + faults[0])
        if inert:
            probs.append(f'B block(s) {inert} without a "vb spread:" line with packed spread draws: the trees lever is inert')
        if leak:
            probs.append(f'A block(s) {leak} with the spread on: the key did not switch off')
        if not (faults or inert or leak) and any(w == 'on' for w, _ in blocks):
            info.append(f'trees lever engaged ({len(vb)} "vb spread:" window lines)')
    if name == 'g13b':
        ev = rb.present_events(a.arm)
        if not ev:
            probs.append('no OFXR flight log records: the FG cadence cannot be read')
        else:
            c2 = [x for x in (rb.subs_per_app(ev, [(b['s'], b['e'])]) for w, b in blocks if w == 'off') if x]
            c3 = [x for x in (rb.subs_per_app(ev, [(b['s'], b['e'])]) for w, b in blocks if w == 'on') if x]
            if c2 and c3:
                r = statistics.fmean(c3) / statistics.fmean(c2)
                info.append(f'cadence 2X {statistics.fmean(c2):.2f}, 3X {statistics.fmean(c3):.2f} subs per app frame')
                if r <= 1.2:
                    probs.append(f'the 3X block\'s cadence is {r:.2f} x the 2X block\'s (<= 1.2): triple_frame_gen did not switch live')
    return early.finish(probs, info)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if '--early' in argv:
        import early
        return early.guarded(early_check, argv)
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--run', required=True)
    ap.add_argument('--repo', default=r'E:\Storage\Code Projects\DCSControl\.claude\worktrees\r12-integ')
    ap.add_argument('--plan', default=os.path.join(HERE, 'plan5.json'))
    ap.add_argument('--substitute', default='')
    ap.add_argument('--heavy-mission', default='')
    ap.add_argument('--judder', default='')
    ap.add_argument('--dcs-logs', default=rb3.DCS_LOGS)
    ap.add_argument('--out', default='')
    a = ap.parse_args(argv)
    a.out = a.out or os.path.join(a.run, 'readout-block5.md')
    plan = json.load(open(a.plan, encoding='utf-8-sig'))
    c = rb2.Ctx2(a)
    import exitrule as er
    rows, body = [], []
    c.plan_keys = plan.get('keys', {})      # rev5: the lever keys of each item (item_lever)
    for it in plan['blocks']['block5']['items']:
        name = it['name']
        c.older = []
        c.exit_kill = False
        c.exit_before = None
        c.worker_kill = False
        c.nr_kill = False
        c.nr_lost = []          # rev16: [(arm, latch)] of the device-lost DLSS 5 latch (rb2.nr_keep_through)
        try:
            st, notes, arms = read_item(c, it)
        except Exception as e:      # a read-out that breaks on odd data must not hide the others
            st, notes = 'ERROR', [f'{type(e).__name__}: {e}']
            try:                    # rev5: still the item's arms, so the rig error / exit notes are not lost
                arms = c.newest(name, name)
            except Exception:
                arms = []
        errs = rb.arm_errors(sorted(set(arms)))
        # rev4 (review 3 item 1): a lever item whose exit verdict is a KILL keeps it when the rig's only errors are a crash / not
        # running at stop (exitrule.split_rig_errors); any other rig error (VRAM gate, watchdog, ...) is still NO DATA
        # rev5: the same split with hard evidence for frozen / awake / VR start errors; a crash before the lever was switched on
        # (c.exit_before) reads NO DATA "crashed before the lever was switched" through the same errors
        kill = bool(c.exit_kill) and name in BAD_EXIT_VERDICT
        before = bool(c.exit_before) and name in BAD_EXIT_VERDICT
        block, passed = er.split_rig_errors(errs, c.a.dcs_logs)
        through = (kill or before) and bool(passed) and not block
        for arm, e in (passed + block if through else errs):
            notes.insert(0, f'arm {os.path.basename(arm)}: the rig reports "{e[:260]}": read through to its exit (rev4/rev5: a crash is judged, not NO DATA)'
                         if through else f'arm {os.path.basename(arm)} aborted by the rig: {e[:200]}')
        # rev12: a cum_* worker failure inside the blocks (read from the logs) stays a KILL when the rig's only errors are the
        # in-flight watchdog's abort (the watchdog stops the start on that same failure): not INVALID (watchdog)
        # rev13 (review 12 #1): only when the watchdog's own error names the worker failure (its WD_WORKER_TAG words or a worker
        # failure line); a watchdog abort for any other reason stays INVALID (watchdog) whatever the logs show after it
        wd_only = bool(errs) and all(rb.WATCHDOG_TAG in e and (WD_WORKER_TAG in e or cl.worker_failure(e)) for _, e in errs)
        if not through and getattr(c, 'worker_kill', False) and st.startswith('KILL') and wd_only:
            notes.insert(0, f'the in-flight watchdog stopped the start ({errs[0][1][:200]}); the worker failure inside the blocks is read '
                         'from the logs: the KILL stands (rev12: a failed lever is not hidden as INVALID (watchdog))')
        elif not through and getattr(c, 'nr_kill', False) and rb2.nr_kill_through(st, errs, notes, getattr(c, 'nr_lost', []), c.a.dcs_logs):
            # rev15: a device-lost DLSS 5 latch inside the blocks (rev14: a KILL in every case) stands through the rig's /
            # watchdog's errors; rev16 (the user's rule, rb2.nr_keep_through): only when the latch came before the error time,
            # never over a VRAM gate / guard error (its note is in notes either way)
            pass
        elif not through:
            st = rb.aborted_status(st, errs, notes)
            for arm, e in block:
                if '[rev5: no hard evidence' in e:
                    notes.insert(0, f'arm {os.path.basename(arm)}: {e[e.index("[rev5"):][:200]}')
        mis = MISSION.get(name)
        for arm in sorted(set(arms)):
            why = mission_check(arm, mis)
            if why and kill and not block:
                notes.insert(0, why + ' (not applied: the exit verdict is a KILL, rev4)')
            elif why and before and not block:
                notes.insert(0, why + ' (not applied: crashed before the lever was switched, rev5)')
            elif why:
                notes.insert(0, why)
                st = 'NO DATA'
        if before and not block:
            st = er.BEFORE_STATUS
        notes += [rb.arm_info(x) + ' (whole arm)' for x in sorted(set(arms))]
        rows.append(f'| {name} | {LABEL.get(name, "")} | **{st}** | {len(set(arms))} |')
        body.append(f'### {name}: {LABEL.get(name, "")} -> {st}\n')
        body.append(f'Arm folders: {", ".join(os.path.basename(x) for x in sorted(set(arms))) or "none"}\n')
        body += [('- ' + n) if not n.startswith('|') else n for n in notes]
        body.append('')
    md = [f'# Read-out block5: {os.path.basename(os.path.normpath(a.run))}', '',
          f'Written {dt.datetime.now():%Y-%m-%d %H:%M} by readout_block5.py.', '',
          '| item | what | verdict | arms |', '|---|---|---|---|'] + rows + ['', '## Items', ''] + body
    try:                            # the G11 instrument re-measured with DCS in front (VERDICTS.md G11)
        import readout_aa_pool as aap
        md += [''] + aap.pool([a.run])[0]
    except Exception as e:
        md += ['', f'A/A pool: ERROR {type(e).__name__}: {e}']
    with open(a.out, 'w', encoding='utf-8') as fh:
        fh.write('\n'.join(md))
    print('\n'.join(rows))
    print('wrote', a.out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
