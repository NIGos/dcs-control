# R152 Per-eye single pass, terrain stage: design locked down, offline proof (DCS Control 0.7)

Branch `dev/0.7-per-eye-pass` (from `foveated-fg`). Offline only: DCS, SteamVR and Pimax software were not started.
Earlier work: `native/dcsqvcull/PER_EYE_PASS_DESIGN.md` (stages 0-2, parked 2026-11-11), R120a (single-pass stereo
with a full second position on this GPU), R53 (why a geometry-shader broadcast lost early-Z), R151 (FocusTwin).
Tags: **[M]** measured offline here (tool and data named), **[V]** verified in code or bytecode, **[D]** derived,
**[G]** guess, **[L]** needs the live check named in section 9. Scope: the data is ATMOSX (census and captures of
2026-11-17/18) unless a line says stock.

## 0. Verdict

- The mechanism is fixed: NVIDIA single-pass stereo with a full second position (`NV_XYZW_RIGHT`), one draw per
  terrain patch for the periphery and the focus view of an eye, the focus pass skipping exactly those draws and
  compositing them. Exact by construction: every way the merged result could differ from stock is either proven
  bit-equal offline or checked byte for byte every frame with a stock fallback.
- **Proven offline** (section 8): the 11 terrain vertex shaders of the census clone bit-exactly against stock with
  real DCS per-view constants (both positions); the focus constants every merged shader reads are predicted byte-exact
  in 10 of 10 census eyes (5 scenes, flight included) given the jitter phase; 6,707 of 6,709 focus terrain draws in
  6 census captures have an identical-state periphery draw in the same order. End to end on captured draws with
  DCS's shaders (8.3): periphery and focus G-buffer, depth and stencil bit-identical on WARP and on the RTX 5090 with
  real single-pass stereo; **motion vectors bit-identical on WARP but not on the GPU** (last-bit differences, at most
  0.5 px), because the recomputation at the composite is compiled differently by the driver. Exact
  motion vectors need the focus's `gPrevFrameTransform` predicted (L3b); until then that one target is "near".
- **Design changes against PER_EYE_PASS_DESIGN.md**, forced by the data:
  1. *Which draws go to the focus* is decided per draw from the previous frame's focus pass, and a focus run is
     composited only if its draws equal the slice's key for key; otherwise the deferred draws are replayed stock.
     (The old design assumed "periphery list ⊇ focus list" was enough; it is, but then every periphery-only patch
     must be proven fragment-free in the focus, which nothing guarantees offline.)
  2. *Motion vectors are recomputed at the composite.* The terrain pixel shaders' motion vectors need the focus
     view's `gPrevFrameTransform` (cPerView rows 32-35), a per-frame reprojection matrix with no known formula from
     data available at the periphery pass [M: differs in every component between the views, `pv_rows.py`]. The pixel
     clone stores the interpolated world position; the composite redoes DCS's motion-vector arithmetic with DCS's real
     focus buffers. Exact on WARP, last-bit differences on the GPU (8.3, 8.5).
- **Gain** is unchanged from the brief's numbers: shareable focus front end 1.60 ms (benchmark ramp) / 1.37 ms
  (cockpit) / 0.27 ms (one towns pose), all classes; terrain patches alone are part of it (section 6). Net after
  copies and composites ≈ 0.8-1.4 ms when forest and buildings join [D, PARALLEL.md]; terrain alone is not measured.

## 1. Mechanism

| Piece | What | Where |
|---|---|---|
| NvAPI | `NvAPI_D3D_QuerySinglePassStereoSupport` (bit 1 = second position), `NvAPI_D3D11_CreateVertexShaderEx` with the custom semantics `NV_XYZW_RIGHT` and `NV_VIEWPORT_MASK`, `NvAPI_D3D_SetSinglePassStereoMode(ctx, 2, rtIndexOffset, independentViewportMask = 1)`, off with `(ctx, 1, 0, 0)` | `nvapi_sps_min.h` (public SDK declarations, no driver setting touched) |
| Vertex clone | `pep::PatchVsDualPosition`: every instruction depending on a per-view TerrainContext row is repeated on twin registers reading an injected buffer; the twin of `SV_Position` is written to `NV_XYZW_RIGHT`; the mask output reads the injected word. Same opcodes, same order as a focus-pass run. Terrain shaders: 4 instructions repeated of 125-297 | `per_eye_pass.h` (exists since stage 0) |
| Pixel clone | `pep::PatchPsViewSelect`: every read of a per-view row of b7 / b10 / b11 becomes `cb13[2 i + view]`; **new**: the view index is `SV_ViewportArrayIndex` (0 / 1 whatever the RT offset), and the input that feeds the motion vectors (the interpolated world position `v0`) is copied to a new render-target output | `per_eye_pass.h` (options `indexSv`, `copyInput`; `indexFromCb` is the WARP emulation's) |
| Targets | per eye: one texture array per DCS G-buffer target, its depth-stencil, and an R32G32B32A32 world-position array; 1 + 2 slices (slice 0 periphery, slices 1-2 two focus runs) at the larger size per axis (1132 x 1120); RT index offset = slice | `pep_terrain_d3d.h` `EyeTargets` |
| Plan | per eye: which periphery draw goes into which focus slice, which focus draws are deferred, when to composite, when to replay | `pep_terrain.h` `EyePlan` |
| Composite rule | when "draw the run over the target" equals "reduce the run in a cleared slice, then draw the slice with the run's own depth-stencil and blend state" | `pep_terrain.h` `CompositeOk` |
| Focus constants | prediction at the periphery pass, byte verify at the focus pass | `pep_terrain.h` `PredictFocus`, `VerifyFocus`, `JitterTable` |

## 2. Per eye, per frame

DCS renders periphery L, periphery R, focus L, focus R, each a full pipeline [V R120b]. In each main G-buffer pass the
models come first and the terrain item (Visualizer TerrainObject) is the last item [M C4, PER_EYE §12.1].

**Periphery main pass, terrain item:**
1. At the item's start: copy DCS's periphery targets into slice 0 (colours by `CopySubresourceRegion` of the
   periphery rectangle; depth by an `SV_Depth` pass and stencil by 8 bit-plane passes, because a depth-stencil copy must
   be a whole subresource of equal size). Clear the focus slices (depth 0 = far in reverse-Z, stencil to a value the
   run's test passes, world position to a NaN sentinel). Bind the arrays, two viewports (0 = periphery, 1 = focus,
   both at the origin), stereo on.
2. Every draw of the item renders with DCS's own state into slice 0 (a stock shader under stereo renders view 0
   only, R120a T13), so the periphery is stock by construction, blended buildings and all.
3. A draw that is mergeable (section 3) and predicted for focus run k: DCS's `VSSetShader` / `PSSetShader` are
   swapped to the clones, the injected buffers bound, the RT index offset set to k: the same draw also lands in slice
   k with the focus constants.
4. At the item's end: stereo off, slice 0 back to DCS's targets (same copies reversed), DCS's state restored.

**Focus main pass, terrain item:** at the first terrain draw `VerifyFocus` compares, byte for byte, every row any
merged shader read for the focus with DCS's focus upload. Then per draw `EyePlan::FocusDraw`:
- a mergeable draw whose key equals the next draw of slice k: **deferred** (not issued, its calls recorded);
- the run ends exactly where the slice ends: **composite** slice k (one full-screen triangle over DCS's focus targets
  with the run's own depth-stencil state, stencil ref and blend state; colours from the slice, depth by `SV_Depth`,
  motion vectors recomputed) and drop the recording;
- anything else (a different draw, a run shorter than its slice, wrong constants): **replay** the recorded draws stock,
  in order, then continue stock. A run longer than its slice: composite, then the rest stock.

So DCS's second pass for the focus view is kept and *reduced*: models, grass, trees, buildings, refused shaders and
every unmatched terrain draw stay DCS's; only exactly-matched terrain runs are skipped.

**Prediction:** the two focus runs (maximal sequences of mergeable draws between other work) with the most triangles
in the previous frame, by draw id (shaders, index buffer object and offset, arguments, read vertex buffers). The census
shows ids stable across frames (static scenes 99.9 %, low flight 99.6 % of draws kept over ~5 frames) while the
per-draw constants (the key) change every frame in flight [M `census_pf.py`, prediction block]; the key is compared
within the frame only. With two slices the composite order is exact even when other draws sit between the runs
(e.g. `simple5.1` between two `splatmap5.1` runs): each run is composited at its own end.

**Why compositing is exact (`CompositeOk`, [V] proof in the header, tested on WARP):** opaque draws with a depth test
`<, <=, >, >=` and depth write leave per texel the extreme-depth fragment (ties: the later one for `>=`), which is what
the slice keeps; that fragment passes over the target exactly when one of the run's fragments would have. Stencil is
admitted when fail / depth-fail ops are KEEP, the pass op is KEEP / ZERO / REPLACE, and no value that passes the test
fails it after its own write (checked over all 256 values): then the test is a property of the target texel, applied
once at the composite. Refused: blending, logic op, alpha to coverage, partial sample mask, increment / decrement ops,
"first fragment wins" stencil patterns. Coverage of a slice texel: depth ≠ +0.0 or world-position w ≠ the sentinel.

## 3. Per class

| Class | Draws (census, focus, per eye) | State | Plan |
|---|---|---|---|
| Terrain patches `surface5.0`, `splatmap5.1` | 71 + 220-241 in Germany F2 [M] | built, proven offline (section 8) | this stage |
| Forest `speedtree5.1` | 60-102 indirect draws | instancer: instances ordered by racing atomics in each view's own chain (PER_EYE §10.3) → the focus chain's arguments and instance buffers differ from the periphery's | next: merge only if the focus instance set equals the periphery's filtered set per (type, LOD) **and** order; else needs a deterministic instance order (sort pass) → "indistinguishable", not bit-identical |
| Buildings `varyhouse*` | 300-700 draws | as forest, plus `BlendEnable` on some (R53) → refused by `CompositeOk` | after forest |
| Grass, cluster | small | per-view distance (grass) | probably never |
| Models | 37 % of focus triangles | own focus LOD (Scene.dll) | never (different content) |

## 4. The focus constants and eye tracking

- Rows the 21 terrain shaders read from the per-view buffers [M `pep_exact predict`]: b11 20, 21 (view-projection,
  per view), 22, 23, 35, 38, 40, 44 (render size, per view), 45-129 (indexed `surfaceLod`, shared; 128 per view);
  b7 32, 33, 35, 106 (motion vectors only: deferred), 107 (mip bias, per view), 149; b10 9-13, 44, 77 (shared).
- Sources: shared rows = the periphery's buffer; b11 20 / 21 = `pep::BuildVpRows(periphery rows 0-2, focus sx, cx,
  sy, cy)`; other per-view rows = the last focus upload; the jittered focus centre (cx, cy) = `JitterTable`
  (periphery centre → focus centre last seen with it; cleared when the focus's unjittered centre moves).
- Result: frame 1 of each census eye predicted from frame 0's focus and frame 1's periphery: **10 of 10 eyes byte-equal
  for every read row** (Germany ramp F2, low flight F2, low flight F1, cockpit ramp, sea F1) [M]. The jitter step in
  pixels is equal in both views to float precision and the focus centre is constant between frames with fixed
  foveation [M]; whether a table or a formula reproduces the jittered centre's float bits live is check L3.
- **Eye tracking:** a moving gaze moves the focus centre every frame; the table then misses and the focus renders
  stock (no gain, no harm). The exact source is the gaze-dependent focus FOV that our Quad Views layer hands DCS in
  `xrLocateViews`: publish it (shared memory) and derive cx / cy with DCS's own formula (to be pinned live, L4). Until
  then the gain holds for fixed foveation and steady gaze only.
- **Focus culling:** the focus's terrain list is the periphery's cut by the focus frustum (same LOD): 6,707 of 6,709
  focus draws have a periphery draw with the same bound state, in the same order [M, 6 captures]; the 2 others differ
  in per-draw constants. Correctness never depends on it: a focus draw missing from the slice, or a slice draw the
  focus lacks, makes the run replay. It decides the gain only.

## 5. Interactions

- **Shadow recorder, cascade cache:** other passes, untouched. **G-buffer recorder:** replays model command lists
  before the terrain item; the block starts after them. Stereo mode is context state and survives
  `ExecuteCommandList` (R120a): it is set only inside the terrain item, cleared before DCS pops its frame buffer.
- **`[Water] SkipHiddenWater`:** reads the G-buffer depth after the pass; slice 0 is copied back and the focus slice
  composited before the pass ends, so it sees stock depth. The water mask pass also draws `surface5.0` (not merged).
- **DLSS:** inputs are the G-buffer, depth, motion vectors and jitter of each view: all stock bytes (the jitter is in
  the predicted rows, verified). **Motion vectors, frame-generation companions** (depth export, motion export,
  cockpit mask, symbology): read after the G-buffer pass → stock content. **Fixation depth, colour, GazeDof:** later.
- **Fallback:** per draw (not mergeable → stock), per run (no slice, mismatch, short → replay), per eye (constants →
  all stock), per session (no NvAPI / no second-position support / a fault / the kill switch / F10 / MFD views /
  a device proxy → feature off). A miss costs time, never pixels.

## 6. Cost and gain, terrain stage [D unless marked]

- Saved per eye: the focus front end of the merged patch draws. Focus patch triangles: a2_f2 2.5 M (surface) +
  0.24 M (splatmap); b_towns 0.2 M + 0.13 M [M levers capture]; at ~0.11 ms per M input triangles (PARALLEL §1.1)
  ≈ 0.30 ms (a2_f2) / 0.04 ms (b_towns) per eye, minus view-1 primitive work in the merged draws.
- Added per eye: periphery copy in + out (colour copies small; depth + 16 stencil-plane full-screen passes at 624 x 616),
  focus slice clears, one or two composites at 1132 x 1120, the clones' extra 4 instructions per vertex, the replay
  recording on the render thread. R53 measured 0.11 ms per frame for comparable copies.
- **So terrain alone is roughly break-even to +0.4 ms per frame; the 0.8-1.4 ms needs forest and buildings in the
  same slices.** This stage exists to make the machinery exact; the gain gate is after forest (section 10).
- VRAM: ≈ 140 MB per eye at 2 focus slices (G-buffer 5 x R8G8, MV, depth, world position) [D].

## 7. What is built (files)

- `src/pep_terrain.h` — `EyePlan`, `CompositeOk`, `PredictFocus` / `VerifyFocus`, `JitterTable`, `ReadRows`,
  `FindMvShape`.
- `src/pep_terrain_d3d.h` — `EyeTargets` (arrays, copy in / out, clears, merged binding, composite with the
  motion-vector recompute), stereo on / off, D3D state → plan conversions.
- `src/per_eye_pass.h` — pixel patcher options `indexSv`, `copyInput`, `indexFromCb`.
- `tools/pep_exact/` — `pep_exact.exe` (`vs`, `predict`, `render`), `pep_pairs.py` (census → per-view buffers),
  `rules/terrain.txt`. `tools/shader_exact/` and `src/dxbc_patch.h` — the rewriter and its harness, brought over.
- `test/pep_terrain_test.h` — the plan, the composite rule, the constants, the patcher options, a WARP composite and
  copy round trip (`QV_PEPT_ONLY=1`).
- **Not built:** the DCS hook (no key exists yet, nothing is installed in DCS). It needs: a `Create*Shader` hook from
  payload load keeping terrain bytecode and building clones on a worker after the start gate; the terrain-item
  vtable swap (FocusTwin's `SwapIn` pattern, without its descriptor reads) to see the item's binds and draws; a
  per-draw key from the shadowed state plus the uploaded constant bytes; the focus-run recorder (setters forwarded
  and logged, uploads copied) for replay; the per-eye view identification by TerrainContext (per_eye_live.h's rules);
  writes to bound resources between the periphery and focus pass invalidating the slice. Key to come:
  `[PerEye] Terrain=0` (default off, hot-reloadable, a `per-eye terrain:` log line).

## 8. Offline proof

### 8.1 Vertex clones [M]
`pep_exact vs`: the 11 terrain vertex shaders of the live census (2 `surface5.0`, 9 `splatmap5.1`), 20 census eye
pairs (5 scenes x 2 frames x 2 eyes, DCS's own TerrainContext / SharedParams bytes), random other inputs shaped by
`rules/terrain.txt`, every output of every vertex by stream output: own outputs = stock with the periphery's
constants, **bit-identical, 0 differences**; second position = stock with the focus's constants, **bit-identical, 0
differences**; 81,920 vertices per shader, about 53,000 of them with different periphery and focus positions. Same
result on WARP and on the RTX 5090 (11 of 11 shaders, 0 differences each).

### 8.2 Focus constants [M]
`pep_exact predict`: 10 of 10 eyes byte-equal (section 4).

### 8.3 Render: captured draws, stock two-pass against merged [M]
`pep_exact render`: index buffers and arguments of the left eye's terrain draws of the levers capture (a2_f2, Germany
F2): 4 `surface5.0` + 48 `splatmap5.1` draws the focus also drew, periphery-only draws, never-merged draws between
the runs (one on a merged draw's own geometry: exact depth ties decided by order), two "model" draws before the
terrain item (one marking a stencil bit the terrain's test must respect), 625,192 triangles; DCS's shaders
(`77c7e37c` / `c0283c78`, `0e4f8776` / `74063503`), DCS's per-view buffers of a census pair, synthetic geometry,
textures and per-draw constants (the claim is equality for equal inputs). Four frames: 1 no prediction (all stock),
2 merged (28 draws drawn once for both views, 2 composites, 28 focus draws skipped), 3 and 4 a patch left the focus
(the plan replays 2 draws of one run, composites the other). Compared: five G-buffer slices, motion vectors, depth,
stencil of both views, every texel (periphery 384,384, focus 1,267,840).

| Device | Pairs | Periphery | Focus G-buffer, depth, stencil | Focus motion vectors |
|---|---|---|---|---|
| WARP (merged draw emulated: the same clones, view 1 by the clone with its positions swapped and the view index from a constant) | low flight F2, cockpit ramp, Germany ramp; 4 frames each | identical | identical | identical |
| RTX 5090, real single-pass stereo (RT offset 1 and 2, independent viewport masks) | low flight F2 | identical | **identical** | **383 of 1,267,840 texels differ (0.03 %), largest 0.5 px** |
| same | cockpit ramp (camera nearly still: tiny vectors) | identical | **identical** | **1,228,060 texels differ (97 %), largest 1.7e-5 px** |

So on the GPU everything the merged draw writes is bit-identical, including through single-pass stereo with RT
offset 2 (L7's offline half); the recomputed motion vectors are not: the driver compiles DCS's shader and the
composite's identical DXBC arithmetic to different machine code (fused multiply-adds, reciprocal division), so the
results differ in the last bits: rarely when the vectors are large (one half-float step, 0.5 px at 512-1024 px),
almost everywhere when they are tiny (last bits of values near 0, at most 1.7e-5 px). Compiling the composite without
`/Gis` made the flight case worse (541 texels). See 8.5 and section 11.

### 8.4 Unit tests [M]
`test/pep_terrain_test.h` (in `DcsQvCullTests`, `QV_PEPT_ONLY=1` alone): the plan (no prediction, hit, mismatch,
short run, long run, wrong constants, ambiguous id, slice state, prediction order), the composite rule (10 accepted /
refused shapes), the constants (prediction, one-bit verify, deferred rows), the jitter table, `ReadRows` /
`FindMvShape`, the patcher's new options, and on WARP a run composited over a target with depth ties and a
stencil-masked region against the same run drawn directly (5 targets, 0 differences) and the periphery copy in / out
round trip (colours, depth, every stencil bit: exact). Full module run: `ctest` 4 of 4 passed (DcsQvCullTests
279 s).

### 8.5 Float exactness, stated plainly
- Positions, depth, stencil, colours: the same instructions on the same inputs (the clones), copies by
  `CopySubresourceRegion` or exact float `SV_Depth` writes: bit-identical by construction and by test.
- Motion vectors: recomputed in the composite by HLSL compiled with `/Gis` to the same DXBC operation sequence as
  DCS's shaders (dp4 x 4, dp4 x 3, div, div, add, mul 0.5, utof, mul, mul (1, -1)). **Bit-identical on WARP, not on
  the NVIDIA driver** (last-bit differences: 0.03 % of texels up to 0.5 px in flight, 97 % up to 1.7e-5 px with a
  still camera; 8.3). The cause is the driver's own code
  generation, which no DXBC we write can pin. Exact alternatives, both open: (a) predict the focus's
  `gPrevFrameTransform` (cPerView 32-35) byte-exactly at the periphery pass, so the pixel clone computes the motion
  vectors itself in the merged draw (DCS's own instructions, like every other output); needs its formula from a live
  capture (L3b); (b) accept the motion vectors as "near" (one half-float step on 1 texel in 3,300), which DLSS and
  frame generation would not see, but which breaks the "bit-identical" claim.
- Not covered offline: the real driver's single-pass stereo with RT offset 2 (P1 used 1) and DCS's real textures
  and geometry (synthetic here; the claim is equality for equal inputs).

## 9. Live checks (in order; each says what passes)

| # | Check | How | Pass |
|---|---|---|---|
| L1 | Hook sees the terrain item: binds, draws, keys; the 2 surface + 9 splatmap shaders cloned at load | dev key, log line counts | ≥ 99 % of focus terrain draws have bytecode and a clone |
| L2 | Census facts hold live, per frame: focus terrain draws = periphery draws by key, same order | measure-only mode of the hook | ≥ 99 % |
| L3 | Constants: `VerifyFocus` hit rate, fixed gaze, F2 held pose and in flight | log | ≥ 99 % fixed gaze (jitter table warm) |
| L3b | `gPrevFrameTransform` of the focus: capture both views' cPerView 32-35 and the inputs a formula could use (this and last frame's view rows, projections) for 600 frames; fit offline | measure-only capture | a formula byte-exact in 100 % of frames → exact motion vectors in the merged draw; else motion vectors stay "near" |
| L4 | Eye-tracked focus: hit rate with the headset worn, gaze moving fast; then with the Quad Views FOV source | user session | report; ≥ 90 % with the FOV source |
| L5 | Image identity per view, held pose, sim paused: same-frame verify (the focus pass run stock into a private target set and compared with the composite result, every texel of the 5 G-buffer slices, motion vectors, depth, stencil) | `[PerEye] TerrainVerify` | 0 texels over 10 min in F2, F1, flight |
| L6 | Depth and motion vectors reaching frame generation: OFXR depth / motion exports unchanged ON vs OFF (paused) | export dumps, `dump_diff.py` | byte-identical |
| L7 | Driver: RT index offset 2, stereo state across `ExecuteCommandList`, no hang at start gate | probe on DCS's device | as P1 |
| L8 | Gain: GPU ms ON / OFF in ABBA blocks, three scenes (Germany F2 ramp, cockpit F1, low flight), stock DCS and ATMOSX | `GpuPassTiming`, ON/OFF blocks with spread | report terrain-only gain (expected −0.1 to +0.3 ms) |

## 10. Go / stop

- Continue to forest and buildings if L1-L3 and L5-L7 pass, whatever L8 says for terrain alone (terrain is the
  carrier, not the gain).
- Stop if L5 shows any texel difference that is not explained by a bug fixable offline, or if L8 shows the fixed
  costs (copies, composites, recording) above 0.4 ms per frame, which would eat most of the forest gain.
- Motion vectors: if L3b finds no exact formula, the user decides whether last-bit motion-vector differences
  (everything else bit-identical) are acceptable; L5 then gates the other targets at 0 texels and the motion vectors
  at "≤ one half-float step".
- After forest: gate ≥ 0.5 ms net per frame in F2 flight on ATMOSX and > 0 on stock DCS, else park.

## 11. Remaining work and risks

| Item | Estimate [G] |
|---|---|
| DCS hook for the terrain stage (shader registry, item swap, keys, recorder / replay, verify mode, key, log) | 2-3 weeks |
| Live L1-L8 and fixes | 1-2 weeks |
| Forest: deterministic instance order or set-equality proof, instancer clones (5x dearer VS), indirect-draw keys | 2-3 weeks |
| Buildings (blend-enabled subset refused, the rest as forest) | 1-2 weeks |
| Eye-tracked prediction from the Quad Views FOV | 1 week |

Main risks: the recorder's render-thread cost and complexity (FocusTwin's listener cost 0.42 ms per pass — the replay
recorder must only log setters inside focus runs); the fixed copy / composite costs eating the terrain gain; instance
order in forest and buildings preventing bit-exact merging; NVIDIA dropping the legacy VRWorks path; F1 needing the
cockpit's depth before the terrain (covered by the copy-in here, unlike the old design).
