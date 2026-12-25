// Fixed Quad Views focus relative to the head direction at recenter.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace dcsvr {
struct HeadSettings {
    bool enabled{};
    float yawGain{0.15f}, pitchGain{0.15f};
    float yawDeadzone{5.f}, pitchDeadzone{5.f};

    bool operator==(const HeadSettings& b) const {
        return enabled == b.enabled && yawGain == b.yawGain && pitchGain == b.pitchGain &&
               yawDeadzone == b.yawDeadzone && pitchDeadzone == b.pitchDeadzone;
    }
};

// DCS can center the view on a different thread from xrLocateViews.
inline std::atomic<bool> headRecenter{};
// Head angle is on. The engine module's Lua hook reads DCS's input only while this is true.
inline std::atomic<bool> headFocusOn{};

struct HeadFocus {
    struct Angles { float yaw{}, pitch{}; };
    Angles shift{};
    float yawReference{};
    const void* space{};
    std::int64_t time{};
    bool wasOff{};

    // DCS keeps its own centering for as long as it runs, so the forward direction outlives the session.
    void NewSession() {
        shift = {};
        space = nullptr;
        time = 0;
        headRecenter.store(false, std::memory_order_relaxed);
    }

    template <class View>
    Angles Update(const View* views, const void* base, std::int64_t displayTime, const HeadSettings& settings) {
        headFocusOn.store(settings.enabled, std::memory_order_relaxed);
        if (!settings.enabled) {
            wasOff = true;
            return shift = {};
        }
        // Switched on in flight: DCS may have been centered while nobody looked, so the head's direction now is forward.
        if (wasOff) headRecenter.store(true, std::memory_order_relaxed);
        wasOff = false;
        if (space == base && displayTime <= time) return shift;
        // Use one forward direction for both eyes, including on canted displays.
        float x = 0.f, y = 0.f, z = 0.f;
        for (int eye = 0; eye < 2; ++eye) {
            const auto& q = views[eye].pose.orientation;
            x -= 2.f * (q.x * q.z + q.w * q.y);
            y += 2.f * (q.w * q.x - q.y * q.z);
            z += 2.f * (q.x * q.x + q.y * q.y) - 1.f;
        }
        const Angles current{std::atan2(x, -z), std::atan2(y, std::hypot(x, z))};
        // A pose that is not finite: the focus stays, and a centering waits for the next pose.
        if (!std::isfinite(current.yaw) || !std::isfinite(current.pitch)) return shift;
        // DCS centers yaw only. A headset space change keeps the DCS offset.
        if (headRecenter.exchange(false, std::memory_order_relaxed)) yawReference = current.yaw;
        space = base;
        time = displayTime;
        const auto move = [](float angle, float deadzone, float gain) {
            constexpr float pi = 3.14159265f;
            const float delta = std::remainder(angle, 2.f * pi);
            return gain * std::copysign(std::max(0.f, std::abs(delta) - deadzone * (pi / 180.f)), delta);
        };
        shift = {move(current.yaw - yawReference, settings.yawDeadzone, settings.yawGain),
                 move(current.pitch, settings.pitchDeadzone, settings.pitchGain)};
        return shift;
    }

    // Translate the fixed inset in projection space. Stop at the edge without shrinking it: an inset as large as the view
    // (the narrower of two uneven eyes can have one) stays where it is.
    static void Move(float& low, float& high, float outerLow, float outerHigh, float angle) {
        if (angle == 0.f) return;
        const float a = std::tan(low), b = std::tan(high);
        const float center = (a + b) * 0.5f, half = (b - a) * 0.5f;
        const float next = std::max(std::min(std::atan(center) + angle, std::atan(std::tan(outerHigh) - half)),
                                    std::atan(std::tan(outerLow) + half));
        const float target = std::tan(next);
        low = std::atan(target - half);
        high = std::atan(target + half);
    }
};
} // namespace dcsvr
