// The forecast of the head's turn (xrfg/edge_lead.hpp, docs/EDGE_LEAD.md) and the block that tells the other layers and the
// engine module about it (xrfg/dcsvr_edge_lead.h). No OpenXR, no graphics card, no clock: the times are made up here.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "xrfg/dcsvr_edge_lead.h"
#include "xrfg/edge_lead.hpp"
#include "xrfg/edge_lead_stats.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
namespace lead = xrfg::edge_lead;
using lead::EdgeLead;
using lead::Quat;
using lead::Settings;
using lead::Turn;
using lead::Vec;

constexpr double kDegrees = 57.29577951308232;
constexpr std::int64_t kMs = 1'000'000;
// The told display times run on another clock than the calls.
constexpr std::int64_t kFar = 777'000'000'000;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}
Quat yaw(double degrees) { return lead::to_quat({0.0, degrees / kDegrees, 0.0}); }
double angle(const Quat& a, const Quat& b) { return lead::length(lead::to_vector(lead::multiply(lead::conjugate(a), b))) * kDegrees; }
bool same_bits(const Turn& a, const Turn& b) { return a.on == b.on && std::memcmp(&a.by, &b.by, sizeof a.by) == 0; }

struct Drive {
    double until{3000.0};       // ms
    double lead_ms{74.0};       // from the call to the hand-over of its picture
    double horizon_ms{};        // how far ahead the runtime predicts; the asked time at most
    int refreshes{2};           // from one call to the next
    double noise{};             // degrees, per axis and answer
    double from{0.0};
};
// A head that follows `head(t)`, at 90 Hz: one sample per refresh, one call every so many.
template <class Head>
Turn drive(EdgeLead& e, Head head, const Drive& d = {}) {
    std::mt19937 random(7);
    std::normal_distribution<double> shake(0.0, d.noise > 0.0 ? d.noise / kDegrees : 1.0);
    const auto seen = [&](double t) {
        const Quat q = yaw(head(t));
        return d.noise > 0.0 ? lead::multiply(q, lead::to_quat({shake(random), shake(random), shake(random)})) : q;
    };
    Turn last;
    int i = 0;
    for (double t = d.from; t <= d.until; t += 11.111, ++i) {
        const auto now = static_cast<std::int64_t>(t * 1e6);
        const auto ahead = static_cast<std::int64_t>(d.lead_ms * 1e6);
        const Quat at_now = seen(t);
        e.sample(now, at_now);
        if (i % d.refreshes != 0) {
            continue;
        }
        if (t - d.from > d.lead_ms) {
            e.shown(now + kFar, now);
        }
        last = e.turn(now + ahead + kFar, now, at_now, d.horizon_ms > 0.0 ? seen(t + std::min(d.horizon_ms, d.lead_ms)) : at_now);
    }
    return last;
}
const auto kSteady = [](double t) { return 0.1 * t; }; // 100 deg/s
constexpr double kEverything = std::numeric_limits<double>::infinity();
const auto kStill = [](double) { return 12.0; };

void still_head() {
    for (const Settings& s : {Settings::designed(), Settings::calm()}) {
        EdgeLead e(s);
        const Turn x = drive(e, [](double t) { return 0.01 * std::sin(t); });
        float q[4] = {0.1F, 0.2F, 0.3F, 0.9F};
        const float was[4] = {0.1F, 0.2F, 0.3F, 0.9F};
        lead::turn_view(x, yaw(5.0), q);
        require(!x.on && std::memcmp(q, was, sizeof q) == 0, "a still head gets its views back bit for bit");
    }
}

void steady_turn() {
    for (const Settings& s : {Settings::designed(), Settings::calm()}) {
        EdgeLead e(s);
        const Turn x = drive(e, kSteady);
        require(x.on && std::abs(x.degrees - 0.9 * 7.4) < 0.15 && std::abs(x.lead_ms - 74.0) < 0.1,
                "100 deg/s for 74 ms: nine tenths of 7.4 degrees, the lead learnt across two clocks; got " + std::to_string(x.degrees));
        require(angle(yaw(x.degrees), x.by) < 1e-6, "the turn goes the way the head goes");
    }
}

void calm_leaves_slow_looks() {
    const auto slow = [](double t) { return 0.014 * t; };   // 14 deg/s
    const auto middle = [](double t) { return 0.0275 * t; }; // half way from 15 to 40
    EdgeLead designed(Settings::designed()), calm(Settings::calm()), half(Settings::calm());
    require(drive(designed, slow).on, "as designed: 14 deg/s is a movement");
    require(!drive(calm, slow).on, "calm: 14 deg/s stays as it is");
    const Turn x = drive(half, middle);
    require(std::abs(x.degrees - 0.5 * 0.9 * 27.5 * 0.074) < 0.03, "calm: half of the forecast half way, got " + std::to_string(x.degrees));
}

// A head that looks around: turns of up to 110 deg/s, that slow down, end and go back.
double looking_around(double t) { return 20.0 * std::sin(t / 230.0) + 15.0 * std::sin(t / 610.0); }

void predicting_runtime() {
    for (const auto& [refreshes, lead_ms] : {std::pair{1, 44.0}, {2, 63.0}, {3, 84.0}}) {
        EdgeLead steady(Settings::designed()), around(Settings::designed());
        const Drive d{.lead_ms = lead_ms, .horizon_ms = kEverything, .refreshes = refreshes};
        require(!drive(steady, kSteady, d).on && std::isinf(steady.horizon_ms()), "a runtime that predicts is left alone");
        drive(around, looking_around, d);
        require(std::isinf(around.horizon_ms()), "in every movement, got " + std::to_string(around.horizon_ms()));
    }
    EdgeLead near_enough(Settings::designed());
    require(!drive(near_enough, kSteady, {.lead_ms = 44.0, .horizon_ms = 40.0}).on, "a few ms are not worth a forecast");
}

// The Pimax: 17 to 20 ms ahead, however far DCS asks.
void fixed_horizon() {
    constexpr double kPimax = 17.0;
    for (const auto& [refreshes, lead_ms] : {std::pair{1, 27.0}, {1, 44.0}, {2, 63.0}, {3, 84.0}}) {
        const std::string where = std::to_string(static_cast<int>(lead_ms)) + " ms: ";
        EdgeLead steady(Settings::designed()), around(Settings::designed());
        const Turn x = drive(steady, kSteady, {.lead_ms = lead_ms, .horizon_ms = kPimax, .refreshes = refreshes});
        require(x.on && std::abs(x.lead_ms - (lead_ms - kPimax)) < 0.5 && std::abs(x.ahead_ms - lead_ms) < 0.1,
                where + "the forecast takes over where the runtime ends, got " + std::to_string(x.lead_ms));
        drive(around, looking_around, {.lead_ms = lead_ms, .horizon_ms = kPimax, .refreshes = refreshes});
        require(std::abs(around.horizon_ms() - kPimax) < 1.5, where + "the horizon of a head that looks around, got " + std::to_string(around.horizon_ms()));
    }
    // From 90 to 30 pictures per second and back: what was learnt holds at once, for the first picture whose lead is known.
    for (const auto& [before, after] : {std::pair{Drive{.lead_ms = 44.0, .refreshes = 1}, Drive{.lead_ms = 84.0, .refreshes = 3}},
                                        std::pair{Drive{.lead_ms = 84.0, .refreshes = 3}, Drive{.lead_ms = 44.0, .refreshes = 1}}}) {
        EdgeLead e(Settings::designed());
        Drive first = before, then = after;
        first.horizon_ms = then.horizon_ms = kPimax;
        then.from = 3011.0;
        then.until = 3011.0;
        drive(e, kSteady, first);
        const Turn x = drive(e, kSteady, then);
        require(x.on && std::abs(x.lead_ms - (after.lead_ms - kPimax)) < 0.5, "another cadence, the same horizon, got " + std::to_string(x.lead_ms));
    }
}

// The runtime's answer has the head at the horizon, where it already turns slower.
void brake_from_the_horizon() {
    constexpr double kFrom = 2940.0, kSlower = 0.002; // deg/ms per ms: from 200 deg/s to rest in 100 ms
    const auto head = [=](double t) {
        const double braking = std::clamp(t - kFrom, 0.0, 100.0);
        return 0.2 * (std::min(t, kFrom) + braking) - 0.5 * kSlower * braking * braking;
    };
    EdgeLead e(Settings::designed());
    const Turn x = drive(e, head, {.lead_ms = 63.0, .horizon_ms = 17.0});
    constexpr double kAsked = 270 * 11.111; // the last call
    const double way = head(kAsked + 63.0) - head(kAsked + 17.0);
    require(x.on && std::abs(x.degrees - 0.9 * way) < 0.05, "nine tenths of " + std::to_string(way) + " degrees, got " + std::to_string(x.degrees));
}

void stop_and_cap() {
    EdgeLead stop(Settings::designed());
    require(!drive(stop, [](double t) { return t < 200.0 ? 0.1 * t : 20.0; }).on, "after a stop nothing is left");
    EdgeLead fast(Settings::designed());
    require(std::abs(drive(fast, [](double t) { return 0.4 * t; }, {.lead_ms = 95.0}).degrees - 15.0) < 1e-9, "never more than the cap");
}

void one_answer_per_time() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    const Turn a = e.turn(5000 * kMs + kFar, 3012 * kMs, yaw(301.2), yaw(301.2));
    const Turn b = e.turn(5000 * kMs + kFar, 3020 * kMs, yaw(302.0), yaw(302.0));
    e.settings(Settings::calm());
    const Turn c = e.turn(5000 * kMs + kFar, 3021 * kMs, yaw(302.1), yaw(302.1));
    require(a.on && same_bits(a, b) && same_bits(a, c), "one answer per display time, whoever asks again and whatever changed since");
}

void asked_for_now() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    require(!e.turn(3000 * kMs + kFar - 5 * kMs, 3012 * kMs, yaw(301.2), yaw(301.2)).on, "a time that is past gets no forecast");
}

void not_ready() {
    EdgeLead e(Settings::designed());
    for (int i = 0; i < 300; ++i) {
        const std::int64_t now = i * 11 * kMs;
        e.sample(now, yaw(kSteady(now * 1e-6)));
        if (i < 4) {
            e.shown(now + kFar, now);
        }
        require(!e.turn(now + 74 * kMs + kFar, now, yaw(kSteady(now * 1e-6)), yaw(kSteady(now * 1e-6))).on,
                "no forecast before five pictures were handed over");
    }
}

void recentre_and_gap() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    e.sample(3012 * kMs, yaw(200.0));
    require(!e.turn(3100 * kMs + kFar, 3012 * kMs, yaw(200.0), yaw(200.0)).on, "a recentre is not a head movement");
    EdgeLead gap(Settings::designed());
    drive(gap, kSteady);
    gap.sample(3400 * kMs, yaw(340.0));
    require(!gap.turn(3474 * kMs + kFar, 3400 * kMs, yaw(340.0), yaw(340.0)).on, "after a gap the past says nothing");
}

// A small jump of the world looks like a fast head; the runtime tells of it.
void announced_recentre() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    e.recentred();
    const double horizon = e.horizon_ms();
    e.sample(3012 * kMs, yaw(306.2));
    require(!e.turn(3086 * kMs + kFar, 3012 * kMs, yaw(306.2), yaw(306.2)).on, "after a recentre the old path says nothing");
    e.sample(3023 * kMs, yaw(307.3));
    const Turn x = e.turn(3097 * kMs + kFar, 3023 * kMs, yaw(307.3), yaw(307.3));
    require(x.on && std::abs(x.degrees - 6.66) < 0.15 && e.horizon_ms() == horizon, "and what is known about the runtime stays");
}

// The strip of tools/strip.py of the research, and the numbers of the flight log.
// The same without a word from the runtime, between two samples of the head's path: found at the question itself.
void silent_recentre() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    const double horizon = e.horizon_ms();
    e.sample(3004 * kMs, yaw(300.4));
    require(!e.turn(3083 * kMs + kFar, 3009 * kMs, yaw(330.9), yaw(330.9)).on, "a jump of the world between two samples is no head movement");
    e.sample(3020 * kMs, yaw(332.0));
    const Turn x = e.turn(3094 * kMs + kFar, 3020 * kMs, yaw(332.0), yaw(332.0));
    require(x.on && std::abs(x.degrees - 6.66) < 0.15, "the forecast goes on with the head's path in the new world, got " + std::to_string(x.degrees));
    // Nor may the jump count as a movement the runtime's answers missed or foretold.
    for (int i = 1; i < 20; ++i) {
        const std::int64_t now = (3020 + 11 * i) * kMs;
        const Quat head = yaw(332.0 + 1.1 * i);
        e.sample(now, head);
        static_cast<void>(e.turn(now + 74 * kMs + kFar, now, head, head));
    }
    require(std::abs(e.horizon_ms() - horizon) < 1e-3, "a jump of the world says nothing about the runtime, got " + std::to_string(e.horizon_ms()));
}

void strip_and_stats() {
    const lead::Sides view{56.8, 45.9};
    const auto turned = [&](Quat head) { return lead::missing_strip(yaw(20.0), lead::multiply(yaw(20.0), head), view); };
    require(turned({}) < 1e-9 && std::abs(turned(yaw(5.0)) - 5.0) < 1e-9 && std::abs(turned(yaw(-3.0)) - 3.0) < 1e-9,
            "a head turned by 5 degrees leaves 5 degrees without a picture, to either side");
    require(turned(lead::to_quat({0.05, 0.0, 0.0})) < 0.05, "a nod leaves next to nothing at the sides");
    // strip.strips() for a turn of 4, -7 and 10 degrees about x, y and z, and these borders.
    const double mixed = turned(lead::to_quat(Vec{4.0, -7.0, 10.0} * (1.0 / kDegrees)));
    require(std::abs(mixed - 6.6243) < 1e-3, "a turn about all axes, got " + std::to_string(mixed));
    lead::Stats stats;
    for (int i = 1; i <= 100; ++i) {
        stats.shown(80.0, 80.0, 0.1 * i, 0.05 * i);
        stats.handed_over(i <= 98 ? 2.0 : -12.0);
    }
    stats.shown(10.0, 10.0, 30.0, 30.0);
    stats.shown(90.0, 10.0, 1.0, 2.0);
    stats.shown(90.0, 30.0, 1.0, 3.0);
    require(stats.strips[1].today.count() == 100 && std::abs(stats.strips[1].today.share(0.9) - 9.0) < 0.11 &&
                std::abs(stats.strips[1].turned.share(0.5) - 2.5) < 0.11 && stats.strips[1].today.most() == 10.0, "median, worst tenth, widest");
    require(stats.stopped.today.count() == 1 && stats.stopped.today.most() == 1.0 && stats.stopped.turned.most() == 2.0 &&
                stats.strips[0].turned.count() == 1, "asked for in a fast turn and shown to a head at rest: a class of its own");
    require(stats.looked == 100 && stats.right == 98 && stats.most_off_ms == 12.0, "the lead: 98 of 100 within 11 ms");
}

void bad_poses() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const Quat bad{nan, 0.0, 0.0, 1.0}, zero{0.0, 0.0, 0.0, 0.0};
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    for (const Quat& q : {bad, zero}) {
        e.sample(3005 * kMs, q);
        require(!e.turn(3080 * kMs + kFar, 3005 * kMs, q, yaw(300.0)).on && !e.turn(3081 * kMs + kFar, 3005 * kMs, yaw(300.5), q).on,
                "a pose that is no rotation gets no forecast");
    }
    const Turn x = drive(e, kSteady, {.until = 6000.0, .from = 3022.0});
    require(x.on && std::isfinite(x.degrees) && std::abs(x.degrees - 6.66) < 0.15, "and does no harm to the ones after it");
}

void light_and_settings_live() {
    EdgeLead e(Settings::designed());
    drive(e, kSteady);
    Settings later = Settings::designed();
    later.light_ms = 22.0;
    e.settings(later);
    const Turn x = e.turn(3010 * kMs + 74 * kMs + kFar, 3010 * kMs, yaw(301.0), yaw(301.0));
    require(x.on && std::abs(x.lead_ms - 96.0) < 1.0, "light_ms lengthens the lead at once");
}

// The pilot's Pimax: 0.0002 to 0.005 degrees at rest. More than 0.03 would shake the drawn picture of a still head.
void noise_guard() {
    EdgeLead quiet(Settings::designed());
    require(drive(quiet, kSteady, {.noise = 0.005}).on, "a headset as quiet as the Pimax gets the forecast");
    require(quiet.noise_deg() > 0.003 && quiet.noise_deg() < 0.007, "its noise is measured, got " + std::to_string(quiet.noise_deg()));

    EdgeLead loud(Settings::designed());
    drive(loud, kStill, {.noise = 0.05});
    require(loud.noise_deg() > 0.03, "a loud headset is seen as one, got " + std::to_string(loud.noise_deg()));
    require(!drive(loud, kSteady, {.until = 6000.0, .noise = 0.05, .from = 3022.0}).on, "and gets no forecast, in a turn neither");
    require(drive(loud, kSteady, {.until = 24000.0, .noise = 0.005, .from = 6022.0}).on, "until it is quiet again");

    // A head that is never still, with real changes of speed, is not noise.
    EdgeLead busy(Settings::designed());
    drive(busy, [](double t) { return 25.0 * std::sin(t / 250.0); }, {.until = 20000.0, .noise = 0.005});
    require(busy.noise_deg() < 0.03, "a busy head is not taken for noise, got " + std::to_string(busy.noise_deg()));

    EdgeLead early(Settings::designed());
    require(!drive(early, kSteady, {.until = 400.0, .noise = 0.005}).on, "no forecast before the noise is known");
}

void new_session() {
    EdgeLead e(Settings::calm());
    drive(e, kSteady);
    e.reset();
    require(!e.turn(3090 * kMs + kFar, 3012 * kMs, yaw(301.2), yaw(301.2)).on && std::isinf(e.horizon_ms()), "a new session starts from nothing");
    require(!drive(e, [](double t) { return 0.014 * t; }).on && drive(e, kSteady, {.until = 6000.0, .from = 3022.0}).on, "with the settings it had");
}

void geometry() {
    Turn t;
    t.on = true;
    t.by = lead::to_quat({0.03, 0.1, -0.02});
    const Quat head = lead::multiply(yaw(40.0), lead::to_quat({0.2, 0.0, 0.1})), cant = yaw(5.0);
    const Quat view = lead::multiply(head, cant), turned_head = lead::multiply(head, t.by);
    const auto as_float = [](const Quat& q, float out[4]) {
        out[0] = static_cast<float>(q.x), out[1] = static_cast<float>(q.y), out[2] = static_cast<float>(q.z), out[3] = static_cast<float>(q.w);
    };
    const auto as_quat = [](const float q[4]) { return Quat{q[0], q[1], q[2], q[3]}; };
    float q[4];
    as_float(view, q);
    lead::turn_view(t, cant, q);
    require(angle(as_quat(q), lead::multiply(turned_head, cant)) < 1e-4, "a canted view keeps its place on the head");
}

struct Row {
    int kind;
    double at, lead, by[3];
};
constexpr Row kReference[] = {
#include "edge_lead_reference.inc"
};
// The rule written a second time (edge_lead_reference.py) over the same made-up head.
Quat reference_head(double t) {
    constexpr double kMoves[][5] = {{200, 850, 70, -6, 8}, {1150, 700, -80, 4, -10}, {1800, 500, 40, 0, 5},
                                    {2400, 1300, 20, -15, 0}, {3700, 500, 5, 30, -3}, {4250, 300, -25, -20, 6}};
    double by[3] = {};
    for (const auto& m : kMoves) {
        const double s = std::clamp((t - m[0]) / m[1], 0.0, 1.0);
        for (int i = 0; i < 3; ++i) {
            by[i] += m[2 + i] * s * s * s * (10.0 + s * (-15.0 + 6.0 * s));
        }
    }
    return lead::multiply(lead::multiply(yaw(by[0]), lead::to_quat({by[1] / kDegrees, 0.0, 0.0})), lead::to_quat({0.0, 0.0, by[2] / kDegrees}));
}
void reference() {
    double worst = 0.0;
    int turned = 0;
    for (const Row& row : kReference) {
        EdgeLead e(row.kind == 0 ? Settings::designed() : Settings::calm());
        // Three seconds of the same slow turning before the first sample teach the lead, the noise and the runtime's part.
        drive(e, kSteady, {.until = 3000.0, .lead_ms = row.lead});
        const std::int64_t base = 10'000 * kMs;
        for (int i = 8; i >= 0; --i) {
            e.sample(base - i * 11 * kMs, reference_head(row.at - 11.0 * i));
        }
        const Quat now = reference_head(row.at);
        const Turn x = e.turn(base + static_cast<std::int64_t>(row.lead) * kMs + kFar, base, now, now);
        const Vec v = x.on ? lead::to_vector(x.by) * kDegrees : Vec{};
        worst = std::max(worst, lead::length(v - Vec{row.by[0], row.by[1], row.by[2]}));
        turned += x.on ? 1 : 0;
    }
    std::cout << "reference: " << std::size(kReference) << " calls, " << turned << " with a forecast, farthest apart " << worst << " degrees\n";
    require(std::size(kReference) == 200 && turned > 90 && worst < 0.05, "C++ and Python within 0.05 degrees");
}

// ---- The block the other layers read ----
namespace block = dcsvr_edge_lead;

block::Entry entry_for(std::int64_t time, const Turn& t, const Quat (&eyes)[2]) {
    const auto put = [](const Quat& q, float out[4]) { lead::detail::store(q, out); };
    block::Entry e{};
    e.displayTime = time;
    e.degrees = static_cast<float>(t.degrees);
    put(t.by, e.turn);
    put(lead::turn_of(t, eyes[0]), e.eyeTurn[0]);
    put(lead::turn_of(t, eyes[1]), e.eyeTurn[1]);
    return e;
}

void block_absent() {
    block::Entry e{};
    require(!block::find(nullptr, 5, e) && block::mode(nullptr) == block::modes::off, "no block: no turn");
    static block::Block b{};
    require(!block::find(&b, 5, e) && block::mode(&b) == block::modes::off, "a block nobody wrote: no turn");
    block::start_session(&b, 42, block::modes::on);
    require(!block::find(&b, 5, e) && !block::find(&b, 0, e) && block::mode(&b) == block::modes::on, "no entry yet: no turn");
    block::Entry in{};
    in.displayTime = 5;
    block::publish(&b, in);
    require(block::find(&b, 5, e) && !block::find(&b, 4, e) && !block::find(&b, 0, e), "only the time that was turned");
    b.version = 2;
    require(!block::find(&b, 5, e) && block::mode(&b) == block::modes::off, "another version is no turn");
}

void block_ring() {
    static block::Block b{};
    block::start_session(&b, 42, block::modes::on);
    block::Entry in{}, out{};
    for (std::int64_t t = 1; t <= 40; ++t) {
        in.displayTime = t;
        in.degrees = static_cast<float>(t);
        block::publish(&b, in);
        for (std::int64_t back = 0; back < 20 && t - back > 0; ++back) {
            require(block::find(&b, t - back, out) == (back < 16) && (back >= 16 || out.degrees == static_cast<float>(t - back)), "the last 16 times");
        }
    }
    block::set_mode(&b, block::modes::off);
    require(block::find(&b, 40, out), "switched off: a frame that was drawn turned is still known as one");
    block::start_session(&b, 42, block::modes::on);
    require(!block::find(&b, 40, out), "a new session starts empty");
}

// What a reader undoes, against what the writer did.
void block_undo() {
    Turn t;
    t.on = true;
    t.by = lead::to_quat({-0.05, 0.12, 0.03});
    t.degrees = lead::length(lead::to_vector(t.by)) * kDegrees;
    const Quat eyes[2] = {yaw(5.0), lead::multiply(yaw(-5.0), lead::to_quat({0.01, 0.0, 0.02}))};
    const Quat head = lead::multiply(yaw(-70.0), lead::to_quat({0.3, 0.0, -0.2}));
    static block::Block b{};
    block::start_session(&b, 42, block::modes::on);
    block::publish(&b, entry_for(9, t, eyes));
    block::Entry e{};
    require(block::find(&b, 9, e), "the entry");
    const auto apart = [](const float a[4], const Quat& q) { return angle({a[0], a[1], a[2], a[3]}, q); };
    const Quat drawn = lead::multiply(head, t.by);
    for (std::uint32_t view = 0; view < 4; ++view) {
        const Quat given = lead::multiply(head, eyes[view % 2]);
        float q[4];
        lead::detail::store(given, q);
        lead::turn_view(t, eyes[view % 2], q);
        require(apart(q, given) > 7.0, "drawn turned");
        block::view_to_given(e, view, q);
        require(apart(q, given) < 1e-4, "a view goes back to the runtime's");
    }
    // One gaze: from the head the runtime gave to the world, and into the pixels of the view DCS draws.
    const Vec look{0.3, -0.2, -0.93};
    const Vec world = lead::rotate(head, look);
    const auto same = [](const Vec& a, const float v[3]) { return lead::length(a - Vec{v[0], v[1], v[2]}) < 1e-6; };
    float v[3] = {0.3F, -0.2F, -0.93F};
    block::in_head_to_drawn(e, v);
    require(same(lead::rotate(lead::conjugate(drawn), world), v), "a gaze in the axes of the turned views");
    for (std::uint32_t eye = 0; eye < 2; ++eye) {
        const Quat given = lead::multiply(head, eyes[eye]), turned = lead::multiply(drawn, eyes[eye]);
        const Vec in_eye = lead::rotate(lead::conjugate(given), world);
        float g[3] = {static_cast<float>(in_eye.x), static_cast<float>(in_eye.y), static_cast<float>(in_eye.z)};
        block::in_eye_to_drawn(e, eye, g);
        require(same(lead::rotate(lead::conjugate(turned), world), g), "a gaze in the drawn eye's axes");
    }
}

// A reader on another thread gets a whole entry or none.
void block_torn_reads() {
    static block::Block b{};
    block::start_session(&b, 42, block::modes::on);
    std::atomic<bool> stop{false};
    std::atomic<std::int64_t> newest{0};
    std::atomic<int> found{0}, torn{0}, missed{0};
    std::thread reader([&] {
        block::Entry e{};
        while (!stop.load()) {
            const std::int64_t t = newest.load(std::memory_order_acquire);
            if (t == 0) {
                continue;
            }
            const bool have = block::find(&b, t, e);
            // Only a writer that went round the whole ring meanwhile may take the entry away.
            if (!have) {
                missed += newest.load(std::memory_order_acquire) - t < 15 ? 1 : 0;
                continue;
            }
            ++found;
            const float want = static_cast<float>(t % 1000);
            for (const float f : {e.degrees, e.turn[0], e.turn[3], e.eyeTurn[0][0], e.eyeTurn[1][3], e.leadMs, e.speedDegS}) {
                torn += f != want ? 1 : 0;
            }
        }
    });
    block::Entry in{};
    // On a busy PC the reader may get its first turn late: until it has read something, within reason.
    for (std::int64_t t = 1; t <= 2'000'000 || (found < 1000 && t <= 1'000'000'000); ++t) {
        in.displayTime = t;
        const float f = static_cast<float>(t % 1000);
        in.degrees = in.leadMs = in.speedDegS = f;
        for (int i = 0; i < 4; ++i) {
            in.turn[i] = in.eyeTurn[0][i] = in.eyeTurn[1][i] = f;
        }
        block::publish(&b, in);
        newest.store(t, std::memory_order_release);
    }
    stop = true;
    reader.join();
    require(found > 0 && torn == 0 && missed == 0, "found " + std::to_string(found) + ", torn " + std::to_string(torn) + ", missed " + std::to_string(missed));
}

void block_by_name() {
    const std::wstring suffix = L"_edge_lead_tests_" + std::to_wstring(GetCurrentProcessId());
    block::Mapping reader, writer;
    require(reader.open(suffix.c_str()) && writer.open(suffix.c_str()), "both sides open the name");
    block::Entry in{}, out{};
    in.displayTime = 77;
    require(!block::find(reader.get(), 77, out), "a reader that came first finds nothing");
    block::start_session(writer.get(), GetCurrentProcessId(), block::modes::on);
    block::publish(writer.get(), in);
    require(block::find(reader.get(), 77, out) && reader.get()->writerPid == GetCurrentProcessId(), "and then what the writer wrote");
}
} // namespace

int main() {
    int failed = 0;
    const std::pair<const char*, void (*)()> tests[] = {
        {"still head", still_head}, {"steady turn", steady_turn}, {"calm settings", calm_leaves_slow_looks},
        {"predicting runtime", predicting_runtime}, {"fixed horizon", fixed_horizon}, {"brake from the horizon", brake_from_the_horizon},
        {"stop and cap", stop_and_cap}, {"one answer per time", one_answer_per_time},
        {"asked for now", asked_for_now}, {"not ready", not_ready}, {"recentre and gap", recentre_and_gap}, {"bad poses", bad_poses},
        {"announced recentre", announced_recentre}, {"silent recentre", silent_recentre}, {"strip and stats", strip_and_stats},
        {"light and settings", light_and_settings_live}, {"noise guard", noise_guard}, {"new session", new_session},
        {"geometry", geometry}, {"reference", reference}, {"block: absent", block_absent}, {"block: ring", block_ring},
        {"block: undo", block_undo}, {"block: torn reads", block_torn_reads}, {"block: by name", block_by_name},
    };
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "ok    " << name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cout << "FAIL  " << name << ": " << error.what() << '\n';
        }
    }
    return failed == 0 ? 0 : 1;
}
