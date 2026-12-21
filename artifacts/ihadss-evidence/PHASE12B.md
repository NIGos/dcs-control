# Phase 12b: the every-frame trace arm, small and now

Your phase 12 says the evidence flight needs transforms on every frame, but OvlLearnFrameH0 (cockpit_ipd.h:5229) and
ipd_learn_sparse.h keep only 1 in 4 (or 16) frames, and R105's every-frame arm was never merged. The flight is on hold
for this.
Add the smallest change: when the helmet trace key is on (the one docs/IHADSS.md uses for the phase 11 trace), the
observers and the trace record transforms and runs on EVERY frame, for helmet (type 2) records at least, with the raw H/M
rows the reader needs and the same-frame eye pose / camera axes R102:132-142 describes. With the key off: byte-identical,
same frames as today. Update read-helmet-runs.ps1 if needed, and the IHADSS.md trace procedure (which keys the rig sets).
Make the CPU cost of the trace visible in the log (per frame, render thread).
You may build and run the WARP/CPU tests for this change only (BelowNormal): the PC is free of flights right now.
No commits, no personal data. Report in PHASE12B-REPORT.md under 250 words: the change, the keys, the tests.
