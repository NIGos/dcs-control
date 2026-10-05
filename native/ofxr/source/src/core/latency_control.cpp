#include "xrfg/latency_control.hpp"

#include <algorithm>
#include <cmath>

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
    std::uint64_t eye0_microseconds,
    std::uint64_t eye1_microseconds,
    std::uint64_t composition_microseconds,
    std::uint64_t total_microseconds) noexcept {
    SynthesisGpuSplit split{};
    const std::uint64_t staged = pack_microseconds + composition_microseconds;
    const std::uint64_t waits = eye0_microseconds + eye1_microseconds;
    if (staged == 0 && waits == 0) {
        split.shader = static_cast<Nanoseconds>(total_microseconds) * 1000;
        return split;
    }
    split.shader = static_cast<Nanoseconds>(staged) * 1000;
    split.optical_flow_wait = static_cast<Nanoseconds>(waits) * 1000;
    return split;
}

std::size_t display_time_mode(
    std::uint32_t frames_per_application_frame, bool deep_pipeline) noexcept {
    if (frames_per_application_frame > 2) {
        return 2;
    }
    return deep_pipeline ? 1 : 0;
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

AdaptiveFrameGenController::AdaptiveFrameGenController(AdaptiveConfig config) noexcept
    : config_(config), downshift_window_(config.downshift_window) {}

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

} // namespace

AdaptiveStats AdaptiveFrameGenController::stats(
    Nanoseconds now, Nanoseconds span) const noexcept {
    static_assert(kWorkSamples == 512);
    AdaptiveStats result{};
    const Nanoseconds from = std::max(now - span, last_switch_ + config_.settle);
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
    if (mode_ > 2) {
        decision.threshold = static_cast<Nanoseconds>(
            config_.downshift_fraction * static_cast<double>(two_periods));
        decision.stats = stats(now, downshift_window_);
        if (now - last_switch_ < config_.min_dwell ||
            now - (last_switch_ + config_.settle) < downshift_window_) {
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
        }
        return decision;
    }
    decision.threshold = two_periods;
    decision.stats = stats(now, config_.upshift_window);
    // Missed slots over their own, longer window (0005).
    decision.stats.late = stats(now, config_.upshift_late_window).late;
    if (now - last_switch_ < config_.min_dwell) {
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

void AdaptiveFrameGenController::switched(std::uint32_t to, Nanoseconds now) noexcept {
    to = to > 2 ? 3U : 2U;
    if (to == 2 && mode_ > 2) {
        last_downshift_ = now;
    } else if (to == 3 && mode_ == 2) {
        if (last_downshift_ >= 0 && now - last_downshift_ < config_.flap_window) {
            downshift_window_ = std::min(
                downshift_window_ * 2, config_.max_downshift_window);
        } else {
            downshift_window_ = config_.downshift_window;
        }
    }
    mode_ = to;
    last_switch_ = now;
}

} // namespace xrfg::latency
