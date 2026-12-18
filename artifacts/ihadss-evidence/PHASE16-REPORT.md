# Phase 16 · Helmet symbols cost

AH-64D, RTX 5090, Quad Views, 1952×1928 right focus, 45→90 Hz. Estimated steady costs per real frame without diagnostics.

| Choice | Engine MB | OFXR copies + backups MB | Total MB | Added render thread | Added GPU |
|---|---:|---:|---:|---:|---:|
| Off | 97 | 71 + 22 | 190 | baseline | baseline |
| Faster vs Off | 97 | 71 + 22 | 190 | 0.03–0.06 ms | ~0 ms |
| Best vs Faster | 250 | 165 + 66 | 481 | 0–0.01 ms | 0.12–0.25 ms |

Decimal MB, three observed private copies, shared textures counted once. Excludes common colour resources and transient replacements. **+152.4 MB** was Best’s engine atlas and scratch growth, preallocated even in Off by the hotkey. OFXR separately grew backups and copies. **~290 MB extra** depends on resolution and active eyes (1218b DcsQvCull.log:469–478, bridge result 22:23219–40477, December 17:132476–398548, IHADSS.md:243–246).

Faster adds one pose lookup, no GPU pass. Median projection-mapping to first synthesis rose 44/48 µs across 1218b sweeps, ~40 µs in 1218. Best adds 2.71 million pixels. Scaling copy, accumulation and finalize gives ~0.105 ms before transfers and synthesis. Median summed synthesis spans rose 0.032–0.049 ms vs Faster. The 228 MB traffic model gives ~0.23 ms. R96’s 87–156 µs GPU and 28–48 µs CPU cover entire exports. Marker and 1218d trace costs are separate (R95:148–158, R96:60–75, R97:193–201).

Without helmet detection, baseline scans and prediction remain. Neither upgrade adds a lookup or wider textures. Detection persists until reset.

1218b readout:1–7, late (>5 ms)/confirmed pairs · repeats

| Off | Faster | Best | 4 | 5 |
|---|---|---|---|---|
|327/3643 · 234|453/4242 · 305|254/2026 · 178|97/641 · 64|84/627 · 58|

Zero failed submissions. Short unequal windows cannot establish causation.

Current wording is sound.

- **Best** covers the whole sharp area for about 300 MB more video memory on this setup.
- **Faster** saves memory but can cut off edge symbols during fast head turns.
- **Off** restores the 0.7.7 behavior.
