# Documentation index

Every document in the repository, grouped by who reads it. One line each. The project overview is the
[README](../README.md) at the repository root.

## Pilots

- [USER_GUIDE.md](USER_GUIDE.md): every page of the app in order, what each feature costs, the in-flight keys, and what
  to do when something goes wrong. Start here.
- [SETUP.md](SETUP.md): installing, the guided setup, prerequisites and the Pimax / Sboys routes.
- [FIRST_FLIGHT.md](FIRST_FLIGHT.md): a careful first-test checklist for a new PC or headset.
- [FRAME_PACING.md](FRAME_PACING.md): frame generation (2X / 3X / Auto), FPS limits and how the refresh rate is read.
- [NEURAL_TUNING.md](NEURAL_TUNING.md): the DLSS 5 page's controls and their mapping from RenoDX settings.
- [RELEASE_NOTES.md](RELEASE_NOTES.md): what changed in each version.

## Features in depth

- [PERCEPTION.md](PERCEPTION.md): the perception features (eye-focus blur, G vision, depth boost…) and the gaze and
  saccade helpers they share.
- [PUPIL_SHIFT.md](PUPIL_SHIFT.md): the pupil shift OpenXR layer: rendering each eye from where the pupil is.
- [FIXATION_DEPTH.md](FIXATION_DEPTH.md): how the depth of the point the pilot looks at is measured and filtered.
- [FAR_DEPTH.md](FAR_DEPTH.md): far depth, the disparity warp that separates distant objects from the terrain.
- [FOCUS_MOTION.md](FOCUS_MOTION.md): the focus views' motion vectors and per-pixel depth exported to frame generation
  (motion contract revision 4).
- [QUAD_FOCUS_ADAPTER.md](QUAD_FOCUS_ADAPTER.md): the Cheeky focus-pair adapter that runs DLSS 5 on the Quad Views
  focus views.
- [BINAURAL_AUDIO.md](BINAURAL_AUDIO.md): 3D headphone audio (HRTF) for DCS.
- [BINAURAL_AUDIO_HOOKS.md](BINAURAL_AUDIO_HOOKS.md): the hook contract in DCS's `ed_sound.dll` for 3D audio.
- [COCKPIT_SPACE.md](COCKPIT_SPACE.md): cockpit space, out-of-head 3D audio for every aircraft.
- [INTERFACE.md](INTERFACE.md): the web interface: pages, layout rules, colours and the WebView2 host.
- [APP_ICON.md](APP_ICON.md): the application icon and its files.
- [APPROACHES.md](APPROACHES.md): the October 2026 comparison of ways to combine DLSS, Quad Views and frame generation,
  and the approach chosen (a historical record).

## Performance

- [PERFORMANCE.md](PERFORMANCE.md): the performance and quality controls and the October optimization round.
- [LEVERS.md](LEVERS.md): every performance lever and ini key, with its default and what it does.
- [MEASUREMENTS.md](MEASUREMENTS.md): the verdict ledger: shipped GOs, NO-GOs, reopen candidates, open items and the
  measurement rules.
- [ROBUSTNESS.md](ROBUSTNESS.md): how the engine module keeps working, or stands down safely, when DCS is updated.
- [FRAME_PACING.md](FRAME_PACING.md): frame-generation pacing and FPS caps.
- [OFXR_LIMITS.md](OFXR_LIMITS.md): what the frame-generation layer is known not to do well, with numbers.
- [performance-results.json](performance-results.json): stage-cost benchmark results (DLSS and Quad Views stages).

## Development

### How tracking works

One file per concern; each fact lives in one place and the others link to it.

| Concern | File |
|---|---|
| Every lever and ini key, its default as shipped, its status and its latest verdict (one line) | [LEVERS.md](LEVERS.md) |
| Every verdict with its numbers, date, DCS build and evidence; the pre-registered rules; open and invalid reads | [MEASUREMENTS.md](MEASUREMENTS.md) |
| Everything still owed: flights, reads, pilot checks, with what gives the verdict; in two parts, [Release](MEASUREMENTS.md#release) (blocks the next release) and [Backlog](MEASUREMENTS.md#backlog) | [MEASUREMENTS.md, Retest queue](MEASUREMENTS.md#retest-queue) |
| Work only on branches outside the integration branch, branches to delete, features planned and never built | [PARKED.md](PARKED.md) |
| How each lever finds DCS's code (by content, not by address) and what is still tied to a build | [ROBUSTNESS.md](ROBUSTNESS.md) |
| Frame generation layer limits and its ini keys | [OFXR_LIMITS.md](OFXR_LIMITS.md) |
| What the next version tells users | [RELEASE_NOTES.md](RELEASE_NOTES.md) top section ("# Unreleased" between releases) |

Rules for keeping it current:

- A new verdict gets a row in MEASUREMENTS (with an `<a id>` anchor, date, DCS build and evidence path) and its LEVERS
  verdict cell links that anchor. Pre-registered rules are never loosened after the data; a row whose own numbers meet a
  stated rule may be relabelled, marked "reclassified YYYY-MM-DD by rule (line N)".
- Every open row (NOT RESOLVED, INVALID, NO DATA, PILOT CHECK, never flown, weak, never measured) has a Retest queue
  entry or a "no retest: <reason>" note.
- A queue entry leaves the queue only by linking the new verdict's anchor and its run folder. An entry that blocks the
  release goes in the queue's Release part, any other in Backlog; a branch writes its entry as `Q?` (anchor
  `q-new-<branch>`), numbered at merge (the checker warns until then).
- Engagement and smoke checks that claim no gain are read by `tools/live/readers/readout_logcheck.py`; the check's rule
  is its spec in `tools/live/readers/specs/`, and the spec's sha16 is what MEASUREMENTS registers.
- A branch with commits the integration branch lacks has a PARKED.md row, written from git by
  `tools/check_levers_doc.py --write-branches` (a new branch reads `TODO: describe` until described); a merge moves it
  to "Merged into" by hand.
- Release notes carry no hedged, pending or untested claim: a claim waiting on a flight is listed under
  [Needs update](#needs-update) instead.
- State lines name the integration branch and the date.
- Before a commit, run `py -3 -I tools/check_levers_doc.py` (from the repository root).

### Documents

- [DEVELOPING.md](DEVELOPING.md): branches, worktrees, the quiet lock, build speed, releases, parked features, keeping
  track of levers.
- [PARKED.md](PARKED.md): work that lives only on branches outside the integration branch, and branches to delete.
- [VALIDATION.md](VALIDATION.md): offline validation evidence of the 0.2-0.4 releases (a historical record).
- [history/PLAN_DCS_VR.md](history/PLAN_DCS_VR.md): the feasibility and development plan of October 2026 for the
  0.2-0.4 previews (a historical record).
- [THIRD_PARTY.md](THIRD_PARTY.md): pinned third-party components, their revisions, licences and local changes.
- [../README.md#for-developers](../README.md#for-developers): how the pieces fit, build and test commands, the command
  line, documentation screenshots.

### Component documents

- [native/dcs-cpu-opt/README.md](../native/dcs-cpu-opt/README.md): the CPU optimizations component (imported from
  Rolln-dev/dcs-cpu-opt).
- [native/dcsqvcull/tools/README_hook_sigs.md](../native/dcsqvcull/tools/README_hook_sigs.md): byte signatures of the
  engine module's hook sites, to check them after a DCS update.
- [native/dcsqvcull/PER_EYE_PASS_DESIGN.md](../native/dcsqvcull/PER_EYE_PASS_DESIGN.md): design and gates of one
  geometry pass per eye (parked).
- [native/dcsqvcull/FOCUS_TWIN_RETEST.md](../native/dcsqvcull/FOCUS_TWIN_RETEST.md): the FocusTwin retest and why it was
  shelved.
- [native/dcsqvcull/LIVE_MEASUREMENT_PLAN.md](../native/dcsqvcull/LIVE_MEASUREMENT_PLAN.md): the live measurement plan of
  the 2026-11-10 audit (a record).
- [native/pupil_shift/virtual_lens/README.md](../native/pupil_shift/virtual_lens/README.md): the virtual lens study for
  the Pimax micro-OLED optics.
- [tools/rig/README.md](../tools/rig/README.md): the unattended frame-generation flight rig: how to run it.
- [tools/rig/RIG.md](../tools/rig/RIG.md): how the rig was built and what its first flights showed (a record; the
  README wins where they differ).
- [tools/release-matrix/README.md](../tools/release-matrix/README.md): the release flight matrix that must pass before a
  release.
- [tools/runtime-probe/README.md](../tools/runtime-probe/README.md): the runtime probe for two-layer composition.
- [tools/runtime-probe/CHAIN.md](../tools/runtime-probe/CHAIN.md): the probe's chain mode, the whole layer chain without
  DCS.
- [tools/runtime-probe/REPLAY.md](../tools/runtime-probe/REPLAY.md): the foveated replay tool.
- [tools/listening-test/README.md](../tools/listening-test/README.md) and
  [RATING_SHEET.md](../tools/listening-test/RATING_SHEET.md): the blind cockpit space listening test.
- `tools/fgpace`, `tools/bench`, `tools/abtest`, `tools/etw`, `tools/vram`, `tools/shaders`, `tools/symbols`: measurement
  and analysis scripts; each script's header says what it does.
- `scripts/`: build, test, release and check scripts; usage is in [DEVELOPING.md](DEVELOPING.md) and the root
  [README](../README.md#build-and-test).

## Release

- [RELEASE_NOTES.md](RELEASE_NOTES.md): one section per version; its first heading sets the version being released.
- [DEVELOPING.md#releases](DEVELOPING.md#releases): how a release is built, signed, tested and uploaded.
- [tools/release-matrix/README.md](../tools/release-matrix/README.md): the flight matrix gate.
- [screenshots/](screenshots/) and [app-icon-preview.png](app-icon-preview.png): images used by the guide, the manual and
  the README, rendered by the app's documentation views.

## Where things live

- **`artifacts/`** (git-ignored, local to the developer's PC): flight runs and readouts
  (`artifacts/motion-study/fg-diag/runs/`), audits, plans, rig output and built native components. The evidence that
  [MEASUREMENTS.md](MEASUREMENTS.md) cites is there; it is not published.
- **Engine research notes** (a local folder outside the repository): the research notes and reports behind the October engine levers.
- **`external/`** (git-ignored): the pinned upstream trees the build scripts clone and patch.
- **Session notes and memory** of the developer's assistants are not in the repository. Anything a reader needs must be
  written into these documents.

## Needs update

When a document falls behind the app, list it here with what to change. Open on 2026-12-21 (`integ/levers-079`,
55196c73; last release 0.7.8-preview.2):

- **RELEASE_NOTES, next version**: there is no "# Unreleased" section for what `integ/levers-079` adds. When it becomes
  a release, the notes name what ships: the Cull hidden distant trees option (judged usable 12-21,
  [Q66](MEASUREMENTS.md#q66)), the grass shader choice of packed distant trees ([Q82](MEASUREMENTS.md#q82)) and the
  frame-generation summary in the diagnostic package. Measurement keys (EmptyItemsSkip) and levers still owed a flight
  stay out: the release offset at 2X ([Q69](MEASUREMENTS.md#q69)), PayloadLean=2 (Q72) and the empty-items lever
  (still on `dev/empty-items-lever`).
- **RELEASE_NOTES, free cadence**: the claim stays out. OFXR 0223 engages (12-12, the 3X lock is gone), but the A/B
  against adaptive 2X is NOT RESOLVED: the scene had no headroom to gain ([Q6](MEASUREMENTS.md#q6)).
- **MEASUREMENTS, 0.7.8 waivers**: 0.7.8-preview shipped on 12-21 with the pilot's waivers for the release matrix, Q48,
  Q81 and Q82. The Q82 row says so; the [Q48](MEASUREMENTS.md#q48) and [Q81](MEASUREMENTS.md#q81) rows do not yet.
- **USER_GUIDE, PICO headsets**: "Optimizations only" is still the advice for a PICO. GitHub #80 reports frame
  generation and Quad Views on a Pico 4 through the Quest 3 VD route with Runtime override set to PICO Connect's own
  OpenXR runtime. Update the guide when a PICO route exists or the setup is confirmed here.
- **User manual**: README and USER_GUIDE link the 0.7.7 manual (the guide says it was made for 0.7.7). If a 0.7.8
  edition is made, update both links.

Checked and still accurate: PUPIL_SHIFT.md's "(experimental)" title (the app still tags Pupil shift EXPERIMENTAL);
VALIDATION.md, APPROACHES.md, history/PLAN_DCS_VR.md and tools/rig/RIG.md carry their historical-record notes; the State
lines of LEVERS, MEASUREMENTS, PARKED and ROBUSTNESS (integ/levers-079) and the DCS version-by-date map (2.9.34 from
12-17).
