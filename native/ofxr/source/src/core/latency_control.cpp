#include "xrfg/latency_control.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace xrfg::latency {
namespace {

// Rounds to the nearest whole number of periods, halves away from zero.
[[nodiscard]] Nanoseconds round_periods(Nanoseconds value, Nanoseconds period) noexcept {
    if (period <= 0) {
        return 0;
    }
    const Nanoseconds half = period / 2;
    return value >= 0 ? (value + half) / period : -((-value + half) / period);
}

} // namespace

TripleReleaseWindow observe_triple_release(
    TripleReleaseTuner& tuner, Nanoseconds period, bool late) noexcept {
    TripleReleaseWindow report{};
    if (period <= 0) {
        return report;
    }
    if (late) {
        ++tuner.window_late;
    }
    if (++tuner.window_frames < TripleReleaseTuner::kWindowFrames) {
        return report;
    }
    const std::uint32_t late_count = tuner.window_late;
    const std::uint32_t unwritten = tuner.window_unwritten;
    tuner.window_frames = 0;
    tuner.window_late = 0;
    tuner.window_unwritten = 0;
    auto& delay = tuner.delay;
    auto& ceiling = tuner.ceiling;
    if (ceiling < 0) {
        ceiling = period * 2;
    }
    if (late_count >= 2) {
        // Only a delay can be blamed. Frames that are late with none applied
        // are the title's own and say nothing about where the ceiling goes.
        if (delay > 0) {
            tuner.last_failure = delay;
            ceiling = std::max<Nanoseconds>(0, delay - TripleReleaseTuner::kBackoffStep);
            delay = ceiling;
            tuner.hold = tuner.backoff;
            tuner.backoff = std::min(
                tuner.backoff * 2, TripleReleaseTuner::kMaxHoldWindows);
        }
    } else if (late_count == 0) {
        if (tuner.last_failure >= 0 && delay >= tuner.last_failure) {
            // On time where it failed before: the room has grown.
            tuner.backoff = TripleReleaseTuner::kBaseHoldWindows;
            tuner.last_failure = -1;
        }
        if (delay < ceiling) {
            delay = std::min(ceiling, delay + TripleReleaseTuner::kRaiseStep);
        } else if (tuner.hold > 0) {
            --tuner.hold;
        } else {
            // Also from a zero ceiling: being pushed all the way down once
            // must not cost the rest of the session.
            ceiling = std::min(period * 2, ceiling + TripleReleaseTuner::kRaiseStep);
            delay = ceiling;
        }
    }
    report.closed = true;
    report.delay = delay;
    report.ceiling = ceiling;
    report.late = late_count;
    report.unwritten = unwritten;
    report.hold = tuner.hold;
    return report;
}

TripleReleaseWindow observe_triple_slack(
    TripleReleaseTuner& tuner, Nanoseconds period, Nanoseconds slack) noexcept {
    TripleReleaseWindow report{};
    if (period <= 0) {
        return report;
    }
    if (slack < 0) {
        ++tuner.window_late;
    }
    tuner.slack[tuner.window_frames % TripleReleaseTuner::kWindowFrames] = slack;
    if (++tuner.window_frames < TripleReleaseTuner::kWindowFrames) {
        return report;
    }
    const std::uint32_t late_count = tuner.window_late;
    const std::uint32_t unwritten = tuner.window_unwritten;
    tuner.window_frames = 0;
    tuner.window_late = 0;
    tuner.window_unwritten = 0;
    auto sorted = tuner.slack;
    std::sort(sorted.begin(), sorted.end());
    const Nanoseconds low = sorted[1];
    auto& delay = tuner.delay;
    auto& ceiling = tuner.ceiling;
    if (ceiling < 0) {
        ceiling = period * 2;
    }
    if (low < 0) {
        // Two or more frames written after their hand-over. Only a delay
        // can be given back; with none, the lateness is the title's own.
        if (delay > 0) {
            tuner.last_failure = delay;
            const Nanoseconds back = std::max(
                TripleReleaseTuner::kBackoffStep, kSlackMargin - low);
            ceiling = std::max<Nanoseconds>(0, delay - back);
            delay = ceiling;
            tuner.hold = tuner.backoff;
            tuner.backoff = std::min(
                tuner.backoff * 2, TripleReleaseTuner::kMaxHoldWindows);
        }
    } else if (low >= kSlackMargin) {
        if (tuner.last_failure >= 0 && delay >= tuner.last_failure) {
            tuner.backoff = TripleReleaseTuner::kBaseHoldWindows;
            tuner.last_failure = -1;
        }
        // Delaying the release moves the frame's readiness later by at most
        // the same amount, so what is left above the margin is what can be
        // taken - a step at a time.
        const Nanoseconds raise = std::min(kMaxSlackRaise, low - kSlackMargin);
        if (raise > 0) {
            if (delay < ceiling) {
                delay = std::min(ceiling, delay + raise);
            } else if (tuner.hold > 0) {
                --tuner.hold;
            } else {
                ceiling = std::min(period * 2, ceiling + raise);
                delay = ceiling;
            }
        }
    }
    report.closed = true;
    report.delay = delay;
    report.ceiling = ceiling;
    report.late = late_count;
    report.unwritten = unwritten;
    report.hold = tuner.hold;
    report.slack_valid = true;
    report.slack_low = low;
    report.slack_median = sorted[sorted.size() / 2];
    return report;
}

void SubmissionTally::add(
    SubmissionKind kind, Nanoseconds wait_to_submit, Nanoseconds threshold) noexcept {
    const auto index = static_cast<std::size_t>(kind);
    if (index >= kSubmissionKinds) {
        return;
    }
    ++frames[index];
    if (submission_late(wait_to_submit, threshold)) {
        ++late[index];
    }
    worst = std::max(worst, wait_to_submit);
    if (kind == SubmissionKind::gen1) {
        worst_gen1 = std::max(worst_gen1, wait_to_submit);
    }
}

Nanoseconds lead_slack_with_lateness(
    Nanoseconds written_slack,
    Nanoseconds wait_to_submit,
    Nanoseconds threshold) noexcept {
    if (!submission_late(wait_to_submit, threshold)) {
        return written_slack;
    }
    return std::min(written_slack, threshold - wait_to_submit);
}

LateFrameSkipController::LateFrameSkipController(LateSkipConfig config) noexcept
    : config_(config), dwell_(config.min_dwell) {
    if (config_.window_frames == 0) {
        config_.window_frames = 1;
    }
}

void LateFrameSkipController::reset() noexcept {
    active_ = false;
    window_frames_ = 0;
    window_late_ = 0;
    window_ready_ = 0;
    good_windows_ = 0;
    entered_at_ = 0;
    left_at_ = -1;
    dwell_ = config_.min_dwell;
}

LateSkipStep LateFrameSkipController::observe_leader(
    Nanoseconds now, bool late) noexcept {
    if (active_) {
        // A first synthetic made while the skip is on (a frame prepared just
        // before it engaged) says nothing about the skip.
        return {};
    }
    window_late_ += late ? 1U : 0U;
    if (++window_frames_ < config_.window_frames) {
        return {};
    }
    return close_window(now);
}

LateSkipStep LateFrameSkipController::observe_skipped(
    Nanoseconds now, bool would_be_ready) noexcept {
    if (!active_) {
        return {};
    }
    window_ready_ += would_be_ready ? 1U : 0U;
    if (++window_frames_ < config_.window_frames) {
        return {};
    }
    return close_window(now);
}

LateSkipStep LateFrameSkipController::close_window(Nanoseconds now) noexcept {
    LateSkipStep step{};
    step.window_closed = true;
    step.window_late = window_late_;
    step.window_ready = window_ready_;
    window_frames_ = 0;
    window_late_ = 0;
    window_ready_ = 0;
    if (!active_) {
        if (step.window_late >= config_.enter_late) {
            // Back within the flap window of leaving: the room it left on
            // did not last, so it stays longer this time.
            if (left_at_ >= 0 && now - left_at_ < config_.flap_window) {
                dwell_ = std::min(dwell_ * 2, config_.max_dwell);
            } else {
                dwell_ = config_.min_dwell;
            }
            active_ = true;
            entered_at_ = now;
            good_windows_ = 0;
            step.transition = LateSkipTransition::entered;
        }
    } else {
        good_windows_ = step.window_ready >= config_.exit_ready
            ? good_windows_ + 1
            : 0;
        if (good_windows_ >= config_.exit_windows &&
            now - entered_at_ >= dwell_) {
            active_ = false;
            left_at_ = now;
            good_windows_ = 0;
            step.transition = LateSkipTransition::left;
        }
    }
    step.dwell = dwell_;
    return step;
}

SynthesisGpuSplit split_synthesis_gpu_time(
    std::uint64_t pack_microseconds,
    std::uint64_t optical_flow_microseconds,
    std::uint64_t composition_microseconds,
    std::uint64_t total_microseconds,
    bool flow_on_queue) noexcept {
    SynthesisGpuSplit split{};
    const std::uint64_t staged = pack_microseconds + composition_microseconds;
    if (flow_on_queue || (staged == 0 && optical_flow_microseconds == 0)) {
        split.shader = static_cast<Nanoseconds>(total_microseconds) * 1000;
        // DCS Control (0275): a prime's pack and flow stay at 1X.
        const std::uint64_t kept = flow_on_queue
            ? std::min(total_microseconds, pack_microseconds + optical_flow_microseconds) : 0U;
        split.freed_at_one = static_cast<Nanoseconds>(total_microseconds - kept) * 1000;
        return split;
    }
    split.shader = static_cast<Nanoseconds>(staged) * 1000;
    split.freed_at_one = split.shader;
    split.optical_flow_wait = static_cast<Nanoseconds>(optical_flow_microseconds) * 1000;
    return split;
}

std::size_t display_time_mode(
    std::uint32_t frames_per_application_frame,
    bool deep_pipeline,
    std::uint32_t triple_depth_slots) noexcept {
    if (frames_per_application_frame > 2) {
        // DCS VR Control (0007): 3X has a deeper pipeline of its own.
        // DCS VR Control (0008): by the slots taken, none being 3X's own.
        if (!deep_pipeline || triple_depth_slots == 0) {
            return 2;
        }
        // DCS VR Control (0009): up to four slots, modes 3 to 6.
        return 2U + std::min(triple_depth_slots, TripleDepth::kMaxSlots);
    }
    return deep_pipeline ? 1 : 0;
}

bool retime_display_time_correction(DisplayTimeCorrector& corrector, Nanoseconds period) noexcept {
    if (period <= 0) {
        return false;
    }
    if (corrector.last_period <= 0) {
        corrector.last_period = period;
        return false;
    }
    if (!display_period_changed(corrector.last_period, period)) {
        return false;
    }
    corrector.correction = period * std::clamp(
        round_periods(corrector.correction, corrector.last_period),
        Nanoseconds{0}, DisplayTimeCorrector::kMaxPeriods);
    corrector.last_period = period;
    restart_display_time_learning(corrector);
    return true;
}

DisplayTimeStep observe_presented(
    DisplayTimeCorrector& corrector,
    Nanoseconds residual,
    Nanoseconds period) noexcept {
    DisplayTimeStep step{};
    step.before = corrector.correction;
    step.after = corrector.correction;
    if (period <= 0) {
        return step;
    }
    if (retime_display_time_correction(corrector, period)) {
        step.after = corrector.correction;
        step.changed = step.after != step.before;
        return step;
    }
    if (corrector.skip > 0) {
        --corrector.skip;
        return step;
    }
    corrector.window[corrector.count++] = residual;
    if (corrector.count < corrector.window.size()) {
        return step;
    }
    auto sorted = corrector.window;
    std::sort(sorted.begin(), sorted.end());
    corrector.count = 0;
    const std::size_t n = sorted.size();
    step.window_closed = true;
    step.median = sorted[n / 2];
    step.spread = sorted[(n * 9) / 10] - sorted[n / 10];
    if (step.spread > period / 2) {
        // The frames do not agree on where they land: a stall, a menu, a
        // switch. Nothing to learn from this window.
        corrector.pending_step = 0;
        return step;
    }
    const Nanoseconds periods = round_periods(step.median, period);
    if (periods == 0) {
        corrector.pending_step = 0;
        corrector.learned[corrector.mode] = corrector.correction;
        return step;
    }
    if (corrector.pending_step != periods) {
        // Once is not enough: the next window has to ask for the same step.
        corrector.pending_step = periods;
        return step;
    }
    corrector.pending_step = 0;
    const Nanoseconds moved = std::clamp(
        corrector.correction + periods * period,
        Nanoseconds{0},
        DisplayTimeCorrector::kMaxPeriods * period);
    if (moved != corrector.correction) {
        corrector.correction = moved;
        corrector.skip = DisplayTimeCorrector::kSettleSamples;
        step.changed = true;
    }
    step.after = corrector.correction;
    return step;
}

Nanoseconds rebase_display_time_correction(
    DisplayTimeCorrector& corrector,
    std::size_t new_mode,
    Nanoseconds old_virtual_period,
    Nanoseconds new_virtual_period,
    Nanoseconds period) noexcept {
    new_mode = std::min(new_mode, DisplayTimeCorrector::kModes - 1);
    static_cast<void>(retime_display_time_correction(corrector, period));
    if (corrector.learned[new_mode] >= 0) {
        corrector.correction = corrector.learned[new_mode];
    } else if (old_virtual_period > 0 && new_virtual_period > 0 && period > 0) {
        // Whatever the application adds by pipelining its own frames scales
        // with its period; whole periods either way.
        const long double scaled =
            static_cast<long double>(corrector.correction) *
            static_cast<long double>(new_virtual_period) /
            static_cast<long double>(old_virtual_period);
        const Nanoseconds periods = static_cast<Nanoseconds>(
            std::llround(scaled / static_cast<long double>(period)));
        corrector.correction = std::clamp(
            periods * period, Nanoseconds{0},
            DisplayTimeCorrector::kMaxPeriods * period);
    }
    corrector.mode = new_mode;
    corrector.count = 0;
    corrector.pending_step = 0;
    corrector.skip = DisplayTimeCorrector::kSettleSamples;
    return corrector.correction;
}

void restart_display_time_learning(DisplayTimeCorrector& corrector) noexcept {
    corrector.learned.fill(-1);
    corrector.count = 0;
    corrector.pending_step = 0;
    corrector.skip = DisplayTimeCorrector::kSettleSamples;
}

Nanoseconds rebase_display_time_for_depth(
    DisplayTimeCorrector& corrector,
    std::size_t new_mode,
    std::int32_t slots_added,
    Nanoseconds period) noexcept {
    new_mode = std::min(new_mode, DisplayTimeCorrector::kModes - 1);
    if (period <= 0) {
        period = corrector.last_period;
    }
    static_cast<void>(retime_display_time_correction(corrector, period));
    if (corrector.learned[new_mode] >= 0) {
        corrector.correction = corrector.learned[new_mode];
    } else if (period > 0) {
        corrector.correction = std::clamp(
            corrector.correction + static_cast<Nanoseconds>(slots_added) * period,
            Nanoseconds{0},
            DisplayTimeCorrector::kMaxPeriods * period);
    }
    corrector.mode = new_mode;
    corrector.count = 0;
    corrector.pending_step = 0;
    corrector.skip = DisplayTimeCorrector::kSettleSamples;
    return corrector.correction;
}

AdaptiveFrameGenController::AdaptiveFrameGenController(AdaptiveConfig config) noexcept
    : config_(config),
      downshift_window_(config.downshift_window),
      probe_interval_(config.probe_interval) {}

void AdaptiveFrameGenController::start(std::uint32_t mode, Nanoseconds now) noexcept {
    mode_ = mode > 2 ? 3U : 2U;
    last_switch_ = now;
    last_downshift_ = -1;
    downshift_window_ = config_.downshift_window;
    frame_count_ = 0;
    frame_next_ = 0;
    latency_count_ = 0;
    latency_next_ = 0;
    late_count_ = 0;
    late_next_ = 0;
    late_leader_filled_ = 0;
    late_leader_next_ = 0;
    // 0007: a probe is due one interval after a start in 3X.
    probing_ = false;
    probe_started_ = -1;
    probe_interval_ = config_.probe_interval;
    next_probe_at_ = now + probe_interval_;
    quiet_until_ = -1; // 0009
    // DCS Control (0047): a start (a manual choice, a scene change) owes
    // nothing to the switches before it.
    backoff_level_ = 0;
    backoff_at_ = now;
    backoff_switch_at_ = -1;
    backoff_switch_to_ = mode_;
}

std::uint32_t AdaptiveFrameGenController::backoff_cap() const noexcept {
    // DCS Control (0047): 3 for 5 s doubled up to 40 s.
    std::uint32_t cap = 0;
    Nanoseconds hold = config_.min_dwell;
    while (hold > 0 && hold < config_.max_hold && cap < 16) {
        hold *= 2;
        ++cap;
    }
    return cap;
}

std::uint32_t AdaptiveFrameGenController::backoff_level(Nanoseconds now) const noexcept {
    // DCS Control (0047): one level off per backoff_decay since the last
    // reversal (or the last decay step a switch took).
    if (backoff_level_ == 0 || config_.backoff_decay <= 0 || now <= backoff_at_) {
        return backoff_level_;
    }
    const Nanoseconds steps = (now - backoff_at_) / config_.backoff_decay;
    return steps >= static_cast<Nanoseconds>(backoff_level_)
        ? 0U
        : backoff_level_ - static_cast<std::uint32_t>(steps);
}

Nanoseconds AdaptiveFrameGenController::hold(Nanoseconds now) const noexcept {
    // DCS Control (0047): min_dwell doubled per level, at most max_hold
    // (never below min_dwell).
    Nanoseconds hold = config_.min_dwell;
    const std::uint32_t level = backoff_level(now);
    for (std::uint32_t i = 0; i < level && hold < config_.max_hold; ++i) {
        hold *= 2;
    }
    return std::max(config_.min_dwell, std::min(hold, std::max(config_.max_hold, config_.min_dwell)));
}

void AdaptiveFrameGenController::scene_changed(Nanoseconds now) noexcept {
    // DCS VR Control (0009): see the declaration.
    const std::uint32_t mode = mode_;
    start(mode, now);
    quiet_until_ = now + config_.scene_settle;
    // The dwell is behind it: the ordinary rules decide from quiet_until_.
    last_switch_ = quiet_until_ - std::max(config_.min_dwell, config_.settle);
    next_probe_at_ = quiet_until_ + config_.scene_probe_delay;
}

void AdaptiveFrameGenController::add_late_leaders(
    Nanoseconds at, std::uint32_t count) noexcept {
    if (count == 0) {
        return;
    }
    late_leader_at_[late_leader_next_] = at;
    late_leader_count_[late_leader_next_] = count;
    late_leader_next_ = (late_leader_next_ + 1) % kLateEvents;
    late_leader_filled_ = std::min(late_leader_filled_ + 1, kLateEvents);
}

void AdaptiveFrameGenController::add_frame(
    Nanoseconds at, Nanoseconds cpu, Nanoseconds gpu) noexcept {
    if (cpu < 0) {
        return;
    }
    // DCS VR Control (0005): a stall is not a rate; see AdaptiveConfig.
    if (cpu > config_.stall || gpu > config_.stall) {
        return;
    }
    frame_at_[frame_next_] = at;
    cpu_[frame_next_] = cpu;
    gpu_[frame_next_] = gpu < 0 ? -1 : gpu;
    frame_next_ = (frame_next_ + 1) % kWorkSamples;
    frame_count_ = std::min(frame_count_ + 1, kWorkSamples);
}

void AdaptiveFrameGenController::add_latency(
    Nanoseconds at, Nanoseconds latency) noexcept {
    if (latency < 0 || latency > config_.stall) {
        return;
    }
    latency_at_[latency_next_] = at;
    latency_[latency_next_] = latency;
    latency_next_ = (latency_next_ + 1) % kWorkSamples;
    latency_count_ = std::min(latency_count_ + 1, kWorkSamples);
}

void AdaptiveFrameGenController::add_late(Nanoseconds at, std::uint32_t count) noexcept {
    if (count == 0) {
        return;
    }
    // DCS VR Control (0005): an episode, not a count. Anchored at its first
    // miss rather than extended by each one, so misses that keep coming open
    // a new episode every late_episode_gap.
    if (late_count_ != 0) {
        const Nanoseconds episode =
            late_at_[(late_next_ + kLateEvents - 1) % kLateEvents];
        if (at >= episode && at - episode < config_.late_episode_gap) {
            return;
        }
    }
    late_at_[late_next_] = at;
    late_next_ = (late_next_ + 1) % kLateEvents;
    late_count_ = std::min(late_count_ + 1, kLateEvents);
}

namespace {

// Nearest-rank p90 of the first n values (sorted in place); -1 for none.
[[nodiscard]] Nanoseconds nearest_rank_p90(
    std::array<Nanoseconds, 512>& values, std::size_t n) noexcept {
    if (n == 0) {
        return -1;
    }
    std::sort(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(n));
    const std::size_t rank = (n * 9 + 9) / 10; // ceil(0.9 n)
    return values[std::max<std::size_t>(rank, 1) - 1];
}

// DCS VR Control (0007): the median of values already sorted by
// nearest_rank_p90; -1 for none.
[[nodiscard]] Nanoseconds sorted_median(
    const std::array<Nanoseconds, 512>& values, std::size_t n) noexcept {
    return n == 0 ? -1 : values[(n - 1) / 2];
}

} // namespace

AdaptiveStats AdaptiveFrameGenController::stats(
    Nanoseconds now, Nanoseconds span) const noexcept {
    return stats_between(
        std::max(now - span, last_switch_ + config_.settle), now);
}

AdaptiveStats AdaptiveFrameGenController::stats_between(
    Nanoseconds from, Nanoseconds now) const noexcept {
    static_assert(kWorkSamples == 512);
    // DCS VR Control (0009): nothing from a scene's settle.
    from = std::max(from, quiet_until_);
    AdaptiveStats result{};
    const auto inside = [&](Nanoseconds at) { return at > from && at <= now; };
    std::array<Nanoseconds, kWorkSamples> values{};
    std::size_t n = 0;
    for (std::size_t index = 0; index < latency_count_; ++index) {
        if (inside(latency_at_[index])) {
            values[n++] = latency_[index];
        }
    }
    result.latency_p90 = nearest_rank_p90(values, n);
    std::array<Nanoseconds, kWorkSamples> cpu{};
    std::array<Nanoseconds, kWorkSamples> gpu{};
    std::size_t cpu_n = 0;
    std::size_t gpu_n = 0;
    n = 0;
    for (std::size_t index = 0; index < frame_count_; ++index) {
        if (!inside(frame_at_[index])) {
            continue;
        }
        ++result.frames;
        cpu[cpu_n++] = cpu_[index];
        if (gpu_[index] >= 0) {
            gpu[gpu_n++] = gpu_[index];
            values[n++] = std::max(cpu_[index], gpu_[index]);
        } else if (result.latency_p90 >= 0) {
            // No GPU figure: the old evidence stands in for it.
            values[n++] = std::max(cpu_[index], result.latency_p90);
        }
    }
    result.gpu_samples = static_cast<std::uint32_t>(gpu_n);
    result.cpu_p90 = nearest_rank_p90(cpu, cpu_n);
    result.gpu_p90 = nearest_rank_p90(gpu, gpu_n);
    result.samples = static_cast<std::uint32_t>(n);
    result.p90 = nearest_rank_p90(values, n);
    result.p50 = sorted_median(values, n); // 0007
    if (result.gpu_p90 >= 0 || result.cpu_p90 >= 0) {
        result.limiter = result.gpu_p90 > result.cpu_p90
            ? AdaptiveLimiter::gpu
            : AdaptiveLimiter::cpu;
    }
    for (std::size_t index = 0; index < late_count_; ++index) {
        if (inside(late_at_[index])) {
            ++result.late;
        }
    }
    for (std::size_t index = 0; index < late_leader_filled_; ++index) {
        if (inside(late_leader_at_[index])) {
            result.late_leaders += late_leader_count_[index];
        }
    }
    return result;
}

AdaptiveDecision AdaptiveFrameGenController::evaluate(
    Nanoseconds now, Nanoseconds period) const noexcept {
    AdaptiveDecision decision{};
    if (period <= 0) {
        return decision;
    }
    const Nanoseconds two_periods = period * 2;
    // DCS VR Control (0009): a new scene settles first.
    const bool quiet = now < quiet_until_;
    if (mode_ > 2) {
        decision.threshold = static_cast<Nanoseconds>(
            config_.downshift_fraction * static_cast<double>(two_periods));
        decision.stats = stats(now, downshift_window_);
        // DCS Control (0047): the back-off's hold (min_dwell at level 0);
        // only this direction waits it out, 3X being the clean shape.
        if (quiet || now - last_switch_ < hold(now) ||
            now - (last_switch_ + config_.settle) < downshift_window_ ||
            (quiet_until_ >= 0 && now - quiet_until_ < downshift_window_)) {
            return decision;
        }
        // Nine frames in ten judged: frames with no evidence at all must not
        // leave the decision to the few that have it.
        if (decision.stats.samples >= config_.min_samples_down &&
            decision.stats.samples * 10 >= decision.stats.frames * 9 &&
            decision.stats.late == 0 &&
            decision.stats.p90 <= decision.threshold) {
            decision.target = 2;
            decision.reason = AdaptiveReason::headroom;
            return decision;
        }
        // DCS VR Control (0007): or try it; see AdaptiveConfig::probe.
        if (config_.probe && now >= next_probe_at_) {
            decision.probe_interval = probe_interval_;
            const AdaptiveStats recent = stats(now, config_.probe_lookback);
            const bool load_fresh = projected_gpu_load_ >= 0.0 &&
                now - projected_gpu_load_at_ <= 2 * kSecond;
            decision.projected_gpu_load = load_fresh ? projected_gpu_load_ : -1.0;
            const bool work_rules_out =
                recent.samples >= config_.min_samples_up && recent.p50 >= 0 &&
                static_cast<double>(recent.p50) >
                    config_.probe_impossible_fraction *
                        static_cast<double>(two_periods);
            const bool gpu_rules_out = load_fresh &&
                projected_gpu_load_ > config_.probe_impossible_gpu_load;
            decision.stats.p50 = recent.p50;
            if (work_rules_out || gpu_rules_out) {
                decision.probe = AdaptiveProbeEvent::skipped;
            } else {
                decision.target = 2;
                decision.reason = AdaptiveReason::probe;
                decision.probe = AdaptiveProbeEvent::started;
            }
        }
        return decision;
    }
    decision.threshold = two_periods;
    decision.stats = stats(now, config_.upshift_window);
    // Missed slots over their own, longer window (0005).
    decision.stats.late = stats(now, config_.upshift_late_window).late;
    // DCS VR Control (0007): a probe is judged on its own window, and fails
    // past min_dwell: what it tried did not work, and every slot it stays
    // costs the user.
    if (probing_) {
        decision.probe_interval = probe_interval_;
        const Nanoseconds judged_from = probe_started_ + config_.probe_settle;
        decision.probe_late = late_episodes_since(judged_from, now);
        // Its own settle, shorter than stats()'s.
        const AdaptiveStats window = stats_between(judged_from, now);
        const bool slow = window.samples >= config_.min_samples_up &&
            window.p90 > two_periods;
        if (decision.probe_late >= config_.probe_fail_episodes || slow) {
            decision.target = 3;
            decision.reason = AdaptiveReason::probe_failed;
            decision.probe = AdaptiveProbeEvent::failed;
            decision.probe_interval = std::min(
                probe_interval_ * 2, config_.probe_max_interval);
            decision.stats.p90 = window.p90;
        } else if (now - probe_started_ >= config_.probe_window) {
            decision.probe = AdaptiveProbeEvent::kept;
            // DCS VR Control (0008): unchanged until the next return to 3X
            // says whether 2X held past flap_window (switched()).
            decision.probe_interval = probe_interval_;
            decision.stats.p90 = window.p90;
        }
        return decision;
    }
    if (quiet || now - last_switch_ < config_.min_dwell) {
        return decision;
    }
    if (decision.stats.late >= config_.upshift_late_episodes) {
        decision.target = 3;
        decision.reason = AdaptiveReason::late;
    } else if (decision.stats.samples >= config_.min_samples_up &&
               decision.stats.p90 > two_periods) {
        decision.target = 3;
        decision.reason = AdaptiveReason::slow;
    }
    return decision;
}

void AdaptiveFrameGenController::switched(
    std::uint32_t to, Nanoseconds now, AdaptiveReason reason) noexcept {
    to = to > 2 ? 3U : 2U;
    // DCS Control (0047): the back-off. The level decays first (whole
    // backoff_decay steps; the part of a step still running carries over),
    // then a return to 3X within reversal_window of the counted switch into
    // 2X raises it and restarts the clean time. Probes are not counted.
    if (to != mode_ && reason != AdaptiveReason::probe &&
        reason != AdaptiveReason::probe_failed) {
        const std::uint32_t decayed = backoff_level(now);
        if (decayed != backoff_level_) {
            backoff_at_ += static_cast<Nanoseconds>(backoff_level_ - decayed) *
                config_.backoff_decay;
            backoff_level_ = decayed;
        }
        if (to == 3 && backoff_switch_at_ >= 0 && backoff_switch_to_ == 2 &&
            now - backoff_switch_at_ < config_.reversal_window) {
            backoff_level_ = std::min(backoff_level_ + 1, backoff_cap());
            backoff_at_ = now;
        } else if (backoff_level_ == 0) {
            backoff_at_ = now;
        }
        backoff_switch_at_ = now;
        backoff_switch_to_ = to;
    }
    if (to == 2 && mode_ > 2) {
        // DCS VR Control (0007): a probe is a trial, not a downshift the
        // headroom rule made: it leaves the headroom rule's flap record
        // (last_downshift_) as it was. DCS VR Control (0008): 0007 cleared
        // it, so an upshift after a probe always found "no recent downshift"
        // and reset a window that real flaps had doubled.
        if (reason == AdaptiveReason::probe) {
            probing_ = true;
            probe_started_ = now;
        } else {
            last_downshift_ = now;
            probing_ = false;
            probe_started_ = -1;
        }
    } else if (to == 3 && mode_ == 2) {
        // DCS VR Control (0008): a return to 3X within flap_window of a
        // probe's start is that probe failing, whether its own window had
        // already declared it kept or not: a burst a few seconds after the
        // window closed flapped exactly as one inside it does. It backs the
        // probe off and leaves the headroom rule's window alone (the probe
        // was not the headroom rule's downshift).
        const bool probe_flap = probe_started_ >= 0 &&
            (probing_ || now - probe_started_ < config_.flap_window);
        if (probe_flap) {
            probe_interval_ = std::min(
                probe_interval_ * 2, config_.probe_max_interval);
        } else {
            if (last_downshift_ >= 0 &&
                now - last_downshift_ < config_.flap_window) {
                downshift_window_ = std::min(
                    downshift_window_ * 2, config_.max_downshift_window);
            } else {
                downshift_window_ = config_.downshift_window;
            }
            // A probe whose 2X held past flap_window succeeded: the interval
            // starts again from the base one.
            if (probe_started_ >= 0) {
                probe_interval_ = config_.probe_interval;
            }
        }
        probing_ = false;
        probe_started_ = -1;
        next_probe_at_ = now + probe_interval_;
    }
    mode_ = to;
    last_switch_ = now;
}

void AdaptiveFrameGenController::probe_kept(Nanoseconds now) noexcept {
    static_cast<void>(now);
    probing_ = false;
    // DCS VR Control (0008): the interval is not reset here. The probe's
    // start is kept, and the next return to 3X decides: within flap_window
    // of it, the probe failed after all; later, it succeeded (switched()).
}

void AdaptiveFrameGenController::probe_skipped(Nanoseconds now) noexcept {
    next_probe_at_ = now + probe_interval_;
}

void AdaptiveFrameGenController::set_projected_gpu_load(
    Nanoseconds at, double load) noexcept {
    projected_gpu_load_ = load;
    projected_gpu_load_at_ = at;
}

std::uint32_t AdaptiveFrameGenController::late_episodes_since(
    Nanoseconds from, Nanoseconds now) const noexcept {
    std::uint32_t episodes = 0;
    for (std::size_t index = 0; index < late_count_; ++index) {
        if (late_at_[index] > from && late_at_[index] <= now) {
            ++episodes;
        }
    }
    return episodes;
}

// ---------------------------------------------------------------------------
// DCS VR Control (0007): blocked intervals.

void BlockedIntervalLog::add(
    std::uint32_t thread, Nanoseconds start, Nanoseconds end) noexcept {
    if (end <= start) {
        return;
    }
    entries_[next_] = Entry{start, end, thread};
    next_ = (next_ + 1) % kCapacity;
    filled_ = std::min(filled_ + 1, kCapacity);
}

void BlockedIntervalLog::reset() noexcept {
    next_ = 0;
    filled_ = 0;
}

namespace {

// Union length of [start, end) pairs, sorted in place.
[[nodiscard]] Nanoseconds union_length(
    std::array<std::pair<Nanoseconds, Nanoseconds>, BlockedIntervalLog::kCapacity>& spans,
    std::size_t n) noexcept {
    std::sort(spans.begin(), spans.begin() + static_cast<std::ptrdiff_t>(n));
    Nanoseconds total = 0;
    Nanoseconds open_start = 0;
    Nanoseconds open_end = -1;
    bool open = false;
    for (std::size_t index = 0; index < n; ++index) {
        const auto [start, end] = spans[index];
        if (!open) {
            open_start = start;
            open_end = end;
            open = true;
        } else if (start <= open_end) {
            open_end = std::max(open_end, end);
        } else {
            total += open_end - open_start;
            open_start = start;
            open_end = end;
        }
    }
    if (open) {
        total += open_end - open_start;
    }
    return total;
}

} // namespace

BlockedSplit BlockedIntervalLog::blocked(
    Nanoseconds from,
    Nanoseconds to,
    std::uint32_t frame_thread,
    Nanoseconds other_until) const noexcept {
    BlockedSplit split{};
    if (to <= from) {
        return split;
    }
    other_until = std::clamp(other_until, from, to);
    std::array<std::pair<Nanoseconds, Nanoseconds>, kCapacity> own{};
    std::array<std::pair<Nanoseconds, Nanoseconds>, kCapacity> all{};
    std::size_t own_n = 0;
    std::size_t all_n = 0;
    for (std::size_t index = 0; index < filled_; ++index) {
        const Entry& entry = entries_[index];
        const bool mine = entry.thread == frame_thread;
        const Nanoseconds limit = mine ? to : other_until;
        const Nanoseconds start = std::max(entry.start, from);
        const Nanoseconds end = std::min(entry.end, limit);
        if (end <= start) {
            continue;
        }
        all[all_n++] = {start, end};
        if (mine) {
            own[own_n++] = {start, end};
        }
    }
    split.own = union_length(own, own_n);
    split.total = union_length(all, all_n);
    return split;
}

// ---------------------------------------------------------------------------
// DCS VR Control (0007): GPU busy time.

void GpuBusyMeter::observe(const GpuBusySample& sample) noexcept {
    if (sample.span <= 0 || sample.process_busy_delta < 0 ||
        sample.adapter_busy_delta < 0) {
        // Counters that went backwards (an adapter reset): start over.
        pending_ = {};
        return;
    }
    pending_.at = sample.at;
    pending_.process_busy_delta += sample.process_busy_delta;
    pending_.adapter_busy_delta += sample.adapter_busy_delta;
    pending_.frames_delta += sample.frames_delta;
    pending_.span += sample.span;
    if (pending_.span < kMinimumSpan) {
        return;
    }
    GpuBusyReading reading{};
    reading.valid = true;
    reading.at = pending_.at;
    const double span = static_cast<double>(pending_.span);
    reading.process_load = static_cast<double>(pending_.process_busy_delta) / span;
    reading.adapter_load = std::max(
        reading.process_load,
        static_cast<double>(pending_.adapter_busy_delta) / span);
    reading.per_frame = pending_.frames_delta == 0
        ? -1
        : pending_.process_busy_delta /
              static_cast<Nanoseconds>(pending_.frames_delta);
    latest_ = reading;
    pending_ = {};
}

GpuBusyReading GpuBusyMeter::fresh(
    Nanoseconds now, Nanoseconds max_age) const noexcept {
    if (!latest_.valid || now - latest_.at > max_age) {
        return {};
    }
    return latest_;
}

double projected_gpu_load_at_double_rate(
    double process_load, double adapter_load) noexcept {
    process_load = std::max(0.0, process_load);
    const double others = std::max(0.0, adapter_load - process_load);
    return others + process_load * 1.5;
}

// ---------------------------------------------------------------------------
// DCS Control (0032): per-frame cadence.

namespace {

// Nearest-rank p90 of the first n values of a cadence window (sorted in
// place); -1 for none.
[[nodiscard]] Nanoseconds cadence_p90(
    std::array<Nanoseconds, CadenceController::kSamples>& values,
    std::size_t n) noexcept {
    if (n == 0) {
        return -1;
    }
    std::sort(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(n));
    const std::size_t rank = (n * 9 + 9) / 10; // ceil(0.9 n)
    return values[std::max<std::size_t>(rank, 1) - 1];
}

[[nodiscard]] Nanoseconds fraction_of(double fraction, Nanoseconds value) noexcept {
    return static_cast<Nanoseconds>(fraction * static_cast<double>(value));
}

} // namespace

CadenceController::CadenceController(CadenceConfig config) noexcept
    : config_(config) {
    if (config_.min_samples == 0) {
        config_.min_samples = 1;
    }
    config_.max_run_three = std::max(config_.max_run_three, config_.min_run_three);
    run_required_ = config_.min_run_three;
}

void CadenceController::start(Nanoseconds now) noexcept {
    level_ = 2;
    run_three_ = 0;
    level_since_ = now;
    last_down_at_ = -1;
    run_required_ = config_.min_run_three;
    sample_count_ = 0;
    sample_next_ = 0;
    late_count_ = 0;
    late_next_ = 0;
    one_fit_since_ = -1;
    one_entered_at_ = -1;
    // Nothing into or out of 1X yet: the spacing does not apply.
    one_allowed_at_ = now;
    backoff_ = 0;
    failed_in_row_ = 0; // DCS Control (0071)
    late_gate_ = false; // DCS Control (0075)
    last_late_at_ = -1;
    three_on_misses_ = false; // DCS Control (0079)
    miss_hold_ = false;
    work_before_three_ = -1; // DCS Control (0098)
    excess_pending_ = false;
    three_excess_ = -1;
    two_from_three_ = false;
}

// DCS Control (0098): CadenceConfig::three_exit_learned.
Nanoseconds CadenceController::three_exit_limit(Nanoseconds period) const noexcept {
    const Nanoseconds two_periods = period * 2;
    const Nanoseconds down = fraction_of(config_.down_fraction, two_periods);
    if (!config_.three_exit_learned) {
        return down;
    }
    if (three_excess_ < 0) {
        return std::max(down, fraction_of(config_.three_exit_plain_fraction, two_periods));
    }
    return std::max(down, std::min(down + three_excess_,
                                   fraction_of(config_.up_fraction, two_periods)));
}

void CadenceController::add_frame(
    Nanoseconds at,
    Nanoseconds cpu,
    Nanoseconds gpu,
    Nanoseconds synthesis) noexcept {
    if (cpu < 0 || cpu > config_.stall || gpu > config_.stall) {
        return;
    }
    samples_[sample_next_] = Sample{at, cpu, gpu < 0 ? -1 : gpu,
                                    synthesis < 0 ? -1 : synthesis};
    sample_next_ = (sample_next_ + 1) % kSamples;
    sample_count_ = std::min(sample_count_ + 1, kSamples);
}

void CadenceController::add_late(Nanoseconds at, std::uint32_t count) noexcept {
    if (count == 0) {
        return;
    }
    // A miss ends the 1X entry test's clean stretch, episode or not.
    one_fit_since_ = -1;
    last_late_at_ = at; // DCS Control (0075)
    if (late_count_ != 0) {
        const Nanoseconds episode =
            late_at_[(late_next_ + kLateEvents - 1) % kLateEvents];
        // DCS Control (0071): 1X's own gap (CadencePreference).
        const Nanoseconds gap = level_ == 1 ? config_.one_late_episode_gap
                                            : config_.late_episode_gap;
        if (at >= episode && at - episode < gap) {
            return;
        }
    }
    late_at_[late_next_] = at;
    late_next_ = (late_next_ + 1) % kLateEvents;
    late_count_ = std::min(late_count_ + 1, kLateEvents);
}

CadenceController::WindowStats CadenceController::window_stats(
    Nanoseconds from, Nanoseconds now) const noexcept {
    WindowStats stats{};
    std::array<Nanoseconds, kSamples> judged{};
    std::array<Nanoseconds, kSamples> cpu{};
    std::array<Nanoseconds, kSamples> gpu_one{};
    std::size_t judged_n = 0;
    std::size_t cpu_n = 0;
    std::size_t gpu_n = 0;
    for (std::size_t index = 0; index < sample_count_; ++index) {
        const Sample& sample = samples_[index];
        if (sample.at <= from || sample.at > now) {
            continue;
        }
        cpu[cpu_n++] = sample.cpu;
        judged[judged_n++] = std::max(sample.cpu, sample.gpu);
        if (sample.gpu >= 0) {
            gpu_one[gpu_n++] = std::max<Nanoseconds>(
                0, sample.gpu - std::max<Nanoseconds>(0, sample.synthesis));
        }
    }
    stats.judged_samples = static_cast<std::uint32_t>(judged_n);
    stats.gpu_samples = static_cast<std::uint32_t>(gpu_n);
    stats.judged = cadence_p90(judged, judged_n);
    stats.cpu = cadence_p90(cpu, cpu_n);
    stats.gpu_one = cadence_p90(gpu_one, gpu_n);
    return stats;
}

std::uint32_t CadenceController::late_episodes_between(
    Nanoseconds from, Nanoseconds now) const noexcept {
    std::uint32_t episodes = 0;
    for (std::size_t index = 0; index < late_count_; ++index) {
        if (late_at_[index] > from && late_at_[index] <= now) {
            ++episodes;
        }
    }
    return episodes;
}

void CadenceController::fill(CadenceStep& step) const noexcept {
    step.level = level_;
    step.run_required = run_required_;
    step.backoff = backoff_;
    step.one_allowed_at = one_allowed_at_;
    step.miss_hold = config_.three_accountable && miss_hold_; // DCS Control (0079)
}

void CadenceController::leave_one(
    Nanoseconds now, CadenceEvent event, CadenceStep& step) noexcept {
    const Nanoseconds held = one_entered_at_ >= 0 ? now - one_entered_at_ : 0;
    const bool failed = held < config_.one_failed_within &&
        (event == CadenceEvent::one_left_late ||
         event == CadenceEvent::one_left_slow);
    if (failed) {
        backoff_ = backoff_ <= 0
            ? config_.one_backoff_first
            : std::min(backoff_ * 2, config_.one_backoff_max);
        ++failed_in_row_; // DCS Control (0071)
    } else if (held >= config_.one_reset_after) {
        backoff_ = 0;
        failed_in_row_ = 0;
    }
    one_allowed_at_ = now + std::max(config_.one_spacing, failed ? backoff_ : 0);
    // DCS Control (0071): failed too often in a row: not again in this scene
    // (scene_changed and start allow it again).
    if (one_given_up()) {
        one_allowed_at_ = now + 86'400 * kSecond;
    }
    // Slots missed at 1X say nothing about 2: they would send it on to 3.
    late_count_ = 0;
    late_next_ = 0;
    level_ = 2;
    level_since_ = now;
    run_three_ = 0;
    one_fit_since_ = -1;
    one_entered_at_ = -1;
    // DCS Control (0102): this 2 comes from 1X, not from 3: its missed
    // slots count from the start (0098's settle is for a 3 -> 2 only).
    two_from_three_ = false;
    // DCS Control (0075): what this 1X leaves behind at 2 is judged by
    // 0072's rule until 2 has been clean for up_late_gate_clean.
    late_gate_ = event == CadenceEvent::one_left_late ||
        event == CadenceEvent::one_left_slow;
    last_late_at_ = now;
    step.event = event;
}

CadenceStep CadenceController::decide(Nanoseconds now, Nanoseconds period) noexcept {
    CadenceStep step{};
    step.previous = level_;
    if (period <= 0) {
        fill(step);
        return step;
    }
    const Nanoseconds two_periods = period * 2;
    if (level_ == 1) {
        // Nothing from the first one_grace counts: the switch's own
        // re-phasing.
        const Nanoseconds judged_from = std::max(
            now - config_.one_exit_window, one_entered_at_ + config_.one_grace);
        const WindowStats stats = window_stats(judged_from, now);
        step.predicted = stats.judged;
        step.predicted_cpu = stats.cpu;
        step.predicted_gpu_one = stats.gpu_one;
        step.late_episodes = late_episodes_between(
            std::max(now - config_.late_window,
                     one_entered_at_ + config_.one_grace),
            now);
        if (now - one_entered_at_ >= config_.one_reset_after) {
            backoff_ = 0;
            failed_in_row_ = 0; // DCS Control (0071)
        }
        if (now >= one_entered_at_ + config_.one_grace) {
            // DCS Control (0070): the slower miss rule, and the p90 only
            // where the preference judges by it (CadencePreference).
            const bool sparse = config_.one_exit_sparse_episodes != 0 &&
                late_episodes_between(
                    std::max(now - config_.one_exit_sparse_window,
                             one_entered_at_ + config_.one_grace),
                    now) >= config_.one_exit_sparse_episodes;
            if (step.late_episodes >= config_.one_exit_episodes || sparse) {
                leave_one(now, CadenceEvent::one_left_late, step);
            } else if (config_.one_exit_slow &&
                       stats.judged_samples >= config_.min_samples &&
                       stats.judged > fraction_of(config_.one_exit_fraction, period)) {
                leave_one(now, CadenceEvent::one_left_slow, step);
            }
        }
        fill(step);
        return step;
    }
    const WindowStats stats = window_stats(now - config_.window, now);
    step.predicted = stats.judged;
    step.predicted_cpu = stats.cpu;
    step.predicted_gpu_one = stats.gpu_one;
    // Misses since the level was entered: at 2 they are 2's; at 3 they
    // decide nothing. DCS Control (0098): a 2 entered from 3 counts them
    // from two_settle_after_three on (CadenceConfig::three_exit_learned).
    const Nanoseconds misses_from = level_ == 2 && two_from_three_ && config_.three_exit_learned
        ? level_since_ + config_.two_settle_after_three
        : level_since_;
    step.late_episodes = late_episodes_between(
        std::max(now - config_.late_window, misses_from), now);
    const bool enough = stats.judged_samples >= config_.min_samples;
    if (level_ == 2) {
        // DCS Control (0072): and, where the preference asks for it, only
        // with the work to show for it (CadenceConfig::up_late_min_fraction).
        // DCS Control (0075): and only for what a failed 1X left behind:
        // once 2 has gone up_late_gate_clean without a missed slot the rule
        // is 0032's again.
        if (late_gate_ && now - last_late_at_ >= config_.up_late_gate_clean) {
            late_gate_ = false;
        }
        const bool gated = late_gate_ && config_.up_late_min_fraction > 0.0;
        // DCS Control (0079): and not while 3 has shown that it does not
        // cure them (CadenceConfig::three_accountable): only the work sends
        // 2 to 3 then.
        const bool miss_held = config_.three_accountable && miss_hold_;
        const bool missed = !miss_held &&
            step.late_episodes >= config_.up_late_episodes &&
            (!gated ||
             (enough &&
              stats.judged > fraction_of(config_.up_late_min_fraction, two_periods)));
        if ((missed ||
                (enough &&
                    stats.judged > fraction_of(config_.up_fraction, two_periods))) &&
            !three_allowed_) {
            // DCS Control (0034): due, but there is no slot for a frame of
            // three yet: 2 holds (and 1X is not entered from a frame this
            // heavy either).
            step.three_held = true;
            one_fit_since_ = -1;
            fill(step);
            return step;
        }
        if (missed ||
            (enough &&
             stats.judged > fraction_of(config_.up_fraction, two_periods))) {
            // Missing slots again within flap_window of leaving 3: 2 did not
            // hold though the work said it would, so 3 is held twice as long
            // this time. Work that grew is a change, not a flap.
            run_required_ = missed && last_down_at_ >= 0 &&
                    now - last_down_at_ < config_.flap_window
                ? std::min(run_required_ * 2, config_.max_run_three)
                : config_.min_run_three;
            // DCS Control (0079): taken on missed slots alone, 3 answers
            // for them (below); taken on the work, the hold on missed slots
            // ends.
            const bool over = enough &&
                stats.judged > fraction_of(config_.up_fraction, two_periods);
            three_on_misses_ = missed && !over;
            if (over && miss_hold_) {
                miss_hold_ = false;
                if (config_.three_accountable) {
                    step.event = CadenceEvent::miss_hold_lifted;
                }
            }
            level_ = 3;
            level_since_ = now;
            run_three_ = 0;
            one_fit_since_ = -1;
            // DCS Control (0098): the work at 2 behind the move, for the
            // excess at 3 (none without enough samples).
            work_before_three_ = enough ? stats.judged : -1;
            excess_pending_ = true;
            two_from_three_ = false;
            fill(step);
            return step;
        }
        // 1X: from 2 only, on a clean stretch of one_enter_hold.
        const Nanoseconds one_limit =
            fraction_of(config_.one_enter_fraction, period);
        // DCS Control (0075): the CPU's own limit where the preference
        // gives one (CadenceConfig::one_enter_cpu_fraction).
        const Nanoseconds cpu_limit = config_.one_enter_cpu_fraction > 0.0
            ? fraction_of(config_.one_enter_cpu_fraction, period)
            : one_limit;
        const bool fits = config_.one_enabled && enough &&
            stats.gpu_samples >= config_.min_samples &&
            stats.cpu >= 0 && stats.cpu <= cpu_limit &&
            stats.gpu_one >= 0 && stats.gpu_one <= one_limit &&
            late_episodes_between(now - config_.late_window, now) == 0;
        if (!fits) {
            one_fit_since_ = -1;
        } else if (one_fit_since_ < 0) {
            one_fit_since_ = now;
        }
        // DCS Control (0075): given up, and 2 has passed the entry test
        // one_give_up_clean without a missed slot, or one_enter_hold with
        // CPU and GPU at 0032's own entry fraction (the work dropped): one
        // more attempt, now.
        if (fits && one_given_up() && config_.one_give_up_clean > 0) {
            const Nanoseconds plain =
                fraction_of(CadenceConfig{}.one_enter_fraction, period);
            const Nanoseconds clean = now - one_fit_since_;
            if (clean >= config_.one_give_up_clean ||
                (clean >= config_.one_enter_hold && stats.cpu <= plain &&
                 stats.gpu_one <= plain)) {
                failed_in_row_ = config_.one_max_failed - 1;
                one_allowed_at_ = now;
            }
        }
        if (fits && now - one_fit_since_ >= config_.one_enter_hold &&
            now >= one_allowed_at_) {
            late_gate_ = false; // DCS Control (0075)
            two_from_three_ = false; // DCS Control (0102): 1X ends the 3 -> 2
            level_ = 1;
            level_since_ = now;
            one_entered_at_ = now;
            one_fit_since_ = -1;
            // Into 1X counts as a change involving it.
            one_allowed_at_ = now + config_.one_spacing;
            step.event = CadenceEvent::one_entered;
        }
        fill(step);
        return step;
    }
    // 3.
    ++run_three_;
    one_fit_since_ = -1;
    // DCS Control (0098): once a whole window of 3 lies past three_settle,
    // its work less the work at 2 behind the move is the excess (0 to the
    // cap), kept until the scene changes; without the work at 2 the last
    // excess stays.
    if (excess_pending_ && enough &&
        now - level_since_ >= config_.three_settle + config_.window) {
        excess_pending_ = false;
        if (work_before_three_ >= 0) {
            three_excess_ = std::clamp<Nanoseconds>(
                stats.judged - work_before_three_, 0, config_.three_exit_offset_cap);
        }
    }
    const bool light = enough && stats.judged <= three_exit_limit(period);
    // DCS Control (0079): entered on missed slots alone, and the evidence
    // that sent 2 here is there again at 3 (its own slots, from
    // three_settle after the switch) while the work fits 2: 3 gives time,
    // which was not short. Back to 2 now, whatever the run, with no longer
    // run for the next time, and missed slots alone do not come back here
    // (CadenceConfig::three_accountable).
    if (config_.three_accountable && three_on_misses_ && light) {
        const Nanoseconds judged_from = level_since_ + config_.three_settle;
        const std::uint32_t at_three = late_episodes_between(
            std::max(now - config_.late_window, judged_from), now);
        if (at_three >= config_.up_late_episodes) {
            level_ = 2;
            level_since_ = now;
            last_down_at_ = now;
            run_three_ = 0;
            run_required_ = config_.min_run_three;
            three_on_misses_ = false;
            miss_hold_ = true;
            two_from_three_ = true; // DCS Control (0098)
            excess_pending_ = false;
            step.late_episodes = at_three;
            step.event = CadenceEvent::three_left_no_gain;
            fill(step);
            return step;
        }
    }
    if (run_three_ >= run_required_ && light) {
        level_ = 2;
        level_since_ = now;
        last_down_at_ = now;
        run_three_ = 0;
        three_on_misses_ = false; // DCS Control (0079)
        two_from_three_ = true; // DCS Control (0098)
        excess_pending_ = false;
    }
    fill(step);
    return step;
}

CadenceStep CadenceController::scene_changed(Nanoseconds now) noexcept {
    CadenceStep step{};
    step.previous = level_;
    if (level_ == 1) {
        leave_one(now, CadenceEvent::one_left_scene, step);
    }
    // DCS Control (0071): a new scene may hold 1X where the last did not:
    // it is tried again (after the spacing, and what is left of the backoff).
    if (one_given_up()) {
        one_allowed_at_ = now + std::max(config_.one_spacing, backoff_);
    }
    failed_in_row_ = 0;
    late_gate_ = false; // DCS Control (0075)
    last_late_at_ = -1;
    three_on_misses_ = false; // DCS Control (0079)
    miss_hold_ = false;
    work_before_three_ = -1; // DCS Control (0098): a new scene, a new excess
    excess_pending_ = false;
    three_excess_ = -1;
    two_from_three_ = false;
    level_ = 2;
    level_since_ = now;
    run_three_ = 0;
    // A new scene: no flap record either.
    last_down_at_ = -1;
    run_required_ = config_.min_run_three;
    sample_count_ = 0;
    sample_next_ = 0;
    late_count_ = 0;
    late_next_ = 0;
    one_fit_since_ = -1;
    fill(step);
    return step;
}

// DCS Control (0059): see CadenceTimeResync.
std::int64_t CadenceTimeResync::observe(
    std::uint32_t frames,
    Nanoseconds told,
    Nanoseconds residual,
    Nanoseconds period,
    Nanoseconds last_told,
    std::optional<std::int64_t> told_periods) noexcept {
    blocked = BlockedMove{}; // DCS Control (0061)
    if (frames == 0 || period <= 0) {
        return 0;
    }
    // DCS Control (0061): everything below is the frame's level's own.
    const std::size_t level = level_index(frames);
    if (told <= settle_until[level]) {
        return 0;
    }
    // DCS Control (0063): the offset the frame was told with.
    const std::int64_t told_with = told_periods ? *told_periods : periods_for(frames);
    // DCS Control (0061): a level judged for the first time takes the offset
    // it was told by (another level's, periods_for) as its own.
    // DCS Control (0063): the one carried with the frame.
    if (!learnt[level]) {
        offset[level] = std::clamp<std::int64_t>(told_with, -kMaxPeriods, kMaxPeriods);
        learnt[level] = true;
    }
    last_level = level;
    const std::int64_t periods = residual_periods(residual, period);
    if (periods == 0) {
        streak[level] = 0;
        unanimous[level] = false; // DCS Control (0063): a frame on time
        // DCS Control (0062): the level's offset confirmed (kConfirmCadence
        // frames on time in a row, and every one after them): its hold
        // counts from here, so a reversal has to persist the whole hold.
        if (level != 0 && hysteresis.confirm_restarts_hold) {
            if (on_time[level] < confirm_for(level) &&
                ++on_time[level] == confirm_for(level)) {
                ++hold_restarts;
                rephase_until[level] = 0; // DCS Control (0074): in phase
            }
            if (on_time[level] >= confirm_for(level) && told > hold_from[level]) {
                hold_from[level] = told;
                // DCS Control (0063): unanimity counts from the new hold_from.
                unanimous[level] = true;
                unanimous_periods[level] = 0;
            }
        }
        return 0;
    }
    on_time[level] = 0; // DCS Control (0062)
    // DCS Control (0063): every judged frame since hold_from off by the same.
    if (unanimous[level]) {
        if (unanimous_periods[level] == 0) {
            unanimous_periods[level] = periods;
        } else if (unanimous_periods[level] != periods) {
            unanimous[level] = false;
        }
    }
    if (streak[level] != 0 && candidate[level] == periods) {
        ++streak[level];
    } else {
        candidate[level] = periods;
        streak[level] = 1;
    }
    // DCS Control (0060): 2 and 3 confirm over kConfirmCadence.
    if (streak[level] < confirm_for(level)) {
        return 0;
    }
    // DCS Control (0060): the hysteresis (2 and 3, 0061: each its own). A run
    // against the level's last move inside the hold is dropped and has to
    // confirm again after it.
    const std::int64_t sign = periods > 0 ? 1 : -1;
    const bool reverses = level != 0 && last_move_sign[level] == -sign;
    // DCS Control (0062): the hold counts from hold_from (the last move, or
    // the level's last frame on time in a confirmed run, if later).
    // DCS Control (0063): effective_hold, at most kUnanimousHold for a
    // unanimous shift whatever the back-off level.
    // DCS Control (0074): not the first confirmed move after a 1X was left
    // (CadenceTimeResync::left_one).
    const bool rephasing = level != 0 && told <= rephase_until[level];
    if (reverses && !rephasing &&
        told - hold_from[level] < effective_hold(level, told)) {
        ++held;
        streak[level] = 0;
        // DCS Control (0061): recorded (adaptive_switch result=15), at most
        // one per level per kBlockedRecordInterval.
        ++blocked_since[level];
        if (blocked_recorded_at[level] == 0 ||
            told - blocked_recorded_at[level] >= kBlockedRecordInterval) {
            blocked = BlockedMove{level, periods, blocked_since[level],
                backoff_level(level, told), effective_hold(level, told)};
            blocked_since[level] = 0;
            blocked_recorded_at[level] = told;
        }
        return 0;
    }
    // Shown later than told: told later from here (and the reverse). The
    // level's offset stays within kMaxPeriods.
    // DCS Control (0063): from the offset the frame was told with; the same
    // as the level's own but for a level's first judged frame.
    const std::int64_t whole = offset[level];
    const std::int64_t moved = std::clamp<std::int64_t>(
        told_with + periods, -kMaxPeriods, kMaxPeriods) - whole;
    offset[level] += moved;
    if (moved != 0) {
        ++moves;
        ++level_moves[level]; // DCS Control (0062)
        // DCS Control (0060): the back-off decays (whole kBackoffDecay steps,
        // the running one carried over), then a reversal within
        // kReversalWindow raises it, as 0047's does for 3X.
        // DCS Control (0062): the instance's hysteresis (30 s doubled up to
        // 120 s: level 2 at most; 0061's 2 s up to 16 s, level 3).
        if (level != 0) {
            const std::uint32_t decayed = backoff_level(level, told);
            if (decayed != backoff[level]) {
                backoff_at[level] += static_cast<Nanoseconds>(backoff[level] - decayed) *
                    hysteresis.backoff_decay;
                backoff[level] = decayed;
            }
            // DCS Control (0074): the transition's move is no reversal, and
            // the one move its window allows.
            if (rephasing) {
                rephase_until[level] = 0;
            }
            if (reverses && !rephasing &&
                told - last_move_at[level] < hysteresis.reversal_window) {
                backoff[level] =
                    std::min<std::uint32_t>(backoff[level] + 1, hysteresis.max_backoff);
                backoff_at[level] = told;
            } else if (backoff[level] == 0) {
                backoff_at[level] = told;
            }
            last_move_at[level] = told;
            last_move_sign[level] = moved > 0 ? 1 : -1;
            // DCS Control (0062): a new hold from this move.
            hold_from[level] = told;
            on_time[level] = 0;
            // DCS Control (0063): unanimity counts from it again.
            unanimous[level] = true;
            unanimous_periods[level] = 0;
        }
    }
    // DCS Control (0061): only this level's frames told so far land off by
    // the move.
    settle_level(level, last_told);
    return moved;
}

CadenceStep CadenceController::stop(Nanoseconds now) noexcept {
    CadenceStep step{};
    step.previous = level_;
    if (level_ == 1) {
        leave_one(now, CadenceEvent::one_left_stopped, step);
    }
    level_ = 2;
    level_since_ = now;
    run_three_ = 0;
    one_fit_since_ = -1;
    three_on_misses_ = false; // DCS Control (0079)
    miss_hold_ = false;
    excess_pending_ = false; // DCS Control (0098)
    two_from_three_ = false;
    fill(step);
    return step;
}

} // namespace xrfg::latency
