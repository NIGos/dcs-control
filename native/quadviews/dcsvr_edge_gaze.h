// DCS Control: Quad Views' gaze while "Fast head-turn compensation" turns the views (docs/EDGE_LEAD.md; copied into Quad-Views-Foveated by
// scripts/build-quadviews.ps1; tested by tests/quadviews-gaze and tests/quadviews-edge).
//
// OFXR gives DCS views that look where the head will look, and a gaze located in VIEW as seen from that turned head. The
// turn is another one in every frame: the gaze filter would take it for a movement of the eye, start its saccades and end
// its rests. So the gaze is brought back to the runtime's head as it is read (RuntimeGaze), everything is measured,
// filtered and decided there, and only the point it comes to is turned into the view DCS draws (EdgeToDrawn).
#pragma once

#include "dcsvr_edge_lead.h"
#include "dcsvr_gaze.h"

#include <cmath>
#include <cstdint>

namespace dcsvr {

// The located gaze in the runtime's head.
// The filter knows a tracker's repeated sample by its bits, and a repeated sample seen from two turned heads comes back a
// few bits apart: one as near to the last as only rounding gets it is the last one.
class RuntimeGaze {
  public:
    void Take(const dcsvr_edge_lead::Block* block, int64_t time, float v[3]) {
        dcsvr_edge_lead::Entry entry;
        const bool turned = dcsvr_edge_lead::find(block, time, entry);
        if (turned) dcsvr_edge_lead::in_head_to_given(entry, v);
        if ((turned || m_turned) && Near(v[0], m_last[0]) && Near(v[1], m_last[1]) && Near(v[2], m_last[2])) {
            for (int i = 0; i < 3; ++i) v[i] = m_last[i];
        }
        for (int i = 0; i < 3; ++i) m_last[i] = v[i];
        m_turned = turned;
    }

  private:
    // 0.0003 degrees: ten times what the two turns round off, a hundredth of a resting tracker's noise.
    static bool Near(float a, float b) { return std::fabs(a - b) <= 5e-6f; }
    float m_last[3]{};
    bool m_turned{false};
};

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
