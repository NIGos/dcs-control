// R42 colour modes, the D3D11 part ([Color] Mode, default 0 = nothing armed, nothing changed;
// docs\research\R42_color_modes.md). The pure parts (parameters, ini, constant buffer, CPU reference) are in
// color_grade.h.
//
// What it does, per HMD view (0 periphery L, 1 periphery R, 2 focus L, 3 focus R): at the first draw of the view's
// ToneMappingPass (fixation_depth.h arms the draw entries for that pass and calls ToneDrawPre / ToneDrawPost around
// DCS's draw) the bound state is checked (R8G8B8A8_UNORM target of the size the view's CopyToHMDPass reads, PS t0 an
// R16G16B16A16_FLOAT texture of that size, t1 the 8-byte-stride luminance buffer, b0 cbTonemapParams, no 3D LUT).
// Then DCS's pixel shader is swapped for ours for that one draw: same draw, same bindings, same target, so the cost
// is a few more ALU per pixel; the HUD / MFD symbology (OverlayLDRPass, GUIPass) is drawn after it and is not
// touched. DCS's pixel shader, PS b13 and PS t16 go back right after the draw.
// Small extras on the GPU (only when the mode needs them):
//  - view 1: 16 bytes of b0 (exposure key .. EC) copied into our state buffer: the EC all views use (EqualizeEc);
//  - view 0: the adaptation step (1 thread) on DCS's adapted luminance (t1[1].x) with asymmetric time constants and
//    the focus / periphery log-average ratio (MeterFocus); views 0 and 2: a 16 x 16-thread log-average meter. At a new
//    scene DCS's own value is used until it has settled (kAdaptHlsl).
// One state for the whole frame: the four views get the same exposure (no seam, no eye difference).
// Timing ([Color] Timing=1, also with Mode 0 = stock): GPU timestamps around each view's tone-map draw (and ours).
// Render-thread functions run inside DCS's draw hook (fixation_depth.h); the config thread compiles and creates.
#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>

#include <atomic>
#include "cost_timing.h"  // [Log] CostTiming
#include <mutex>
#include <string>
#include <vector>

#include "color_grade.h"
#include "vrfx.h"  // R51 [VrFx] GazeDof / GVision: run inside this pass (psFx, one prep dispatch per view)
// R57: with [Color] Mode 0 the effects run on psFxStock, the same source compiled with QV_STOCK=1: vrfx::StockCb's
// values become compile-time constants, so R42 / R50's colour, glare and night-vision code (off in that constant
// buffer) is not in the shader. Same output; a smaller shader is cheaper for every pixel (R57: about -0.025 ms over the
// four views). Used only while the frame's constant buffer is the stock one (Rt::cbStock).

namespace cpass {

using LogFn = void (*)(const char*, ...);
inline LogFn g_log = nullptr;

// Our slots in DCS's tone-map pixel shader stage (restored after the draw) and the state layout (bytes).
constexpr UINT kPsCbSlot = 13, kPsStateSlot = 16;
constexpr UINT kStAdapted = 0, kStValid = 4, kStDcs = 8, kStTarget = 12, kStPeri = 16, kStFocus = 20, kStEcRow = 32;
// After a reset: the seconds waited for DCS's value, its calm frames in a row, the seconds it was near the meter.
constexpr UINT kStWaited = 24, kStCalm = 28, kStNear = 52;
constexpr UINT kRsBytes = 32;  // R81: the adaptation reset log reads state bytes 0..31 (adapted .. calm frames)
constexpr UINT kStateBytes = vrfx::kStFxBytes;  // R51: 512 -> 768 (DCS adapted luminance at 48, per-view gProj at 512)
// R50: per-eye glare stamp (+64), periphery size (+72), and each view's gProj copy (+256 + v * 64).
constexpr UINT kStStamp = 64, kStPeriSize = 72, kStProj = 256;
constexpr UINT kPsViewSlot = 12, kPsAuxSlot = 17, kPsAuxN = 5, kPsSamplerSlot = 15;
static_assert(kStProj + 4 * 64 <= vrfx::kStFxProj && kStNear >= vrfx::kStFxLum + 4 && kStStamp >= kStNear + 4,
              "R50 / R51 state layout");
static_assert(vrfx::kPsFxCbSlot != kPsViewSlot && vrfx::kPsFxCbSlot != kPsCbSlot &&
                  vrfx::kPsFxSrvSlot >= kPsAuxSlot + kPsAuxN,
              "R50 / R51 PS slots");
constexpr UINT kGlareAlloc = 640;  // level 0 allocation (periphery up to 4 x 640 px a texel's 4 px; wider: GlareWide)
// A periphery over 2560 px a side: the first reduction takes 8 or 16 px a texel and the state holds the size / 2 or / 4
// (rounded up), so all later steps and the tone map see a periphery of at most 2560 px. 1: the plain chain.
inline UINT GlareWide(UINT W, UINT H) {
  const UINT m = W > H ? W : H, full = 4 * kGlareAlloc;
  return m <= full ? 1 : m <= 2 * full ? 2 : 4;
}

#include "color_pass/shaders.inc"  // The tone map, adaptation and glare shaders
#include "color_pass/objects.inc"  // Compilation and the D3D objects
#include "color_pass/state.inc"  // Shared state; the render thread's state and the checks of what DCS bound
#include "color_pass/steps.inc"  // Per frame: timing, readbacks, glare; [VrFx] steps and constants
#include "color_pass/identity.inc"  // Mode 0's check that our stock replica gives DCS's pixels
#include "color_pass/tone_draw.inc"  // The tone map draw: our pixel shader in, DCS's back
#include "color_pass/control.inc"  // Config thread: Tick
}  // namespace cpass
