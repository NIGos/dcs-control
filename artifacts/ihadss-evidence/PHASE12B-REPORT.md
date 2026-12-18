# Phase 12b · Every-frame helmet trace

Built `artifacts/native/dcsqvcull/DcsQvCullPayload.dll` locally. No installation or commit.

Active text-only bursts arm HDR observation on every frame. Extra samples cover aligned type-2 draws and never train the IPD learner. The normal sampling schedule remains unchanged. H/M rows retain their format. W supplies matched world transforms, A the G-buffer camera axes and position, E the submitted eye poses, FOVs and display time. Missing uploads remain missing. Each `symtrace: helmet frame` log line measures render-thread trace and observer work in microseconds, including ordinary samples and excluding draws, setup and disk writing.

Use the 2X rig with a live OFXR mask reader and scale 1. Under [Perception] set CockpitMaskExport=1, CockpitTrueIpd=1, CockpitTrueIpdOverlays=1 and CockpitTrueIpdOverlayPath=cpu. Set SymbologyTraceViews, SymbologyTraceSegments, SymbologyTraceTone and SymbologyTraceEffects to zero. Change SymbologyTrace from 0 to 30 once settled. Reset to 0 between bursts. See docs/IHADSS.md.

`tools/rig/read-helmet-runs.ps1 -Session $session -ExpectedFrames 30`

BelowNormal Release build, five jobs. CPU/WARP groups cktest, mask65test, r94, cktest::r128t and ipdsparsetest passed 445 checks. One DCS signature check skipped. All 14 reader fixtures passed. WARP verified consecutive transforms, normal learner cadence during and after tracing, unchanged drawing and four-view pose pairing. Live upload coverage and timing remain to be measured.
