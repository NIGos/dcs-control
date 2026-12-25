// G-buffer recorder, R18 stages S1-S3: the G-buffer passes' ModelMaterialMT
// draws recorded on worker threads into D3D11 command lists in DCS's exact
// order and executed with ExecuteCommandList(TRUE) inside DCS's own G-buffer
// pass, DCS drawing every other item between the lists. [Model]
// GBufferRecorder (default 0), GBufferRecorderScope, GBufferRecorderWaitUs,
// GBufferRecorderIsland, GBufferRecorderMaxSegments, GBufferRecorderHelpers, [Suite]
// GBufferRecVerify (+Sec, +Stride), [Suite]
// BenchGBufferRecorder (bench mode 29).
//
// Tags: [V] verified in the binary (DCS 2.9.30: NGModel, dx11backend,
// GraphicsCore) or the shader sources, [I] inferred, [M] measured. Design and
// section numbers: docs/research/R18_gbuffer_recorder.md; the template is
// shadow_rec.h (R17 A1).
//
// What DCS does per G-buffer model draw [V NGModel, re-read 2026-10-10]:
//  SceneRenderable vt[1] 0x44350: pass [r+0x60] in {1,2} -> lock add
//  [globals+0x1e8], [r+0x78]; mat->vt[4] 0x16140(mat, item, &{1,1,1e5},
//  pass, mesh [item+0xc0], mesh2, &ctx r+0x64, &size r+0x6c):
//   mat+0x18c = [item+0xd4]; DX11Shader vt[27](h [mat+0x68], page buffer):
//   sbPositions; 0xeb60: per {dst, prop} at [mat+8, mat+0x10)
//   prop->vt[9](prop, &copy of item[0..16], dst) [V 0xeb80-0xeb97]; 0xcf80:
//   slot 26 per texture handle (streaming request vt[23](size), compat,
//   getSRV, SetResource); then 0x15e20: mat+0xb0..0xef = item+0x60..0x9c,
//   mat+0x110 = arg 3 (1.0), mat+0x114/0x118 = viewport / frame-buffer size
//   ratios (renderer vt[40], vt[54]) [V 0x15e2b-0x1600d]; pass 1 with
//   props+0x33 == 0 and ctx byte 0 == 0: technique [mat+0x1d8], pass index 0
//   [V 0x16019-0x16081]; the submit 0x131e0: [mat+0x1c0]->vt[2](mat+0x90,
//   0x130), shader vt[13](h [mat+0x70], buffer), indices, vertex stream,
//   technique, DX11Renderer::draw (FX Apply, input layout, DrawIndexed(3 *
//   [mesh+0x210])) [V 0x131fa-0x132e8]. The draw itself is the shadow
//   recorder's (same submit, same mesh fields): its mesh table and probe
//   checks are reused.
//
// This file:
//  - Scope ([Model] GBufferRecorderScope): bits 0-15 = G-buffer executions by
//    their ordinal since RenderGraph::render entry (the "#k" of the GPU pass
//    profile); up to 4 of them, one job each on a primary worker plus up to
//    2 helpers ([Model] GBufferRecorderHelpers). Bit 16 = also
//    BM_ALPHA_TEST (A2C) draws besides BM_NONE. Default 0x10004: execution #2
//    (the heaviest in the S0 GPU profile, 2.7 ms, and later in the frame than
//    #0, so its job has more lead), BM_NONE and A2C.
//  - Execution identity (R24 2): SceneRenderer adds per main viewport up to
//    three G-buffer passes, each with its own collection: SM_GBUFFER_PBR_COCKPIT
//    (4, F1 only, first), SM_GBUFFER_PBR (0) and SM_GBUFFER_PBR_DECAL (3); the
//    MFD sensor views (TV/FLIR/NVD, alternate frames) run the same view setup
//    before the main viewports [V SceneRenderer 0x39020, 0x22c8f, 0x23bdf]. So
//    plain ordinals shift in F1 and on MFD frames. A slot is bound to a
//    collection identity instead: (shading model, viewport tag, rank among
//    the frame's collections with both equal), read from the render graph's
//    collection descriptors [V GraphicsCore 0x56a60, 0x40a20, 0x50fa4]. The
//    scope bits keep their meaning: bit o = the o-th non-cockpit execution of
//    a base frame (one with no more executions than the frame before, seen
//    twice with the same sequence), which is the plain ordinal in F2. [Model]
//    GBufferRecorderByOrdinal=1: the plain ordinal (before R24).
//  - Cockpit ([Model] GBufferRecorderCockpit, default 1 since 2026-12-03; R24 4): for each
//    scoped SM_GBUFFER_PBR execution, its view's cockpit execution in slot
//    s + 4, and cockpit items (renderable byte 0x64) recorded with the
//    normal_cockpit* technique [mat+0x1e0], P0 (stencil ref 40 from DCS's own
//    state, as every key) [V NGModel 0x16015-0x160b2: the per-draw writes are
//    the same, 0x190 is not written on the opaque pass-1 route]. A material
//    drawn both in and out of the cockpit in one vector stays DCS's. A
//    render-target texture of a segment must not be a target of the pass
//    (else the segment is stock); whether it was drawn to since its last mip
//    generation is counted at the exec entries (the writer-before-reader
//    order, R24 3.4). Under plain ordinals (identity dropped: DCS 2.9.32 tags
//    every world execution 0 and every cockpit execution 600) the cockpit
//    execution is paired by its ClippingVolume with the scoped slot that drew
//    its view's SM_GBUFFER_PBR execution (CockpitSlotByVolume, 2026-12-03).
//  - Recordable (S3): NGModel SceneRenderable items with ModelMaterialMT,
//    model pass 1, opaque (props+0x33 == 0), not cockpit (ctx byte 0), blend
//    mode in scope, key and mesh probed, sbPositions page view present, every
//    texture set in the texture table (usable, no swap due), every texture the
//    pass reads mapped to a PS slot by the key's probe. Everything else is
//    residual: DCS draws it in place, between our lists.
//  - Keys (DX11Shader, technique [mat+0x1d8], renderer+0xd4 flags): the VS
//    slots from the reflection of shadow_inst's (b) G-buffer VS (only
//    def_uniforms, sbPositions, cPerFrame b6 / cPerView b7 / cAmbientMap b8
//    and samplers allowed); the rest from DCS's own draw read back right after
//    its D3D draw (probe): VS, PS, states, samplers, PS slots holding the
//    material CB, the page view and each read texture (found by the view the
//    texture's FX variable holds after the draw). The pass's read names
//    (shadow_inst's (a) RDEF) must all be def_uniforms, the three context
//    buffers, sbPositions, samplers or the shader's texture records (the
//    reads table, per (shader, technique)).
//  - Texture table (R18 3.3): per (texture, aux, type) DCS's getSRV inputs
//    and one reference per view, built on the render thread (getDesc and
//    compat are DCS calls); workers pick a view with getSRV's own math from
//    the entry (no DCS call). Missing or unusable entries make the draw
//    residual and are (re)built after the pass. Changed only under an
//    exclusive SRW lock taken with TryAcquire on the render thread; a job
//    holds it shared from its first read until its lists are recorded.
//  - Jobs (workers): the vector is snapshotted; pass 1 decides per item and
//    marks per DX11Shader whether any of its items here inherits an FX
//    variable (a texture record the pass reads that the item does not set, or
//    no page buffer) or is not analysed: such a shader is drawn by DCS
//    entirely (R18 3.1, gb_batch's rule). Pass 2 checks keys, meshes, pages,
//    textures. Runs of recordable items shorter than the island ([Model]
//    GBufferRecorderIsland, default 30) stay residual; at most [Model]
//    GBufferRecorderMaxSegments (default 12) segments, the longest. Stage A
//    is split: the per-item reads of DCS memory in chunks on the primary and
//    the helpers, then a serial commit in vector order. The recorded draws are
//    cut by draw count into one run per recording worker; each run is one
//    command list per segment it covers, so a segment executes its lists one
//    after the other, in order. Each list: the frame buffer's
//    RTVs, DSV, viewports and scissors, our copies of b6-b8, then per draw
//    the key's objects, the mesh's input layout and buffers, the page view,
//    the read textures' views and the CB window, in vector order. CB window =
//    the material's def_uniforms bytes (snapshot), +0xfc = [item+0xd4], the
//    animated properties written by DCS's own vt[9] into the window, +0x20 =
//    item+0x60..0x9c, +0x80 = the 12 bytes DCS wrote at mat+0x110 in this
//    execution (learned from a stock draw, inputs checked at the pass).
//  - Pass (render thread): DCS's loop is handed [front entry, residual items
//    and one exec entry per segment, in order] ({begin, end} swapped for the
//    call, as shadow_rec.h S6). The front entry runs after the frame buffer,
//    clears and binder: it checks RTVs, DSV, viewports, scissors, renderer
//    flags, the context buffers and the ratio inputs against the job. An exec
//    entry replays its segment's streaming requests (vt[23] once per
//    (texture, size)), checks its textures (table entries against the live
//    textures), the guarded material dwords (what the key's stages read, minus
//    the per-draw overrides) and the page views, copies DCS's bound b6-b8 into
//    ours and executes the list; on any failure DCS draws that segment's
//    items itself right there (vt[1], in order). After the pass, for executed
//    segments: the triangle counter sum, each material whose last item was
//    recorded gets the bytes DCS's last draw leaves (0x18c, animated, 0xb0,
//    0x110), and each FX variable whose last writer was recorded is set to
//    that writer's value (texture view or page view).
// Verification ([Suite] GBufferRecVerify): the scoped execution runs twice in
// the same frame from the same target contents (gb_batch.h's verifier:
// targets captured at the front entry, restored between the runs, all 6 RTs
// and the DSV compared bit for bit); the first 3 compares stock vs stock
// (reproducibility), then stock vs recorded. R129: every stock vs recorded
// compare also runs a same-frame stock control (a second stock run from the
// same init, between the stock and the recorded run); texels where the two
// stock runs differ are DCS's own variation (R127 germany: execution #0's
// motion vectors) and do not count. A difference elsewhere is unexplained;
// unexplained differences in 3 consecutive compares of one execution latch
// the recorder off (GBufferRecVerifyNoLatch=1: never). R133: a second stock
// control C2 runs after the recorded run (A, C1, B, C2, the mask built after
// all four, no readback between the runs); a texel counts as unexplained only
// when B matches none of A, C1, C2 (R131's burst onset: B equal to the later
// C2, a DCS input that changed between C1 and B, not a recorder difference).
// [Suite] GBufferRecVerifyDump=N writes the runs of N failing compares (R133).
// While verifying, the immediate state is read before and after
// each ExecuteCommandList and must be equal (R18 T9). [Suite]
// GBufferRecVerifyStride=N forces every N-th recordable draw residual and the
// island to N-1 (R18 T10).
//
// Fail-safe: a failed check makes the segment (or the execution) stock;
// DCS memory is read under SEH; a fault, a verify mismatch or a worker fault
// latches the recorder off for the session; off = pass-through. Requires
// G-buffer batching off, a device that is not SINGLETHREADED, driver command
// lists and constant-buffer offsets.
// Included once from main.cpp inside its anonymous namespace, after
// pass_timing.h, gb_count.h, shadow_inst.h, shadow_batch.h, gb_batch.h,
// split_filter.h, shadow_rec.h and gb_rec_count.h.
#pragma once

namespace gbrec {

// cockpit_ipd.h's ownship ([Perception] CockpitTrueIpdOwnship): an HMD view's world execution whose item vector
// it handed DCS's loop with its own switch entries. The recorder steps aside for exactly that execution (DCS draws
// it stock, over that vector; the slot stays bound and alive), and starts no job while the hint is set (an
// execution stepped aside within the last frames), so no worker records a pass it will not execute.
thread_local bool t_ownAside = false;
std::atomic<bool> g_ownAsideHint{false};
std::atomic<uint64_t> g_ownAsidePasses{0}, g_ownAsideJobsSkipped{0};
// Stage 2 (CockpitTrueIpdOwnship=2): the recorder keeps the execution. Jobs started while g_ownKey names the locked
// instance record its items in segments of their own (a run of ownship items never shares a segment with other
// items: PlanSegments splits at the change) and bracket each run of them in the handed list, segment exec entries
// and residual items alike, with cockpit_ipd.h's switch entries (g_ownInE / g_ownOutE: the true eye's cPerView in,
// DCS's back). An ownship segment reads the switched cPerView: ExecSegment copies the b6-b8 DCS has bound at its
// exec entry, i.e. after the switch-in. 0.5.9 left them residual (kROwnship): an execution that showed little but
// the ownship (F-14 rear view: ~85 of ~88 items) then had nothing recordable left and went stock as a whole, and the
// ownship's ~40-70 items per execution were drawn by DCS every frame, scale 1 included (live 2026-10-14). With
// g_ownRecSegs off (tests) they stay residual as in 0.5.9. t_own2: cockpit_ipd.h's GbBegin asks for the ownship at
// the true eye in this execution. The recorder uses its job only when the job was built for the same instance;
// otherwise (no job, another key, a stock path, verify's stock run) it hands the vector to g_ownSwapFn (stage 1:
// DCS's loop over the vector with the switch entries) and draws stock. All or nothing per execution, never a mix.
std::atomic<const void*> g_ownKey{nullptr};
std::atomic<bool> g_ownRecSegs{true};
void* g_ownInE = nullptr;
void* g_ownOutE = nullptr;
bool (*g_ownSwapFn)(void** vec) = nullptr;
thread_local bool t_own2 = false;
uint64_t g_ownSwIn = 0, g_ownSwBoundDiff = 0;  // cockpit_ipd.h's switch-ins; of a struct not bound at VS b7
void (*g_ownAwayFn)(bool on) = nullptr;  // cockpit_ipd.h: the ownship's camera moved far aside (verify's mask run)
// Verify's ownship mask (stage 2): runs, failures, compares classified, differing texels inside / outside it.
std::atomic<uint64_t> g_ownMaskRuns{0}, g_ownMaskFailed{0}, g_ownMaskCompares{0}, g_ownMaskIn{0}, g_ownMaskOut{0};  // cockpit_ipd.h's switch-ins done / without a source (verify diagnostics)
std::atomic<uint64_t> g_own2Live{0}, g_own2Fallback{0}, g_own2Items{0}, g_own2Runs{0}, g_own2NoKey{0};
std::atomic<uint64_t> g_own2RecItems{0};  // ownship items drawn from command lists in the executions kept
// Why an execution fell back to stage 1 (the sum is g_own2Fallback):
//  kOwnFbScope: not one of the recorder's executions (decal / A2C ordinals out of its scope, the recorder off or
//               on another thread, a contained fault): stage 1 by design, nothing recorded was lost;
//  kOwnFbStock: one of its executions, but drawn stock anyway (no job yet, late, failed, nothing recordable, item
//               vector changed, verify's stock run): stage 1 costs nothing extra there;
//  kOwnFbKey:   its job was ready but built for another instance (or none): the only case that drops a usable job.
enum : int { kOwnFbScope = 0, kOwnFbStock = 1, kOwnFbKey = 2 };
std::atomic<uint64_t> g_own2FbWhy[3] = {};
// Stage 2's fallback for this execution (render thread, before DCS's loop runs over vec): stage 1's vector.
void Own2Fallback(void** vec, int why = kOwnFbScope) {
  if (!t_own2) return;
  t_own2 = false;
  g_own2Fallback++;
  g_own2FbWhy[why >= 0 && why < 3 ? why : 0]++;
  if (vec && g_ownSwapFn) g_ownSwapFn(vec);
}

using shrec::Mix;
using shrec::SafeRel;

#include "gb_rec/scope.inc"  // Constants, the reasons a draw stays stock, which execution is which view
#include "gb_rec/tables.inc"  // Pure helpers; the reads table and the key tables with their compaction
#include "gb_rec/job.inc"  // A job's environment, the job and its build on a worker
#include "gb_rec/record.inc"  // Recording on a worker
#include "gb_rec/checks.inc"  // Render thread: the job's checks, streaming replay, restores; the texture table's upkeep
#include "gb_rec/probe_check.inc"  // Probes: DCS's own draw read back and compared; probe lean
#include "gb_rec/state.inc"  // Runtime state, fault containment, the pass state at the front entry
#include "gb_rec/segments.inc"  // The front entry, segments recorded again when their textures changed, their execution
#include "gb_rec/probe_call.inc"  // The probe call and the state dump ([Suite] GBufferRecStateDump)
#include "gb_rec/pass.inc"  // The pass: run, verified run, taking the job, the wrapper of DCS's execution
#include "gb_rec/render_entry.inc"  // RenderGraph::render entry: arming, stale jobs
#include "gb_rec/control.inc"  // Install, shutdown, statistics lines, the stock reasons of a view profile
}  // namespace gbrec
