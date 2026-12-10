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
  and the approach chosen.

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

- [DEVELOPING.md](DEVELOPING.md): branches, worktrees, the quiet lock, build speed, releases, parked features, keeping
  track of levers.
- [PARKED.md](PARKED.md): work that lives only on branches outside the integration branch, and branches to delete.
- [VALIDATION.md](VALIDATION.md): offline validation evidence of the 0.2-0.4 releases (a historical record).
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

Found while building this index. Not rewritten here.

- [QUAD_FOCUS_ADAPTER.md](QUAD_FOCUS_ADAPTER.md): titled "Experimental" and describes "the 0.2 preview". The adapter is
  now the normal route for DLSS 5 on the Quad Views focus views; the title and the first paragraph need updating.
- [APPROACHES.md](APPROACHES.md): written for the 0.2 preview (2 October 2026) with no historical-record note, unlike
  VALIDATION.md and PLAN_DCS_VR.md. Add the note or update it.
- [PLAN_DCS_VR.md](../PLAN_DCS_VR.md): a historical plan at the repository root. Move it into `docs/` next to the other
  records, or leave it with its note.
- [PERFORMANCE.md](PERFORMANCE.md): covers the October round and the controls up to 11-23. The 0.7.x levers and verdicts
  are in LEVERS.md and MEASUREMENTS.md; add a pointer to them.
- [NEURAL_TUNING.md](NEURAL_TUNING.md): names Cheeky's DLSS-NR 310.8 evaluator (October); check against the runtime the
  current build ships.
- [DEVELOPING.md](DEVELOPING.md), section Branches: describes `release/<version>` plus topic branches; current work runs
  through integration branches (`r10/integ`, `r11/integ`). Describe that flow.
- [RELEASE_NOTES.md](RELEASE_NOTES.md): the 0.7.5 section states DCS 2.9.32.30490. The next section must state 2.9.33.

Checked and still accurate: PUPIL_SHIFT.md's "(experimental)" title (the app still tags Pupil shift EXPERIMENTAL);
VALIDATION.md, PLAN_DCS_VR.md and tools/rig/RIG.md carry their historical-record notes.
