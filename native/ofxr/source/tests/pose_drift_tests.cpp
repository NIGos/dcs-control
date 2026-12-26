// DCS Control (0224): the pose drift diagnostic's math and window (xrfg/pose_drift.hpp, GitHub #64).
#include "xrfg/pose_drift.hpp"
#include "xrfg/helmet_head_lock.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

namespace pd = xrfg::pose_drift;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

bool near(double value, double expected, double tolerance) { return std::fabs(value - expected) <= tolerance; }

constexpr double kPi = 3.14159265358979323846;

// A rotation of `degrees` about the axis (x, y, z) (normalised here).
pd::Quat axis_angle(double x, double y, double z, double degrees) {
    const double length = std::sqrt(x * x + y * y + z * z);
    const double half = degrees * kPi / 360.0;
    const double s = std::sin(half) / length;
    return pd::Quat{x * s, y * s, z * s, std::cos(half)};
}

pd::Quat yaw(double degrees) { return axis_angle(0.0, 1.0, 0.0, degrees); }

pd::Quat multiply(const pd::Quat& p, const pd::Quat& q) {
    return pd::Quat{
        p.w * q.x + p.x * q.w + p.y * q.z - p.z * q.y,
        p.w * q.y - p.x * q.z + p.y * q.w + p.z * q.x,
        p.w * q.z + p.x * q.y - p.y * q.x + p.z * q.w,
        p.w * q.w - p.x * q.x - p.y * q.y - p.z * q.z,
    };
}

void angle_tests() {
    const pd::Quat identity{};
    require(pd::angle_deg(identity, identity) == 0.0, "angle: identity to itself is 0");
    require(near(pd::angle_deg(identity, yaw(10.0)), 10.0, 1e-9), "angle: a 10 degree yaw");
    require(near(pd::angle_deg(yaw(30.0), yaw(-15.0)), 45.0, 1e-9), "angle: between two yaws");
    const pd::Quat q = axis_angle(1.0, 2.0, 3.0, 25.0);
    const pd::Quat negated{-q.x, -q.y, -q.z, -q.w};
    require(near(pd::angle_deg(q, negated), 0.0, 1e-9), "angle: q and -q are one rotation");
    require(near(pd::angle_deg(identity, negated), 25.0, 1e-9), "angle: -q from identity is still 25");
    const pd::Quat scaled{q.x * 3.0, q.y * 3.0, q.z * 3.0, q.w * 3.0};
    require(near(pd::angle_deg(identity, scaled), 25.0, 1e-9), "angle: length does not matter");
    require(near(pd::angle_deg(identity, yaw(180.0)), 180.0, 1e-9), "angle: half a turn");
    require(near(pd::angle_deg(identity, yaw(270.0)), 90.0, 1e-9), "angle: the short way round");
    // Small angles stay exact (an acos of a dot product would lose them in double).
    require(near(pd::angle_deg(yaw(40.0), yaw(40.0 + 1e-5)), 1e-5, 1e-12), "angle: 1e-5 degree exact");
    // A pitch after a head orientation: the relative angle is the pitch's, whatever the base.
    const pd::Quat head = axis_angle(0.3, 1.0, -0.2, 70.0);
    require(near(pd::angle_deg(head, multiply(head, axis_angle(1.0, 0.0, 0.0, 2.5))), 2.5, 1e-9),
            "angle: relative to any base");
    require(pd::angle_deg(pd::Quat{0, 0, 0, 0}, identity) == 0.0, "angle: zero quaternion gives 0");
}

void speed_tests() {
    require(near(pd::angular_speed_deg_s(yaw(0.0), yaw(1.0), 10'000'000), 100.0, 1e-6), "speed: 1 degree in 10 ms");
    require(pd::angular_speed_deg_s(yaw(0.0), yaw(1.0), 0) == 0.0, "speed: no time, no speed");
    require(pd::angular_speed_deg_s(yaw(0.0), yaw(1.0), -5) == 0.0, "speed: backwards, no speed");
    require(pd::angular_speed_deg_s(yaw(0.0), yaw(1.0), 200'000'000, 100'000'000) == 0.0,
            "speed: past the gap, no speed");
}

void series_tests() {
    pd::Series series;
    for (int i = 10; i >= 1; --i) {
        series.add(i);
    }
    const pd::Stats stats = series.take();
    require(stats.count == 10 && near(stats.mean, 5.5, 1e-12) && stats.max == 10.0, "series: count, mean, max");
    require(stats.p90 == 9.0, "series: nearest-rank p90 of 1..10 is 9");
    require(series.take().count == 0, "series: take empties it");
    series.add(4.0);
    const pd::Stats one = series.take();
    require(one.p90 == 4.0 && one.max == 4.0 && one.mean == 4.0, "series: one sample");
    for (std::size_t i = 0; i < pd::kSampleCap + 100; ++i) {
        series.add(i < pd::kSampleCap ? 1.0 : 50.0);
    }
    const pd::Stats capped = series.take();
    require(capped.count == pd::kSampleCap + 100 && capped.max == 50.0, "series: past the cap, every sample counts");
    require(capped.p90 == 1.0, "series: past the cap, p90 of the kept samples");
}

// A head turning at `speed` degrees per second about y; frames of N refreshes at `refresh` Hz. Each frame's images:
// N-1 synthetics shown 1..N-1 refreshes before the real frame's display time, all with the real frame's pose (the
// hypothesis), then the real frame at its own time. Returns the first closed window.
pd::WindowRecord run_turn(double speed, double refresh, int multiplier, double seconds, std::int64_t real_late_ns = 0) {
    const double period_ns = 1e9 / refresh;
    pd::Window window;
    pd::WindowRecord record{};
    bool closed = false;
    const auto head_at = [&](double t_ns) { return yaw(speed * t_ns * 1e-9); };
    const int frames = static_cast<int>(seconds * refresh / multiplier);
    for (int f = 1; f <= frames && !closed; ++f) {
        const double rendered = 1e9 + f * multiplier * period_ns; // the real frame's display time
        const pd::Quat render_pose = head_at(rendered);
        for (int k = multiplier - 1; k >= 1 && !closed; --k) {
            const double shown = rendered - k * period_ns;
            const auto place = static_cast<pd::Place>(multiplier - k);
            closed = window.add(place, render_pose, head_at(shown), std::llround(shown), std::llround(rendered),
                                &record);
        }
        if (!closed) {
            const double shown = rendered + static_cast<double>(real_late_ns);
            closed = window.add(pd::real, render_pose, head_at(shown), std::llround(shown), std::llround(rendered),
                                &record);
        }
    }
    require(closed, "turn: a window closed");
    return record;
}

void window_tests() {
    // 3X at 72 Hz, 100 deg/s: the first synthetic 2 refreshes early (27.8 ms, 2.78 deg), the second 1 (1.39 deg).
    {
        const pd::WindowRecord r = run_turn(100.0, 72.0, 3, 11.0);
        const double p = 1000.0 / 72.0;
        require(r.number == 1, "3X: window 1");
        require(near(r.span_ns * 1e-9, 10.0, 0.05), "3X: the window spans 10 s of display time");
        require(near(r.places[pd::real].angle.mean, 0.0, 1e-6) && r.places[pd::real].angle.max < 1e-6,
                "3X: the real frame carries its own pose");
        require(near(r.places[1].angle.mean, 100.0 * 2 * p / 1000.0, 1e-4), "3X: first synthetic 2.78 deg");
        require(near(r.places[1].angle.p90, 100.0 * 2 * p / 1000.0, 1e-4), "3X: first synthetic p90");
        require(near(r.places[2].angle.mean, 100.0 * p / 1000.0, 1e-4), "3X: second synthetic 1.39 deg");
        require(near(r.places[1].offset_mean_ms, 2 * p, 1e-3) && near(r.places[2].offset_mean_ms, p, 1e-3),
                "3X: offsets two and one refresh");
        // The window's first sample has no speed yet (1 of 240 first synthetics): within 0.02 deg.
        require(near(r.places[1].expected_mean, r.places[1].angle.mean, 0.02) &&
                    near(r.places[2].expected_mean, r.places[2].angle.mean, 1e-3),
                "3X: expected (speed x offset) equals measured");
        require(near(r.speed.mean, 100.0, 1e-3) && near(r.speed.max, 100.0, 1e-3), "3X: head speed 100 deg/s");
        require(r.places[pd::repeat].angle.count == 0, "3X: no repeats");
        require(r.places[1].angle.count == r.places[2].angle.count &&
                    r.places[pd::real].angle.count == r.places[1].angle.count,
                "3X: one of each per frame");
    }
    // 2X at 90 Hz, 60 deg/s: the synthetic one refresh early, 0.667 deg.
    {
        const pd::WindowRecord r = run_turn(60.0, 90.0, 2, 10.5);
        require(near(r.places[1].angle.mean, 60.0 / 90.0, 1e-4), "2X: synthetic 0.667 deg");
        require(r.places[2].angle.count == 0, "2X: no second synthetic");
        require(near(r.places[pd::real].angle.mean, 0.0, 1e-6), "2X: real 0");
    }
    // A real frame shown 5 ms after its render time: its angle is the head's turn over those 5 ms, offset -5 ms.
    {
        const pd::WindowRecord r = run_turn(100.0, 90.0, 2, 10.5, 5'000'000);
        require(near(r.places[pd::real].angle.mean, 0.5, 1e-4), "late real: 0.5 deg");
        require(near(r.places[pd::real].offset_mean_ms, -5.0, 1e-6), "late real: offset -5 ms");
    }
    // Still head: every angle 0, speed 0.
    {
        const pd::WindowRecord r = run_turn(0.0, 90.0, 3, 10.5);
        require(r.places[1].angle.max == 0.0 && r.speed.max == 0.0, "still: nothing moves");
    }
}

void gap_and_failure_tests() {
    pd::Window window;
    pd::WindowRecord record{};
    // Two samples 200 ms apart: no speed sample, so no expected angle.
    require(!window.add(pd::first_synthetic, yaw(0.0), yaw(1.0), 1'000'000'000, 1'011'000'000, &record), "gap: first");
    require(!window.add(pd::first_synthetic, yaw(0.0), yaw(30.0), 1'200'000'000, 1'211'000'000, &record),
            "gap: second");
    window.note_failure();
    window.note_failure();
    const pd::WindowRecord r = window.take();
    require(r.speed.count == 0, "gap: no speed sample over 200 ms");
    require(r.places[1].expected_mean == 0.0, "gap: no expected angle");
    require(r.locate_failures == 2, "failures counted");
    require(window.take().locate_failures == 0, "failures: take empties them");
}

void pack_tests() {
    pd::WindowRecord record{};
    record.number = 7;
    record.span_ns = 10'005'000'000;
    record.places[1].angle = pd::Stats{720, 2.5, 2.75, 4.0};
    record.places[1].expected_mean = 2.4;
    record.places[1].offset_mean_ms = 22.222;
    record.places[0].angle = pd::Stats{720, 0.01, 0.02, 0.05};
    record.places[0].offset_mean_ms = -3.5;
    record.speed = pd::Stats{2160, 120.5, 180.25, 250.0};
    record.locate_failures = 3;
    const pd::Fields s = pd::pack_place(record, 1);
    require(s.result == 1 && s.dur_us == 720, "pack: place and samples");
    require((s.a & 0xFFFFFFFFULL) == 2'500'000 && (s.a >> 32) == 2'750'000, "pack: mean and p90 in micro-degrees");
    require((s.b & 0xFFFFFFFFULL) == 4'000'000 && (s.b >> 32) == 2'400'000, "pack: max and expected");
    require((s.c & 0xFFFFFFFFULL) == 22'222 && (s.c >> 32) == 7, "pack: offset us and window");
    const pd::Fields r = pd::pack_place(record, 0);
    require(static_cast<std::int32_t>(static_cast<std::uint32_t>(r.c & 0xFFFFFFFFULL)) == -3'500,
            "pack: a negative offset as int32");
    require((r.a & 0xFFFFFFFFULL) == 10'000, "pack: 0.01 deg is 10000 micro-degrees");
    const pd::Fields v = pd::pack_speed(record);
    require(v.result == pd::kSpeedResult && v.dur_us == 10'005'000, "pack speed: result and span");
    require((v.a & 0xFFFFFFFFULL) == 120'500 && (v.a >> 32) == 180'250, "pack speed: mean and p90 mdeg/s");
    require((v.b & 0xFFFFFFFFULL) == 250'000 && (v.b >> 32) == 2160, "pack speed: max and samples");
    require((v.c & 0xFFFFFFFFULL) == 3 && (v.c >> 32) == 7, "pack speed: failures and window");
    require(pd::to_u32(-1.0) == 0 && pd::to_u32(1e12) == 0xFFFFFFFFULL, "pack: clamped to 32 bits");
}

} // namespace

int main() {
    try {
        namespace hl = xrfg::helmet_head_lock;
        const hl::Quat t{0,0,0,1}, s{0,-0.004f,0,1}, real{0,0.002f,0,1}, bad{0,0,0,0};
        const auto old = hl::target_to_display(s,t);
        const auto rel = hl::lookup(s,t,&real);
        require(old && rel && rel->y > old->y && std::abs(rel->y - .006f) < .000001f, "pair sign");
        require(!hl::lookup(bad,t,&real) && hl::lookup(s,t,&bad)->y == old->y &&
            hl::lookup(s,t,nullptr)->y == old->y, "invalid and off retain absolute");
        const hl::Quat roll{0,0,.2f,.98f};
        const auto mixed = hl::lookup(s,roll,&real);
        require(mixed && mixed->x > .002f && mixed->y > .005f, "non-commuting order");
        require(hl::next_mode(1)==2 && hl::next_mode(2)==4 && hl::next_mode(4)==5 &&
            hl::next_mode(5)==3 && hl::next_mode(3)==1 && hl::mode_flags(5)==hl::omit && hl::mode_flags(1)==0 && hl::mode_flags(2)==hl::relative &&
            hl::mode_flags(3)==(hl::relative|hl::whole) && hl::mode_flags(4)==hl::unlocked, "flight sequence");
        // DCS Control (0274): where a pair's real pose comes from.
        {
            require(hl::uses_head_turn(3, false) && !hl::uses_head_turn(2, false) && hl::uses_head_turn(2, true) &&
                !hl::uses_head_turn(1, true), "head turn: which frames");
            constexpr std::int64_t ms = 1'000'000, period = 11 * ms;
            const auto yaw = [](double degrees) {
                const double half = degrees * 3.14159265358979 / 360.0;
                const hl::Quat q{0, static_cast<float>(std::sin(half)), 0, static_cast<float>(std::cos(half))};
                return std::array<hl::Quat, 2>{q, q};
            };
            const auto pair_at = [&](double first, double second, bool a = true, bool b = true) {
                hl::PairEyes pair{};
                pair.valid = {a, b};
                pair.synthetic = {yaw(first), yaw(second)};
                return pair;
            };
            const auto degrees = [](const hl::Quat& a, const hl::Quat& b) {
                return (*hl::turn_between(a, b))[1] * 57.29577951308232;
            };
            const auto near_to = [](double a, double b) { return std::abs(a - b) < 0.003; };
            const std::array<std::uint32_t, 2> triple{2, 1}, two{1, 0};
            hl::HeadTurn head;
            // No rate yet: the runtime's answer, and none without one.
            head.note(1, 1000 * ms, yaw(0));
            auto pair = pair_at(0, 0);
            const auto still = yaw(0.05);
            head.align(pair, triple, period, &still);
            require(pair.source == hl::RealSource::runtime && near_to(degrees(yaw(0)[0], pair.real[0]), 0.05), "head turn: no rate");
            pair = pair_at(0, 0);
            head.align(pair, triple, period, nullptr);
            require(pair.source == hl::RealSource::none, "head turn: neither rate nor answer keeps 0230");
            // 2X frames 22 ms apart give the rate a following 3X frame needs: 1 deg in 22 ms, 0.5 per refresh.
            head.note(1, 1022 * ms, yaw(1));
            pair = pair_at(1, 1);
            auto same = yaw(1);
            head.align(pair, triple, period, &same);
            require(pair.source == hl::RealSource::measured && !head.predicts() && near_to(head.share(), 0), "head turn: no prediction seen");
            require(near_to(degrees(pair.synthetic[1][0], pair.real[0]), 0.5) &&
                near_to(degrees(pair.synthetic[0][1], pair.real[1]), 1.0), "head turn: both synthetics against one real pose");
            // One synthetic without a pose, either one; a late-skip frame; 2X.
            pair = pair_at(1, 0, true, false);
            head.align(pair, triple, period, &same);
            require(near_to(degrees(yaw(1)[0], pair.real[0]), 1.0) && !pair.valid[1], "head turn: the first alone");
            pair = pair_at(0, 1, false, true);
            head.align(pair, triple, period, &same);
            require(near_to(degrees(yaw(1)[0], pair.real[0]), 0.5) && !pair.valid[0], "head turn: the second alone");
            pair = pair_at(1, 0, true, false);
            head.align(pair, two, period, &same);
            require(near_to(degrees(yaw(1)[0], pair.real[0]), 0.5), "head turn: one refresh");
            pair = pair_at(1, 1, false, false);
            head.align(pair, triple, period, &same);
            require(pair.source == hl::RealSource::none, "head turn: no synthetic posed");
            pair = pair_at(1, 1);
            head.align(pair, triple, 0, &same);
            require(pair.source == hl::RealSource::none, "head turn: no period");
            // 2X, calm: nothing of the turn in a slow head, half of it at 27.5 degrees a second, all of it from 40 on.
            for (const auto& [speed, share] : {std::pair{10.0, 0.0}, {27.5, 0.5}, {40.0, 1.0}, {150.0, 1.0}}) {
                hl::HeadTurn slow;
                slow.note(1, 1000 * ms, yaw(0));
                slow.note(1, 1022 * ms, yaw(speed * 0.022));
                pair = pair_at(speed * 0.022, 0, true, false);
                const auto answer = yaw(speed * 0.022);
                slow.align(pair, two, period, &answer, true);
                require(pair.source == hl::RealSource::measured &&
                    near_to(degrees(answer[0], pair.real[0]), speed * 0.011 * share), "head turn: calm at 2X");
            }
            // A bad answer counts as none.
            const std::array<hl::Quat, 2> zero{bad, bad};
            pair = pair_at(1, 1);
            head.align(pair, triple, period, &zero);
            require(pair.source == hl::RealSource::measured, "head turn: a zero answer");
            // A stretch without pairs (1X, a pause), another space, a recentre: no stale rate.
            for (int kind = 0; kind < 3; ++kind) {
                hl::HeadTurn cut = head;
                cut.note(kind == 1 ? 2 : 1, (kind == 0 ? 1322 : 1044) * ms, yaw(kind == 2 ? 90 : 2));
                pair = pair_at(2, 2);
                const auto answer = yaw(2);
                cut.align(pair, triple, period, nullptr);
                require(pair.source == hl::RealSource::none, "head turn: a cut keeps no rate");
                cut.align(pair, triple, period, &answer);
                require(pair.source == hl::RealSource::runtime, "head turn: a cut takes the runtime's answer");
            }
            // A runtime that predicts is used as it answers, also once the head has turned back.
            hl::HeadTurn good;
            for (int i = 0; i < 40; ++i) {
                const double at = i < 20 ? i : 40 - i, rate = i < 20 ? 1.0 : -1.0;
                good.note(1, (1000 + 33 * i) * ms, yaw(at));
                pair = pair_at(at, at + rate / 3);
                const auto answer = yaw(at + rate * 2 / 3);
                good.align(pair, triple, period, &answer);
                require(pair.source == hl::RealSource::runtime && near_to(degrees(pair.synthetic[0][0], yaw(at)[0]), 0),
                    "head turn: a predicting runtime");
            }
        }
        hl::Trial test;
        const auto all = hl::armed | hl::relative | hl::whole;
        require(test.poll(10, all) == 0 && !test.views && !test.confirmed(2, 1), "V1 writer enabled trial");
        require(!hl::needs_real(0,0) && !hl::needs_real(hl::relative,0) && !hl::reserve_mask(0,0,0)
            && !hl::reserve_mask(1,0,0) && !hl::reserve_mask(0,0,10), "no-helmet locate/allocation");
        require(test.poll(hl::query|10, all)==(hl::reply|hl::armed|hl::relative), "wide before backups");
        test.ready = 8;
        require(test.poll(hl::query|10, all)==(hl::reply|all), "V2 ready");
        test.drew[3] = 15;
        require(!test.confirmed(3,15), "missing periphery");
        test.drew[1] = 15;
        require(test.confirmed(3,15) && !test.confirmed(3,16), "panel must follow actual pair");
        test.failed = true;
        require(!(test.poll(hl::query|10,all)&hl::whole) && !test.confirmed(3,15) && test.confirmed(2,15),
            "wide failure changed pair mode");
        test.poll(hl::query,all);
        require(!test.views && !test.ready && !test.failed && !test.drew[3], "mission reset");
        const auto best = hl::relative | hl::whole;
        require(test.poll(hl::query|10,best)==(hl::reply|hl::relative|hl::reserve), "Best reserves before the backups");
        test.failed = true;
        require(test.poll(hl::query|10,best)==(hl::reply|hl::relative), "a failed Best keeps the wide atlas");
        require(test.poll(hl::query|10,hl::relative)==(hl::reply|hl::relative), "Faster reserves");
        test.poll(hl::query,best);
        require(test.poll(hl::query|10,best)==(hl::reply|hl::relative|hl::reserve), "the next mission tries Best again");
        angle_tests();
        speed_tests();
        series_tests();
        window_tests();
        gap_and_failure_tests();
        pack_tests();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    std::cout << "pose drift tests passed\n";
    return 0;
}
