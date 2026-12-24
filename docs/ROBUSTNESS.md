# How the levers find DCS, and what is not robust yet

DCS updates move code. A lever that finds DCS by what the code *is* keeps working, or refuses cleanly with one log line,
when ED ships a new build. A lever that finds DCS by *where the code was* (a fixed address, a PE stamp) can only work on
the builds it knows. This file explains each way the levers find DCS and lists every item that still depends on a fixed
address or a stamp, with a plan for each. Every lever's method is in its row of [LEVERS.md](LEVERS.md) (column
"Finds DCS").

State: `feat/view-angles` (e64b0773), 2026-12-24, DCS 2.9.34.31370. S7 is merged (48387e98). Since S7 no engine-module lever or
counter finds DCS by a fixed address or a PE stamp; the open list below is empty. Outside the engine module, dcs-cpu-opt
still also accepts 2.9.32 builds by PE identity as a fast path (section 5); on any other build its content checks decide.
On 2.9.33 the S7 resolution rests on the offline resolver tests: the only live resolve log on 2.9.33 (verify r12) was
taken on trial-r12 bc02bccf, before S7; the re-read on the final package (cand-r12d) passed on 2026-12-12
([MEASUREMENTS.md, r12 verify](MEASUREMENTS.md#r12-verify-2-9-33)).

## What 2.9.34 taught (2026-12-17)

DCS 2.9.34.31370 moved data and a little code; the functions our levers rest on kept every instruction. Still six levers
of 67 were refused ("code differs"). Cause: `gen_resolve_manifest.py` took an address out of a function's hash only when
capstone called the displacement 4 bytes wide, and capstone calls it 2 for every instruction with a 66 prefix and for some
VEX / EVEX forms (`movdqa`, `pxor`, `ucomisd`, `cmp word ptr [rip+x], imm`...). 21 functions had such an address left in
their hash, so any shift of their constants refused them: the safe way to fail, but a needless one.

- The generator now reads the displacement's place and width from ModRM and SIB (`tools/x86_disp.py`), and stops when the
  bytes there are not the displacement that was decoded. `tools/test_x86_disp.py` encodes every opcode of every legacy,
  VEX and EVEX map with a RIP operand and checks each.
- The manifest is still made from 2.9.33 and holds on both builds: 67 of 67 levers, 390 of 390 dependencies.
- A looser hash could match a second function that differs only in an address. Every function found by a pattern or by its
  signature is unique on both builds (but `etg.zoneWalk`, which only forbids: exactly 13 functions have its code on both
  builds, all 13 are forbidden, and any other number refuses every write in the module), and test
  `resolve M9` plants such a twin of each: ambiguous, refused. Functions named by a vtable slot or a call are told apart
  by that, not by the hash: the first six culling tasks now have the same one.
- The 50 constants whose address left the hash this way (20 functions, 16-byte `movdqa` and one 8-byte `comisd`) are back
  in by their contents (`pe.h`, `Const`): moved with the same bytes they verify, one changed bit refuses (test `resolve
  M10`). A 51st, in the zone visitor, stays out: anchors carry no constants, and the visitor is forbidden anyway. The
  hash still does not check what `movss`, `lea` or an integer read finds behind its address, as it never did.
- `test/dcs_places.h` lists where 2.9.34 has the places that moved, worked out by comparing the two builds function by
  function without the manifest. Test `resolve places` holds every dependency of all 12 modules to it, and on 2.9.33 to
  the manifest's own. The other tests look their 2.9.33 addresses up on the installed build (`rstest::Place`). On a build
  neither knows, `resolve places` is a SKIP: make the table (compare the builds) before the next release.

## The rule that comes first: the terrain zone check

edterrainGraphics41 contains a per-item zone check that is ED protection code (a hidden per-area flag, the same decoder
that gates developer tools elsewhere, records loaded with `ITerrainSecurity`). We **never patch, hook, time, cache, skip,
reuse the result of, or feed different inputs to** the zone check, in any build, not even as an opt-in option. **Reading
it is allowed** (to understand the code around it).
One exception, by the user's ruling of 2026-12-23: a research build may show in the right eye the terrain DCS chose
for the left eye in the same frame; the check itself runs as DCS runs it, and its code and inputs stay untouched.

How the code enforces it:

- `native/dcsqvcull/src/resolve/forbid.h`: each module can declare forbidden zones. For edterrainGraphics41 they are the
  hard ranges of the analysed builds plus the extents of four anchor functions found by content (the decoder, the walk,
  the visitor, the last walk) and the span between them. A `kWrite` dependency (written, hooked or timed) that overlaps a
  zone is `Forbidden`. If an anchor is not found exactly as often as on the analysed builds (once, the walk 13 times),
  the zone cannot be located and **every** `kWrite` dependency of that module refuses: the protection never depends on
  finding the helper.
- `resolve/payload.h` `TargetAllowed`: code addresses learnt at run time (the developer counters' vtable slots) are
  refused when their function overlaps a zone, or when the zone cannot be located.
- Upstream work is allowed: reducing terrain visits before they reach the visitor (for example merging each view's water
  sample into its main sample through DCS's own merge path, `[Water] MergeWaterSample`, `robust/water-merge`, merged in
  r12 and NO-GO for exactness on 2.9.33) is fine, as long as the visitor and
  the check are never touched. `[RtMeasure] QuadtreeWalk` (branch `diag/rt-measure`) times the walk and must never be
  merged.

Any new lever, probe or counter in edterrainGraphics41 must be a manifest dependency with `kWrite`, so the forbidden
zones apply to it.

- `tools/gen_resolve_manifest.py` `zone_guard` (S7) applies the rule at generation too: no edterrainGraphics41
  dependency other than the anchors may overlap the zone check's code (hard ranges, anchor extents and their callees),
  and no `kWrite` dependency may be a function that reaches the check through direct calls (E8 / E9 chains): a hook or
  timer there would bracket it. The generator stops with the dependency's name. `--zone-selftest` checks the guard
  (a dependency on the visitor, the decoder, a hooked caller of the walk and a call site in the walk range are refused).
- Since 2026-12-16 the guard refuses the same ranges as the resolver (`refused_ranges`). The walk has identical copies
  elsewhere, so the span between the anchors is `0x24160..0x72f7f` in 2.9.33, far wider than the check. A live try of
  four functions in there was refused in DCS after the generator had accepted them. The guard also refuses a hooked
  import with a user in those ranges, and any fixed address in them that a test or bench takes (`dcsmod::`). The range
  stays as wide as it is.
- Virtual calls cannot be followed statically, so each terrain hook or timer site also carries a reasoned check (section
  7, "Zone-check evidence"). A timer found to bracket the check is dropped or narrowed, never kept.

## How levers find DCS

### 1. The content-resolved manifest (engine module)

`native/dcsqvcull/src/resolve/`, generated table `manifest_gen.h` (67 levers, 390 dependencies). Introduced by the update-robust waves;
since wave 2 no lever uses the analysed-stamp fast path.

- **Dependencies** (`dep.h`): each lever declares what it relies on.
  - `Function`: a wildcard pattern unique in the code sections, a masked-hash signature over the `.pdata` index, a vtable
    slot, the E8/E9 target inside a verified parent, or an export name. Verified by its `.pdata` extent and its masked
    hash (FNV-1a 64 with every rel32 and RIP displacement that leaves the function zeroed).
  - `Vtable`: RTTI type name plus COL offset (unique), verified by its entry count. Never "RTTI at an address".
  - `CallSite`: a pattern inside a verified parent; verified by its fixed bytes and its call target.
  - `Global`: the RIP target of named instructions in verified parents; every use must agree. Never a hard `.data` RVA.
  - `Field`: a displacement read from named instructions (a layout value learnt from the code); every use must agree,
    optionally one of an allowed set.
  - `Import`, `Export`: by name.
  - Flags: `kSoft` (a measurement the lever can run without), `kWrite` (forbidden zones apply), `kMulti`.
  - `hint` is the RVA on the build the manifest was generated from: a test oracle and a "moved" counter, never a
    permission.
- **Resolver** (`resolver.h`): each dependency ends `Verified`, `Missing`, `Ambiguous` (more than one candidate:
  refused, never "the first one"), `Changed` (bytes, extent, call target or extracted values disagree) or `Forbidden`.
  A lever is Ready only when every non-soft dependency is Verified. A refusal is one log line that names every
  refusing dependency, the first one first:
  `resolve: <Lever> off: <dep> <state>: <why> (<module> 0x<stamp>); <dep> <state>: <why> (<module> 0x<stamp>); +N
  resting on them`. Dependencies refused only because one they rest on is refused are counted (`+N resting on them`),
  not listed; the resolve report lists them. **The PE stamp decides nothing**; it is a cache key part and a log label.
- **Grants and the write ledger** (`ledger.h`): a `Grant` names a Verified dependency's extent (or a runtime object
  reached through one, `Derive`). Only the resolver can make one, so a raw RVA cannot reach a write (compile time).
  Every write through `HookSlot` / `WriteBytes` is checked against its grant; with the ledger on (tests, debug runs)
  every write is recorded and a write outside every grant counts as a violation.
- **Cache** (`cache.h`): `%LOCALAPPDATA%\DcsControl\resolve\<module>-<stamp>-<size>-<textDigest>.json`. A hit only says
  where to look; every check runs again there, and a failed one drops the entry and re-scans. Nothing in the cache can
  make a dependency Verified.
- **PE layer** (`pe.h`): sections and characteristics, the `.pdata` function index (unwind chains followed to the root),
  masked hashes, and the text digest (code sections with relocated bytes zeroed).

Levers on the manifest: cost weights, G-buffer and shadow recorders, shadow instancing, batching and texture skip, big
pages, allocator and frame-heap slabs, plain counter, FX constant buffer skip, constant upload skip, texture dedupe,
task-queue clock, split filter, SRV sites, cascade cache, pass flush, parallel upload, peripheral LOD, low-power pacer,
cockpit mask / content time / frame start / frame timeline / GPU pass timing OpenXR hooks, view profile pacer, the
manifest-based suite counters, and since S7 (r12) every developer lever and counter that used fixed addresses (section 7).

### 2. By name: exports, imports, RTTI

Several levers need no pattern at all: Scene.dll's collect export and the IView vtable export (the core hook), the
`ED_get_time` import slot of dx11backend (streaming timer cache), GraphicsCore exports (night tone), NGX and NVAPI
exports (DLSS presets, edge repair), edObjects and World.dll exports (perception tick, frame contract), RTTI names
(ownship). A name that disappears refuses the lever.

Partition boost writes `DCSScene+0x40`; `scene_check.h` verifies with a register- and frame-agnostic matcher that the
collect function still reads that field and takes `min()` with its last stack argument before anything is written.

### 3. D3D11 identification (no DCS code address)

Many GPU levers touch no DCS code. They intercept D3D11/DXGI and recognise DCS's work by:

- **pass names**: the render pass's RTTI name (water passes, tone map, G-buffer, overlay passes);
- **shader output or bytecode**: ChainFast, ShaderFast and the addsubobjects grid identify their compute kernels by the
  output they produce (at creation, or by bind-time identification during the first 180 s of flight); Packed distant trees
  identifies DCS's billboard VS by a stream-output compare; a periodic verify turns a lever off on a mismatch;
- **draw shape and bound state**: the 720-byte SpeedTree billboard vertex buffer (Faster distant trees, VB pin), the
  tone-map draw's bound resources (colour modes, check-bound cache), the terrain constant buffer by its size (three views).

A DCS update that changes a shader or a pass makes these levers stay stock (no match), never draw wrong.

### 4. The audio resolver (3D headphone audio)

`native/dcsqvcull/src/audio_hooks.h` with the generated `audio_sigs.h` (from `tools/gen_audio_sigs.py`). Each ed_sound
location (P3a, P3b, P4, P5, panner, voice render, mix; cockpit space optional) has a unique pattern, the `.pdata` extent
of the function holding it and a masked function hash; call targets and the mutex are checked too. The recorded RVAs of
the analysed build (ed_sound stamp `0x6b127b3f`, 2.9.33) are only a fast path and are verified the same way; any other
build resolves by pattern. Seven rows must resolve or 3D audio stays off and DCS's own panning plays.

### 5. dcs-cpu-opt's signatures

`native/dcs-cpu-opt/src/lib.rs`:

- Faster asset decompression: the three zlib imports of edCore; a stream it does not support goes to DCS's decoder.
- Alternative terrain lookup, Faster ground vehicle routes: a signature unique in the code sections (two matches refuse),
  the extent from `.pdata`, a hash of every byte except relocated displacements, and the displacement targets checked.
  2.9.32 builds are also accepted by PE identity (a legacy fast path).
- Low-power pacer: the full wait-loop pattern in Visualizer.
- Reduce sound update frequency (r12, `robust/cpuopt-sound` ffe45931): the same scheme. `SND_process` is the export and its
  signature's only match in the code sections; it, `update_source` and the three functions a skipped `update_source`
  would run are hashed whole (`.pdata` extent, outgoing displacements masked); both `update_source` call sites, the
  frame counter and the scan's telemetry globals must agree with the hashed instructions. Any mismatch refuses. The
  2.9.32 / 2.9.33 ed_sound identities remain only as a fallback proof; the init line names the proof
  (`sound=on(by=content)`).

### 6. Scene layout and overlay camera sites (r12, `robust/s6-layout` 52cb60f3)

- SceneLayout: `scene_layout.h`'s `render::CollectionInfo` / `ClippingVolume` values (the 0x6D8 stride included) are
  learnt at install from Scene.dll's code: four exports, six callees by call, the volume constructor by hash, 26 field
  derivations (`scene_layout_check.h`). The collect hook classifies views and reads CollectionInfo only when every
  learnt value equals the compiled one; otherwise it passes every volume through and logs which value differs. One
  value is weaker: the view-projection offset `kCiViewProj` is only range-checked, not derived from an instruction.
- OverlayCpu: the dual camera's overlay path and Sharp HUD no longer use `ovl_cpu.h`'s per-build tables (2.9.30-2.9.32,
  `kCurCtxRva`, now deleted). The replay / composite / Visualizer overlay vtable slots, the render import slot and return
  site, `currentContext` and every record / RenderObject / context offset come from the OverlayCpu lever (CockpitBase,
  Visualizer, GraphicsCore, GraphicsVista); writes go through ledger grants, a mismatch refuses with a named reason.
- The dead signature-scan path is removed: `[General] SigScan` is a retired key, `hook_sigs.h`, `reloc.h` and
  `gen_hook_sigs.py` are deleted (`InCode` is `resolve::pe::InCode`), the app no longer writes `SigScan=1`.

### 7. The developer levers and counters moved off fixed addresses (r12, S7, `robust/s7-dev`)

Until S7 these checked RTTI, code bytes or a code hash at a recorded RVA, or the edterrainGraphics41 PE stamp, so they
could only run on the builds they knew. They now resolve like every other manifest lever (generator sections
`build_s7a` .. `build_s7d`, tests `native/dcsqvcull/test/robust_s7_test.h`: identity, restamp, moved functions,
hashed-byte changes, shifted fields, the zone refusal, the write ledger, the loader-mapped modules).

| Item | Keys | How it finds DCS now (manifest lever) |
|---|---|---|
| Task timing | `[General] Diagnostics` (ttiming) | `TaskTiming`: Scene's seven `collectSceneObjectsInFrustum2<N>` task vtables by RTTI, each `_Do_call` (slot 2, timed) by masked hash; the group pointer (+0x10) learnt from 14 uses. |
| Join tail counter | `[Suite] JoinTailCount` | `JoinTailCount`: both chunk task vtables by RTTI, the slot-2 thunk exact and its jump to the hashed chunk body, the launcher and inline call by call target and pattern; edCore ThreadPool by RTTI, slot 8 hashed; GraphicsCore's wait loop inside the exported `collectRenderablesAggregated`, its slot learnt, the return address from the site. On 2.9.33 the return address had moved (0xbda59 -> 0xbda49): the reason it did not resolve on 2026-12-10. The 2026-12-11 r12 flight skipped too ("collect wait loop differs"): it flew trial-r12 bc02bccf, before S7. The S7 form resolved in flight on 2026-12-12 (cand-r12d, counter start PASS; [W-19](MEASUREMENTS.md#w-19-culling-join-tail-r15-f3)). |
| Direct upload | `[Model] DirectUpload`, `[Suite] DirectUploadCount`, `DirectUploadVerify` | `DirectUploadCount` / `DirectUpload`: StructBufferManager slot 8 hashed, page fields (used, data, GPU buffer, stride) and the update slot learnt; DX11StructuredBuffer Map (slot 3) hashed with its buffer fields learnt, Unmap (slot 4) exact; the counter now also requires the learnt page layout. |
| FX apply skip, FX apply counter | `[D3D] FxApplySkip`, `[Suite] FxApplyCount` | `FxApplyCount` / `FxApplySkip`: SPassBlock vtable by RTTI, Apply = vt[13] hashed; ApplyPassBlock, ApplyRenderStateBlock, ApplyShaderBlock and the record evaluators by call and hash; the three pdata-less leaves by their generated masked signatures; the split filter's state sites, the SRV site, DX11Renderer vt[37] drawIndirect (hash plus image-relative jump table) and its `call [rax+0x68]` site. Every offset read is an instruction byte of those hashed functions. |
| Late draw runs | `[D3D] LateDrawRuns` | `LateRuns`: ModelMaterialMT and GlassMaterialMT vtables by RTTI, both draws (slot 4), their default routes, the submit, SceneRenderable's render and the draw head's two callees by masked hash; plus `FxApplySkip` (Apply and everything it runs) and `ForwardPass` (slot 19). One missing: the lever stays off. |
| Forward recorder counter, forward split | `[Suite] ForwardRecCount`, `ForwardSplit` | `ForwardPass`: SimplePassData vtable by RTTI, the execute body by hash, slot 19 must point at a thunk that jumps to it; seven offsets learnt and compared. `ForwardRenderer`: DX11Renderer vt[54] / vt[40] exact, +0xd4 / +0x2120 learnt from drawIndirect. Both had not started since the slot-19 thunk moved (2.9.30 0xa9ed0, 2.9.32+ 0xa9ec0). ModelDesc property classes by RTTI name. |
| G-buffer batching, recorder collection check, G-buffer counter | `[Model] GBufferBatching`, `[Model] GBufferRecorder`, `[Suite] GBufferRecCount` | Found by the S7 sweep (not on the old list). `GBufferBatch`: NGModel draw callees by call and hash, the renderer's `pRenderApi` import slot, DX11Shader vt[27] and the FX SetResource leaf, ModelDesc's five property classes by RTTI with their evaluators; the recorder's collection check uses S3's `GBufferCollections`; the counters share `gbbatch::RendererIn`. |
| Terrain counter | `[RtMeasure] TerrainRt`, `[Suite] Terrain` | `TerrainCount`: TerrainRenderable vtable by RTTI, vt[6] render hashed (kWrite). |
| Terrain items | `[Diag] TerrainItems` | `TerrainItems` (+ `TerrainCount`): MetaMaterial and MetaMaterial_Instancer2 vt[8] hashed (kWrite); `TerrainItemsIndirect`: DX11Renderer vt[37]. The stamp gate is gone. |
| Terrain phases | `[Diag] TerrainPhases` | `TerrainPhases`: ITerrainGraphicsImpl4 vt[2] (kWrite), its body and tail by call and hash (every phase store pinned). **Narrowed**: no timer of ours (below). |
| Empty bucket skip, oracle | `[RtMeasure] EmptySkip`, `EmptySkip2`, `EmptyOracle` | `EmptySkip`: InstanceManager2 vt[30] hasInstances (kWrite) and vt[33] as exact leaves (no .pdata), the layout check kept as a second check; `EmptySkipCaller`, `EmptyOracleItems`: Instancer2 vt[8] / vt[6]. |
| Motion probes | `[Suite] MotionProfile` | `MotionDrain`: Visualizer's frame-start drain (`movsd; jmp [rip]`, its slot = edCore's `make_render_thread_tasks` import); `MotionMip`: dx11backend's mip-finalize lambda hashed; `MotionSpatial`: the terrain build-spatial lambda hashed (kWrite). **Dropped**: "terrain build objects" (below). |

#### Zone-check evidence (hook and timer sites in or around edterrainGraphics41)

Every site lies outside the hard ranges and passed `zone_guard` (no overlap, no direct-call path into the check). Where
virtual calls matter:

- **Dropped: motion probe "terrain build objects"** (parseSample lambda, 0xe5030 on 2.9.33). It calls
  `buildObjectsForRegularSquare2` (0xe5af0), whose lambda (0xe4fb0 -> 0xe40c0) runs the decoder (0x61050) per placed
  object: timing it times the check.
- **Narrowed: TerrainPhases.** ITerrainGraphicsImpl4 vt[2] runs the per-frame update; its phase B loop calls each layer's
  vt+0x50, which for `surface5FileGraphics` is vf10 (0x726a0), the quadtree parse that runs the visitor and the check.
  The `__rdtsc` around the original and the wall figure are removed; the hook only reads DCS's own phase fields after
  the call. The log line and `diag_report.py` say B is DCS's own figure and includes its zone check.
- **Kept: TerrainRenderable vt[6], MetaMaterial vt[8], Instancer2 vt[8]** (render stage). Their direct-call closures reach
  none of the only entries into the check (surface5FileGraphics vt[2] / vt[10], Scene5fileGraphics vt[1], the
  buildObjects lambda, the stream callbacks 0x763d0 / 0x763f0, all found from the call graph and the vtables); their
  indirect calls are binder, FX and renderer slots.
- **Pass-through only: DX11StructuredBuffer vt[2] / vt[3], DX11ConstantBuffer vt[2]** (dx11backend; `[RtMeasure] EmptyItemsCount` /
  `EmptyItemsSkip`, developer only, default 0). Slots 2 were hooked before (`[Model] ParallelUpload`, `SkipSameConstantUpload`). DCS's function is always
  called, once, with its own arguments, and never timed: the clock holds the module's own notes only. The known callers in edterrainGraphics41 were shown
  by the disassembly helper, which refuses protected functions, their callers and callees; what protected code itself calls is not looked at.
- **Kept: InstanceManager2 vt[30] / vt[33]**: leaves without calls.
- **Kept: terrain build spatial** (0xe51b0): its closure (0xe5e80, 39 functions) holds no zone code; its pool task body
  is a 7-instruction state setter.
- **Kept: TerrainObject vt[1]** (Visualizer 0x1307f0, timed per class by ForwardRecCount / ForwardSplit, refused by
  `TargetAllowed` in a forbidden zone): it calls `ITerrainGraphics` vt[5] (edterrainGraphics41 0x10b680), whose 116-function
  direct closure reaches no zone code and which never reads the layer vector (+0xf60); its only vt+0x50 call is on the
  dispatch object (+0xf58, `lTerraDispatchGraphics`, whose vt[10] is a two-instruction getter).

#### Retired

- **Focus twin** (`[Model] FocusTwin`, `FocusTwinInstancer`): shelved R151, compiled only in the research build, its
  places fixed RVAs of 2.9.30-2.9.32. Not ported (no gain even if fixed); it never installs ("retired" line), row in
  [LEVERS.md](LEVERS.md#removed).

## Open list: items that are not robust yet

Empty since S7. The S7 sweep of `native/dcsqvcull/src` found no remaining code check at a constant RVA or stamp gate
outside resolver dependencies. What remains is not build detection:

- `prefetch_fix.h` compares a patched module's stamp and size only to see that the module was not swapped (unload
  safety), after finding its sites by content.
- `audio_hooks.h`'s analysed-build fast path is verified the same way as any other build (section 4).
- `shadow_rec.h` `CheckSortSites` is used only by a test fixture; production uses `ResolveSortIn`.
- Legacy offline tools (`tools/hooks_curated.py`, `hooks_manifest.json`, `extract_manifest.py`,
  `dcs_patch_check.py`) still list 2.9.32 constants; nothing in the payload reads them, and `dcs_patch_check.py`'s
  "unchanged" is not the payload's verdict (it says so when run). Use the resolve report below.

Rule, unchanged: a measurement that logged "refused" or never started is no evidence. A NO-GO cannot rest on it
("NO-GO needs evidence").

## After every DCS update

1. Check `dcs.log`'s version against the install's `bin` dates before trusting a live result.
2. Run the resolve report: offline, minutes, DCS not started (it reads the DLLs from disk; nothing is injected or
   written):

       set DCS_BIN=<DCS install>\bin
       set QV_RESOLVE_REPORT=1          (or a file path: the report is also written there)
       artifacts\native\dcsqvcull\test\test_main.exe

   It prints DCS.exe's version, per DLL the dependencies verified / moved / refused, and per lever `OK` or `REFUSED`
   with **every** refusing dependency and its reason. Exit code 0: every lever OK; 1: a lever refused; 2: no DCS
   install or a DLL not readable. It covers the manifest's levers only: a lever's own install-time checks, the audio
   sites (`tools/gen_audio_sigs.py --report`), dcs-cpu-opt and the shader-side layouts (cockpit per-view constants)
   are outside it.
3. Run the engine module's resolver suites against the real install (`QV_RESOLVE_ONLY=1 test_main.exe`, `DCS_ROOT`
   set, not `none`): the mutation tests then show which oracles moved.
4. After a flight, read the module's `resolve:` lines in `DcsQvCull.log`: every lever that refused names all of its
   refusing dependencies in one line.
5. Update [LEVERS.md](LEVERS.md)'s 2.9.x column from the report; regenerate the manifest
   (`tools/gen_resolve_manifest.py`, its zone guard included) against the new build.
