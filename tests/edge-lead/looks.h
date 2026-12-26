// Looks around for the tests of "Fast head-turn compensation" (docs/EDGE_LEAD.md): the head's path, the eyes that hold points of the world
// and jump between them, a tracker's noise, its repeated samples and its gaps, and the turn a forecast adds in each frame.
// The same in every run and on every PC; made up, no recording. tests/quadviews-edge, native/pupil_shift and
// native/dcsqvcull fly them.
#pragma once

#include <windows.h>

#include "../../native/ofxr/source/include/xrfg/dcsvr_edge_lead.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace edge_looks {

constexpr double Degrees = 57.29577951308232;
constexpr std::int64_t Step = 22'222'222;  // DCS at 45 pictures a second, in nanoseconds

struct Quat {
    double x, y, z, w;
};
struct Dir {
    double x, y, z;
};
inline Quat operator*(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat Inverse(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Dir Rotate(const Quat& q, const Dir& v) {
    const Quat r = q * Quat{v.x, v.y, v.z, 0} * Inverse(q);
    return {r.x, r.y, r.z};
}
inline Quat FromFloats(const float q[4]) {
    const double n = std::sqrt(double(q[0]) * q[0] + double(q[1]) * q[1] + double(q[2]) * q[2] + double(q[3]) * q[3]);
    return {q[0] / n, q[1] / n, q[2] / n, q[3] / n};
}
inline void Store(const Quat& q, float out[4]) { out[0] = float(q.x), out[1] = float(q.y), out[2] = float(q.z), out[3] = float(q.w); }
// Yaw left, pitch up, in degrees.
inline Quat Facing(double yaw, double pitch) {
    return Quat{0, std::sin(yaw / 2 / Degrees), 0, std::cos(yaw / 2 / Degrees)} * Quat{std::sin(pitch / 2 / Degrees), 0, 0, std::cos(pitch / 2 / Degrees)};
}
// Degrees between two directions.
inline double Between(const Dir& a, const Dir& b) {
    const Dir c{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    return Degrees * std::atan2(std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z), a.x * b.x + a.y * b.y + a.z * b.z);
}
// The rotation that turns -Z to d.
inline Quat Looking(const Dir& d) {
    const double n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), w = std::sqrt((1 - d.z / n) / 2);
    return {d.y / n / (2 * w), -d.x / n / (2 * w), 0, w};
}

struct Moment {
    float head[4]{0, 0, 0, 1};
    float gaze[4]{0, 0, 0, 1};  // looks down its -Z, in the head the runtime knows
    bool gazeValid = true;
    bool jump = false;      // the eyes jumped here
    Quat turn{0, 0, 0, 1};  // where Fast head-turn compensation expects the head, seen from where the runtime has it
    float degrees = 0;      // of the turn; 0: nothing added
};

constexpr int Frames = 900, LostFrom = 880;
inline double Yaw(double t) { return 40 * std::sin(1.3 * t) + 12 * std::sin(3.7 * t + 0.7) + 3 * std::sin(9.1 * t); }  // to about 120 deg/s
inline double Pitch(double t) { return 9 * std::sin(1.3 * t + 1) + 2 * std::sin(6.1 * t); }

// lead: how far ahead the views are turned, in seconds.
inline std::vector<Moment> Looks(double lead = 0.052) {
    std::mt19937 random(20261226);
    // Not the library's distributions: they differ from one standard library to the next.
    const auto number = [&] { return random() / 4294967296.0; };
    const auto noise = [&] {  // degrees: a tracker at rest
        double sum = 0;
        for (int i = 0; i < 12; i++) sum += number();
        return 0.012 * (sum - 6);
    };
    std::vector<Moment> all(Frames);
    Dir target{0, 0, -1};
    for (int i = 0; i < Frames; i++) {
        Moment& m = all[i];
        const double t = i * (Step / 1e9);
        const Quat head = Facing(Yaw(t), Pitch(t)), ahead = Facing(Yaw(t + lead), Pitch(t + lead));
        Store(head, m.head);
        // The forecast: the head's own path, and now and then a frame it adds nothing to.
        if (i % 40 < 36) m.turn = Inverse(FromFloats(m.head)) * ahead;
        if (m.turn.w < 0) m.turn = {-m.turn.x, -m.turn.y, -m.turn.z, -m.turn.w};
        m.degrees = float(2 * std::acos(std::min(1.0, m.turn.w)) * Degrees);
        // The eyes hold a point of the world while the head turns, and jump to another a few times a second. Now and then
        // they rest on one far ahead for some seconds.
        const int phase = i % 300;
        m.jump = phase == 176 || (phase < 176 && i % 11 == 0);
        if (m.jump) {
            const double across = phase == 176 ? 0 : 48 * number() - 24, up = phase == 176 ? 3 : 32 * number() - 17;
            target = Rotate(head, Rotate(Facing(-across, up), {0, 0, -1}));
        }
        const Dir seen = Rotate(Inverse(head), target);
        const double right = std::clamp(std::atan2(seen.x, -seen.z) * Degrees, -26.0, 26.0) + noise();
        const double high = std::clamp(std::atan2(seen.y, -seen.z) * Degrees, -20.0, 18.0) + noise();
        Store(Looking({std::tan(right / Degrees), std::tan(high / Degrees), -1}), m.gaze);
        // Nothing new from the tracker: its last sample again. A blink. At the end the eyes are lost.
        if (i % 7 == 3) std::copy(all[i - 1].gaze, all[i - 1].gaze + 4, m.gaze);
        m.gazeValid = !(i % 97 > 93) && i < LostFrom;
    }
    return all;
}

// What OFXR writes for this moment. inHead: each eye's rotation in the head (canted displays).
inline dcsvr_edge_lead::Entry EntryOf(const Moment& m, std::int64_t time, const Quat inHead[2]) {
    dcsvr_edge_lead::Entry entry{};
    entry.displayTime = time;
    entry.degrees = m.degrees;
    Store(m.turn, entry.turn);
    for (int e = 0; e < 2; e++) Store(Inverse(inHead[e]) * m.turn * inHead[e], entry.eyeTurn[e]);
    return entry;
}

}  // namespace edge_looks
