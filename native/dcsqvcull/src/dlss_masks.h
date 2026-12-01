// The masks of DCS's draws the DLSS injection reads ([DLSS] EdgeRepairLightMask, EdgeRepairParticles,
// EdgeRepairGlass; fg-ghosting 2026-11-30): fixation_depth.h draws them per HMD view, dlss_repair.h finds a view's
// masks by DLSS's Color input. (The first version of this registry also carried [DLSS] CockpitBias's band and the
// cockpit mask of EdgeRepairSource=0; both were removed on 2026-12-01: DLSS ignores the bias-current-colour mask, and
// the depth source covers every view without frame generation.)
#pragma once
#include <atomic>
#include <cstdint>

namespace dmask {

// [DLSS] EdgeRepairLightMask (fixation_depth.h writes it, dlss_repair.h reads it): per HMD view the exact mask of this
// frame's emitter draws (DCS's draws in its transparent passes with an additive blend: lights, flares, flames), at the
// size of the colour target they draw into; the DLSS hook finds a view's mask by that target (DLSS's Color input).
struct LightMask {
  const void* color = nullptr;  // DCS's colour target the emitters drew into (identity only)
  void* srv = nullptr;          // ID3D11ShaderResourceView* of the mask (R8_UNORM), held by fixation_depth.h
  void* psrv = nullptr;         // [DLSS] EdgeRepairParticles: the view's transmittance through DCS's alpha effects (R8,
                                // 1 = nothing drawn), held by fixation_depth.h; null when the key is 0
  void* gsrv = nullptr;         // [DLSS] EdgeRepairGlass: the view's transmittance through the cockpit's glass (R8, 1 =
                                // no glass), held by fixation_depth.h; null when the key is 0
  int64_t qpc = 0;              // cleared at (0 = never)
  uint32_t w = 0, h = 0;
  uint32_t vx = 0, vy = 0;      // the view's viewport origin in that target (two views may share one target)
};
inline LightMask g_lm[4];
inline std::atomic<bool> g_lmOn{false};  // the masks are drawn now (the injection running, the key on)
inline std::atomic<bool> g_lmCfg{false};  // the masks are configured (the same without the faults): fixation depth installs for it
// [DLSS] EdgeRepairLightMotion: lights and afterburner flames take their object's motion. Off, the emitter draws are not
// drawn again into the mask (it stays clear and only anchors its view's alpha-effect and glass masks).
inline std::atomic<bool> g_lightOn{true};
// A latched injection fault with the masks still configured (dlss_views.h Tick): fixation depth stays
// installed, its mask textures are released on the render thread at the next boundary outside a mask pass
// (fixation_depth.h OnBoundaryBody), recreated lazily if the masks come back.
inline std::atomic<bool> g_lmReleaseReq{false};
// The DLSS hook AddRefs a mask's views under the shared lock; fixation_depth.h's LightMaskRelease (config thread) nulls
// and releases them under the exclusive one, so an evaluation never binds a view that was just destroyed.
inline SRWLOCK g_lmLock = SRWLOCK_INIT;
// [DLSS] EdgeRepairParticles (percent opacity, 0 off): alpha-blended effect draws (wing vapour cards, vapour and smoke
// particles, wingtip contrails) are drawn again into a transmittance mask; where they are at least this opaque, the
// injection gives them the motion of the object they touch (DCS writes no motion for them: they took the sky's).
inline std::atomic<int> g_pmThr{0};
inline std::atomic<uint64_t> g_pmDraws{0};
// [DLSS] EdgeRepairGlass (percent, 0 off): the cockpit's glass (canopy, windscreen, HUD combiner, rain on the canopy:
// model/glass_material.fx, ONE / SRC1_COLOR in TransparentCockpitPass) writes no motion; DLSS moved its tint with the
// world outside, and the tint's edges lagged behind the head (a darker shadow). Where the glass's transmittance steps
// by at least this much within 2 render px, the injection gives the pixel the cockpit's motion.
inline std::atomic<int> g_glThr{0};
inline std::atomic<uint64_t> g_gmDraws{0};
inline std::atomic<uint64_t> g_lmDraws{0}, g_lmFrames{0};  // emitter-mask draws and frames (fixation_depth.h), for the 30 s line

}  // namespace dmask
