// Frame contract (contract_frame.h): the taps other parts of the module call, declared early (main/views.inc includes
// this right after CollectTapFn) so the collect hook, fixation depth's G-buffer capture, the cockpit mask's
// xrEndFrame hook and its xrLocateViews hook can reach the contract without seeing it. Each tap is nullptr unless
// [Contract] Enable runs (main/contract_tick.inc sets and clears them): off, every call site pays one relaxed load.
// Passive: a tap only reads what its caller already has; it changes nothing the caller or DCS does.
#pragma once

namespace fcttap {

// views.inc Prepare (render thread, each collect call): the call's classified views, as FocusTwin's g_collectTap.
std::atomic<CollectTapFn> g_collect{nullptr};
// fixation_depth.h, a G-buffer pass's end (render thread): DCS's depth target of the pass (identity only) and its width.
using DepthFn = void (*)(const void* tex, uint32_t width);
std::atomic<DepthFn> g_depth{nullptr};
// cockpit_mask.h H_EndFrame (render thread, before forwarding): DCS's XrFrameEndInfo.
using XrEndFn = void (*)(const void* info);
std::atomic<XrEndFn> g_xrEnd{nullptr};
// cockpit_time.h Recording(): the contract wants DCS's xrLocateViews calls recorded (the content time ring) even
// while no frame-generation companion has a reader.
std::atomic<bool> g_wantLocate{false};

}  // namespace fcttap
