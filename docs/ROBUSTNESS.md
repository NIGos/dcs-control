# How the levers find DCS, and what is not robust yet

DCS updates move code. A lever that finds DCS by what the code *is* keeps working, or refuses cleanly with one log line,
when ED ships a new build. A lever that finds DCS by *where the code was* (a fixed address, a PE stamp) can only work on
the builds it knows. This file explains each way the levers find DCS and lists every item that still depends on a fixed
address or a stamp, with a plan for each. Every lever's method is in its row of [LEVERS.md](LEVERS.md) (column
"Finds DCS").

State: integration branch `r11/integ` (9e07e4ed), DCS 2.9.33.31054. 2.9.33 is a rebuild of 2.9.32: the code at every
checked site is identical, only the PE stamps changed. That is why the fixed-address items below still run on it; the
next real code change will turn them off.

## The rule that comes first: the terrain zone check

edterrainGraphics41 contains a per-item zone check that is ED protection code (a hidden per-area flag, the same decoder
that gates developer tools elsewhere, records loaded with `ITerrainSecurity`). We **never patch, hook, time, cache, skip,
reuse the result of, or feed different inputs to** the zone check, in any build, not even as an opt-in option. **Reading
it is allowed** (to understand the code around it).

How the code enforces it:

- `native/dcsqvcull/src/resolve/forbid.h`: each module can declare forbidden zones. For edterrainGraphics41 they are the
  hard ranges of the analysed builds plus the extents of four anchor functions found by content (the decoder, the walk,
  the visitor, the last walk) and the span between them. A `kWrite` dependency (written, hooked or timed) that overlaps a
  zone is `Forbidden`. If an anchor is not found exactly once, the zone cannot be located and **every** `kWrite`
  dependency of that module refuses: the protection never depends on finding the helper.
- `resolve/payload.h` `TargetAllowed`: code addresses learnt at run time (the developer counters' vtable slots) are
  refused when their function overlaps a zone, or when the zone cannot be located.
- Upstream work is allowed: reducing terrain visits before they reach the visitor (for example merging each view's water
  sample into its main sample through DCS's own merge path, `perf/f9-water-merge`) is fine, as long as the visitor and
  the check are never touched. `[RtMeasure] QuadtreeWalk` (branch `diag/rt-measure`) times the walk and must never be
  merged.

Any new lever, probe or counter in edterrainGraphics41 must be a manifest dependency with `kWrite`, so the forbidden
zones apply to it.

## How levers find DCS

### 1. The content-resolved manifest (engine module)

`native/dcsqvcull/src/resolve/`, generated table `manifest_gen.h` (44 levers). Introduced by the update-robust waves;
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
  A lever is Ready only when every non-soft dependency is Verified. A refusal is one log line:
  `resolve: <Lever> off: <dep> <state>: <why> (<module> 0x<stamp>)`. **The PE stamp decides nothing**; it is a cache key
  part and a log label.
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
cockpit mask / content time / frame start / frame timeline / GPU pass timing OpenXR hooks, view profile pacer, and the
manifest-based suite counters.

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
- Reduce sound update frequency: a PE-identity allowlist (see the open list).

### 6. Fixed addresses and stamps

The items in the open list below. They check code bytes, a hash or RTTI at a recorded RVA before they act, so they never
write into the wrong code; but on a build where the code moved they simply stay off.

## Open list: items that are not robust yet

Each item: what it depends on, what breaks on a new DCS build, and the plan.

### scene_layout.h: fixed Scene.dll struct offsets

`native/dcsqvcull/src/scene_layout.h` holds 2.9.30 constants for `render::CollectionInfo` (shading model +0x000, clip
volume +0x008, view-projection +0x198, viewport tag +0x690, aux callback +0x6D0), the plane block (stride 0x28, count
+0x1A8, size 0x1B0) and `render::ClippingVolume` (distance max +0x1F0, exclusion small_vector +0x2C0..+0x2D8). Only
`DCSScene+0x40` (the collect thread cap) is checked against the code (`scene_check.h`).

- Breaks: the core view classification reads these on every collect call. If ED changes a struct, views can be
  misclassified (wrong periphery/focus/cockpit) without any refusal. Users: everything that keys on views (recorders,
  perception exports, quad frame detection), `[Cull] Enabled`, `[Shadow] TightCasters`, `[Views] ThreeViews`.
- Plan: add `Field` dependencies to the manifest for each offset, read from the instructions that use them in Scene.dll's
  collect path (the `CollectionInfo` array index, the clip-volume load, the view-projection load, the exclusion
  small_vector's data/size/capacity), each with the allowed value of today. The hook stays off (`g_collectMissing`
  latches, engine off with one log line) when any disagrees. Add a suite test that runs the resolution against the real
  install (`DCS_ROOT` set, not `none`).

### CollectionInfo stride 0x6D8, never re-derived

Part of the item above but the most dangerous single value: `kCollectionInfoStride = 0x6D8` indexes the per-view array.
A different stride reads the wrong views.

- Plan: a `Field` dependency on the index scaling of the array in `SceneBase::collectRenderables` (the `imul`/`lea` with
  0x6D8), allowed set {0x6D8}, as the first dependency of the collect hook; the same real-install suite test.

### ovl_cpu.h: per-build address table (dual camera overlays, Sharp HUD)

`native/dcsqvcull/src/ovl_cpu.h` `kBuilds[]` lists 2.9.30, 2.9.31 and 2.9.32: per build the RVAs of three vtables
(`ccMTHandlerImpl`, two `_Func_impl_no_alloc` lambdas) with their slot targets, CockpitBase's import slot of
`RenderObject::render` and the record loop's return address; `kCurCtxRva = 0x11d510` is GraphicsCore's
`ContextBase::currentContext` (checked against the export). Every build's code ranges are compared byte for byte first.

- Breaks: on a build none of the rows matches, `CockpitTrueIpdOverlayPath=cpu` cannot set DCS's MVP camera per record, so
  the dual camera's overlays and the symbology export's record replay stay off. 2.9.33 matches the 2.9.32 row (same
  code).
- Plan: move every entry to the manifest: the three vtables as `Vtable` by RTTI name plus slot; the render point as an
  `Import` by name in CockpitBase; the record loop's return as a `CallSite` inside the verified replay function;
  `currentContext` as an `Export` by its decorated name (already known, `kCurCtxExport`). Then delete `kBuilds`.
  The existing per-build tests become oracles for the generated hints.

### [Diag] TerrainItems and TerrainPhases: stamp gate

`terrain_items.h` and `terrain_phases.h` act only when edterrainGraphics41's stamp is `0x6afebe5e` (2.9.32). Off on 2.9.33.

- Breaks: nothing shipped; they are diagnostics. Both time code in edterrainGraphics41, next to the zone check.
- Plan: each timed function becomes a manifest `Function` dependency with `kWrite` (timing counts as a write), so the
  forbidden zones apply; a probe whose function overlaps a zone, or whose zone cannot be located, refuses. A timer whose
  scope includes the zone check (for example a whole "build objects" call that contains the check site) is not ported:
  it is retired, and its row moves to Removed in LEVERS.md.

### Developer levers and suite counters on fixed address plus hash

Each checks RTTI or an exact code hash at a recorded RVA and refuses otherwise. On 2.9.33 they still run (same code).

| Item | Keys | Fixed data | Plan |
|---|---|---|---|
| Direct upload | `[Model] DirectUpload`, `[Suite] DirectUploadCount`, `DirectUploadVerify` | `direct_upload.h`, `du_count.h`: NGModel 0xbdb0 / 0xbeb5, dx11backend 0x321e0, 0x5270, 0x32290; buffer fields 0x20, 0x44 | Closed lever (exact, no gain). Retire to the research archive rather than port. |
| FX apply skip | `[D3D] FxApplySkip`, `[Suite] FxApplyCount` | `fx_skip.h`, `fx_apply_count.h`: dx11backend 0x65850 and nine function ranges with hashes, SPassBlock vtable 0xb96b0 | Closed lever (NO-GO 2026-11-11). Retire; if FxApplyCount is needed again, port it on the split filter's manifest dependencies (same functions). |
| Empty bucket skip, oracle | `[RtMeasure] EmptySkip`, `EmptySkip2`, `EmptyOracle` | `empty_skip_live.h`, `empty_live.h`: InstanceManager2 vtable 0x14f4f8, hasInstances 0xa1f30, 0xa0980; instancer vtable 0x1513f8, render 0xb4180 | Weak NO-GOs (W-4, W-6) may reopen. Port to `Vtable` by RTTI name plus slot (edterrainGraphics41: `kWrite`, zone rules) before any new flight. |
| Terrain counter | `[RtMeasure] TerrainRt`, `[Suite] Terrain` | `terrain_count.h`: TerrainRenderable vtable 0x150ec0 slot 6 | Port to `Vtable` by RTTI name (`kWrite`, zone rules), or retire. |
| Task timing | `[General] Diagnostics` (ttiming) | `task_timing.h`: Scene lambda vtables 0x2af68..0x2b488 with RTTI and slot checks | Port to `Vtable` by RTTI name; Diagnostics is used for support logs. |
| Join tail counter | `[Suite] JoinTailCount` | `join_tail_count.h`: recorded RVAs with RTTI / code hash | Needed for W-19 (not resolved 2026-12-10): port to the manifest first. |
| Forward split, forward recorder counter | `[Suite] ForwardSplit`, `ForwardRecCount` | `fwd_split.h`, `fwd_rec_count.h`: RVAs of 2.9.30; ForwardSplit did not start on 2026-12-03 | Needed for W-7 (glass / forward cockpit recorder): port to the manifest (their slots already pass `TargetAllowed`). |
| Motion probes | `[Suite] MotionProfile` | `motion_probes.h`: recorded RVAs | Port with the next motion study, or retire. |
| Focus twin | `[Model] FocusTwin`, `FocusTwinInstancer` | `focus_twin.h`: edterrainGraphics41 / Visualizer RVAs with `CodeIs` | Shelved (R151). Retire to the archive. |

Rule for all of them until ported: a measurement that logged "refused" or never started is no evidence. A NO-GO cannot
rest on it ("NO-GO needs evidence").

### dcs-cpu-opt: sound cull ed_sound allowlist

`native/dcs-cpu-opt/src/lib.rs` `ED_SOUND_BUILDS`: (stamp, SizeOfImage) = (`0x6ae7205a`, `0xd0c4000`) for 2.9.32.30490
and (`0x6b127b3f`, `0xd0c4000`) for 2.9.33.31054; then the `SND_process` export, a scan and a prologue compare. Any other
ed_sound build: no hook, the log says "unverified ed_sound.dll image" (fails closed).

- Breaks: "Reduce sound update frequency" stops at every DCS update until a row is added.
- Plan: the terrain/transport scheme: a signature unique in ed_sound's code sections, the `.pdata` extent, a masked hash
  of the function and the call-target checks; the allowlist stays only as a fast path that is verified the same way.
  The audio resolver's ed_sound patterns (`audio_sigs.h`) show the masks needed for this module. Until then, after
  each DCS update: check the prologue on the new build and add its row.

### Dead: [General] SigScan, reloc.h and hook_sigs.h

`[General] SigScan` is still read (`main/config_load.inc`) and toggles `reloc::g_enabled`, but no `reloc::Rva` caller is
left: nothing locates DCS code through `reloc.h` / `hook_sigs.h` any more. What remains: `reloc::InCode` in
`shadow_batch.h`, the log and slot-read callbacks set in `main/worker.inc`, the include in `main.cpp`, and comments
(`ng_build.h`, `part_weights.h`, `shadow_tex.h`). The app's developer mode still writes `SigScan=1`
(`DcsQvCullConstantTable`).

- Plan: move the code-section bounds check `InCode` into `resolve/pe.h`; delete `reloc.h`, `hook_sigs.h` and
  `tools/gen_hook_sigs.py`'s output; add `[General] SigScan` to `kRetiredKeys` (logged when non-zero); drop it from
  `DcsQvCullConstantTable`; update the comments that name hook_sigs.h's analysed build.

## After every DCS update

1. Check `dcs.log`'s version against the install's `bin` dates before trusting a live result.
2. Run the engine module's suite against the real install (`DCS_ROOT` set, not `none`): the resolver tests then show
   which dependencies moved.
3. Read the module's `resolve:` summary lines in `DcsQvCull.log`: every lever that refused names its dependency.
4. Check the fixed-address items above (`ovl_cpu.h` build match, `dcs-cpu-opt` sound cull, the developer counters) and
   update [LEVERS.md](LEVERS.md)'s 2.9.x column.
