// Where DCS 2.9.34.31370 holds the manifest's places: an oracle that does not come from the resolver.
//
// Made by comparing 2.9.33.31054's and 2.9.34.31370's modules function by function: functions aligned by their code with
// the addresses taken out and by their order, data through the references of the aligned functions, vtables by class,
// leaves by vtable slot, imports by name. None of the manifest's signatures, masks or patterns took part, so a wrong
// mask that made a signature match somewhere else would show here. Only places that moved are listed; every other
// dependency of a listed module must be where 2.9.33 had it. The comparison placed every dependency but five leaves that
// did not move (two vtable targets in Visualizer, two in ModelDesc, one export of edCore) and edterrainGraphics41's
// forbidden zone (that module's code is byte for byte the same); none of them disagreed with the resolver.
// Included from resolve_test.h.
#pragma once

#include <cstdint>

namespace dcsplaces {

struct Place {
  const char* id;
  uint32_t rva;
};
struct Build {
  const wchar_t* module;
  uint32_t stamp;
  const Place* moved;
  int count;
};

constexpr Place kVisualizer2934[] = {
    {"vis.getInstance", 0x1f3840},
    {"vis.instanceStaticGetter", 0x1f3b70},
    {"vis.instanceStatic", 0x2f5f38},
    {"vis.xr.waitFrame", 0x1e3df0},
    {"vis.xr.beginFrame", 0x1e2a3f},
    {"vis.xr.endFrame", 0x1e306f},
    {"vis.xr.locateViews", 0x1e39b9},
    {"vis.xr.locateSpace", 0x1e3915},
    {"vis.xr.createReferenceSpace", 0x1e2cc0},
    {"vis.xr.acquireSwapchainImage", 0x1e28c0},
    {"vis.xr.waitSwapchainImage", 0x1e3e6f},
    {"vis.xr.allTrampolines", 0x1e28b2},
    {"vis.pacer.static", 0x2ef408},
    {"vis.graphSceneObject.collect", 0x1d4cd3},
};
constexpr Place kGraphicsCore2934[] = {
    {"gc.parseShadowMap", 0xa8180},
    {"gc.shadowMapModule.ctor", 0xa4880},
    {"gc.shadows.parseShadowMap", 0x6c3b0},
    {"gc.gbufferPass.execute", 0x88df0},
    {"gc.gbufferPass.thunk", 0x8b9f0},
    {"gc.collections.push", 0x56a70},
    {"gc.collections.copy", 0x40a30},
    {"gc.collections.dump", 0x50f20},
    {"gc.cascadeShadowPass.execute", 0xa5500},
    {"gc.cascadeShadowPass.casters", 0x8bbd0},
    {"gc.cascadeShadowPass.thunk", 0xa6ec0},
    {"gc.context.updateBuffers", 0x18be0},
    {"gc.collectRenderablesAggregated", 0xbcc60},
    {"gc.collectRenderablesAggregated.tryRunCall", 0xbda56},
    {"gc.simplePass.execute", 0xa95c0},
    {"gc.simplePass.thunk", 0xa9ed0},
};
constexpr Place kCockpitBase2934[] = {
    {"cockpit.ccMTHandlerImpl.vtable", 0x55fb40},
    {"cockpit.handler.replay", 0x4b5ea0},
    {"cockpit.compositeFilter.vtable", 0x55fbc8},
    {"cockpit.handler.replay.compositeVtable", 0x55fbc8},
    {"cockpit.compositeFilter.call", 0x4b3710},
    {"cockpit.handler.replayRange", 0x4b5f70},
    {"cockpit.handler.recordLoop", 0x4b5500},
    {"cockpit.import.render", 0x538530},
    {"cockpit.recordLoop.renderCall", 0x538530},
    {"cockpit.import.roCtor", 0x538580},
    {"cockpit.recordLoop.roCtorCall", 0x538580},
    {"cockpit.import.getCtx", 0x538558},
    {"cockpit.recordLoop.getCtxCall", 0x538558},
    {"cockpit.import.roDtor", 0x538518},
    {"cockpit.recordLoop.roDtorCall", 0x538518},
    {"cockpit.recorder", 0x4b64f0},
};
constexpr Build kBuilds[] = {
    {L"Visualizer.dll", 0x6b214e63u, kVisualizer2934, 14},
    {L"GraphicsCore.dll", 0x6b214c25u, kGraphicsCore2934, 16},
    {L"dx11backend.dll", 0x6b1c53d0u, nullptr, 0},
    {L"edterrainGraphics41.dll", 0x6b214cc8u, nullptr, 0},
    {L"NGModel.dll", 0x6b214ea8u, nullptr, 0},
    {L"metaShader.dll", 0x6b1c53d1u, nullptr, 0},
    {L"Scene.dll", 0x6b1c5493u, nullptr, 0},
    {L"edCore.dll", 0x6b1c53c6u, nullptr, 0},
    {L"animator.dll", 0x6b214cc4u, nullptr, 0},
    {L"CockpitBase.dll", 0x6b214e7au, kCockpitBase2934, 16},
    {L"GraphicsVista.dll", 0x6b214c37u, nullptr, 0},
    {L"ModelDesc.dll", 0x6b1c5af0u, nullptr, 0},
};

}  // namespace dcsplaces
