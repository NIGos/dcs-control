# Phase 13: read the data-collection flight

The rig flew 29710c32 on the AH-64D (ground and air legs). Cleaned evidence: artifacts/ihadss-evidence/flight-1218d/.
Rig report:
- 12 bursts; per-burst transform coverage 0.0 of frames: no helmet draw had all its transforms in any frame, though
  82-93% of draws had theirs. Reader rows almost all "incomplete"; it did not refuse.
- Covered: still head, yaw both ways and pitch nod on the ground; screen record in the air.
- Missing: attitude change with the head still (aircraft moved <= 1.1 deg); moving target; page changes (one mode only,
  and the images show doubled text); screen record on 4 of 7 ground bursts (the 40-frame capture ended before the
  trace began; 110 frames in the air).
- Trace cost 1.85-2.19 ms per traced frame (median), up to 3.1 ms; about 3.8 MB per 30-frame burst.

1. Why is no frame complete? A trace bug (join keys, which upload counts as missing, the 1-in-4 path still gating
   something) or real missing uploads (DCS skips unchanged transforms on its 20 Hz clock, R105)? Show it from the rows.
   If uploads are skipped because nothing changed, "hold last transform" is the truth, not missing data: say so with evidence.
2. With what we have: head yaw both ways separates head-fixed from world-fixed for IHADSS (head-fixed cues stay put in
   view, world-fixed ones move with the world). Classify every run you can on the yaw bursts; report how many runs are
   certain head-fixed, certain world-fixed, uncertain; false head-fixed must be 0 by construction. Match runs to the
   Lua elements (LOS cross 4 lines, acceleration circle, scales, ladder) where geometry allows.
3. "Doubled text" in the images: what is it (our extraction, Quad Views, the capture, or DCS)?
4. The trace costs ~2 ms per traced frame: is that the trace itself or the logging? Can a production classifier be cheap?
5. What a second evidence flight must add (attitude with head still, page changes, longer capture), or whether the data
   already decides. Fix the rig/trace bugs you find (code only; WARP/CPU tests allowed, BelowNormal).
No commits, no personal data. Report in PHASE13-REPORT.md under 700 words.
