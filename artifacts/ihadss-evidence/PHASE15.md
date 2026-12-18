# Phase 15: make the UI/UX tests for the Helmet symbols setting good

The pilot asks to review the UI/UX tests with you and do them properly. In phase 14 the full UI smoke (smoke.js) stalled
creating the WebView2 controller, so only a substitute-DOM check ran: the real app UI was never exercised.

1. Find why the full smoke stalls (WebView2 controller creation: user data folder, sandbox, a running instance, the
   environment the tests run in) and make it run, headless or off-screen, without stealing focus or showing windows to
   the pilot (he is using the PC to browse). If it cannot run here, say exactly why and what would make it run.
2. Review and extend the UI tests for the setting, in the real app UI where possible:
   - the control is where the guide says (Frame generation > Image quality), labels and tooltip verbatim, default dot on Best;
   - choosing each value persists, survives restart, export/import and the reproducible profile.json;
   - availability follows the same rule as the writer (enabled with frame generation in VR, Sharp HUD on or off; disabled
     with a short reason when frame generation is off or in Desktop); keyboard and screen-reader access like other controls;
   - the feature guide entry and the "More" text match the docs; no layout overflow at the app's minimum window size and at
     150% DPI; no console errors;
   - an old profile without the field shows Best; an explicit Off stays Off.
3. Keep the rest of the smoke green. BelowNormal. No DCS, no real GPU, no network, no personal data, no commits.
Report in PHASE15-REPORT.md under 400 words: the stall cause and fix, the tests added, results.
