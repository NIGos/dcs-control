# Phase 12: use everything we already extracted to find how to capture the IHADSS symbols properly

The pilot asks: use all the code and knowledge we extracted earlier to understand how to take the IHADSS symbols properly.
In phase 8 you noted the standalone R89/R95/R96/R105 notes were absent. They are now in
artifacts/ihadss-evidence/research/ (59 notes from our earlier DCS analysis: symbology export R89-R105, R32 dual camera,
R65 cockpit mask, R21 forward recorder, R128 IPD, R147 2.9.31 compatibility, the HANDOFF and REPORT_* reverse-engineering
reports, GUI specs). Also available: tools/symbols (names.json, symmap.py: our symbol map of DCS's binaries; protected.json),
native/dcsqvcull (all hooks, replay and upload observers), the DCS install's cockpit Lua (read-only, never copied), and
DCS's decompiled shaders if referenced by the notes.

A labelled evidence flight is running now (AH-64D, trace of 8b41af0e). Its data will land in flight-1218d/ later.
Meanwhile, analysis and code reading only: NO builds and NO test runs until I tell you (the PC is flying).

Questions, in order:
1. From the notes and our code, what do we already know about how DCS draws the helmet display: the passes (HDR/LDR), the
   per-element records (+0xc9 and the other fields), the controller/element tree, the transforms (head vs world), the
   collimation and clipping, the 20 Hz update, the material and texture of strokes? Cite note and line.
2. Is there a point in DCS's own pipeline, already observed by our code and not protected, where each element's identity
   (its Lua name or controller, or its parent) is still known, before it becomes an anonymous draw? E.g. the element tree
   walk in CockpitBase, the indicator's render list, per-element constant buffers, or the upload of per-element transforms
   R105 saw on the 50 ms clock. Can we tag each run with its element there, with no new hook into protected functions?
3. Same for colour: did any note find where DCS sets HUD brightness/colour and the tone-map inputs for the overlay pass,
   so that the layer could be produced in the exact same space (or so that we know a clean background exactly)?
4. Is there a simpler capture we missed: e.g. DCS rendering the helmet display into its own texture somewhere (some
   aircraft render MFDs and HMDs to render targets first), an export used by DCS for the 2D HMD view, or the
   HUD_MFD_after_DLSS path?
5. A plan: the most reliable way to take the IHADSS symbols, what the evidence flight must show to confirm it, what to build.
Report in PHASE12-REPORT.md under 700 words, with citations. No commits, no personal data.
