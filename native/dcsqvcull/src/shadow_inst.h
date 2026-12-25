// Exact shadow-caster instancing (R12), stage 1: the compile pipeline and the
// variant map. No draw changes yet. [Model] ShadowInstancing,
// [Suite] ShadowInstCompile.
//
// Tags: [V] verified in the binary (dx11backend.dll / NGModel.dll of DCS
// 2.9.30) or the shader sources, [I] inferred, [M] measured.
//
// What a shader is [V dx11backend]:
//   DX11Shader (vtable 0xb43b8) is built by 0x2f4b0 -> ctor 0x1c750 (bytes at
//   0x1c883..0x1c8d8 hash-checked):
//     +0x50 effect (CEffect, vtable 0xbe700, set by 0x1ee40),
//     +0x58 std::string = the normalized source path (also the effect's
//           srcName), e.g. "model/def_material.fx",
//     +0x78 std::string = the shader key, 0xa1a60 (hash-checked):
//           path [":" {name ["=" value] ";"}...],
//     +0x98 std::vector of 0xa0-byte defines: name = char[] at +8, value =
//           char[] at +0x58 (the D3D_SHADER_MACRO built by 0xa19d0,
//           hash-checked); "=value" is in the key when qword +0x50 != 0.
//   The shader manager (0x2be50) merges its own global defines into the same
//   vector before building the key and compiling (the fxo keys show
//   DIRECTX11=true, USE_DCS_DEFERRED=1), so +0x98 is exactly the macro list
//   DCS compiled with. The key reconstructed from +0x58/+0x98 is compared to
//   +0x78 for every shader: a mismatch rejects the key.
// How DCS compiles [V 0x2e720]: D3DCompile2(src, len, name, macros, include,
//   NULL, "fx_5_0", 0x8000 (O3), 0, 0, NULL, 0). Its include handler
//   (IncludesProvider, vtable 0xb5288, Open 0xe3e0) looks up
//   "/shaders/" + folder(main path) + name first, then "/shaders/" + name.
//   Folders ending in "inter/" get a special rule (0x2e8f1), not reproduced:
//   such keys are rejected. We serve the same lookup order from
//   Bazar\shaders (shader mods in the VFS are not seen).
// The device [V]: CEffect vt[4] (0x66a40, hash-checked) is FX11's
//   GetDevice: *out = [effect+0x150], AddRef -- the device the effect created
//   every shader with. Cross-checked once with ID3D11DeviceChild::GetDevice
//   of DCS's own VS of a shadow pass (FX shader variable vt[32]
//   GetVertexShader, 0x5e790: [block+0x18], AddRef). If the device was
//   created SINGLETHREADED our VS objects are created on the render thread
//   (in the caster observer), otherwise on the compile worker.
// Shaders seen: inst_count.h's ShadowMapRenderable slot-1 hook calls our
//   observer for every caster (render thread). ModelMaterialMT materials
//   (vtable 0x592f0) with a DX11Shader at mat+0x30 are snapshotted once per
//   shader (path, key, defines, technique handles mat+0x210/0x218 and names,
//   live pass counts and VS pointers) and queued; the compile workers do the
//   rest. DCS memory is only read on the render thread.
//
// Per key, variants: (a) the unmodified sources, (b) the same with
// QV_SHADOW_INSTANCED defined and two included files edited in memory
// (R12 sec. 1.3):
//   model/common/uniforms.hlsl: posStructOffset in def_uniforms becomes
//     qvPsoBase (same type and offset), plus `static uint posStructOffset;`.
//   model/functions/lk_shadow.hlsl: StructuredBuffer<uint> qvInstOffsets :
//     register(t127); lk_shadow_vs gets `uint qvIID : SV_InstanceID` and
//     starts with posStructOffset = qvInstOffsets[qvPsoBase + qvIID].
// Static checks per technique pass (both shadow techniques), with D3DReflect:
//   output signature byte-identical; input signature = (a)'s + one
//   SV_InstanceID; every constant buffer identical (name, size, variables,
//   offsets, types, flags) except posStructOffset -> qvPsoBase at the same
//   offset; bindings = (a)'s + qvInstOffsets at t127.
//
// G-buffer instancing, stage 1 (R13 sec. 3, 5): the same pipeline for the
// main-pass techniques. ModelMaterialMT::draw (vt[4] 0x16140) -> 0x15e20
// selects, for model passes 1 and 2, normal_cf[_db] (handle mat+0x1d8) or,
// in the cockpit, normal_cockpit_cf[_db] (mat+0x1e0); opaque pass 1 = P0
// (deferred_ps_c, the G-buffer), else forward P1..P4 / cockpit P1..P8. Pass 8
// is flat_shadow / flat_shadow_transparent (flat_shadow_vs, alpha blended;
// not compiled here). Every normal* pass sets model_vs_c = model_vs of
// model/functions/vertex_shader.hlsl (forest.hlsl's model_vs is included by
// no effect). Variant (b) for these keys: QV_MODEL_INSTANCED, uniforms.hlsl
// edited as above (shared guard) and model_vs given the same three lines as
// lk_shadow_vs. Per pass: checks 1-3 above, check 4 (a disassembly dataflow
// compare, CompareDisasm) and the reflection gate on (a) (GatePass: which
// def_uniforms members each stage reads; prevFrameTransform at CB
// +0x20..+0x5f must be unused for the batching key to leave it out, and
// posStructOffset must be read by the VS only). Map entries carry the gate:
// FindVsEx, PrevTransformUnused, CbUsedDwords. Keys come from
// SceneRenderable vt[1] (gb_count.h's hook, observer GbObserver), collected
// by [Suite] GBufferInstCompile only. Each G-buffer pass also keeps the
// resources its stages bind in (a) (PassGate::reads, GbPassReadTextures),
// for the R14 lead 3 counter [Suite] GBufferTexCount (measurement only).
// Compile results persist on disk (see "Disk cache" below): later starts load
// them without D3DCompile, and entries a DCS or module update made stale are
// recompiled from the main menu on ("Prewarm").
// Included once from main.cpp inside its anonymous namespace, after
// inst_count.h, gb_count.h and shadow_tex.h.
#pragma once

#include "fnv.h"

namespace shadowinst {

#include "shadow_inst/fx_parser.inc"  // FX11 fx_5_0 binaries read (pure); the resources a shadow technique reads
#include "shadow_inst/sources.inc"  // DCS's shader sources: in-memory edits, the include handler
#include "shadow_inst/compile.inc"  // The compiler and the static checks of a variant against DCS's
#include "shadow_inst/dataflow_check.inc"  // Check 4: the disassembly difference followed as a dataflow; the material constants a stage reads
#include "shadow_inst/runtime.inc"  // Observed shaders, snapshots, the published variants, a shadow key compiled
#include "shadow_inst/gbuffer_keys.inc"  // G-buffer keys (normal*, normal_cockpit*): compiled and logged
#include "shadow_inst/disk_cache.inc"  // The disk cache of compiled keys ([Model] ShaderCacheDir)
#include "shadow_inst/prewarm.inc"  // Prewarm from the cache, the compile workers, the observer of DCS's draws
#include "shadow_inst/gbuffer_observer.inc"  // The G-buffer observer; the texture counter ([Suite] GBufferTexCount)
#include "shadow_inst/control.inc"  // Install, the suite's phases, statistics, shutdown
}  // namespace shadowinst
