// DCS Control: Quad Views' gaze while "Fast head-turn compensation" turns the views (docs/EDGE_LEAD.md; copied into Quad-Views-Foveated by
// scripts/build-quadviews.ps1; tested by tests/quadviews-gaze and tests/quadviews-edge).
//
// OFXR gives DCS views that look where the head will look; a gaze located in VIEW stays the one in the runtime's head. The turn
// is another one in every frame, so everything is measured, filtered and decided in the runtime's head, and only the point it
// comes to is turned into the view DCS draws (EdgeToDrawn).
#pragma once

#include "dcsvr_edge_lead.h"
#include "dcsvr_gaze.h"

#include <cmath>
#include <cstdint>

namespace dcsvr {

// The edges of one eye's view as tangents.
struct EdgeView {
    float left{}, right{}, down{}, up{};
};

// A point of an eye's view as the runtime gave it (-1 .. 1 across and up), in the view DCS draws. share: how much of the
// turn, for a focus on its way to a place that is fixed on the drawn view.
inline GazeVec2 EdgeToDrawn(const dcsvr_edge_lead::Entry& entry, uint32_t eye, const EdgeView& view, GazeVec2 point, float share = 1.f) {
    const float halfWidth = (view.right - view.left) * 0.5f, halfHeight = (view.up - view.down) * 0.5f;
    float v[3]{view.left + halfWidth * (point.x + 1.f), view.down + halfHeight * (point.y + 1.f), -1.f};
    dcsvr_edge_lead::in_eye_to_drawn(entry, eye, v);
    // Beside the view or behind it: no point of it.
    if (!(halfWidth > 0.f && halfHeight > 0.f) || !(v[2] < -0.05f)) return point;
    const GazeVec2 drawn{(v[0] / -v[2] - view.left) / halfWidth - 1.f, (v[1] / -v[2] - view.down) / halfHeight - 1.f};
    return {point.x + (drawn.x - point.x) * share, point.y + (drawn.y - point.y) * share};
}

} // namespace dcsvr
