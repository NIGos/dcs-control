// Update-robust S6: scene_layout.h's structure offsets learnt from the installed Scene.dll's code.
//
// The resolver lever SceneLayout (tools/gen_resolve_manifest.py, build_s6) finds the Scene functions that read or
// write render::CollectionInfo and render::ClippingVolume (exported SceneBase members, the functions they call, the
// volume constructor by its signature), each by its .pdata extent and masked hash, and learns every offset from the
// instructions that use it (all uses of one field must agree). Check() compares each learnt value with the one
// scene_layout.h is compiled for: all equal -> layout::g_verified = 1 and the collect hook may classify views and
// patch volumes; any dependency missing or any value different -> -1, with the field named in the log line. No value
// is ever taken from a guess: a moved function is found again (same answer), a shifted field turns the lever off.
//
// kCiViewProj (+0x198) has no reader in Scene.dll that names it: only its container is learnt (the context block the
// CollectionInfo copy moves: +contextAt, contextBytes long), and the check requires the 64-byte matrix inside it.
#pragma once
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include "resolve/payload.h"
#include "scene_layout.h"

namespace layout {

struct SceneLearnt {
  int64_t stride, shading, clipVolume, tag, aux, auxFunction, fnImpl, contextAt, contextBytes, distanceMax,
      outVectorStride, planeStride, planeMax, planeExtraAt, planeCount, planeExtraCount, planeBlockSize, builderBase,
      builderD, builderMaskP, builderMaskN, exclPtr, exclSize, exclCap, exclInline, exclInlineCap;
};

// The learnt values through `e` (Scene.dll resolved): nullptr and *out, or why not (the resolver's line, or the
// first field that differs from scene_layout.h).
inline const char* VerifySceneIn(resolve::Engine& e, SceneLearnt* out, std::string* line) {
  namespace rg = resolve::gen;
  const resolve::Engine::Decision d = e.Lever(rg::kLeverSceneLayout);
  if (!d.ready) {
    *line = d.line;
    return line->c_str();
  }
  SceneLearnt l{};
  struct F {
    uint16_t dep;
    int64_t* to;
  };
  const F fs[] = {
      {rg::SC_ciStride, &l.stride},           {rg::SC_ciShadingModel, &l.shading},
      {rg::SC_ciClipVolume, &l.clipVolume},   {rg::SC_ciViewportTag, &l.tag},
      {rg::SC_ciAuxCallback, &l.aux},         {rg::SC_ciAuxFunction, &l.auxFunction},
      {rg::SC_fnImpl, &l.fnImpl},             {rg::SC_ciContextAt, &l.contextAt},
      {rg::SC_ciContextBytes, &l.contextBytes}, {rg::SC_volDistanceMax, &l.distanceMax},
      {rg::SC_outVectorStride, &l.outVectorStride}, {rg::SC_planeStride, &l.planeStride},
      {rg::SC_planeMax, &l.planeMax},         {rg::SC_planeExtraAt, &l.planeExtraAt},
      {rg::SC_planeCount, &l.planeCount},     {rg::SC_planeExtraCount, &l.planeExtraCount},
      {rg::SC_planeBlockSize, &l.planeBlockSize}, {rg::SC_builderBase, &l.builderBase},
      {rg::SC_builderD, &l.builderD},         {rg::SC_builderMaskP, &l.builderMaskP},
      {rg::SC_builderMaskN, &l.builderMaskN}, {rg::SC_exclPtr, &l.exclPtr},
      {rg::SC_exclSize, &l.exclSize},         {rg::SC_exclCap, &l.exclCap},
      {rg::SC_exclInline, &l.exclInline},     {rg::SC_exclInlineCap, &l.exclInlineCap},
  };
  for (const F& f : fs) {
    const resolve::Outcome& o = e.Dep(f.dep);
    if (o.state != resolve::State::Verified) {  // (the lever said ready: not reached)
      *line = std::string("scene layout: ") + rg::kDeps[f.dep].id + " not verified";
      return line->c_str();
    }
    *f.to = o.value;
  }
  // Each compiled value against what Scene's code gives (derived ones from their parts).
  struct C {
    const char* name;
    int64_t learnt;
    int64_t compiled;
  };
  const C cs[] = {
      {"CollectionInfo stride", l.stride, static_cast<int64_t>(kCollectionInfoStride)},
      {"CollectionInfo shading model", l.shading, static_cast<int64_t>(kCiShadingModel)},
      {"CollectionInfo clip volume", l.clipVolume, static_cast<int64_t>(kCiClipVolume)},
      {"CollectionInfo viewport tag", l.tag, static_cast<int64_t>(kCiViewportTag)},
      {"CollectionInfo aux callback", l.aux, static_cast<int64_t>(kCiAuxCallback)},
      {"CollectionInfo aux callback (std::function + _Impl)", l.auxFunction + l.fnImpl,
       static_cast<int64_t>(kCiAuxCallback)},
      {"output vector stride", l.outVectorStride, static_cast<int64_t>(kVectorStride)},
      {"plane stride", l.planeStride, static_cast<int64_t>(kPlaneStride)},
      {"plane d", l.builderD - l.builderBase, static_cast<int64_t>(kPlaneD)},
      {"plane mask p", l.builderMaskP - l.builderBase, static_cast<int64_t>(kPlaneMaskP)},
      {"plane mask n", l.builderMaskN - l.builderBase, static_cast<int64_t>(kPlaneMaskN)},
      {"planes max", l.planeMax, kMaxPlanes},
      {"planes extra array", l.planeExtraAt, kMaxPlanes * static_cast<int64_t>(kPlaneStride)},
      {"planes count", l.planeCount, static_cast<int64_t>(kPlaneCount)},
      {"planes extra count", l.planeExtraCount, static_cast<int64_t>(kPlaneExtraCount)},
      {"plane block size", l.planeBlockSize, static_cast<int64_t>(kPlaneBlockSize)},
      {"ClippingVolume distance max", l.distanceMax, static_cast<int64_t>(kVolDistanceMax)},
      {"ClippingVolume exclusion data", l.exclPtr, static_cast<int64_t>(kVolExclPtr)},
      {"ClippingVolume exclusion size", l.exclSize, static_cast<int64_t>(kVolExclSize)},
      {"ClippingVolume exclusion capacity", l.exclCap, static_cast<int64_t>(kVolExclCap)},
      {"ClippingVolume exclusion inline storage", l.exclInline, static_cast<int64_t>(kVolExclInline)},
      {"ClippingVolume exclusion inline capacity", l.exclInlineCap, kVolExclInlineCap},
      {"ClippingVolume size", l.exclInline + l.exclInlineCap * l.planeBlockSize, static_cast<int64_t>(kVolSize)},
  };
  for (const C& c : cs) {
    if (c.learnt != c.compiled) {
      char b[256];
      snprintf(b, sizeof(b), "scene layout: %s is 0x%llx in this Scene.dll's code, 0x%llx compiled", c.name,
               static_cast<unsigned long long>(c.learnt), static_cast<unsigned long long>(c.compiled));
      *line = b;
      return line->c_str();
    }
  }
  // Structural: the tag and the aux callback inside the stride; the view-projection matrix inside the context block.
  if (l.tag + 4 > l.stride || l.aux + 8 > l.stride || l.contextAt + l.contextBytes > l.stride ||
      static_cast<int64_t>(kCiViewProj) < l.contextAt ||
      static_cast<int64_t>(kCiViewProj) + 64 > l.contextAt + l.contextBytes) {
    *line = "scene layout: the CollectionInfo parts learnt from Scene's code do not fit its stride";
    return line->c_str();
  }
  if (out) *out = l;
  return nullptr;
}

// The same through the payload's resolver for the Scene image at `scene`.
inline const char* VerifyScene(const uint8_t* scene, SceneLearnt* out = nullptr) {
  static thread_local std::string line;
  if (!scene) return "scene layout: Scene.dll not loaded";
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  resolve::Engine& e = resolve::payload::Get();
  e.ResolveModule(resolve::gen::kScene, scene);
  return VerifySceneIn(e, out, &line);
}

}  // namespace layout
