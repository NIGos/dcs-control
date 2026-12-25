// Shadow recorder, R17 stages S1-S6 (R15 A1): the cascades' ModelMaterialMT
// shadow casters recorded on worker threads into D3D11 command lists, which
// the render thread executes inside DCS's own cascade passes. [Model]
// ShadowRecorder (default 0), ShadowRecorderScope, ShadowRecorderWaitUs,
// ShadowRecorderPriority, ShadowRecorderSplit, ShadowRecorderHelpers, ShadowRecorderInstancing,
// ShadowRecorderNest (default 0; [Model] SmallGpuBundle turns it on too; perf audit A6 b),
// [Suite] ShadowRecVerify, [Suite] BenchShadowRecorder (bench mode 28).
//
// Tags: [V] verified in the binary (DCS 2.9.30: NGModel, dx11backend,
// GraphicsCore) or the shader sources, [I] inferred, [M] measured. Design and
// section numbers: docs/research/R17_shadow_recorder.md.
//
// What DCS does per ModelMaterialMT caster [V, R17 2.1]: ShadowMapRenderable
// vt[1] (NGModel 0x443e0) tail-jumps to the material's slot 5 (0x17750:
// mat+0x18c = [item+0xd4]; FX sbPositions = page [item+0xd0]; when textured,
// slot 26 per texture handle: streaming request vt[23], view, SetResource;
// shadow_tex.h runs a copy that skips the sets no shadow pass reads but keeps
// their streaming request), then the submit 0x131e0: material CB upload
// (mat+0x90, 0x130 bytes, Map DISCARD on [mat+0x1c0]), indices [mesh+0], the
// vertex stream [mesh+0x18] (DX11Shader vt[38] 0x1dbc0), the technique, and
// DX11Renderer::draw 0x14870(pass 0, prim [mesh+0x20c], start 0, count
// [mesh+0x210], instances 0): FX pass Apply (states by renderer+0xd4,
// shaders, CBs, SRVs, samplers), input layout and vertex buffers (0x1ad10),
// topology, index buffer ([ib+0x28], [ib+0x3c] == 4 ? R32 : R16, offset 0)
// and, for prim 4, DrawIndexed(3 * count, 0, 0) [V 0x14a5e, 0x14c1c].
//
// This file:
//  - Scope ([Model] ShadowRecorderScope): bits 0-3 = cascades (the index at
//    pass+0x60; one worker and one command list each, S5), bit 8 =
//    untextured casters (S3), bit 9 = textured casters (S4). 0x101 = cascade
//    0 untextured, 0x30f = all four cascades, both kinds. DCS draws every
//    other caster of those passes as before, in the same pass.
//  - Probes (render thread, R17 S2): a caster whose key or mesh is not known
//    yet is drawn by DCS through shadow batching's renderer vtable copy, and
//    right after DCS's D3D draw (shadowbatch::t_after) the immediate context
//    and the drawing DX11Shader's stream state are read back. Keys are
//    (DX11Shader, technique, renderer flags): VS (reflection of shadow_inst's
//    compile (b) of pass 0: only b7, def_uniforms, sbPositions), states, and
//    for alpha-tested keys the PS with its samplers and the slot of each
//    texture the shadow pass reads (found by the view DCS's own draw bound
//    there). Meshes are (mesh, DX11Shader, technique).
//  - Jobs (workers, queued at RenderGraph::render entry, R17 6.4): each
//    cascade's vector is snapshotted and classified; recordable casters get
//    the material's 0x130 CB bytes with +0xfc = [item+0xd4] in the worker's CB
//    ring and one DrawIndexed with the key's and mesh's objects (and, when
//    textured, the read textures' views at the key's PS slots). Split
//    cascades ([Model] ShadowRecorderSplit) share each job with up to 3
//    helper workers ([Model] ShadowRecorderHelpers; by caster count, one
//    more after a late or tight job): stage A's reads (committed by the
//    primary in vector order as they arrive) and chunks of both phases'
//    groups, each helper on its own list. Scheduling only: the same
//    classification, the same draws, executed in list order (order-free).
//  - Texture views (S4): a streamed texture's views are released by DCS's
//    mip-set swap on the render thread (getSRV 0x47c60 -> 0x49ca0 -> 0x48e60,
//    which calls Release on every view of the old set [V]), so a worker never
//    reads a view itself. The worker collects the job's (texture, aux, type)
//    keys and waits; the render thread predicts each view (gb_batch.h
//    PredictView, DCS's getSRV without a swap) and takes a reference
//    (snapshot), after the first top-level render pass that ends once the
//    keys are ready (pass_timing.h's execute hook), at the latest at the
//    cascade's pass; then the worker records with those views. A key with a
//    swap due, an unknown texture class or an unpredictable view makes its
//    casters residual.
//  - Pass (render thread): the job is waited for (bounded) and checked:
//    vector identity, page views, the CB dwords its keys' shaders read
//    (guard: the G-buffer passes run between render entry and the cascades
//    and may rewrite material bytes [R17 3]). Then DCS's loop is given a new
//    caster list for the call (S6): {begin, end} of the cascade's vector
//    descriptor (read once by 0xa5500 at 0xa5631, after its clear and binder;
//    the loop calls only item->vt[1](item, data+0x10) [V 0xa5640]) point at
//    [our exec object, residual casters...], restored in a __finally. The
//    exec object's vt[1] runs first in the loop: it checks the depth target,
//    viewports, scissors and renderer flags against the recorded ones,
//    replays each recorded texture's streaming request once (vt[23], size
//    Vec2i(-1,-1) as slot 5) and re-predicts every recorded texture's view
//    (must equal the snapshot, no swap due), then CopyResource(our b7, DCS's
//    b7) and ExecuteCommandList(list, TRUE) (the immediate state is
//    restored). If a check fails it calls vt[1] of every recorded caster
//    itself, so DCS draws them stock right there. Recorded casters never
//    reach any hook. After the pass each recorded material's mat+0x18c is set
//    to its last caster's [item+0xd4] (the stock end state).
// Order: every caster of a cascade is depth GREATER with writes and no
// blending [M S0], so each texel's result does not depend on the draw order
// [R17 4]. Skipping a caster's slot-5 work (FX variable sets, material CB
// upload, DX11Shader stream lists) is what shadow batching's members already
// do (shadow_batch.h; shadow_tex.h exactness part 3). Streaming requests:
// stock makes one per texture set per caster; the replay makes one per
// texture per cascade with the same size [I: tex_bind.h, repeats of the same
// (texture, size) within a 1 ms tick store the same flag and {level, time};
// the replay runs within the cascade's pass]. Shadow batching's groups
// (material, mesh, page, read-texture key) are recorded whole or not at all:
// a group class with any residual caster makes all of its casters residual.
//
// Verification ([Suite] ShadowRecVerify): each recorded cascade runs twice in
// the same frame, stock (DCS draws every caster, the original list) and
// recorded, each from its own clear; the depth targets are compared texel for
// texel (shadow_batch.h's compare), per cascade; any difference latches the
// recorder off.
//
// Fail-safe: an unknown class, an unprobed key or mesh, a failed check or a
// changed field makes that caster residual (DCS draws it) or the whole pass
// stock; DCS memory is read under SEH; a fault, a verify mismatch or a
// worker fault latches the recorder off for the session; off = pass-through
// (the chain stays installed once it was). Requires shadow batching's hooks
// (installed, batching itself on or off), its leaders passing the group base
// without swapping [item+0xd4] (shadowbatch::g_psoDirect), G-buffer batching
// off (its leaders still swap it), a device that is not SINGLETHREADED and
// has driver command lists and constant-buffer offsets.
// Included once from main.cpp inside its anonymous namespace, after
// pass_timing.h, shadow_batch.h, gb_batch.h, shadow_rec_count.h,
// deferred_rec.h and split_filter.h.
#pragma once

// The long-session round (2026-10-12): mesh relearn at reused addresses and
// table compaction here and in gb_rec.h, cost-weight eviction
// (part_weights.h), retired big pages across hot reloads (big_pages.h), the
// D3DKMT process handle (perf_mon.h). The offline tests key on it.
#define QV_LONG_SESSION_FIXES 1


namespace shrec {

#include "shadow_rec/keys.inc"  // Constants, the reasons a caster stays stock, the static facts of a key, the key and mesh tables
#include "shadow_rec/textures.inc"  // Compaction (both recorders); the texture classes and the texture table
#include "shadow_rec/job.inc"  // A job's environment and the job
#include "shadow_rec/build.inc"  // Stage A on workers: the reads, then the commit in vector order
#include "shadow_rec/record.inc"  // Stage B on workers: groups, recording, the job's body and its start
#include "shadow_rec/probe_check.inc"  // Probes: DCS's own draw read back and compared
#include "shadow_rec/state.inc"  // Runtime state, the pass target
#include "shadow_rec/pass.inc"  // The pass: first caster, probe call, run, verified run, taking the job, the wrapper
#include "shadow_rec/render_entry.inc"  // RenderGraph::render entry; the early start at Scene's sort
#include "shadow_rec/control.inc"  // Install, shutdown, statistics lines, the stock reasons of a view profile
}  // namespace shrec
