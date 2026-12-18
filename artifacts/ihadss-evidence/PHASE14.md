# Phase 14: ship the helmet fix in the app, default Whole + pair, Pair for performance

The pilot flew modes 1-5 in his headset (18-12, 15:50, package be59650a). His words: "with 2 and 3 already much better, I
notice no problems; 4 seems to darken the IHADSS; 5 also good; between 2, 3 and 5 no visible differences; the doubling is
resolved". Then: "put both: default 3, and 2 for those who want performance; integrate it all well in the UI/UX".

Build, on this branch, from current HEAD:
1. A user setting for helmet symbols under frame generation, with three choices, shown wherever the app already talks about
   helmet symbols (src/DcsVr.App/ui/app.js, src/DcsVr.Core/Models.cs, ConfigurationWriters.cs; find the existing 0230
   head-lock wording, "helmet symbols"):
   - Best (default): Whole + pair  -> hud_helmet_whole=1, hud_helmet_pair_relative=1
   - Faster: Pair                   -> hud_helmet_whole=0, hud_helmet_pair_relative=1
   - Off: as 0.7.7                  -> both 0 (keep, for comparison and fallback)
   Labels and descriptions: short, human, clear, no jargon, no "experimental" warnings, no internals; match the app's
   existing style (see how other options word cost and benefit). One line saying what Faster gives up (rare cuts at the
   edge of the sharp area in fast head turns, bigger savings in memory). Existing profiles and saved user choices: a profile
   that never set it gets the new default; an explicit choice is kept. Profile export/import and reproducible profile.json
   carry it. Effective-mode panel text in the headset stays consistent with the names.
2. The in-flight hotkey stays a developer/diagnostic tool, not a user feature (keep it behind DCSVR_HELMET_HOTKEY).
3. Docs: USER_GUIDE.md and the manual source (artifacts/manual if present on this branch; else just USER_GUIDE) get a short
   user paragraph; LEVERS.md / IHADSS.md the keys and defaults; RELEASE_NOTES "unreleased" entry in the house style
   (New / Improved / Changed / Fixed, no hedges: only what is proven: the pilot's headset check and the rig figures).
   The manual holds no bugs, histories or internals.
4. Tests: app/core unit tests for the setting, the writer (ini values for each choice), migration of old profiles, the UI
   smoke (smoke.js) and the existing suites. Byte check: "Off" writes exactly what 0.7.7 wrote.
5. Before any build or test run, check that DCS.exe is not running (tasklist); if it is, wait and check every 2 minutes.
   BelowNormal, no real GPU tests, no DCS, no network, no personal data, no commits.
Report in PHASE14-REPORT.md under 500 words: what changed (files), the UI text verbatim, tests and results, what a
cost flight must still measure.
