# Constant-buffer bytes shared between the two eyes

State: **closed, NO-GO, 2026-12-15** ([ledger row](../../../docs/MEASUREMENTS.md#cb-share-between-eyes)). Source: survivor 1 of the
Codex debate of the 2026-12-14 audit. Tools: `tools/cb_share_bench` (census of the recorded frames, bench, results). Rule,
fixed before the first run: the lever is built only if the bench shows at least 0.15 ms per frame of calling-thread time,
net, with the GPU time no worse than +0.02 ms. No design came out above zero, so neither the lever nor the counting rider
below was built. The table of what a hook must keep true stays useful for any lever that replaces DCS's buffers.

## The idea

DCS writes an effect's constant buffer with UpdateSubresource before each item's draw. The right eye often writes the
same bytes as the left one. The hook would keep the left eye's bytes on the GPU and bind them again instead of uploading.

Two shapes:

- **Ring**: the bytes go to slices of one dynamic buffer; draws bind it with an offset (`*SetConstantBuffers1`).
- **Pool**: the bytes go to a spare DEFAULT buffer of the same size; draws bind that buffer whole.

Both replace the buffer DCS believes is bound, and both pay on every upload, hit or not: the buffer's lookup, a hash of the
bytes, a table, a CPU copy, and a new bind per stage. Today those binds are dropped, because the pointer does not change.

## What the known numbers said before the bench

- `tools/cb_upload_bench` (removed, tag `archive/2026-12-25/before-cleanup`), repeated twice on 2026-12-08 (RTX 5090,
  thread pinned, other load 14-33 % of the CPU): one
  upload **with its two binds** costs 45-46 ns at 304 bytes and 67-71 ns at 2,176 bytes; one ring slice (map, copy, two
  offset binds) 60-62 and 79-97 ns. A ring slice is slower than the upload it replaces, so a ring pays only through hits.
- The claim's 2,104 hits (1,181 + 923) at 45-71 ns are 0.09-0.15 ms per frame if a hit cost **nothing**. The debate says
  the same from the other side: 71 ns saved per hit to reach 0.15 ms.
- So the claim alone is unlikely to pass, unless an upload costs much more inside DCS than in the bench, or the other
  passes (the census counts them) add many more hits. The bench's `drop` arm is that ceiling for the whole frame.

## What a hook has to keep true

| Subject | What breaks | Ring | Pool |
|---|---|---|---|
| `*GetConstantBuffers` called by DCS or a middleware | it returns our buffer; bound back later, it gives our bytes of that moment | the Get entries need hooks too: without the `1` form the offset is lost | whole buffer: a bind back before the next upload is right |
| Our own save and restore pairs (`color_pass.h`: b0 and the effect slot) | they use the form without offsets: the restore binds the ring from byte 0 | every one has to move to the `1` form | nothing to change |
| Code that copies from the bound buffer (`color_pass.h` copies a row of b0) | a copy from offset 0 of the ring | wrong bytes | right bytes |
| The recorders' probes (`shadow_rec.h`, `gb_rec.h`: the PS slots whose buffer **equals** the VS material buffer) | every slot that holds the ring is equal | wrong slot mask | right while one DCS buffer is the same pool buffer in every stage |
| Split filter (`split_filter.h`) and `[Effects] SkipSameConstantBuffer` (`fx_skip.h`) | they know the pointers DCS passed. After a bind of ours behind them, DCS binds its buffer, the filter sees the same pointer and drops it, and our old slice stays | `*SetConstantBuffers1` through the table makes the filter forget the whole stage (its gain goes); below the table it must be told | must be told: bind through the filter, or mark the slot unknown |
| Which draws see an upload | UpdateSubresource changes a buffer that is already bound, in every stage and slot that holds it | bind all of them again at each upload | same |
| Full content of DCS's own buffer | a hit leaves it old. It is needed for a copy out of it, a partial update, a command list that recorded it, a bind the hook does not see, uninstall | write it back at those points (one UpdateSubresource) | same |
| ExecuteCommandList, ClearState, SwapDeviceContextState | what is bound changes without a Set call; d3d11 also rewrites its table, so hooks are gone until re-armed | drop the slot map; an upload that passes unhooked goes to DCS's buffer while our slice is still bound: every re-arm must bind DCS's buffers back | same |
| Predication | an UpdateSubresource under a predicate may be dropped by the GPU, a map is not | take no upload while a predicate is set (`empty_skip_watch.h` tracks it) | same |
| Offset rule | FirstConstant and NumConstants are multiples of 16 constants (256 bytes) | a 48-byte block takes 256 bytes | none |
| Reads past the buffer | stock returns 0 | the slice's tail would give old ring bytes: zero it (the bench charges it); beyond NumConstants the read is 0 again | same as stock |
| Life of the bytes | NO_OVERWRITE promises that the GPU does not read those bytes any more or yet | one DISCARD per frame and no reuse across frames, or a fence per region | none: UpdateSubresource orders itself |
| Discard by DCS | a DYNAMIC buffer that DCS maps is another path (about 280 maps a frame) | not taken | not taken |
| Other threads | a deferred context and the submission thread (`d3d11_submit.h`) keep their own order | the immediate context on the render thread only; off with the submission thread | same |

The pool is the only shape that leaves our own readers alone. It costs video memory: one buffer per distinct content of a
frame (the census prints the count).

Only FX uploads are candidates (the call sites of `ApplyShaderBlock` in dx11backend). The camera buffers b5-b12 are written
by the engine and are the ones the recorders, the fixation depth and the cockpit levers read: they stay out.

## Counting rider as built (2026-12-15, for [prefilled slices](../../../docs/MEASUREMENTS.md#prefilled-constant-slices), Q62)

`[Suite] CbShareCount=1` (default 0, live, measure only; `src/cb_share_count.h`). Smaller than the first plan below:

- It watches FX Apply (SPassBlock vt[13]), not the D3D context. The uploads of `DX11ConstantBuffer::update` and maps are not
  seen; in the two CPU captures of 12-14 FX Apply was 89-93 % of the constant upload time.
- Of 16 frames two are hashed (repeats of bytes already sent in the frame, any buffer) and one is timed (clock around each
  UpdateSubresource, the clock's cost removed). Its own time in a hashed frame is printed (`self_ms`).
- The terrain census hooks the same slot and needs it untouched: run the rider after the census's last block, with
  `[TerrainHold] On=0`. Whoever comes second waits and says so in the log. The same holds for `[D3D] FxApplySkip`.
- Lines every 10 s: `cb share: ...` and `cb share time: ... net_ms=`, net = repeats a frame x (mean ns - 22).
- Reader rule (Q62): INVALID under 200 hashed or 100 timed frames, with `table_full` or `unread` above 1 % of the uploads,
  `lost` + `armed` above 20 % of the uploads of the timed frames, or uploads a frame more than 20 % apart between hashed and
  timed frames. NO-GO at `net_ms` of 0.05 or less. Above it: the bench again with missed guesses, refills and observers.

## First plan of the rider (not built)

One recording on DCS 2.9.30, parked, in F2, without the draws our recorders took, is weak evidence. The rider counts the
calls that are left today. It flies inside the terrain census flight (`dev/terrain-workers`, `fly-r12-thold.ps1`).

- **Key**: `[Suite] CbShareCount`, default 0, read at start. Measure only: every call goes to d3d11 unchanged. Render
  thread and DCS's immediate context only. It counts in the flight's settle seconds and after its last block, never inside
  a block that decides the terrain census.
- **Hooks**: d3d11's UpdateSubresource and UpdateSubresource1, with the re-arm and co-tenant rules of
  `empty_skip_watch.h`. Copies, partial updates and command lists are seen through the hooks other levers already have.
- **Frames**, in turn: of 16, 13 pass through (one flag read), 2 hash, 1 times. A hashed frame hashes the bytes of every
  constant-buffer upload into a table cleared per frame. A timed frame only reads the clock around the call, so that the
  hash's cache misses are not in the time. No frame-time figure of the flight uses a hashed frame.
- **Counted per hashed frame**, by path (FX by return address; engine `DX11ConstantBuffer`; our payload; other) and by
  view: uploads, bytes, size class (<= 64, 256, 512, 1,024, 4,096, more), hits from the partner eye, hits in the own view,
  repeats of the buffer's last upload, distinct contents and their bytes, partial updates, copies out of a buffer that took
  a hit, uploads under a predicate, command lists executed between a hit and the buffer's next upload. Constant-buffer maps:
  count only. Table full: counted, never silent.
- **Timed per timed frame**, by path and size class: calls, median and mean time of the call, the clock's own cost removed.
- **Lines**, every 10 s and at the end:
  `cb share: N hashed frames, fx U (B KB) hit partner P own V last L; engine ...; payload ...; full content needed: copy C
  partial D list E; distinct S (B KB); table full T` and `cb share time: fx <=64 n/median/mean ...; engine ...`.
- **Reader rule**, fixed now. From the bench: `hit` = what a hit costs in the pool arm, `miss` = what a miss costs more than
  stock. From the flight, per state (still, turning): net = hits x (call time - `hit`) - misses x `miss` - write-backs x
  call time.
  - INVALID: under 200 hashed or 100 timed frames, any table full, or uploads per frame more than 20 % apart between
    hashed and timed frames (hooks lost).
  - NO-GO: the upper 95 % bound of net is under 0.15 ms in the turning state.
  - GO to the lever (dev key, default 0): the lower 95 % bound of net is at least 0.15 ms in both states.
  - Between: not resolved, no build.
