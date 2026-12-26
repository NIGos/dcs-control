#pragma once
// "Fast head-turn compensation" (docs/EDGE_LEAD.md) in the layer: DCS asks where its views are and gets them turned to where the head will be
// when the picture is handed over. Everything about it is here; openxr_layer.cpp only calls these functions at its hooks.
//
// With the option off every one of them is one relaxed load (intercept, attach and the notes about spaces aside: they run
// when an instance, a session or a space is made), and no query, mapping or lock follows.
// The layer's own calls to the runtime (its presenter's, the panel's) do not pass these hooks and see the head unturned.
#include <openxr/openxr.h>

#include <array>
#include <cstdint>

namespace xrfg::edge_lead::layer {

// The runtime below, with every instance made. Best effort: what it does not have is not intercepted.
void attach(XrInstance instance, PFN_xrGetInstanceProcAddr next) noexcept;
// The layer's own xrLocateViews or xrCreateReferenceSpace; null for any other name.
[[nodiscard]] PFN_xrVoidFunction intercept(const char* name) noexcept;

// Before the runtime destroys them.
void destroy_space(XrSpace space) noexcept;
void destroy_session(XrSession session) noexcept;
// XrEventDataReferenceSpaceChangePending: the world jumps at this time.
void recentred(XrSession session, XrTime change) noexcept;

// DCS's xrWaitFrame returned this. The ini's keys are followed here, for this display time and later ones.
void waited(XrSession session, const XrFrameState& frame) noexcept;
// DCS's xrEndFrame: whether it sends the views it was given.
void submitted(XrSession session, const XrFrameEndInfo* frame) noexcept;

// How far the left and right views of this display time were turned ahead, each in its own axes; none: 0, 0, 0, 1.
[[nodiscard]] std::array<XrQuaternionf, 2> ahead(XrSession session, XrTime told) noexcept;

// The soft edge a composed picture gets at its left and right side, degrees; 0: none. Never where it could not show: a runtime that
// hides the edges of the view by a mesh, or one that takes no other field of view than its own.
[[nodiscard]] double rim(XrSession session) noexcept;

// Around the runtime's xrEndFrame for one picture. handing_over() is the time of it, 0 with the option off.
[[nodiscard]] std::int64_t handing_over() noexcept;
struct HandOver {
    std::int64_t at{};   // handing_over()
    XrTime told{};       // the display time DCS had for this picture
    XrTime shown{};      // the one the runtime got
    bool real{};         // drawn by DCS and shown for the first time
};
void handed_over(XrSession session, const HandOver& picture, XrResult result) noexcept;

} // namespace xrfg::edge_lead::layer
