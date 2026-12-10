#pragma once
// DCS Control (0210): free cadence's slots (`[ofxr] free_cadence_slots=1`, under free_cadence=1).
//
// Free cadence (0160) releases the application as soon as a frame ends and tells each frame the first refresh its
// successor can be ready for. Real frame k is then shown at its told time t_k, which lies a whole number of periods
// after t_{k-1} while its content time u_k (when the application was released for it) does not: the latency
// t_k - u_k jumps by up to a period from frame to frame, and the world moves in uneven steps (A2's judder; the model's
// per-refresh content step sd 2.3 -> 3.2 ms). Today's hold avoids it by holding the application to the grid, which is
// the fps free cadence wins back.
//
// Here every refresh shows content on one smooth line instead: slot i of the pair (k-1, k) - the refresh
// t_{k-1} + i period, i = 1..N, the slot at t_k included - shows content time x_i = d_i - L, with the latency L
// moved at most `rate` per slot and kept inside the pair's band [t_k - u_k, t_{k-1} + period - u_{k-1}] (the slot at
// t_k shows no content past u_k and the first no content before u_{k-1}: nothing outside the pair, so the readiness
// of the told chain is unchanged), `margin` inside it where the band allows, and at most `cap` above its bottom (the
// latency bound). A slot is then a synthetic of the pair at f = (x - u_{k-1}) / (u_k - u_{k-1}), the real frame k
// where x lies within `eps` of u_k (no synthesis), or the real frame k-1 again within `eps_previous` of u_{k-1}.
// The slot at t_k is a synthetic where it is not the real frame: one synthesis more per real frame than 0160.
// (Config::ofxr_shape: a real frame decided for any other slot is drawn as a synthetic at fraction 0 or 1.)
//
// A late frame: OFXR decides a pair's slots when the frame ends (its synthesis is queued there), before the GPU
// says whether it is late. The caller passes the slots it expects lost (`skip`, expected_skip: the frame's end on
// the display timeline plus its GPU tail and the synthesis queued ahead, against t_{k-1} + period - margin); the
// controller runs over N + skip slots and returns the last N, which the presenter shows no earlier than planned.
//
// Header only, free of Windows, D3D and OpenXR; times in nanoseconds; content times (u) and display times (t, d)
// may be on two timelines: L carries their offset, only differences are taken. The model is tools/fgpace/slots.py
// (Controller), decision for decision (tools/fgpace/compare_replay.py).
#include <algorithm>
#include <cstdint>

namespace xrfg::latency::free_slots {

using Ns = std::int64_t;

enum class Kind : std::uint8_t {
    synthetic = 1,      // a synthetic of the pair at `fraction`
    real_previous = 2,  // the real frame k-1 again
    real_current = 3,   // the real frame k as it is
};

struct Slot {
    Ns display{};   // the slot's display time (nominal: t_{k-1} + (skip + i) period)
    Ns content{};   // the content time it shows
    Kind kind{Kind::synthetic};
    float fraction{};  // (content - u_{k-1}) / (u_k - u_{k-1}), 0..1
};

// Defaults: the model's winner (tools/fgpace/slots_search.py, variant g0.5_0_e1_c10_t3_o on the pilot's and the
// rig's flights at margins 0.10 and 0.15; patch 0210's header has the table).
struct Config {
    Ns rate{500'000};          // the most L moves per slot
    Ns margin{0};              // L kept this far inside the band where it allows
    Ns eps{1'000'000};         // a slot within this of u_k shows the real frame k
    Ns eps_previous{0};        // within this of u_{k-1}: the real frame k-1 again
    Ns cap{10'000'000};        // the band's top at most this above its bottom (-1: none)
    Ns pull{-1};               // L's target: the band's bottom + pull (-1: L stays while the band allows)
    // OFXR's shape: the presenter shows a pair's slots as its synthetics and then its current image, so only the
    // last slot can show a real frame as is. A real frame decided for an earlier slot (or the real frame k-1 for
    // the last) is drawn as a synthetic at fraction 0 or 1 (its content stays u_{k-1} or u_k: the same picture,
    // one synthesis more); a pair of one slot is always its synthetic (presented alone, the current image unshown).
    bool ofxr_shape{true};
};

// floor(v / 2), for any sign (the model's v // 2).
[[nodiscard]] constexpr Ns half(Ns v) noexcept { return v >= 0 ? v / 2 : -((-v + 1) / 2); }

[[nodiscard]] constexpr Ns ceil_div(Ns value, Ns divisor) noexcept {
    return value <= 0 ? -((-value) / divisor) : (value + divisor - 1) / divisor;
}

// The slots a frame is expected to lose: it is expected ready (its first synthetic submittable) at `ready_display`
// on the display timeline; the pair's first slot t_{k-1} + period needs it by t_{k-1} + period - margin.
[[nodiscard]] constexpr std::uint32_t expected_skip(Ns ready_display, Ns told_previous, Ns period,
                                                    Ns margin) noexcept {
    const Ns deadline = told_previous + period - margin;
    if (period <= 0 || ready_display <= deadline) {
        return 0;
    }
    return static_cast<std::uint32_t>(ceil_div(ready_display - deadline, period));
}

// A frame's content time u, when the application was released to start it (the model's u_k: frame k starts, its waits
// over). A frame no xrEndFrame hold released - one free cadence planned, or the first after one - is released at its
// xrWaitFrame's return, after the planner's hold (`free_release`, steady ns): free cadence holds no xrEndFrame, so the
// hold's release (`hold_release`: application_released_at) stands still while it runs. Taken as it was, every free
// frame after the first carried the same one, no pair after the first was placeable (u_k == u_{k-1}) and the slots
// ran one pair per engagement (flight 2026-12-08, arm a2slots_a2_b: four records 42 a=1 in seven minutes); the
// readiness latency, a synthetic's measured fraction and the release offset guard read it stale too. The layer sets
// application_released_at to this at the frame's xrEndFrame, so ProjectionSnapshot::released_at_ns carries it.
// A frame adaptive cadence held (after a held one): the hold's release, as before. 0: not known.
[[nodiscard]] constexpr Ns frame_content(Ns hold_release, Ns free_release) noexcept {
    return free_release > 0 ? free_release : hold_release;
}

// A pair the controller can place: both content times known, the newer after the older.
[[nodiscard]] constexpr bool placeable(Ns u0, Ns u1) noexcept { return u0 > 0 && u1 > u0; }

class Controller {
public:
    static constexpr std::uint32_t kMaxSlots = 16;

    explicit Controller(Config config = {}) noexcept : config_(config) {}

    [[nodiscard]] const Config& config() const noexcept { return config_; }
    // Scene change, stop, fallback: L starts over at the next pair's band.
    void reset() noexcept { has_latency_ = false; }
    [[nodiscard]] bool started() const noexcept { return has_latency_; }
    [[nodiscard]] Ns latency() const noexcept { return latency_; }
    // DCS Control (0219): the last pair's band bottom (t_k - u_k): L above it is the latency the slots add to the
    // real frame's own (record 42 logs L less it; L itself mixes the two timelines).
    [[nodiscard]] Ns band_bottom() const noexcept { return band_bottom_; }

    // The pair (u0 shown at t0, u1 told for t0 + (count + skip) period): writes `count` slots (the slots after the
    // `skip` expected lost) to out[0..count) and returns how many are synthetics. count <= kMaxSlots (more are not
    // written); any skip (its slots are computed, not written).
    std::uint32_t pair(Ns u0, Ns t0, Ns u1, std::uint32_t count, std::uint32_t skip, Ns period,
                       Slot* out) noexcept {
        count = std::min(count, kMaxSlots);
        const std::uint32_t n = count + skip;
        const Ns t1 = t0 + static_cast<Ns>(n) * period;
        const Ns lo = t1 - u1;
        band_bottom_ = lo; // DCS Control (0219)
        Ns hi = t0 + period - u0;
        if (config_.cap >= 0) {
            hi = std::min(hi, lo + config_.cap);
        }
        if (!has_latency_) {
            latency_ = lo + half(hi - lo);
            has_latency_ = true;
        }
        Ns target = 0;
        if (hi >= lo) {
            const Ns m = std::min(config_.margin, half(hi - lo));
            const Ns base = config_.pull < 0 ? latency_ : lo + config_.pull;
            target = std::min(std::max(base, lo + m), hi - m);
        } else {
            target = lo + half(hi - lo);
        }
        Ns latency = latency_;
        std::uint32_t synthetics = 0;
        for (std::uint32_t i = 1; i <= n; ++i) {
            const Ns d = t0 + static_cast<Ns>(i) * period;
            if (target > latency) {
                latency = std::min(target, latency + config_.rate);
            } else if (target < latency) {
                latency = std::max(target, latency - config_.rate);
            }
            latency = std::min(std::max(latency, d - u1), d - u0);
            if (i <= skip) {
                continue;  // expected lost: computed, not shown
            }
            Slot& slot = out[i - 1 - skip];
            const Ns x = d - latency;
            slot.display = d;
            if (x >= u1 - config_.eps) {
                slot.content = u1;
                slot.kind = Kind::real_current;
                slot.fraction = 1.0F;
            } else if (x <= u0 + config_.eps_previous) {
                slot.content = u0;
                slot.kind = Kind::real_previous;
                slot.fraction = 0.0F;
            } else {
                slot.content = x;
                slot.kind = Kind::synthetic;
                slot.fraction = u1 > u0 ? static_cast<float>(static_cast<double>(x - u0) /
                                                             static_cast<double>(u1 - u0))
                                        : 1.0F;
                ++synthetics;
            }
        }
        latency_ = latency;
        if (config_.ofxr_shape) {
            const std::uint32_t shown = count;
            synthetics = 0;
            for (std::uint32_t i = 0; i < shown; ++i) {
                Slot& slot = out[i];
                if (slot.kind != Kind::synthetic &&
                    !(i + 1 == shown && shown > 1 && slot.kind == Kind::real_current)) {
                    slot.kind = Kind::synthetic;
                }
                synthetics += slot.kind == Kind::synthetic ? 1U : 0U;
            }
        }
        return synthetics;
    }

private:
    Config config_;
    Ns latency_{};
    Ns band_bottom_{}; // DCS Control (0219)
    bool has_latency_{};
};

}  // namespace xrfg::latency::free_slots
