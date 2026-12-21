# Phase 16: a realistic cost estimate for Best / Faster / Off, from what we already have (no flight)

The pilot does not need the exact cost, only a realistic estimate for the user text and the release notes. Use the code
at HEAD and the flight data we already have: flight-1218 and flight-1218b (modes switched in flight, per-mode pairs, late
slots, repeats; your phase 4/6 reports: +152.4 MB engine preallocation, frame interval p50/p95, cut counts),
flight-1218c/d, the marker runs, and R96's measured symbology costs (research/R96*). Answer:
1. VRAM: what Best and Faster allocate in a normal user launch (no hotkey, no trace), and what the +152.4 MB was (the
   hotkey's preallocated backups, or Best's own window). Per choice, in MB.
2. Frame time: what Best adds over Faster and Faster over Off, on the render thread and GPU, only while helmet symbols are
   on screen; and on an aircraft without a helmet display (does any work run at all?). Give a range with what it rests on.
3. Missed or late slots per mode from the in-flight mode switches already logged (flight-1218b per-mode pairs/late), with
   the caveat of short windows.
4. One plain sentence per choice the app and notes could use, without percentages if they are not solid ("a little video
   memory", "no measurable cost"), and whether the current UI text is right.
Code and data only: no builds, no GPU, no DCS. No commits. Report in PHASE16-REPORT.md under 350 words.
