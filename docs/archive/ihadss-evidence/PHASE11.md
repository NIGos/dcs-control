# Phase 11: the real helmet symbols in the head-locked layer

The second marker flight PASSED (run 20261218-1207, 1eed96d3): right-eye VIEW marker in 72/72 X submissions, none elsewhere,
0 refusals, placement within 0.0003 px, no blink with 0244. Cost noisy with the pilot at the PC (GPU +0.15 ms vs noise 0.28,
internal end +0.002 ms). The pilot approved going on to the real symbols: "Sì, avanti". His goal: a helmet display with no
defects (no double, trail, residue, cut), placed exactly where DCS would draw it, at the lowest cost.

Solve the two remaining blockers, offline, and build the real-symbol path behind the existing keys (off by default):
1. Element identity. Find a reliable, update-robust way to know, per draw run, whether it is head-fixed or world-fixed
   (conformal), for IHADSS first, then JHMCS, HMCS, Scorpion. Ideas to weigh: the indicator's own Lua element definitions
   (read-only from the DCS install, never copied into the repo) matched to runs by geometry/material/order; DCS's own clip
   and parent hierarchy; the transform each run uses (head-fixed runs have a view-relative transform that does not change with
   aircraft attitude, conformal ones change with it); a per-frame check that drops to today's path on any doubt. Prove it on
   the recorded data we have (flight evidence folders, R71/R95 fixtures) and say what a flight must still confirm.
2. Colour. The symbols must look as DCS draws them. Find the exact way: e.g. tone-map the isolated layer with the same
   per-frame exposure/curve DCS used (read from the frame's constants), composite in the same space, handle glare/bloom
   (or decide it is invisible, with numbers). Target error well below what an eye sees; state the limit up front.
3. Keep: exact placement (as 0243), DCS's clipping to the monocle, right-eye only for IHADSS, hold-last-good on a missed
   sample (0244), same-frame fallback to today's path for any run in doubt, byte-identical with keys off, nothing in
   tools/symbols/protected.json touched.
4. Tests on CPU/WARP: identity classifier on recorded runs (false head-fixed must be 0), colour error vs direct drawing on real
   fixtures, overlaps, clipping, fallback, off = identical. Then the rig plan for one flight that judges real symbols
   (where the reader can see residue, doubles and placement before the compositor) and a cost measure.
5. If identity cannot be made certain for some aircraft, ship the layer only where it is, and leave the rest on today's path.
Same rules: no real GPU, DCS, network, personal data, commits. Python not available to you: list the commands for me.
Report in PHASE11-REPORT.md under 800 words: what is built, tests and results, what a flight must confirm, cost, and the
pilot card in English.
