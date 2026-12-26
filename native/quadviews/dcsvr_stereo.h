// Match the two fixed focus rectangles on a plane in front of the headset.
#pragma once
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>

namespace dcsvr {
// Quest 3 over VD reports sizes before eye poses. Estimate the extra width and
// shared limit at 0.5 m; the projection below uses the runtime's actual eye poses.
inline float StereoWidth(float width, float offset) {
    constexpr float separation = .0922f, sharedWidth = .6982f;
    return std::max(width, std::min(width + std::abs(separation + offset), sharedWidth));
}

// The first two FOVs are the outer views, the next two are the resting focus views.
template <class View, class Fov>
bool MatchStereo(View* views, const Fov* fovs, float yaw, float pitch) {
    using namespace DirectX;
    const auto& a = views[0].pose;
    const auto& b = views[1].pose;
    const auto& q = a.orientation;
    const auto& r = b.orientation;
    // Only parallel eyes project to axis-aligned rectangles on the same plane.
    if (std::abs(q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w) < 1.f - 1e-6f) return false;
    constexpr float distance = .5f;
    XMFLOAT3 baseline{};
    XMStoreFloat3(&baseline, XMVector3InverseRotate(
        XMVectorSubtract(XMVectorSet(b.position.x, b.position.y, b.position.z, 0.f),
                         XMVectorSet(a.position.x, a.position.y, a.position.z, 0.f)),
        XMVectorSet(q.x, q.y, q.z, q.w)));
    Fov matched[2]{};
    const auto match = [&](float Fov::*low, float Fov::*high, int axis, float angle) {
        const float separation = axis == 0 ? baseline.x : baseline.y;
        const float d0 = distance - baseline.z * .5f, d1 = distance + baseline.z * .5f;
        const auto left = [&](int i, float Fov::*edge) { return d0 * std::tan(fovs[i].*edge) - separation * .5f; };
        const auto right = [&](int i, float Fov::*edge) { return d1 * std::tan(fovs[i].*edge) + separation * .5f; };
        const float lo = std::max(left(0, low), right(1, low));
        const float hi = std::min(left(0, high), right(1, high));
        if (lo >= hi) return false;

        // Move the union as a unit, keeping its width up to the shared outer limit.
        const float first = std::min(left(2, low), right(3, low));
        const float last = std::max(left(2, high), right(3, high));
        const float span = std::min(last - first, hi - lo);
        const float limit = std::max(lo, hi - span);
        const float base = std::clamp(first, lo, limit);
        const float shift = std::clamp(angle, std::atan((lo - base) / distance), std::atan((limit - base) / distance));
        const float start = base + distance * std::tan(shift);
        matched[0].*low = std::atan((start + separation * .5f) / d0);
        matched[0].*high = std::atan((start + span + separation * .5f) / d0);
        matched[1].*low = std::atan((start - separation * .5f) / d1);
        matched[1].*high = std::atan((start + span - separation * .5f) / d1);
        return true;
    };
    if (!match(&Fov::angleLeft, &Fov::angleRight, 0, yaw) ||
        !match(&Fov::angleDown, &Fov::angleUp, 1, pitch)) return false;
    views[2].fov = matched[0];
    views[3].fov = matched[1];
    return true;
}
} // namespace dcsvr
