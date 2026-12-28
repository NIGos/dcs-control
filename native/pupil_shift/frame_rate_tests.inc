// Tests at 30, 45 and 90 frames per second: how the pupil and Depth boost follow the eyes. Included by pupil_shift_tests.cpp.

// How the pupil follows the eyes (PupilFollow), at 30, 45 and 90 fps alike.
static void pupil_follow_tests() {
    for (const float fps : {30.0f, 45.0f, 90.0f}) {
        const float dt = 1.0f / fps, r = 0.0105f;
        const auto dir = [](float x, float y) { return normalized({tan_deg(x), tan_deg(y), -1}); };
        const auto deg = [](Vec3 a, Vec3 b) { return std::atan2(length(cross(a, b)), dot(a, b)) * 57.29578f; };
        const auto yaw = [](float d) { return Quat{0, std::sin(d / 114.59156f), 0, std::cos(d / 114.59156f)}; };
        const Quat ahead = yaw(0);
        const Vec3 forward{0, 0, -1};
        Vec3 out[2];
        const auto step = [&](PupilFollow& f, Vec3 g, Quat head) {
            const Vec3 in[2] = {g, g};
            return f.update(in, head, rotate(head, forward), dt, 0.25f, 35.0f, out);
        };
        const auto settle = [&](PupilFollow& f, Vec3 g) { for (int i = 0; i < static_cast<int>(12 * fps); ++i) step(f, g, ahead); };
        // A 20-degree jump of the eyes: the pupil never moves faster than 1 mm/s (the panel at 0.6 m by 0.06 deg/s), and arrives.
        {
            PupilFollow f;
            settle(f, forward);
            Vec3 last = out[0];
            float worst = 0;
            for (int i = 0; i < static_cast<int>(8 * fps); ++i) { step(f, dir(20, 0), ahead); worst = std::max(worst, length(out[0] - last) * r / dt); last = out[0]; }
            check(worst < 0.001f, "pupil follow: the eyes' jump moves the pupil slowly", worst * 1000, 1);
            check(deg(out[0], dir(20, 0)) < 0.5f, "pupil follow: it arrives", deg(out[0], dir(20, 0)), 0.5);
        }
        // The head turns 30 degrees at 60 deg/s with the eyes on a point: the pupil turns back in the head with no lag.
        {
            PupilFollow f;
            settle(f, forward);
            float worst = 0;
            for (int i = 0; i < static_cast<int>(1.5f * fps); ++i) { step(f, forward, yaw(std::min(30.0f, 60.0f * i * dt))); worst = std::max(worst, deg(out[0], forward)); }
            check(worst < 0.05f, "pupil follow: a head turn with the eyes on a point has no lag", worst, 0.05);
        }
        // The eyes go along with the head, 90 degrees at 90 deg/s: the pupil stays in the head, and is right when the head stops.
        // Then the same with the eyes 20 degrees ahead into the turn: never on the other side.
        for (const float into : {0.0f, 20.0f}) {
            PupilFollow f;
            settle(f, forward);
            const auto in_head = [&](float turn) { const Vec3 l = rotate(conjugate(yaw(turn)), out[0]); return std::atan2(l.x, -l.z) * 57.29578f; };
            float away = 0, turn = 0;
            const float seconds = 1.0f;
            const Vec3 look = dir(-into, 0);  // yaw is positive to the left
            for (int i = 0; i <= static_cast<int>(seconds * fps); ++i) { turn = std::min(90.0f, 90.0f * i * dt); step(f, rotate(yaw(turn), look), yaw(turn)); away = std::max(away, in_head(turn)); }
            check(away < 9.0f, "pupil follow: eyes that go along with the head do not leave the pupil behind", away, into);
            for (int i = 0; i < static_cast<int>(2 * fps); ++i) step(f, rotate(yaw(turn), look), yaw(turn));
            check(in_head(turn) < 1.0f, "pupil follow: after such a turn the pupil is not on the other side", in_head(turn), into);
        }
        // Three degrees of tracker noise, then a spike and a pair of bad samples: under 0.03 mm from frame to frame.
        {
            Random rng;
            PupilFollow f;
            settle(f, dir(0, -20));
            Vec3 last = out[0];
            float worst = 0;
            for (int i = 0; i < static_cast<int>(6 * fps); ++i) { step(f, dir(rng.gauss() * 3, -20 + rng.gauss() * 3), ahead); worst = std::max(worst, length(out[0] - last) * r); last = out[0]; }
            check(worst < 0.00004f, "pupil follow: tracker noise does not show", worst * 1000, 0.04);
            settle(f, dir(0, -20));
            last = out[0];
            for (int i = 0; i < 40; ++i) step(f, i == 5 || i == 20 || i == 21 ? dir(15, -20) : dir(0, -20), ahead);
            check(deg(out[0], last) < 0.05f, "pupil follow: single and paired tracker spikes never move the pupil", deg(out[0], last), 0.05);
        }
        // A blink keeps the direction; a gaze lost for good takes the pupil slowly to rest, along with the head, and then stops.
        {
            PupilFollow f;
            settle(f, dir(10, -10));
            const auto none = [&](Quat head) { return f.update(nullptr, head, rotate(head, forward), dt, 0.25f, 35.0f, out); };
            bool held = true;
            for (int i = 0; i < static_cast<int>(0.25f * fps); ++i) held = none(ahead) && held && deg(out[0], dir(10, -10)) < 0.5f;
            check(held, "pupil follow: a blink keeps the gaze", deg(out[0], dir(10, -10)), 0.5);
            Vec3 last = out[0];
            float worst = 0;
            int frames = 0;
            while (frames < static_cast<int>(20 * fps) && none(ahead)) { worst = std::max(worst, length(out[0] - last) * r / dt); last = out[0]; ++frames; }
            check(worst < 0.001f && frames < static_cast<int>(10 * fps), "pupil follow: a lost gaze takes the pupil slowly to rest", worst * 1000, frames * dt);
            check(!none(ahead), "pupil follow: at rest without a gaze there is no shift", 0, 0);
        }
        // The space recentred by 40 degrees: the pupil stays where it is in the head.
        {
            PupilFollow f;
            settle(f, dir(10, 0));
            const Vec3 in[2] = {rotate(yaw(40), dir(10, 0)), rotate(yaw(40), dir(10, 0))};
            f.update(in, yaw(40), rotate(yaw(40), forward), 0.011f, 0.25f, 35.0f, out);
            check(deg(out[0], in[0]) < 0.1f && f.take_stats().jumps == 1, "pupil follow: recentring the space does not move the pupil", deg(out[0], in[0]), 0.1);
        }
        // Never beyond the limit, however far the head turns away from the point.
        {
            PupilFollow f;
            settle(f, forward);
            step(f, forward, yaw(20)); step(f, forward, yaw(40)); step(f, forward, yaw(60));
            check(deg(out[0], rotate(yaw(60), forward)) < 35.1f, "pupil follow: the gaze limit holds", deg(out[0], rotate(yaw(60), forward)), 35);
        }
    }
}

// ---- The same eyes at 30, 45 and 90 frames per second ------------------------------------------------------------
static constexpr int kFrameRates[] = {30, 45, 90};
static std::int64_t frame_time(int frame, int fps) { return 1'000'000'000 + frame * 1'000'000'000LL / fps; }
static Vec3 yaw_direction(float deg) { return normalized({tan_deg(deg), 0, -1}); }

static void frame_rate_tests() {
    // An 8 degree saccade (39 ms) is seen wherever it falls between the frames, and the new fixation is measured within
    // 150 ms of its end.
    for (const int fps : kFrameRates) {
        constexpr float amplitude = 8, seconds = 0.039f;
        int seen = 0;
        float slowest = 0;
        for (int phase = 0; phase < 20; ++phase) {
            FixationEstimator e;
            const float start = 1 + phase / 20.0f / fps;
            bool saccade = false;
            float settled = 9;
            for (int i = 0; i < 2 * fps; ++i) {
                const float t = static_cast<float>(i) / fps, u = std::clamp((t - start) / seconds, 0.0f, 1.0f);
                e.update(frame_time(i, fps), true, yaw_direction(amplitude * u * u * (3 - 2 * u)), 0, 1.5f);
                saccade = saccade || e.saccade();
                if (saccade && e.settled() && t > start + seconds) settled = std::min(settled, t - start - seconds);
            }
            seen += saccade;
            slowest = std::max(slowest, settled);
        }
        check(seen == 20 && slowest < 0.15f, "an 8 degree saccade is seen and its landing measured", seen, slowest);
    }
    // One gaze shared by both eyes is recognised as such in about a second.
    for (const int fps : kFrameRates) {
        FixationEstimator e;
        int frames = 0;
        while (e.source() != DepthSource::constant && frames < 10 * fps) {
            e.update(frame_time(frames, fps), true, yaw_direction(10 * std::sin(6.0f * frames / fps)), 0, 1.5f);
            ++frames;
        }
        check(frames <= 1.1f * fps, "a shared gaze is recognised within 1.1 s", static_cast<double>(frames) / fps, 1.1);
    }
    // The far distance follows the object within 70 ms.
    for (const int fps : kFrameRates) {
        DeciderRun t;
        t.in.dt = 1.0f / fps;
        t.depth(summary(0, 1, 0, 0, 500)); t.frames(fps);
        t.depth(summary(0, 1, 0, 0, 160));
        int frames = 0;
        while (t.d.far_distance_m() != 160 && frames < fps) { t.frames(1); ++frames; }
        check(frames <= 0.07f * fps, "the far distance is new within 70 ms", static_cast<double>(frames) / fps, 0.07);
    }
    // Realistic without a scene depth: the target holds for 5 s (a wide head turn), not for ever, and a cockpit fixation
    // ends it at once.
    for (const int fps : kFrameRates) {
        DeciderRun t;
        t.in.dt = 1.0f / fps;
        t.s.mode = DepthMode::realistic; t.s.far_start_m = 150; t.s.far_full_m = 400; t.cap = 1.25f;
        t.depth(summary(0, 1, 0, 0, 500)); t.frames(fps);
        t.in.depth_fresh = false; t.in.vergence_ok = true; t.in.vergence = Fixation::far_; t.in.vergence_w = 0;
        DeciderRun cockpit = t;
        t.frames(static_cast<int>(4.9f * fps));
        check(t.d.target() == 1.25f, "realistic: the target holds for 4.9 s without a scene depth", t.d.target(), 1.25);
        t.frames(static_cast<int>(0.2f * fps));
        check(t.d.state() == Fixation::far_ && t.d.target() == 1.0f, "realistic: and is 1 after 5 s", t.d.target(), 1);
        cockpit.frames(fps);
        cockpit.in.vergence = Fixation::near_; cockpit.in.vergence_w = 1 / 0.7f;
        const int frames = cockpit.until(Fixation::near_, fps);
        check(frames > 0 && frames <= 0.35f * fps && cockpit.d.target() == 1.0f, "realistic: a cockpit fixation ends the hold within 0.35 s", frames, 0.35 * fps);
    }
}

// The world's scale with the engine's dual camera (DualFarTarget and DepthBoostController::slide).
static void dual_camera_tests() {
    struct Dual {
        DualFarTarget target;
        DepthBoostController scale;
        int fps;
        float step_mm{};
        int reversals{};
        float direction{};
        // The eyes on something that asks for `wanted`; the last 80 ms are the saccade away from it.
        void look(float wanted, float seconds, bool far_known = true) {
            for (int i = 0, n = static_cast<int>(seconds * fps); i < n; ++i) {
                const bool saccade = i >= n - 0.08f * fps;
                const float before = scale.scale();
                const float held = target.update(far_known, saccade, !saccade, wanted, 1.0f / fps);
                const float move = (scale.slide(true, 0.064f, held, 20, 1.0f / fps) - before) * 64;
                step_mm = std::max(step_mm, std::fabs(move));
                if (move * direction < 0) ++reversals;
                if (move != 0) direction = move;
            }
        }
    };
    for (const int fps : kFrameRates) {
        Dual d{{}, {}, fps};
        d.look(1.25f, 0.7f);
        check(d.scale.scale() == 1.0f, "dual: one far look does not raise the scale", d.scale.scale(), 1);
        for (int i = 0; i < 3; ++i) d.look(1.25f, 0.7f);
        check(d.scale.scale() > 1.249f, "dual: several do", d.scale.scale(), 1.25);
        check(d.step_mm <= 0.501f && std::fabs(d.step_mm - std::min(20.0f / fps, 0.5f)) < 0.001f, "dual: 20 mm/s, at most 0.5 mm per frame", d.step_mm, 0.5);
        d.look(1.0f, 1.0f, false);
        check(d.scale.scale() > 1.249f, "dual: a cockpit glance keeps the scale", d.scale.scale(), 1.25);
        for (int i = 0; i < 30; ++i) d.look(i % 3 ? 1.25f : 1.02f, 0.7f);
        check(d.reversals == 0 && d.scale.scale() > 1.249f, "dual: glances at a near ridge between far ones do not pump the scale", d.reversals, d.scale.scale());
        d.look(1.0f, 1.2f);
        check(d.scale.scale() == 1.0f, "dual: an aircraft within FarStartM is x1 at once", d.scale.scale(), 1);
        d.reversals = 0; d.direction = 0;
        for (int i = 0; i < 30; ++i) d.look(i % 2 ? 1.25f : 1.02f, 0.7f);
        check(d.reversals == 0 && d.scale.scale() < 1.03f, "dual: glances from ridge to ridge leave it alone", d.reversals, d.scale.scale());
        Dual stare{{}, {}, fps};
        stare.look(1.25f, 3.2f);
        check(stare.scale.scale() > 1.249f, "dual: a look that stays confirms itself", stare.scale.scale(), 1.25);
    }
}

// What the eyes look at among the far samples of the gaze cone (far_object.h), through the decider to the scale.
static void far_object_tests() {
    constexpr float sky = 20000;
    using Scene = std::function<float(float x_deg, float y_deg)>;
    // An F-16 from behind, `metres` away in front of the sky: fuselage, wings and tail.
    const auto fighter = [&](float metres) -> Scene {
        return [=](float x_deg, float y_deg) {
            const float x = std::fabs(x_deg) / 57.29578f * metres, y = y_deg / 57.29578f * metres;
            const bool hit = x * x + y * y / 0.9f < 1 || (x < 4.7f && std::fabs(y - 0.1f) < 0.1f) || (x < 0.12f && y > 0 && y < 3.2f);
            return hit ? metres : sky;
        };
    };
    const auto look = [&](const Scene& scene, float x_deg, float y_deg) {
        std::vector<float> far_m;
        int cone = 0;
        for (int i = -12; i <= 12; ++i)
            for (int j = -12; j <= 12; ++j) {
                if (i * i + j * j > 144) continue;
                ++cone;
                const float m = scene(x_deg + i / 12.0f, y_deg + j / 12.0f);
                if (m > 3) far_m.push_back(m);
            }
        return dcsvr_far_object::Distance(far_m, cone);
    };
    // Tracker noise of 0.3 degrees around a constant error: the largest and the last scale of 10 s.
    struct Scales { float highest{1}, last{1}; };
    const auto stare = [&](const Scene& scene, float y_deg, int fps) {
        Random rng;
        DeciderRun t;
        t.in.dt = 1.0f / fps;
        t.s.mode = DepthMode::realistic; t.s.far_start_m = 150; t.s.far_full_m = 400; t.cap = 1.25f;
        DualFarTarget target;
        DepthBoostController scale;
        Scales s;
        for (int i = 0; i < 10 * fps; ++i) {
            t.depth(summary(0, 1, 0, 1, look(scene, 0.3f * rng.gauss(), y_deg + 0.3f * rng.gauss())));
            t.frames(1);
            s.last = scale.slide(true, 0.064f, target.update(t.d.far_target_known(), false, !t.d.hold_up(), t.d.target(), t.in.dt), 20, t.in.dt);
            s.highest = std::max(s.highest, s.last);
        }
        return s;
    };
    for (const int fps : kFrameRates)
        for (const float metres : {80.0f, 100.0f, 140.0f}) {
            for (const float error : {0.0f, 0.5f}) {
                const Scales on = stare(fighter(metres), error, fps);
                check(on.highest == 1.0f, "a fighter against the sky is x1", on.highest, metres);
            }
            const Scales beside = stare(fighter(metres), -2.2f, fps);
            check(beside.last > 1.249f, "the sky just below it is the sky", beside.last, metres);
        }
    // Pixels that are not what the eyes look at leave the sky the sky.
    Random rng;
    const auto stray = [&](float, float) { return rng.gauss() > 1.7f ? 20.0f + 300.0f * std::fabs(rng.gauss()) : sky; };
    const auto symbology = [&](float x, float y) { return std::fabs(x) < 0.15f || std::fabs(y) < 0.15f ? 0.7f : sky; };
    const auto canopy_frame = [&](float x, float) { return x > 0.4f ? 1.2f : sky; };
    const auto own_nose = [&](float, float y) { return y < -0.3f ? 5.0f : sky; };
    check(look(stray, 0, 0) == sky, "a few stray distances do not pull the sky in", look(stray, 0, 0), sky);
    check(look(symbology, 0, 0) == sky, "HUD symbols do not", look(symbology, 0, 0), sky);
    check(look(canopy_frame, 0, 0) == sky, "the canopy frame does not", look(canopy_frame, 0, 0), sky);
    check(look(own_nose, 0, 0) == sky, "the own nose does not", look(own_nose, 0, 0), sky);
    // Continuous ground is one surface: its median, as without an object.
    const auto ground = [&](float, float y) { return 100.0f / std::tan((3.0f - y) / 57.29578f); };
    check(std::fabs(look(ground, 0, 0) - ground(0, 0)) < 20, "ground at a grazing angle keeps its median", look(ground, 0, 0), ground(0, 0));
    std::vector<float> none;
    check(dcsvr_far_object::Distance(none, 100) == 0, "no far samples: 0");
}
