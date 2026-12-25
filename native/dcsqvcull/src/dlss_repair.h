// [DLSS] EdgeRepair (fg-ghosting 2026-11-30, default 0): the world just uncovered by the cockpit, repaired after DCS's
// DLSS from the current frame.
//
// Why. When the head turns, a canopy strut moves against the terrain behind it (parallax about the neck: 1-2 render
// pixels a frame more than the world). DCS's motion vectors are right there (checked 2026-11-30: the cockpit edge's
// MV matches the stencil edge's real shift within the jitter), but the world the strut uncovers has no history: DLSS
// fills it from the strut's history and, at dusk or at night where strut and terrain look alike, its colour check
// keeps that for several frames: a trail of 3-5 copies of the edge. DLSS's own "trust the current frame" mask
// (DLSS.Input.Bias.Current.Color.Mask) is ignored by this DLSS (measured with presets E, M and F).
//
// What. Per HMD view, at render resolution, an age per pixel: 0 where the world was under the cockpit in the previous
// frame (the previous cockpit mask at the pixel's previous position, by DCS's MV), else the age at the previous
// position + 1 (carried with the world's motion). After DLSS, every output pixel whose age is below EdgeRepairFrames
// takes, weighted by 1 - age / frames, the current frame's colour: a Catmull-Rom sample of DLSS's own input at the
// unjittered position, from world texels only (the nearer object's texels get no weight, so the strut's colour cannot leak
// in). Elsewhere the output is not touched. Still head: nothing is uncovered, nothing changes.
//
// Inputs: DLSS's Depth input of the evaluation (an occluder is any texel nearer by EdgeRepairDepthRatio: a canopy
// strut, the aircraft in the external view; every view, no frame generation needed), the NGX parameters (Color,
// MotionVectors, Output, Depth, subrects, jitter) and the sizes of the feature (remembered at its creation). Render
// thread only (inside DCS's EvaluateFeature call). Any failure: that evaluation is left as DLSS made it; a creation
// failure turns the repair off for the session (logged once).
// Before() runs ahead of NGX (the injection: DLSS gets a copy of DCS's motion vectors, RestoreParams() puts DCS's back);
// After() repairs DLSS's output once NGX returned. The two run apart: the repair with EdgeRepair, the
// injection with any of EdgeRepairLightMotion (lights and flames; 0 / 1, default 0), EdgeRepairParticles and
// EdgeRepairGlass; a fault of one leaves the other running.
// Modes: EdgeRepair=1 replaces DLSS's output with the Catmull-Rom sample (flown 2026-11-30: removes the trail in the
// cockpit at dusk and behind the aircraft in a night F2 orbit; slight render-resolution steps on some edges); 3 clips
// it into the colour box (mean +- sigma) of the current frame's world texels around the pixel (TAA's variance clipping:
// keeps DLSS's antialiasing, but misses a trail whose colour lies inside a dark background's box); 2 paints the repaired
// pixels magenta (diagnosis). The app writes 1; 2 and 3 are set by hand in a developer ini.
#pragma once

namespace drep {

// DLSS's creation flag NVSDK_NGX_DLSS_Feature_Flags_DepthInverted (DCS sets it: reversed Z). Not a shader flag: the
// shaders get the opposite, flag::kDepthNotInverted (DepthNotInverted below).
constexpr uint32_t kNgxCreateDepthInverted = 8u;
struct Sizes {
  const void* h = nullptr;
  uint32_t inW = 0, inH = 0, outW = 0, outH = 0;
  uint32_t createFlags = 0;  // DLSS's creation flags (NVSDK_NGX_DLSS_Feature_Flags_*: kNgxCreateDepthInverted)
  int cls = 0;               // the view's class at its creation (dlssv::Class: 0 unknown, 1 periphery, 2 focus)
};
// Whether the view's depth must be turned into reversed Z (created without kNgxCreateDepthInverted). Unknown sizes: no.
inline bool DepthNotInverted(const Sizes* sz) { return sz && !(sz->createFlags & kNgxCreateDepthInverted); }
inline Sizes g_sizes[32];
inline std::atomic<int> g_sizeNext{0};
inline void RememberSizes(const void* h, uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH, uint32_t createFlags,
                          int cls = 0) {
  if (!h || !outW || !outH) return;
  for (Sizes& s : g_sizes)
    if (s.h == h) {
      s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.createFlags = createFlags, s.cls = cls;
      return;
    }
  Sizes& s = g_sizes[g_sizeNext.fetch_add(1) & 31];
  s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.createFlags = createFlags, s.cls = cls;
  s.h = h;
}
inline const Sizes* FindSizes(const void* h) {
  for (const Sizes& s : g_sizes)
    if (s.h == h) return &s;
  return nullptr;
}

#include "dlss_repair/shaders.inc"  // The flags and constants shared with the shaders; the age, tone, blend, meter and injection shaders
#include "dlss_repair/view_state.inc"  // Per DLSS view: the gate, its state, the developer tuning file, flags, timing
#include "dlss_repair/objects.inc"  // Compilation and the D3D objects: per view, idle release, tile lists, tone
#include "dlss_repair/evaluate.inc"  // Around DCS's DLSS call: Cheeky's status, the inputs, what is due, the dispatches (Before, After)
}  // namespace drep
