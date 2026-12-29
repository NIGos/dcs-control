#pragma once
// DCS VR Control: the decisions behind the layer's latency controls, kept free
// of Windows, D3D and OpenXR so they can be unit tested on their own. The
// layer feeds them what it measures and acts on what they return.
//
//   TripleReleaseTuner         how long 3X keeps the application after its
//                              frame is handed over (the release delay)
//   DisplayTimeCorrector       how far the display time the application is
//                              told must move to name the scanout its real
//                              frame actually lands on
//   AdaptiveFrameGenController when to run 2X and when 3X
//   SubmissionTally            (0006) which submissions reached the runtime
//                              late after its wait for their slot
//   LateFrameSkipController    (0006) when 3X stops making a first synthetic
//                              that keeps missing its slot
//   split_synthesis_gpu_time   (0006) synthesis shader time apart from the
//                              optical-flow engine waits
//   BlockedIntervalLog         (0007) the layer's holds on every application
//                              thread, attributed to the frame they delayed
//   GpuBusyMeter               (0007) GPU busy time per application frame
//                              from the scheduler's running-time counters
//   TripleDepth                (0007) the 3X deeper pipeline's one-slot shift
//   SceneChange                (0009) a stall of the application (a mission
//                              load) that starts every adaptive state over
//   GenerationStall            (DCS Control 0029) the bound on the
//                              application's waits for the presenter, and
//                              the latch that fails generation open
//   measured_interpolation_fraction
//                              (DCS Control 0029) a synthetic's position
//                              from measured release times after a late frame
//   CadenceController          (DCS Control 0032) under `[ofxr]
//                              adaptive_cadence`, each application frame's
//                              own cadence: 1, 2 or 3 display periods
//
// All times are nanoseconds on one monotonic timeline the caller chooses.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace xrfg::latency {

using Nanoseconds = std::int64_t;

inline constexpr Nanoseconds kMillisecond = 1'000'000;
inline constexpr Nanoseconds kSecond = 1'000'000'000;

// ---------------------------------------------------------------------------
// 3X release delay.
//
// One observation per application frame: whether that frame's first synthetic
// was late by the test the caller applies. Judged a window of kWindowFrames at
// a time. A window with none late raises the delay by kRaiseStep up to the
// ceiling, and once at the ceiling and past the hold, probes kRaiseStep above
// it. One with two or more late puts the ceiling kBackoffStep under the delay
// that failed and holds it there for `backoff` windows; each further failure
// doubles that hold, up to kMaxHoldWindows, and a clean window at or above the
// delay that last failed (the room has grown) brings it back to
// kBaseHoldWindows. Late frames with no
// delay applied move nothing: they are the application's own, and a start-up
// burst once put the ceiling at zero for forty seconds. The ceiling never goes
// below zero and a zero ceiling still probes, so a tuner that was pushed all
// the way down comes back up once its frames are on time again.
struct TripleReleaseTuner {
    static constexpr std::uint32_t kWindowFrames = 30;
    static constexpr std::uint32_t kBaseHoldWindows = 10;
    static constexpr std::uint32_t kMaxHoldWindows = 80;
    static constexpr Nanoseconds kRaiseStep = 2 * kMillisecond;
    static constexpr Nanoseconds kBackoffStep = 3 * kMillisecond;

    Nanoseconds delay{0};
    // Negative until the first window sets it to two periods: the
    // application needs the third to render in.
    Nanoseconds ceiling{-1};
    std::uint32_t hold{};
    std::uint32_t backoff{kBaseHoldWindows};
    // The delay of the last window that failed; negative when none has, or
    // since a clean window reached it again.
    Nanoseconds last_failure{-1};
    std::uint32_t window_frames{};
    std::uint32_t window_late{};
    // First synthetics handed to the runtime before their output was written,
    // this window. Recorded for the log whatever the test in force.
    std::uint32_t window_unwritten{};
    // DCS VR Control (0004): the slack test's window; see
    // observe_triple_slack.
    std::array<Nanoseconds, kWindowFrames> slack{};

    void reset() noexcept { *this = TripleReleaseTuner{}; }
};

struct TripleReleaseWindow {
    bool closed{};
    Nanoseconds delay{};
    Nanoseconds ceiling{};
    std::uint32_t late{};
    std::uint32_t unwritten{};
    std::uint32_t hold{};
    // The slack test only: the window's second-lowest and median slack.
    bool slack_valid{};
    Nanoseconds slack_low{};
    Nanoseconds slack_median{};
};

// One frame's observation. A non-positive period is ignored.
TripleReleaseWindow observe_triple_release(
    TripleReleaseTuner& tuner, Nanoseconds period, bool late) noexcept;

// DCS VR Control (0004): the release delay steered on slack rather than on a
// yes/no lateness test, for runtimes that pace the presenter with their own
// wait (everything but SteamVR).
//
// Why: judged yes/no at the first synthetic's own hand-over, a first live
// flight on Pimax OpenXR (DCS World, 90 Hz, 3X) logged "delay 0, 30 of 30
// late, 30 unwritten, ceiling 22.2 ms" every second for the whole flight.
// Its frames were queued ~1.5 ms before their first synthetic's slot and
// that synthetic was written ~30 ms later: the delay could only ever be at
// zero, which is right, but the test could not tell that from a title with
// 28 ms of room and two slow frames a second - with any lateness at zero
// delay it never raised, and it never said how much room there was.
//
// One sample per application frame: how long before its hand-over the
// frame's first synthetic was written (negative: after it; a slot that came
// with nothing queued is reported as minus one period). Judged kWindowFrames
// at a time on the second-lowest sample, so one outlier a second neither
// raises nor lowers it:
//   low >= kSlackMargin   raise by what is left above the margin, at most
//                         kMaxSlackRaise, through the same ceiling and hold
//                         as observe_triple_release
//   low < 0, delay > 0    back off by the shortfall plus the margin (at least
//                         kBackoffStep), put the ceiling there and hold it,
//                         doubling the hold for every further failure
//   otherwise             in band, or late with nothing to give back: hold.
// `late` in the window report counts negative samples.
inline constexpr Nanoseconds kSlackMargin = 2 * kMillisecond;
inline constexpr Nanoseconds kMaxSlackRaise = 4 * kMillisecond;

TripleReleaseWindow observe_triple_slack(
    TripleReleaseTuner& tuner, Nanoseconds period, Nanoseconds slack) noexcept;

// ---------------------------------------------------------------------------
// DCS VR Control (0006): late submissions.
//
// Live DCS flights on Pimax OpenXR in 3X (90 Hz) logged "a:~90 fps" from the
// runtime with "Missed:30, Discard:30" every second. The first synthetic after
// each real frame reached the runtime 4.8-8.5 ms (p50) and 9.9-17.4 ms (p90)
// after the runtime's xrWaitFrame for its slot had returned, against 1.1 ms or
// less on a healthy slot: it needs the application's next real frame, and
// with the GPU over budget that frame came late. The runtime then shows the
// previous image again for that slot and throws one of the next two away, so
// the headset sees about 60 distinct frames a second, unevenly - while every
// count the layer kept (by display time) read a clean 90.
//
// So every presenter submission is timed from the return of the runtime wait
// for its slot to the moment it is handed to the runtime's xrEndFrame, and is
// late past kLateSubmissionThreshold. What is late is reported by kind.
inline constexpr Nanoseconds kLateSubmissionThreshold = 2 * kMillisecond;

enum class SubmissionKind : std::uint32_t {
    real = 0,    // an application frame (owned real, prime or passed through)
    gen1 = 1,    // the first synthetic after a real frame
    gen2 = 2,    // 3X: the second synthetic
    repeat = 3,  // nothing new: the previous frame again
};
inline constexpr std::size_t kSubmissionKinds = 4;

[[nodiscard]] constexpr bool submission_late(
    Nanoseconds wait_to_submit,
    Nanoseconds threshold = kLateSubmissionThreshold) noexcept {
    return wait_to_submit > threshold;
}

// Per-second tallies of the presenter's submissions, by kind.
struct SubmissionTally {
    std::array<std::uint32_t, kSubmissionKinds> frames{};
    std::array<std::uint32_t, kSubmissionKinds> late{};
    // The latest a gen1 went out, and the latest of anything, after its wait.
    Nanoseconds worst_gen1{};
    Nanoseconds worst{};

    void add(SubmissionKind kind, Nanoseconds wait_to_submit,
        Nanoseconds threshold = kLateSubmissionThreshold) noexcept;
    void reset() noexcept { *this = SubmissionTally{}; }
};

// The 3X release delay's slack sample for a first synthetic, given how late it
// was handed over. A first synthetic that was written before its hand-over but
// handed over late (its slot's wait had returned more than the threshold
// before) is late all the same: the room the slack test measured was room the
// slot did not have. Its sample is then no larger than minus that excess, so
// the tuner backs off; on time, the written slack stands.
[[nodiscard]] Nanoseconds lead_slack_with_lateness(
    Nanoseconds written_slack,
    Nanoseconds wait_to_submit,
    Nanoseconds threshold = kLateSubmissionThreshold) noexcept;

// ---------------------------------------------------------------------------
// DCS VR Control (0006): 3X late-frame skip.
//
// While the first synthetic of each application frame keeps missing its slot,
// it is not made at all: its slot shows the frame the runtime already has
// (the presenter re-presents the previous real frame on time), the second
// synthetic - a period further away, so a period more for the application's
// frame to arrive - and the real frame keep theirs, and synthesis does one
// interpolation per frame instead of two. The runtime stops missing and
// discarding, and the GPU time goes to the application's frame.
//
// One observation per application frame, at the slot a first synthetic would
// take:
//   off: whether the first synthetic went out late (by the test above), or
//        its slot came with nothing queued
//   on:  whether it would have been on time - the frame's second synthetic,
//        made at the same point in the GPU's work, was queued and written
//        when that slot came
// Judged kWindowFrames at a time:
//   off -> on  enter_late or more late in one window
//   on -> off  exit_windows windows in a row with at least exit_ready ready,
//              and never sooner than the dwell after entering
// The dwell starts at min_dwell and doubles, up to max_dwell, when the skip
// comes back within flap_window of leaving; a full flap_window off resets it.
//
// DCS VR Control (0009): off unless `[ofxr] late_frame_skip=1`, and then the
// last resort: under 3X's deeper pipeline the layer feeds it only once
// TripleDepth has taken all its slots (more depth fixes lateness without
// losing a frame; the skip loses one in three). And it lets go sooner: one
// window with 24 of 30 skipped slots that would have been ready (0006: two
// windows of 28). A live flight's skip held for 60 s with the application
// at 30 frames a second because the stricter test was never met.
struct LateSkipConfig {
    std::uint32_t window_frames{30};
    std::uint32_t enter_late{6};
    std::uint32_t exit_ready{24};
    std::uint32_t exit_windows{1};
    Nanoseconds min_dwell{3 * kSecond};
    Nanoseconds max_dwell{24 * kSecond};
    Nanoseconds flap_window{15 * kSecond};
};

enum class LateSkipTransition : std::uint32_t {
    none = 0,
    entered = 1,
    left = 2,
};

struct LateSkipStep {
    LateSkipTransition transition{LateSkipTransition::none};
    // A window closed with this observation; its counts are below.
    bool window_closed{};
    std::uint32_t window_late{};
    std::uint32_t window_ready{};
    Nanoseconds dwell{};
};

class LateFrameSkipController {
public:
    explicit LateFrameSkipController(LateSkipConfig config = {}) noexcept;

    // Starts over, off, keeping nothing.
    void reset() noexcept;
    // Off: one first synthetic's slot, late or not.
    LateSkipStep observe_leader(Nanoseconds now, bool late) noexcept;
    // On: one skipped slot, and whether its first synthetic would have been
    // ready for it.
    LateSkipStep observe_skipped(Nanoseconds now, bool would_be_ready) noexcept;
    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] Nanoseconds dwell() const noexcept { return dwell_; }

private:
    LateSkipStep close_window(Nanoseconds now) noexcept;
    LateSkipConfig config_;
    bool active_{};
    std::uint32_t window_frames_{};
    std::uint32_t window_late_{};
    std::uint32_t window_ready_{};
    std::uint32_t good_windows_{};
    Nanoseconds entered_at_{};
    Nanoseconds left_at_{-1};
    Nanoseconds dwell_{};
};

// ---------------------------------------------------------------------------
// DCS VR Control (0006): what synthesis costs the GPU.
//
// The NVIDIA path times the pack (downscale) on the layer's queue, the eyes'
// optical flow - which runs on the optical-flow engine while the queue waits
// for it - and the final draw. Adaptive 2X/3X was given the
// whole span, so a live DCS flight's synthesis read 7.4 ms when the shader
// work was about 1.5: 2.9 ms per eye was the graphics queue waiting for the
// engine, which takes nothing from the application's rendering. The shader
// part is the pack plus the composition; the waits are reported separately.
// Without the stage marks the span is all shader work.
// DCS Control (0275): so it is with `flow_on_queue` (the FidelityFX backend,
// whose optical flow is shader work on the queue). `freed_at_one` is the part
// adaptive cadence's 1X does without, which its prediction of 1X takes off: all
// of the shader work on NVIDIA; on FidelityFX not the pack nor the flow, which
// every 1X frame runs too (record_prime keeps the engine's history).
struct SynthesisGpuSplit {
    Nanoseconds shader{};
    Nanoseconds optical_flow_wait{};
    Nanoseconds freed_at_one{};
};

[[nodiscard]] SynthesisGpuSplit split_synthesis_gpu_time(
    std::uint64_t pack_microseconds,
    std::uint64_t optical_flow_microseconds,
    std::uint64_t composition_microseconds,
    std::uint64_t total_microseconds,
    bool flow_on_queue = false) noexcept;

// ---------------------------------------------------------------------------
// Display time correction.
//
// The application is told a display time on the layer's virtual timeline: the
// presenter's prediction plus one virtual period. Its real frame lands later
// than that, by however deep the presenter's queue is in front of it and by
// however far the application itself pipelines its frames (DCS World waits for
// the next frame before it ends the current one). Measured, not computed: one
// residual per real frame, the runtime display time it was submitted for minus
// the display time the application ended it with. A window of kWindowSamples
// whose spread is under half a period and whose median rounds to a non-zero
// number of periods, twice in a row with the same step, moves the correction
// by that many periods, within [0, kMaxPeriods]. The correction is added to
// what the application is told, so the residual it leaves behind is zero.
struct DisplayTimeCorrector {
    static constexpr std::size_t kWindowSamples = 30;
    static constexpr Nanoseconds kMaxPeriods = 8;
    // Real frames ignored after a correction moves or the mode changes: they
    // were told under the old value and are still in the queue.
    static constexpr std::uint32_t kSettleSamples = 6;
    // Mode keys: what was learned in each shape is kept for when the session
    // comes back to it. DCS VR Control (0007): four, with 3X's deeper
    // pipeline. DCS VR Control (0008): five - 3X's deeper pipeline is keyed
    // by the slots it has actually taken (one or two), and 3X with the
    // deeper pipeline armed but no slot taken yet is 3X's own shape.
    // DCS VR Control (0009): seven, the deeper pipeline taking up to four
    // slots (TripleDepth::kMaxSlots).
    static constexpr std::size_t kModes = 7;

    Nanoseconds correction{0};
    std::array<Nanoseconds, kWindowSamples> window{};
    std::size_t count{};
    std::uint32_t skip{};
    Nanoseconds pending_step{};
    std::array<Nanoseconds, kModes> learned{-1, -1, -1, -1, -1, -1, -1};
    std::size_t mode{};
    // The display period the correction and what was learned are whole
    // numbers of: the first one seen, then each refresh rate taken since
    // (retime_display_time_correction). Also for a rebase made where the
    // presenter's period is not known (a new presenter's).
    Nanoseconds last_period{};

    void reset() noexcept { *this = DisplayTimeCorrector{}; }
};

// 0: 2X shallow, 1: 2X with the deeper pipeline, 2: 3X, 3 (0007): 3X with
// the deeper pipeline. DCS VR Control (0008): 3X's deeper pipeline by the
// slots it has taken (TripleDepth::slots): 3 with one, 4 with two (0009: 5
// with three, 6 with four), and 2 -
// 3X's own shape, which it is - while none is taken. 0007 keyed it on the
// configuration alone, so a session in which no slot could be taken (every
// real frame carrying a quad layer, say) learned and kept "deep" figures for
// a shallow pipeline.
[[nodiscard]] std::size_t display_time_mode(
    std::uint32_t frames_per_application_frame,
    bool deep_pipeline,
    std::uint32_t triple_depth_slots = 0) noexcept;

struct DisplayTimeStep {
    bool window_closed{};
    bool changed{};
    Nanoseconds median{};
    Nanoseconds spread{};
    Nanoseconds before{};
    Nanoseconds after{};
};

// Whether two display periods are two refresh rates, and not one reported
// with a little noise: more than 5% apart, either way (as DisplayPeriodRise).
// The usual rates (72, 80, 90, 120, 144 Hz) are further apart than that; 72 and
// 75 Hz are not, and there a correction of four periods stays 2 ms off.
[[nodiscard]] constexpr bool display_period_changed(Nanoseconds from, Nanoseconds to) noexcept {
    return from > 0 && to > 0 && (to * 100 > from * 105 || from * 100 > to * 105);
}

// The headset's refresh rate changed (display_period_changed against
// last_period): the correction becomes as many periods of the new rate - it
// is the depth of the pipeline, which is counted in periods - and what was
// learned at the old one is dropped and measured again. Steps are whole
// periods, so what was left of the old rate would stay for good (90 to 72 Hz,
// three periods: 5.6 ms). Every function below that is given a period does
// this first. Returns whether it did.
bool retime_display_time_correction(DisplayTimeCorrector& corrector, Nanoseconds period) noexcept;

// `period` at another refresh rate than before: the correction is retimed and
// the step says so (`changed`, no window closed); the residual is not judged.
DisplayTimeStep observe_presented(
    DisplayTimeCorrector& corrector,
    Nanoseconds residual,
    Nanoseconds period) noexcept;

// The pipeline changed shape. Starts from what was learned in the new shape
// if anything was, otherwise from the old correction scaled by the virtual
// periods (rounded to whole periods). Returns the correction now in force.
Nanoseconds rebase_display_time_correction(
    DisplayTimeCorrector& corrector,
    std::size_t new_mode,
    Nanoseconds old_virtual_period,
    Nanoseconds new_virtual_period,
    Nanoseconds period) noexcept;

// DCS VR Control (0009): a scene change (see SceneChange). The correction in
// force stays - it is the pipeline's shape, which the scene does not change -
// but it is measured again from the next real frame, and nothing learned in
// another shape is restored by a later switch: what a heavy mission's frames
// taught is not what the next mission's will.
void restart_display_time_learning(DisplayTimeCorrector& corrector) noexcept;

// DCS VR Control (0008): 3X's deeper pipeline took (`slots_added` > 0) or
// lost (< 0, a new presenter) slots: every real frame from here lands that
// many periods later (earlier). Starts from what was learned in the new
// shape if anything was, otherwise from the correction moved by those
// periods; settles either way (the frames in the queue were told under the
// old value). `period` <= 0 uses the corrector's last observed one. Returns
// the correction now in force.
Nanoseconds rebase_display_time_for_depth(
    DisplayTimeCorrector& corrector,
    std::size_t new_mode,
    std::int32_t slots_added,
    Nanoseconds period) noexcept;

// ---------------------------------------------------------------------------
// Adaptive 2X / 3X.
//
// Fed throughput evidence per application frame and every frame that missed
// its slot. Decides from that, not from the application's paced interval: an
// application paced to a third of the refresh in 3X may well be able to hold
// half of it.
//
// DCS VR Control (0004): throughput, not latency. The first version was fed
// the application's pipeline latency - from its release to the moment its
// frame's first synthetic existed - and a live DCS flight never left 3X on
// it: p90 50-57 ms against a 18.9 ms threshold, every second, while the
// application spent a p50 of 17.5 ms per frame on the CPU. CPU and GPU
// overlap, and so do consecutive frames, so a frame can take 50 ms end to
// end in an application that can start one every 20 ms. A frame's sample is
// now its two throughput costs:
//   cpu  the frame's interval less the time it spent blocked in the layer
//        (the virtual wait, the once-per-frame hold and release delay, the
//        queue's capacity bound, swapchain waits)
//   gpu  the GPU time the frame costs (the layer measures the application's
//        frame on its own context or queue and adds its own synthesis and
//        copy time; negative when nothing measured it)
// and the value judged is max(cpu, gpu). A frame without a GPU figure is
// judged on max(cpu, p90 pipeline latency) when latency samples exist - the
// old, conservative evidence - and is not counted at all otherwise.
//
//   3X -> 2X  p90 value <= downshift_fraction of two periods over the last
//             downshift_window (3 s, doubled after each flap, up to
//             max_downshift_window), with no missed slot in it (the layer
//             reports missed slots in 2X only: in 3X they are the release
//             delay probing), and at least nine frames in ten judged.
//   2X -> 3X  p90 value > two periods over the last upshift_window (0.75 s),
//             or upshift_late_episodes episodes of missed slots over the
//             last upshift_late_window (2 s).
//
// Never within min_dwell of the previous switch, and samples within settle of
// a switch are not counted: the pipeline re-phases once on a switch.
//
// DCS VR Control (0005): one hitch is not a trend. Live DCS flights in 2X
// with p90 work of 12-16 ms (of a 22.2 ms budget) went back to 3X every time
// a single application frame ran long - 52, 72 or 100 ms, terrain streaming
// or a view change - because that one frame left two first synthetics
// unwritten 20 ms apart, and two missed slots in 0.75 s was the whole test.
// Each such switch re-phases the pipeline, moves the display time the
// application is told by a whole period or two, and is followed by a
// downshift a few seconds later: a hitch became four. Missed slots now count
// as episodes - every miss within late_episode_gap of the first miss of an
// episode belongs to it - and it takes several episodes within a longer
// window. An application that really cannot hold 2X misses a slot every few
// frames and gets there within a few hundred milliseconds, and its p90 work
// says so as well. Frames longer than stall (a pause, a loading screen, a
// menu: one sample of 15 s was seen) say nothing about the rate an
// application can hold and are not counted at all.
//
// DCS VR Control (0006): in 2X a submission handed to the runtime late (see
// kLateSubmissionThreshold) is a missed slot as well. A pipelined
// application's presenter has no frame to repeat and waits for the
// application instead, so its slots were never counted missed at all - they
// went out late, and the runtime missed them. In 3X late first synthetics are
// counted (add_late_leaders) but decide nothing.
struct AdaptiveConfig {
    double downshift_fraction{0.85};
    Nanoseconds downshift_window{3 * kSecond};
    Nanoseconds max_downshift_window{48 * kSecond};
    Nanoseconds upshift_window{750 * kMillisecond};
    Nanoseconds min_dwell{5 * kSecond};
    Nanoseconds settle{1 * kSecond};
    // An upshift this soon after a downshift is a flap.
    Nanoseconds flap_window{20 * kSecond};
    Nanoseconds late_episode_gap{100 * kMillisecond};
    Nanoseconds upshift_late_window{2 * kSecond};
    std::uint32_t upshift_late_episodes{3};
    Nanoseconds stall{250 * kMillisecond};
    std::uint32_t min_samples_down{20};
    std::uint32_t min_samples_up{6};

    // DCS VR Control (0007): probing 2X from a stable 3X.
    //
    // Whatever 3X measures is measured under 3X's own cap: an application
    // released once every three periods cannot show that it would hold two.
    // A live DCS flight at 90 Hz judged 18-33 ms of work a frame for minutes
    // on end, never under the 18.9 ms the headroom rule needs, and stayed in
    // 3X - and with it a third of every second's frames synthesized - while
    // the headset's own GPU readout said 50-67%. So, off by default (the
    // layer turns it on with adaptive control): once 3X has been held for
    // probe_interval, 2X is tried for probe_window. Missed slots in it -
    // probe_fail_episodes episodes after probe_settle, the switch's own
    // re-phasing excluded - or a p90 over two periods send it straight back
    // to 3X, past min_dwell, and the interval doubles up to
    // probe_max_interval; a window that holds keeps 2X, where the ordinary
    // rules take over, and the interval starts again from probe_interval.
    // A probe is not made at all, and the interval is not grown, when the
    // evidence says it cannot work: the median judged value over
    // probe_lookback more than probe_impossible_fraction of two periods (3X
    // can inflate the figures it measures, but not past what one frame in
    // three periods allows), or the GPU's projected load at 2X (see
    // projected_gpu_load_at_double_rate) over probe_impossible_gpu_load.
    //
    // DCS VR Control (0008): a probe is judged again at the next return to
    // 3X. Within flap_window of its start it failed after all, kept or not
    // (an application with a short burst every few seconds held each 2.5 s
    // window and was back in 3X a few seconds later: 24 switches in ten
    // minutes, the interval reset by every kept window); the interval only
    // starts again from probe_interval once 2X has held past flap_window. A
    // probe leaves the headroom rule's own flap record (the doubling of
    // downshift_window) as it was.
    //
    // DCS VR Control (0009): the probe's settle is a second and its window
    // three (0007: half a second of two and a half). And the evidence it is
    // judged on changed: a synthetic handed over before it was written was
    // a missed slot at once, but the runtime waits for it on the layer's own
    // queue and shows it if it is written in time - on the live flight both
    // probes failed within 0.7 s on 2 such "episodes" while the headset
    // reported no missed frame at all in either window. Now only one still
    // unwritten at the next slot counts (see the layer's missed slots).
    bool probe{false};
    Nanoseconds probe_interval{20 * kSecond};
    Nanoseconds probe_max_interval{120 * kSecond};
    Nanoseconds probe_window{3 * kSecond};
    Nanoseconds probe_settle{1 * kSecond};
    std::uint32_t probe_fail_episodes{2};
    Nanoseconds probe_lookback{3 * kSecond};
    double probe_impossible_fraction{1.4};
    double probe_impossible_gpu_load{1.0};

    // DCS VR Control (0009): after a scene change (scene_changed()), nothing
    // is judged or counted for scene_settle - the new scene's first frames
    // stream textures and compile shaders, and on a live flight they sent
    // every mission start to 3X within half a second (p90s of 46-215 ms) -
    // and the first probe comes scene_probe_delay after that.
    Nanoseconds scene_settle{2 * kSecond};
    Nanoseconds scene_probe_delay{4 * kSecond};

    // DCS Control (0047): reversals back the controller off. A 66 minute
    // soak over a steady sea (90 Hz) switched 118 times, 61 of them under
    // 10 s after the one before, at exactly min_dwell (5 s) or settle plus
    // the doubled downshift_window (7 s, 13 s). The work was never near a
    // threshold - p90 5-10 ms in both shapes against 18.9 ms down and
    // 22.2 ms up - and every upshift but five was `late`: first synthetics
    // handed over late in bursts of 3-10 episodes a second in 2X, a signal
    // 3X does not have, so 3X found headroom and went back as soon as the
    // dwell let it, over and over. The work thresholds keep their 15% band;
    // what changed is how long 3X holds. A return to 3X within
    // reversal_window of leaving it (2X did not hold) raises the back-off
    // level by one, and 3X then stays at least min_dwell doubled per level,
    // at most max_hold (5, 10, 20, 40 s), before it may leave again (the
    // flap-doubled downshift_window still applies beside it). Each
    // backoff_decay (60 s) without such a return takes a level off (halves
    // the hold, as the stall latch's re-arm delay decays in 0042). A probe
    // and its failure are trials with a backoff of their own and are not
    // counted. Only 3X -> 2X waits: 2X -> 3X keeps min_dwell at every level,
    // so late first synthetics are never kept on screen longer than before;
    // in a ping-pong the session sits in 3X (clean on the soak) and tries 2X
    // less and less often.
    Nanoseconds reversal_window{60 * kSecond};
    Nanoseconds max_hold{40 * kSecond};
    Nanoseconds backoff_decay{60 * kSecond};
};

enum class AdaptiveReason : std::uint32_t {
    none = 0,
    headroom = 1,     // 3X -> 2X
    slow = 2,         // 2X -> 3X, p90 work over budget
    late = 3,         // 2X -> 3X, missed slots
    manual = 4,       // the ini's triple_frame_gen changed (caller's record)
    enabled = 5,      // adaptive turned on or off (caller's record)
    probe = 6,        // (0007) 3X -> 2X, trying 2X from a stable 3X
    probe_failed = 7, // (0007) 2X -> 3X, the probe missed slots or ran slow
    // DCS Control (0032): adaptive cadence (CadenceController), the
    // caller's records. a= the level before, b= after, c= see each.
    one_entered = 8,      // 2 -> 1X; c= the p90 GPU at 1X, us
    one_left_late = 9,    // 1X -> 2, missed slots; c= their episodes
    one_left_slow = 10,   // 1X -> 2, p90 work over the period; c= it, us
    one_left_scene = 11,  // 1X -> 2, a scene change; c= 0
    one_left_stopped = 12, // 1X -> 2, cadence or generation stopped; c= 0
    cadence = 13,         // cadence on (a=0) or off (b=0), or its 2X shape
    // DCS Control (0079): CadenceConfig::three_accountable, the caller's
    // records as above. 14 and 15 are the told time's resync records
    // (0059, 0061), written by number.
    three_no_gain = 16,    // 3 -> 2, 3 missed as many slots; c= their episodes at 3
    miss_hold_lifted = 17, // 2 -> 3 on the work, missed slots count again; c= the p90, us
};

// DCS VR Control (0007): what a probe did; see AdaptiveConfig::probe.
enum class AdaptiveProbeEvent : std::uint32_t {
    none = 0,
    started = 1,  // the decision's target is 2
    kept = 2,     // the window held: 2X stays (caller: probe_kept)
    failed = 3,   // the decision's target is 3
    skipped = 4,  // not tried: the evidence rules it out (caller: probe_skipped)
};

// Which cost bounds the application, by the p90s: 1 CPU, 2 GPU, 0 neither
// measured.
enum class AdaptiveLimiter : std::uint32_t { none = 0, cpu = 1, gpu = 2 };

struct AdaptiveStats {
    // p90 of the judged value, max(cpu, gpu); -1 without judged frames.
    Nanoseconds p90{-1};
    // Judged frames.
    std::uint32_t samples{};
    // Episodes of missed slots (DCS VR Control 0005: not single misses; see
    // AdaptiveConfig).
    std::uint32_t late{};
    // Each component on its own, -1 without samples.
    Nanoseconds cpu_p90{-1};
    Nanoseconds gpu_p90{-1};
    Nanoseconds latency_p90{-1};
    // Frames seen, and those of them with a GPU figure.
    std::uint32_t frames{};
    std::uint32_t gpu_samples{};
    AdaptiveLimiter limiter{AdaptiveLimiter::none};
    // DCS VR Control (0006): first synthetics handed over late in 3X
    // (add_late_leaders). 3X has nowhere lower to go, so nothing decides on
    // these; they are what the status record shows.
    std::uint32_t late_leaders{};
    // DCS VR Control (0007): the median of the judged value, -1 without
    // judged frames.
    Nanoseconds p50{-1};
};

struct AdaptiveDecision {
    std::uint32_t target{};     // 0: stay
    AdaptiveReason reason{AdaptiveReason::none};
    AdaptiveStats stats;
    Nanoseconds threshold{};
    // DCS VR Control (0007): a probe's part in this decision, the interval
    // to the next one as it will stand, the probe window's missed-slot
    // episodes so far, and the projected GPU load it saw (-1: none).
    AdaptiveProbeEvent probe{AdaptiveProbeEvent::none};
    Nanoseconds probe_interval{};
    std::uint32_t probe_late{};
    double projected_gpu_load{-1.0};
};

class AdaptiveFrameGenController {
public:
    explicit AdaptiveFrameGenController(AdaptiveConfig config = {}) noexcept;
    // DCS Control (0226): the session's own configuration, for callers that judge with its thresholds.
    [[nodiscard]] const AdaptiveConfig& config() const noexcept { return config_; }

    // Starts (or restarts) in `mode` at `now`; the dwell counts from here.
    void start(std::uint32_t mode, Nanoseconds now) noexcept;
    // One application frame: its CPU time and its GPU time (negative: not
    // measured). A negative CPU time is ignored, and so is a frame either of
    // whose times is over the stall bound.
    void add_frame(Nanoseconds at, Nanoseconds cpu, Nanoseconds gpu) noexcept;
    // One frame's pipeline latency, release to first synthetic written.
    // Diagnostic, and the fallback for frames without a GPU figure.
    void add_latency(Nanoseconds at, Nanoseconds latency) noexcept;
    // Missed slots at `at`. Counted as episodes: one that falls within
    // late_episode_gap of the first miss of the current episode belongs to it.
    void add_late(Nanoseconds at, std::uint32_t count = 1) noexcept;
    // DCS VR Control (0006): first synthetics handed over late in 3X, counted
    // one by one (AdaptiveStats::late_leaders).
    void add_late_leaders(Nanoseconds at, std::uint32_t count = 1) noexcept;
    [[nodiscard]] AdaptiveDecision evaluate(
        Nanoseconds now, Nanoseconds period) const noexcept;
    // The caller applied a switch. DCS VR Control (0007): with the decision's
    // reason, so a probe is known for one.
    void switched(
        std::uint32_t to,
        Nanoseconds now,
        AdaptiveReason reason = AdaptiveReason::none) noexcept;
    // DCS VR Control (0009): the application stalled long enough to be a
    // new scene (see SceneChange). Starts over in the mode it is in, as if
    // the session had just begun there, except that the dwell is behind it:
    // every sample, missed slot and late first synthetic is forgotten, the
    // probe's backoff and the headroom rule's flap record are cleared, and
    // after scene_settle the ordinary rules decide at once (3X -> 2X as soon
    // as a full downshift_window has been seen, the first probe
    // scene_probe_delay later).
    void scene_changed(Nanoseconds now) noexcept;
    [[nodiscard]] Nanoseconds quiet_until() const noexcept { return quiet_until_; }
    // DCS VR Control (0007): the caller acted on a probe event that moves
    // nothing (AdaptiveProbeEvent::kept and ::skipped).
    void probe_kept(Nanoseconds now) noexcept;
    void probe_skipped(Nanoseconds now) noexcept;
    // DCS VR Control (0007): the GPU's load projected to 2X (a fraction of
    // the adapter's time), as last measured; see
    // projected_gpu_load_at_double_rate. Negative: not measured.
    void set_projected_gpu_load(Nanoseconds at, double load) noexcept;
    [[nodiscard]] bool probing() const noexcept { return probing_; }
    [[nodiscard]] Nanoseconds probe_interval() const noexcept {
        return probe_interval_;
    }
    [[nodiscard]] Nanoseconds next_probe_at() const noexcept {
        return next_probe_at_;
    }

    [[nodiscard]] std::uint32_t mode() const noexcept { return mode_; }
    [[nodiscard]] Nanoseconds downshift_window() const noexcept {
        return downshift_window_;
    }
    // DCS Control (0047): the back-off level at `now`, decayed by the clean
    // time since the last quick return to 3X, and the hold it puts before
    // 3X may leave (min_dwell at level 0); see
    // AdaptiveConfig::reversal_window.
    [[nodiscard]] std::uint32_t backoff_level(Nanoseconds now) const noexcept;
    [[nodiscard]] Nanoseconds hold(Nanoseconds now) const noexcept;
    // Over (now - span, now], ignoring what fell within settle of a switch.
    [[nodiscard]] AdaptiveStats stats(
        Nanoseconds now, Nanoseconds span) const noexcept;

private:
    static constexpr std::size_t kWorkSamples = 512;
    static constexpr std::size_t kLateEvents = 128;
    AdaptiveConfig config_;
    std::uint32_t mode_{3};
    Nanoseconds last_switch_{};
    Nanoseconds last_downshift_{-1};
    Nanoseconds downshift_window_{};
    std::array<Nanoseconds, kWorkSamples> frame_at_{};
    std::array<Nanoseconds, kWorkSamples> cpu_{};
    std::array<Nanoseconds, kWorkSamples> gpu_{};
    std::size_t frame_count_{};
    std::size_t frame_next_{};
    std::array<Nanoseconds, kWorkSamples> latency_at_{};
    std::array<Nanoseconds, kWorkSamples> latency_{};
    std::size_t latency_count_{};
    std::size_t latency_next_{};
    // Each entry is the first miss of an episode.
    std::array<Nanoseconds, kLateEvents> late_at_{};
    std::size_t late_count_{};
    std::size_t late_next_{};
    // 0006: one entry per late first synthetic, with its count.
    std::array<Nanoseconds, kLateEvents> late_leader_at_{};
    std::array<std::uint32_t, kLateEvents> late_leader_count_{};
    std::size_t late_leader_filled_{};
    std::size_t late_leader_next_{};
    // 0007: the probe.
    bool probing_{};
    // DCS VR Control (0008): kept after the probe's window, until the next
    // return to 3X; -1 when no probe is pending judgement.
    Nanoseconds probe_started_{-1};
    Nanoseconds probe_interval_{};
    Nanoseconds next_probe_at_{};
    double projected_gpu_load_{-1.0};
    Nanoseconds projected_gpu_load_at_{};
    // DCS VR Control (0009): nothing is decided before this, and nothing
    // before it is counted (scene_changed()).
    Nanoseconds quiet_until_{-1};
    // DCS Control (0047): the back-off. The level, the time its decay counts
    // from, and the last counted switch (when, and to which mode).
    std::uint32_t backoff_level_{};
    Nanoseconds backoff_at_{};
    Nanoseconds backoff_switch_at_{-1};
    std::uint32_t backoff_switch_to_{};
    // The highest level that still lengthens the hold.
    [[nodiscard]] std::uint32_t backoff_cap() const noexcept;
    // Missed-slot episodes after `from`, up to `now`.
    [[nodiscard]] std::uint32_t late_episodes_since(
        Nanoseconds from, Nanoseconds now) const noexcept;
    // stats() over (from, now], with no settle of its own.
    [[nodiscard]] AdaptiveStats stats_between(
        Nanoseconds from, Nanoseconds now) const noexcept;
};

// ---------------------------------------------------------------------------
// DCS VR Control (0007): the layer's holds on the application, attributed to
// the frame they delayed.
//
// Adaptive control's CPU figure is a frame's interval less the time the
// layer held the application. 0004 took only the thread that calls
// xrEndFrame into account, which misses an application whose frame starts on
// another thread: DCS World calls xrWaitFrame on its main thread once the
// render thread's xrEndFrame has returned, and the render thread begins its
// next frame only after that - a hold there delays the frame exactly as much
// as one on the render thread does, and was counted as the application's own
// work.
//
// Every hold is logged as an interval, with the thread it was on. A frame's
// blocked time is the union, within its interval, of
//   - every hold on the thread that ends the frame, wherever it falls, and
//   - holds on any other thread that fall between the frame's start and the
//     moment its own thread entered xrBeginFrame: the stretch in which the
//     frame was waiting to start at all.
// Holds on other threads after that overlap the frame's own work - a wait
// thread that sits in xrWaitFrame while the render thread draws costs the
// frame nothing - and are not counted. The union, not the sum: two threads
// held at once delay a frame once.
//
// Limits: what the application does between a hold on another thread and
// its own xrBeginFrame (its simulation step, say) is still counted as its
// work, which it is; and a hold the layer cannot see - the application
// waiting on its own threads, or on its GPU - is work too, as far as this
// can tell.
struct BlockedSplit {
    // The union described above.
    Nanoseconds total{};
    // Of it, the frame thread's own holds alone (0004's figure).
    Nanoseconds own{};
};

class BlockedIntervalLog {
public:
    static constexpr std::size_t kCapacity = 512;

    void add(std::uint32_t thread, Nanoseconds start, Nanoseconds end) noexcept;
    // Over (from, to]: the frame thread's holds, and other threads' up to
    // other_until (clamped into the interval).
    [[nodiscard]] BlockedSplit blocked(
        Nanoseconds from,
        Nanoseconds to,
        std::uint32_t frame_thread,
        Nanoseconds other_until) const noexcept;
    void reset() noexcept;

private:
    struct Entry {
        Nanoseconds start{};
        Nanoseconds end{};
        std::uint32_t thread{};
    };
    std::array<Entry, kCapacity> entries_{};
    std::size_t next_{};
    std::size_t filled_{};
};

// ---------------------------------------------------------------------------
// DCS VR Control (0007): GPU busy time per application frame.
//
// 0004 timed the application's frame with two GPU timestamps on its own
// context, opened at its release and closed at its next xrEndFrame. That is
// a span, not busy time: on a title that submits as it records, the GPU
// waits for the CPU inside it, so a CPU-bound frame reads as long on the GPU
// as on the CPU, plus the tail of its last commands - on the live DCS flight
// 24-33 ms of "GPU" a frame against a 16-28 ms CPU, with the headset's own
// GPU readout at 50-67%. Timestamps alone cannot tell idle from busy inside
// one stretch of commands.
//
// The operating system's GPU scheduler can: it keeps, per process and per
// engine (node), the time that process's work actually ran (what Task
// Manager shows). The layer samples it a few times a second off the render
// path and feeds the deltas here with the count of application frames: busy
// per frame is the busiest engine's running time over the frames in
// between. It covers everything the process put on that engine - the
// application's frame, the layer's synthesis and copies - and nothing it did
// not run, so idle gaps never count. The adapter's own counters give the
// whole GPU's load, the compositor's and every other process's included,
// which projected_gpu_load_at_double_rate uses.
//
// Limits: a sample spans several frames, so a frame's figure is the average
// over its sample (a single long frame is diluted); engines run concurrently
// and only the busiest is taken, which is right for a GPU-bound title and an
// underestimate for one that alternates engines heavily; and another
// process's work on the same engine slows this one's without showing in its
// figure (it shows in the adapter's load).
struct GpuBusySample {
    Nanoseconds at{};
    // Deltas since the previous sample: the busiest of the process's engines
    // and the busiest of the adapter's (each the max of per-engine deltas),
    // the application frames ended, and the wall time between the samples.
    Nanoseconds process_busy_delta{};
    Nanoseconds adapter_busy_delta{};
    std::uint64_t frames_delta{};
    Nanoseconds span{};
};

struct GpuBusyReading {
    bool valid{};
    Nanoseconds at{};
    // Busy per application frame, -1 without frames in the sample.
    Nanoseconds per_frame{-1};
    // Fractions of the sample's wall time.
    double process_load{};
    double adapter_load{};
};

class GpuBusyMeter {
public:
    // Samples shorter than this are folded into the next one.
    static constexpr Nanoseconds kMinimumSpan = 150 * kMillisecond;
    void observe(const GpuBusySample& sample) noexcept;
    [[nodiscard]] GpuBusyReading latest() const noexcept { return latest_; }
    // The latest reading if it is no older than `max_age` at `now`; an
    // invalid one otherwise.
    [[nodiscard]] GpuBusyReading fresh(
        Nanoseconds now, Nanoseconds max_age) const noexcept;
    void reset() noexcept { *this = GpuBusyMeter{}; }

private:
    GpuBusySample pending_{};
    GpuBusyReading latest_{};
};

// DCS Control (0148): whether the application's next frame gets a GPU bracket
// (xrfg::FrameGpuTimer, opened when its xrEndFrame returns). The bracket is
// only the fallback of the judged GPU figure: sample_application_throughput
// judges the sampler's busy time while its reading is valid, carries frames
// and is at most kSecond old, and the bracket otherwise. The D3D11 bracket
// costs two Flushes of the application's context per frame, so it runs only
// while the reading is not valid, carries no frames, or is older than
// kSecond - kGpuBracketLead: brackets run for kGpuBracketLead (two of the
// sampler's 250 ms intervals) before the reading turns stale, so the ones the
// fallback takes (collected within the last 250 ms) are there when it does.
// `sampler`: whether the session has a sampler at all.
inline constexpr Nanoseconds kGpuBracketLead = 500 * kMillisecond;
[[nodiscard]] inline constexpr bool frame_gpu_bracket_wanted(
    bool sampler, const GpuBusyReading& busy, Nanoseconds now) noexcept {
    return !sampler || !busy.valid || busy.per_frame < 0 ||
        now - busy.at > kSecond - kGpuBracketLead;
}

// The adapter's load if the application ran at one and a half times its 3X
// rate (3X -> 2X): its own share grows by half, everyone else's stays.
// Inputs as fractions of wall time; the result can exceed 1, which is the
// point of it.
[[nodiscard]] double projected_gpu_load_at_double_rate(
    double process_load, double adapter_load) noexcept;

// ---------------------------------------------------------------------------
// DCS VR Control (0007): 3X with the deeper pipeline.
//
// In 3X the application is released on the presenter's count, once every
// three slots, at the slot its previous frame's real one goes out in; its
// next frame's first synthetic takes the slot after that, a single period
// later. Under a pipelined application (DCS World's shape: the presenter
// keeps no frame to repeat and waits for the next one instead) that phase
// never moves, so a frame that needs more than a period to render and
// synthesize sends every first synthetic out late - on the live flight, 16
// to 28 ms of work against an 11.1 ms period, all of them, until the
// late-frame skip stopped making them (the headset saw 60 distinct frames a
// second).
//
// The deeper pipeline re-presents the previous real frame in one slot, once:
// from then on every frame goes out a slot later than it would have - the
// application keeps its rate (that slot advances the presenter's count like
// any other) and its first synthetic has two periods instead of one, paid
// for in a period of latency. If first synthetics still go out late -
// kGrowLate or more of a window of kWindow of them, in kGrowWindows windows
// in a row, so that one hitch (a frame of 90 ms late three first synthetics
// at once) does not add a period of latency for good - one more slot is
// taken the same way, up to kMaxSlots. Slack beyond what the frames use is
// not given back by removing a slot but by the release delay, which keeps one
// period of it in hand (triple_slack_for_tuner).
//
// DCS VR Control (0009): up to four slots, not two. 0007 reasoned that with
// two the first synthetic has the whole three-period cycle, "all an
// application that holds 3X at all can need" - true of its rate, not of its
// latency. A pipelined application starts a frame before the previous one's
// GPU work is done: on a live DCS flight at 30 frames a second (33.5 ms
// apart) a frame took 33 ms from release to its first synthetic in a light
// mission and 36-40 ms in a heavy one and right after a reload. With two
// slots (33.3 ms) the light mission just made it and the others never did:
// every first synthetic went out late, the late-frame skip took over and
// the headset saw 60 distinct frames a second at 30 real ones. Four slots
// give the first synthetic five periods (55.6 ms at 90 Hz). The
// kGrowLateFast-th late one of a window takes the next slot at once (a
// sustained shortfall shows in every first synthetic): the window closes
// there, not at its end, which is a second away at 30 frames a second.
// Otherwise kGrowLate in kGrowWindows windows in a row, so one hitch does not
// add a period.
// Slots are given back only by a new shape: a switch, a new presenter, or a
// scene change (the application stalling drains the queue).
//
// DCS Control (0029): and one at a time once the depth is more than it needs.
// One late episode could add up to four periods (44 ms at 90 Hz) for the rest
// of a mission. After kShrinkWindows windows in a row in which every first
// synthetic was written more than half a period before its hand-over
// (triple_depth_leader_spare) and none was late or missed, one slot is given
// back: the presenter drops one queued first synthetic at its own slot (its
// second synthetic, already written, takes that slot), the reverse of the
// re-presented slot that took it. Never below kBaseSlots, the slot the arm
// takes. Not within the dwell after a slot was taken (kDwellWindows windows,
// doubled up to kMaxDwellWindows when a slot is taken within kFlapWindows of
// one given back), so it cannot oscillate. Off SteamVR only: there a first
// synthetic's slack is measured; SteamVR's yes/no lateness says nothing
// about room to spare.
//
// It is not done by holding every first synthetic until it is a period old
// (2X's deeper pipeline): under a pipelined application there is no frame to
// hold with, and a hold for age would add a slot every time the application
// ran a little late - a pipeline that only ever deepens.
//
// Armed whenever the session takes 3X with the deeper pipeline (its start,
// a switch, a new presenter), which also forgets the slots taken before;
// taken at the first slot after a real frame whose first synthetic (or the
// late-frame skip's one synthetic) is waiting or not yet there, when there
// is a frame to re-present.
struct TripleDepth {
    static constexpr std::uint32_t kMaxSlots = 4;
    static constexpr std::uint32_t kWindow = 30;
    static constexpr std::uint32_t kGrowLate = 3;
    static constexpr std::uint32_t kGrowWindows = 2;
    static constexpr std::uint32_t kGrowLateFast = 10;
    // DCS Control (0029): giving slots back.
    static constexpr std::uint32_t kBaseSlots = 1;
    static constexpr std::uint32_t kShrinkWindows = 3;
    static constexpr std::uint32_t kDwellWindows = 10;
    static constexpr std::uint32_t kMaxDwellWindows = 80;
    static constexpr std::uint32_t kFlapWindows = 30;

    bool active{};               // 3X with the deeper pipeline in force
    bool pending{};              // a slot is wanted
    std::uint32_t slots{};       // taken in this shape
    std::uint32_t inserted{};    // taken over the session, for the log
    std::uint32_t window{};
    std::uint32_t window_late{};
    std::uint32_t late_windows{}; // in a row
    // DCS Control (0029).
    bool shrink_pending{};             // a slot is to be given back
    std::uint32_t given_back{};        // over the session, for the log
    std::uint32_t window_spare{};
    std::uint32_t spare_windows{};     // in a row
    std::uint32_t dwell{};             // windows before one may be given back
    std::uint32_t dwell_length{kDwellWindows};
    std::uint32_t since_given_back{kFlapWindows}; // windows, saturating

    void arm(bool deep_pipeline, std::uint32_t frames_per_application_frame) noexcept {
        active = deep_pipeline && frames_per_application_frame > 2;
        pending = active;
        slots = 0;
        window = 0;
        window_late = 0;
        late_windows = 0;
        // DCS Control (0029): a new shape keeps no record of the old one's.
        shrink_pending = false;
        window_spare = 0;
        spare_windows = 0;
        dwell = 0;
        dwell_length = kDwellWindows;
        since_given_back = kFlapWindows;
    }
    // One first synthetic's slot (not a re-presented one of this): whether
    // it was late. Returns true when this asks for one more slot.
    // DCS Control (0029): and whether it had more than half a period to
    // spare (triple_depth_leader_spare); enough windows of nothing but those
    // set shrink_pending. A late one cancels a give-back still pending.
    // Counted at kMaxSlots as well, where only a give-back can follow.
    bool observe_leader(bool late, bool spare = false) noexcept {
        if (!active || pending) {
            return false;
        }
        ++window;
        window_late += late ? 1U : 0U;
        window_spare += spare && !late ? 1U : 0U;
        if (late) {
            shrink_pending = false;
        }
        // Closes early only to grow, so every window counted below (the
        // dwell, the spare ones, those since a give-back) is a whole one.
        const bool fast = slots < kMaxSlots && window_late >= kGrowLateFast;
        if (window < kWindow && !fast) {
            return false;
        }
        const bool all_spare = window_late == 0 && window_spare >= window;
        late_windows = window_late >= kGrowLate ? late_windows + 1 : 0;
        window = 0;
        window_late = 0;
        window_spare = 0;
        const bool grow =
            fast || (slots < kMaxSlots && late_windows >= kGrowWindows);
        if (grow) {
            late_windows = 0;
            spare_windows = 0;
            shrink_pending = false;
            pending = true;
            return true;
        }
        if (since_given_back < kFlapWindows) {
            ++since_given_back;
        }
        if (dwell > 0) {
            --dwell;
        }
        spare_windows = all_spare ? spare_windows + 1 : 0;
        if (!shrink_pending && dwell == 0 && slots > kBaseSlots &&
            spare_windows >= kShrinkWindows) {
            shrink_pending = true;
            spare_windows = 0;
        }
        return false;
    }
    // At a slot after a real frame (gen1_slot): whether this slot is the one
    // re-presented. `leader_or_empty`: the front of the queue is a first
    // synthetic, or nothing is queued. `can_repeat`: a frame to re-present.
    [[nodiscard]] bool take(
        bool gen1_slot, bool leader_or_empty, bool can_repeat) noexcept {
        if (!pending || !gen1_slot || !leader_or_empty || !can_repeat) {
            return false;
        }
        pending = false;
        ++slots;
        ++inserted;
        window = 0;
        window_late = 0;
        late_windows = 0;
        // DCS Control (0029): the dwell after any grow; doubled when this
        // slot came back soon after one was given back.
        window_spare = 0;
        spare_windows = 0;
        shrink_pending = false;
        dwell_length = since_given_back < kFlapWindows
            ? (dwell_length * 2 < kMaxDwellWindows ? dwell_length * 2
                                                   : kMaxDwellWindows)
            : kDwellWindows;
        dwell = dwell_length;
        return true;
    }
    // DCS Control (0029): at a first synthetic's slot with a give-back
    // pending: whether one slot is given back now. `can_drop`: the frame
    // waiting is a first synthetic, written, with its second synthetic
    // queued and written behind it (the caller drops the first). Never
    // below kBaseSlots.
    [[nodiscard]] bool give_back(bool can_drop) noexcept {
        if (!shrink_pending || !can_drop || !active || pending ||
            slots <= kBaseSlots) {
            return false;
        }
        shrink_pending = false;
        --slots;
        ++given_back;
        window = 0;
        window_late = 0;
        window_spare = 0;
        late_windows = 0;
        spare_windows = 0;
        since_given_back = 0;
        return true;
    }
    // DCS VR Control (0009): every slot it can take is taken and none is
    // wanted - only then may the late-frame skip judge lateness.
    [[nodiscard]] bool exhausted() const noexcept {
        return !active || (!pending && slots >= kMaxSlots);
    }
};

// DCS Control (0257): the once-per-frame hold of fixed 3X with the deeper
// pipeline, and the depth TripleDepth took.
//
// The hold ends when the presenter has counted the frame's own slots since
// the last release, and the next one was counted from where the presenter
// stood then. A release that comes a slot late - the application's thread
// woke after the presenter had counted once more, or the application was
// behind just as a slot was taken - so moved every later release a slot
// later for good: a slot of the depth was gone, and TripleDepth, which only
// counts what it took, went on counting it. At kMaxSlots it can take no more,
// and every first synthetic is late until the next scene change (measured
// 2026-12-21, 90 Hz, fixed 3X: 30 missed slots a second, the GPU at 45 %).
//
// This is how many of the `surplus` slots of a release stay owed: the next
// hold is counted from that much earlier, so the application makes them up.
// Never more than the depth holds (`slots`): an application that cannot make
// them up waits for nothing, as before, and one that recovers has the
// depth back that was taken, no more. Nothing is owed without a slot taken.
[[nodiscard]] constexpr std::uint64_t triple_hold_owed(
    bool active, std::uint32_t slots, std::uint64_t surplus) noexcept {
    return !active ? 0U : surplus < slots ? surplus : slots;
}
// The display time a release `owed` slots late is counted from: that of the
// slot it would have come in. The frame lands where it would have.
[[nodiscard]] constexpr std::int64_t triple_owed_anchor(
    std::int64_t display_time, std::uint64_t owed, std::int64_t period) noexcept {
    const std::int64_t back = static_cast<std::int64_t>(owed) * period;
    return period <= 0 || back >= display_time ? display_time : display_time - back;
}

// ---------------------------------------------------------------------------
// DCS VR Control (0009): a scene change.
//
// DCS World loads a mission with its render loop stopped: on a live flight the
// application's xrEndFrame calls were 22-34 s apart at each load (and 1.8-
// 2.2 s apart at a mission's end), and the frames after it streamed and
// compiled for seconds. Everything the latency controls had learned belonged
// to the scene before: adaptive control switched to 3X on the first frames'
// p90 (46-215 ms) within half a second of every mission start, the probe was
// backed off to 80 s by the previous mission's failures, the late-frame skip
// stayed on, and 3X's deeper pipeline counted slots the drained queue no
// longer had. A gap between two of the application's xrEndFrame calls of
// kSceneChangeGap or more starts all of them over.
inline constexpr Nanoseconds kSceneChangeGap = 1 * kSecond;

[[nodiscard]] constexpr bool scene_change_gap(Nanoseconds gap) noexcept {
    return gap >= kSceneChangeGap;
}

// DCS Control (0045): a scene change's reset of the presenter's state, which
// needs the presenter's content lock, kept across the application's
// xrEndFrame calls until that lock is had. 0042 kept the whole gap instead:
// while a presenter wedged in the runtime's xrEndFrame held the lock (the
// stall latch tripped), every frame started the adaptive controllers over
// again, logged a cadence step, and waited for the lock 250 ms. Now the
// controllers start over once per gap (begin, at the gap's first attempt,
// on that attempt's samples), and only the locked part is retried: waited
// for, bounded, at a gap's first attempt while generation runs, and only
// tried at once (zero_wait) on a retry or while the latch has tripped. A
// newer gap replaces a pending one.
struct SceneReset {
    bool pending{};
    bool retrying{};
    Nanoseconds gap{-1};

    void begin(Nanoseconds new_gap) noexcept {
        pending = true;
        retrying = false;
        gap = new_gap;
    }
    [[nodiscard]] bool zero_wait(bool stalled) const noexcept {
        return retrying || stalled;
    }
    // The lock was not had: kept for the next frame.
    void missed() noexcept {
        retrying = pending;
    }
    void done() noexcept {
        pending = false;
        retrying = false;
        gap = -1;
    }
};

// DCS VR Control (0009): whether a first synthetic was late for the deeper
// pipeline's purposes, off SteamVR: handed over late (`handed_late`, as 0007
// judged it - a slot that came with nothing queued is that too), or written
// too long after its hand-over, by its slack sample (written before its
// hand-over, negative after; see lead_slack_with_lateness). 0007 judged the
// hand-over alone, so a first synthetic handed over on time and written long
// after - what the runtime then waits for, and misses its slot on - never
// asked for depth. Late past half a period: on the live flight first synthetics
// written up to 2 ms after their hand-over were shown (the headset missed
// 0-4 frames a second), and ones written 10-13 ms after missed (29 a
// second).
[[nodiscard]] constexpr bool triple_depth_leader_late(
    Nanoseconds slack, Nanoseconds period, bool handed_late = false) noexcept {
    return handed_late || (period > 0 && slack < -(period / 2));
}

// DCS Control (0029): whether a first synthetic had room to spare for the
// deeper pipeline to give a slot back: handed over on time and written more
// than half a period before its hand-over. With one period less it would
// still be written within half a period of its hand-over, which
// triple_depth_leader_late counts as on time.
[[nodiscard]] constexpr bool triple_depth_leader_spare(
    Nanoseconds slack, Nanoseconds period, bool handed_late = false) noexcept {
    return !handed_late && period > 0 && slack > period / 2;
}

// The release delay's slack sample in 3X with the deeper pipeline: a period
// of the measured slack is the depth itself and is not given back as delay,
// so the tuner keeps that period in hand (it raises only past a period plus
// kSlackMargin, and backs off as soon as less than a period is left).
//
// DCS VR Control (0008): `deep_pipeline` is whether a slot has actually been
// taken (TripleDepth::slots > 0), not the configuration: until one is, the
// pipeline is 3X's shallow one and there is no period of depth to keep.
[[nodiscard]] constexpr Nanoseconds triple_slack_for_tuner(
    Nanoseconds slack, Nanoseconds period, bool deep_pipeline) noexcept {
    return deep_pipeline && period > 0 ? slack - period : slack;
}

// ---------------------------------------------------------------------------
// DCS Control (0029): the application's waits for the presenter, bounded.
//
// The application's xrEndFrame waits on the presenter thread four ways: for
// room in its queue (capacity), for it to drain (idle), for a submission to
// reach the runtime, and for the once-per-pair hold. None had a bound: a
// presenter stalled in a runtime call, or behind a fence that never
// signalled, froze the game with it. Each wait now runs kWaitBound at a time.
// The first time one runs out the latch trips (logged once by the caller),
// and from then on generation fails open: the application's frames pass
// through without synthesis, as with the tray's off switch, and a wait that
// runs out again - kStalledWaitBound, shorter, so the game keeps a usable
// rate while the presenter is gone - lets the application go on without
// it. The latch is re-armed by a scene change, a new presenter or the
// runtime focusing the session again, each of which opens a quiet period of
// kQuiet (adaptive control's scene settle) in which a wait that runs out
// keeps waiting instead: a mission's first frames, or a presenter's first,
// may take that long.
//
// DCS Control (0040): and in flight. In the pipelined presenter mode none of
// those comes after a single hitch of the runtime's (one xrEndFrame over
// half a second), so frame generation stayed off until the next mission. The
// frames passed through meanwhile still go through the presenter, with
// bounded waits for it to drain and to hand their frame to the runtime: once
// kHealthyFrames of them in a row did both within kHealthyWait, and at least
// rearm_delay() has passed since the trip (2 s, doubled with each trip this
// session, at most 64 s, so a runtime that keeps hitching is not chased),
// the latch is re-armed.
//
// DCS Control (0042): at most 16 s, and the doubling decays. Each kRearmDecay
// (60 s) armed without a trip halves the delay the trips so far had built
// (down to the base 2 s) before the next trip doubles it, so a few unrelated
// hitches over a long flight no longer make every later one cost the cap
// (trips 75 s apart had reached 64 s in a live flight).
enum class StallVerdict : std::uint32_t {
    keep_waiting = 0,
    tripped = 1,  // the latch tripped now: the caller logs it, once
    stalled = 2,  // tripped before: fail open again, silently
};

struct GenerationStall {
    static constexpr Nanoseconds kWaitBound = 500 * kMillisecond;
    static constexpr Nanoseconds kStalledWaitBound = 250 * kMillisecond;
    static constexpr Nanoseconds kQuiet = 2 * kSecond;
    // DCS Control (0040).
    static constexpr std::uint32_t kHealthyFrames = 90;
    static constexpr Nanoseconds kHealthyWait = 50 * kMillisecond;
    static constexpr Nanoseconds kRearmDelay = 2 * kSecond;
    // DCS Control (0042): 16 s (0040: 5, 64 s).
    static constexpr std::uint32_t kRearmDelayDoublings = 3;
    static constexpr Nanoseconds kRearmDecay = 60 * kSecond; // DCS Control (0042)

    bool stalled{};
    std::uint32_t trips{};
    Nanoseconds quiet_until{-1};
    // DCS Control (0040): when the latch last tripped, and the passed-through
    // frames since whose waits were all well within the bound.
    Nanoseconds tripped_at{};
    std::uint32_t healthy_frames{};
    // DCS Control (0042): the doublings rearm_delay() holds (0 before any
    // trip, 1 the base delay), decayed at each trip by the armed time since
    // the last re-arm (rearmed_at).
    std::uint32_t delay_level{};
    Nanoseconds rearmed_at{};

    [[nodiscard]] Nanoseconds wait_bound() const noexcept {
        return stalled ? kStalledWaitBound : kWaitBound;
    }
    // A bounded wait ran out at `now`.
    [[nodiscard]] StallVerdict timed_out(Nanoseconds now) noexcept {
        if (stalled) {
            healthy_frames = 0; // DCS Control (0040)
            return StallVerdict::stalled;
        }
        if (now < quiet_until) {
            return StallVerdict::keep_waiting;
        }
        stalled = true;
        ++trips;
        tripped_at = now; // DCS Control (0040)
        healthy_frames = 0;
        // DCS Control (0042): halved for each kRearmDecay armed since the
        // last re-arm, then doubled for this trip.
        if (delay_level > 0 && now > rearmed_at) {
            const auto halvings = (now - rearmed_at) / kRearmDecay;
            delay_level = halvings >= static_cast<Nanoseconds>(delay_level)
                ? 0
                : delay_level - static_cast<std::uint32_t>(halvings);
        }
        delay_level = std::min<std::uint32_t>(delay_level + 1, kRearmDelayDoublings + 1);
        return StallVerdict::tripped;
    }
    void rearm(Nanoseconds now) noexcept {
        stalled = false;
        quiet_until = now + kQuiet;
        healthy_frames = 0; // DCS Control (0040)
        rearmed_at = now; // DCS Control (0042)
    }
    // DCS Control (0040): how long a trip holds at least, doubled with each
    // trip after the first. DCS Control (0042): and halved back for each
    // kRearmDecay without one.
    [[nodiscard]] Nanoseconds rearm_delay() const noexcept {
        const std::uint32_t doublings =
            std::min<std::uint32_t>(delay_level > 0 ? delay_level - 1 : 0, kRearmDelayDoublings);
        return kRearmDelay << doublings;
    }
    // DCS Control (0040): a frame passed through while stalled, all its
    // bounded waits held (`waits_held`), together `waited` long. True when
    // the latch should be re-armed now (the caller re-arms and logs it).
    [[nodiscard]] bool passed_through(Nanoseconds now, Nanoseconds waited, bool waits_held) noexcept {
        if (!stalled) {
            healthy_frames = 0;
            return false;
        }
        if (!waits_held || waited < 0 || waited > kHealthyWait) {
            healthy_frames = 0;
            return false;
        }
        if (healthy_frames < kHealthyFrames) {
            ++healthy_frames;
        }
        return healthy_frames >= kHealthyFrames && now - tripped_at >= rearm_delay();
    }
};

// Waits on `condition` (held through `lock`) until `predicate` holds, at
// most bound() at a time. When a bound runs out, on_timeout() says whether
// to keep waiting. True when the predicate held, false when given up.
template <typename Condition, typename Lock, typename Predicate,
          typename Bound, typename OnTimeout>
[[nodiscard]] bool wait_bounded(
    Condition& condition,
    Lock& lock,
    Predicate predicate,
    Bound bound,
    OnTimeout on_timeout) {
    for (;;) {
        if (condition.wait_for(
                lock, std::chrono::nanoseconds(bound()), predicate)) {
            return true;
        }
        if (!on_timeout()) {
            return predicate();
        }
    }
}

// ---------------------------------------------------------------------------
// DCS Control (0029): where a synthetic belongs, from measured times.
//
// The layer places synthetic `index` (of frames - 1, counted from the first
// shown; it goes out frames - 1 - index display periods before its real
// frame) at 1 - (frames - 1 - index) * period / interval of the way from the
// previous application frame to the current one. The interval it had was
// the difference of the display times the application was told - virtual
// times, whole periods apart, so the fraction was always a third, two thirds
// or a half. After a late application frame the content of the two frames is
// further apart than that: this takes the interval from when the application
// was released for each of them (its frame starts there), measured.
//
// Only off the regular cadence: within kRegularBand of frames periods the
// fixed answer stands (the measured one would only add the release's
// jitter). Nothing when either release is missing, out of order, or the
// interval implausible - no longer than the synthetics need, or more than
// twice the cadence - and the caller keeps its own answer. Clamped to [0, 1].
//
// DCS Control (0040): `previous_frames`, where known (not 0), is the previous
// frame's own cadence. The interval between the two releases is the previous
// frame's hold - its cadence - not the current one's, so across a change of
// cadence (adaptive cadence's 2 <-> 3, or a 2X <-> 3X switch) the regular
// interval read as a late or early frame: 3 -> 2 put the synthetic at 2/3
// instead of 1/2, and 2 -> 3 flipped between 0.05 and 1/3 on a release's
// jitter. The regular cadence, and the twice-the-cadence bound, are the
// previous frame's; the synthetics' own positions stay the current frame's.
inline constexpr Nanoseconds kRegularBandDivisor = 4; // a quarter period

[[nodiscard]] inline std::optional<float> measured_interpolation_fraction(
    Nanoseconds previous_release,
    Nanoseconds current_release,
    Nanoseconds period,
    std::uint32_t frames,
    std::uint32_t index,
    std::uint32_t previous_frames = 0) noexcept {
    if (period <= 0 || frames < 2 || index + 1 >= frames ||
        previous_release <= 0 || current_release <= previous_release) {
        return std::nullopt;
    }
    const Nanoseconds interval = current_release - previous_release;
    const Nanoseconds cadence = period *
        static_cast<Nanoseconds>(previous_frames != 0 ? previous_frames : frames);
    if (interval <= period * static_cast<Nanoseconds>(frames - 1) ||
        interval > cadence * 2) {
        return std::nullopt;
    }
    const Nanoseconds off = interval > cadence ? interval - cadence
                                               : cadence - interval;
    if (off <= period / kRegularBandDivisor) {
        return std::nullopt;
    }
    const Nanoseconds before =
        period * static_cast<Nanoseconds>(frames - 1 - index);
    const double fraction = 1.0 -
        static_cast<double>(before) / static_cast<double>(interval);
    return static_cast<float>(
        fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction));
}

// ---------------------------------------------------------------------------
// DCS Control (0032): per-frame cadence (`[ofxr] adaptive_cadence=1`, under
// adaptive_frame_gen=1).
//
// Adaptive 2X/3X picks one multiplier for seconds at a time. An application
// that can render 40 frames a second at 90 Hz is then held to 30 in 3X, or
// in 2X misses a slot every few frames and the headset sees the previous
// frame again. Under adaptive cadence the session keeps 2X's shape (its
// queue, its depth, its release steering) and every application frame has a
// cadence N of its own:
//
//   - N is this controller's decision as it stands when the application
//     waits for the frame (xrWaitFrame): 2 when its next frame is predicted
//     to fit in two periods, 3 when not, 1 at 1X. The application is handed
//     N periods; the frame carries N, makes N - 1 synthetics at k / N and is
//     held N presenter frames once it is queued. What it queues is what the
//     presenter takes before the next release, so the queue keeps its depth
//     whatever the mix.
//   - The display time it is told advances by N periods from the frame
//     before's (cadence_told_time), plus every slot the presenter lost in
//     between (one the runtime skipped, one shown again) and less what a
//     frame queued short of its own N (a prime, a pass-through). The queue
//     is first in, first out, so the real frame lands exactly there, through
//     every change of N.
//   - 1X: an application with room to spare at the full rate is shown
//     unchanged, one frame per period, no synthesis at all.
//
// A frame that turns out late anyway is shown where the slot it missed puts
// it: its synthetics are placed by the measured interval (DCS Control 0029),
// and the frames told after it carry the lost slot.
//
// The prediction is the p90 of max(CPU, GPU) per application frame (the
// evidence AdaptiveFrameGenController judges) over the last `window`:
//   2 -> 3   over up_fraction of two periods, or up_late_episodes missed-slot
//            episodes at 2 within late_window
//   3 -> 2   at most down_fraction of two periods, and a run of decisions at
//            3 behind it: min_run_three, doubled (up to max_run_three) each
//            time missed slots bring 3 back within flap_window of leaving
//            it, back to min_run_three once 2 has held that long
// so it does not flap on a margin (the 10-point band) or on an application
// that cannot hold 2 for long (the run). Slots missed at 3 decide nothing:
// there is nothing slower to go to.
//
// 1X, only ever from 2:
//   enter   the p90s of CPU and of GPU at 1X (the GPU less the layer's
//           synthesis, which 1X frees; its copies stay) both at most
//           one_enter_fraction of the period, continuously for
//           one_enter_hold with no missed slot, and one_spacing since the
//           last change into or out of 1X (or the backoff, if longer)
//   leave   one_exit_episodes missed-slot episodes within late_window, or the
//           p90 over one_exit_window above one_exit_fraction of the period,
//           or a scene change (at once); nothing is judged, and no sample or
//           miss counts, in the first one_grace after entering. Back at 2,
//           the misses 1X had are forgotten (they would send it on to 3)
//   backoff an attempt that ends within one_failed_within (not by a scene
//           change or a stop) failed: the next waits one_backoff_first, then
//           twice that each time up to one_backoff_max; 1X held for
//           one_reset_after clears it
//
// Cost: one decision per application frame, two small sorts of at most
// kSamples values - about a microsecond on the xrEndFrame thread. No GPU
// work. All times are nanoseconds on the caller's monotonic timeline.
struct CadenceConfig {
    Nanoseconds window{500 * kMillisecond};
    std::uint32_t min_samples{6};
    double up_fraction{0.95};
    double down_fraction{0.85};
    std::uint32_t min_run_three{10};
    std::uint32_t max_run_three{640};
    Nanoseconds flap_window{5 * kSecond};
    Nanoseconds late_episode_gap{100 * kMillisecond};
    Nanoseconds late_window{1 * kSecond};
    std::uint32_t up_late_episodes{2};
    Nanoseconds stall{250 * kMillisecond};
    bool one_enabled{true};
    double one_enter_fraction{0.80};
    Nanoseconds one_enter_hold{5 * kSecond};
    Nanoseconds one_spacing{15 * kSecond};
    double one_exit_fraction{0.95};
    Nanoseconds one_exit_window{500 * kMillisecond};
    std::uint32_t one_exit_episodes{2};
    Nanoseconds one_grace{1 * kSecond};
    Nanoseconds one_failed_within{30 * kSecond};
    Nanoseconds one_backoff_first{30 * kSecond};
    Nanoseconds one_backoff_max{240 * kSecond};
    Nanoseconds one_reset_after{60 * kSecond};
    // DCS Control (0070): see CadencePreference. Whether 1X is left on the
    // p90 over one_exit_fraction of the period, and a second, slower miss
    // rule: one_exit_sparse_episodes missed-slot episodes within
    // one_exit_sparse_window (0: none), counted from the grace's end.
    bool one_exit_slow{true};
    std::uint32_t one_exit_sparse_episodes{0};
    Nanoseconds one_exit_sparse_window{10 * kSecond};
    // DCS Control (0071): the gap that makes two misses at 1X two episodes
    // (late_episode_gap at 2 and 3), and how many attempts at 1X may fail in
    // a row before it is not tried again until the scene changes (0: no
    // limit). See CadencePreference.
    Nanoseconds one_late_episode_gap{100 * kMillisecond};
    std::uint32_t one_max_failed{0};
    // DCS Control (0072): missed slots at 2 send it to 3 only while the p90
    // work is over this fraction of two periods (0: always, as 0032).
    // Flown with 0071 (static sea view, 12.7 ms of work, Smoothness buffer
    // off): after a failed 1X the application's frames reached the presenter
    // 3-5 ms after each slot's wait - its queue one slot short, the release
    // on starvation - which the 2 ms line counts missed, 8-9 a second; that
    // sent a view with 57% of two periods of work to 3, where the misses went
    // on and 30 frames a second were rendered for the rest of the flight
    // (2 held with none before the attempt). 3 gives time, which was not
    // short: there it stays at 2. See CadencePreference.
    double up_late_min_fraction{0.0};
    // DCS Control (0075), from the review of 0070-0074:
    //  - up_late_gate_clean: 0072's rule above holds only for the misses a
    //    failed 1X leaves behind - from a 1X left on misses or on the work
    //    until 2 has gone this long without a missed slot (or 1X is entered
    //    again, or the scene changes). After that, and in a session that
    //    never tried 1X, missed slots at 2 go to 3 as in 0032, whatever the
    //    work: judder that is not the application's own reaches 3 again.
    //  - one_enter_cpu_fraction: the CPU's own entry limit (0: the same as
    //    one_enter_fraction). The estimate that reads high at 2 is the
    //    GPU's - busy time per frame at half the rate; the CPU's is the
    //    frame's interval less its holds and reads the same at either rate -
    //    so 1.10 or 1.25 of the period there only lets in attempts that
    //    cannot hold.
    //  - one_give_up_clean: given up (one_max_failed), 1X is tried once more
    //    when 2 has passed the entry test this long without a missed slot,
    //    or for one_enter_hold with CPU and GPU at 0032's own 0.80 (the work
    //    dropped); 0: only a scene change lifts it. A mission restarted
    //    without the one-second gap a scene change needs no longer leaves
    //    1X off for the session. That attempt failing gives up again.
    Nanoseconds up_late_gate_clean{5 * kSecond};
    double one_enter_cpu_fraction{0.0};
    Nanoseconds one_give_up_clean{0};
    // DCS Control (0079), GitHub #23: 3 answers for the missed slots that
    // sent 2 there. A reporter's flights (bundled Quad Views, Smoothness
    // buffer off, 14-17.6 ms of work against the 18.9 ms a return to 2
    // asks): every first synthetic was handed over 3-6 ms late at 3 as it
    // had been at 2 - the application's release was a slot off, which no
    // cadence changes - so each return to 2 lasted 6-9 frames and doubled
    // the next stay at 3 to 640 decisions: 30 frames a second for 21 s at a
    // time, where a fixed 2X held 45. With this on (off here: the layer
    // turns it on, `[ofxr] cadence_accountable`):
    //  - a 3 entered on missed slots alone (the work under up_fraction) is
    //    judged from three_settle after the switch: once up_late_episodes
    //    missed-slot episodes are there again within late_window - the very
    //    evidence that sent 2 up - and the work is at most down_fraction of
    //    two periods, it goes back to 2 at once, whatever the run, and the
    //    run a return needs starts over at min_run_three;
    //  - from then on missed slots alone do not send 2 to 3: 3 has shown it
    //    does not cure them and costs a third of the real frames. The work
    //    over up_fraction still does, and that ends the hold (missed slots
    //    count again after it); a scene change, a start and a stop end it
    //    too.
    // A 3 that does cure them (fewer episodes than sent it up) is kept and
    // left by the run as before, doubling included.
    bool three_accountable{false};
    Nanoseconds three_settle{300 * kMillisecond};
    // DCS Control (0098, `[ofxr] cadence_3x_exit`, on by default for the
    // balanced and rate preferences; off here: the layer turns it on).
    // A user flight (2026-11-23, Pimax 90 Hz, ATMOSX): the same view read
    // 16.5 ms of work at 2 and 20.7 ms at 3 - busy time per frame grows at
    // the lower rate (+1.4 to +8.4 ms over every 2 -> 3 of the flights) -
    // so the 18.9 ms a return to 2 asks was never met: 95% of the mission
    // at 3 (28 fps) where 2 held 45 whenever it was reached. And four of
    // the five returns to 2 went back up within a second on the switch's
    // own late frames. With this on:
    //  - the 3 -> 2 test takes off the work's own excess at 3: the work at
    //    3 (from three_settle on, a whole window of it) less the work at 2
    //    just before the move up, 0 to three_exit_offset_cap; a return to 2
    //    asks for at most down_fraction of two periods once that is taken
    //    off, never more than up_fraction of two periods in all. Until a
    //    move up has measured it (a move up without the work at 2 behind
    //    it), the limit is three_exit_plain_fraction of two periods. A scene
    //    change forgets the excess.
    //  - slots missed in the first two_settle_after_three after a 3 -> 2
    //    are the switch's own re-phasing (as at 3, three_settle; at 1X,
    //    one_grace): they send nothing to 3 and double no run.
    bool three_exit_learned{false};
    Nanoseconds three_exit_offset_cap{4 * kMillisecond};
    double three_exit_plain_fraction{0.90};
    Nanoseconds two_settle_after_three{300 * kMillisecond};
};

// DCS Control (0070): how readily adaptive cadence passes frames through
// (`[ofxr] cadence_preference`, 0 steady, 1 balanced, 2 rate; steady where
// the key is absent or anything else).
//
// Issue #17, measured on DCS (Pimax, 90 Hz): a cockpit view that holds 90 with
// the layer off (11.1 ms frames, GPU 8.6 ms, render thread 10.2 ms) reads
// 10.2-11.6 ms of GPU at 1X while it runs at 2 - the busy time per frame at
// half the rate is a fifth to a quarter more than the frame costs at the full
// rate - so one_enter_fraction 0.80 (8.9 ms) was never met and 1X never
// entered. The estimate cannot say whether 1X holds there; 1X itself can.
// So the other two preferences enter 1X on a wider estimate - a trial, with
// everything 0032 has for one (the grace, the failed attempt's backoff from
// 30 s doubling to 240 s, the spacing) - and keep it by what 1X shows: slots
// missed, not the p90 against the period (at the full rate the work is the
// interval less the wait, within a few percent of the period whenever the
// application just holds it).
//
//   steady    0032 as it was: enter at 0.80 of the period, leave over 0.95
//             or on 2 missed-slot episodes within a second.
//   balanced  enter at 1.10 of the period for the GPU (the estimate's excess
//             over a real 0.9 or so) and 0.95 for the CPU (0075);
//             leave on 3 episodes within a second or 5 within 10 s.
//   rate      enter at 1.25 for the GPU (what may hold at all), 0.95 for the
//             CPU (0075); leave on 3 episodes
//             within a second or 10 within 10 s.
//
// DCS Control (0071), from the first flights of 0070 (same view, 150 s each):
//   - Smoothness buffer off, balanced: 1X held 28 s, 4 s and 17 s at a clean
//     90 (no application frame over 16 ms, 4.5 ms of each period spent
//     waiting in xrEndFrame) and was left each time on one hiccup of the
//     runtime's own - its xrWaitFrame taking two periods twice, 165-210 ms
//     apart - which 0070 read as two episodes within a second. Each exit
//     then cost 30 s and more of 2 (the failed attempt's backoff). The
//     application without the layer has the same hiccups and nobody counts
//     them. So at 1X under these two preferences misses within 250 ms are one
//     episode (one_late_episode_gap), and the counts are the ones above: a
//     hiccup or two stay, a run of misses leaves within a second.
//   - Smoothness buffer on (`pipelined_deep_hold`): the application ran at
//     87 a second at 1X, unheld (xrEndFrame 0.5 ms), drifted past the 1X
//     deadline and had a slot re-presented (407) every 100-270 ms: 1X does
//     not hold there, and it was tried again at 30, 60, 120 s for a second
//     or two of repeats each. An attempt that fails is now final sooner:
//     balanced gives up after 3 failed in a row, rate after 6, until the
//     scene changes (one_max_failed); steady retries as before.
enum class CadencePreference : std::uint32_t { steady = 0, balanced = 1, rate = 2 };

[[nodiscard]] constexpr CadencePreference cadence_preference_from(
    std::uint32_t value) noexcept {
    return value == 1 ? CadencePreference::balanced
        : value == 2 ? CadencePreference::rate
        : CadencePreference::steady;
}

[[nodiscard]] constexpr CadenceConfig cadence_config_for(
    CadencePreference preference) noexcept {
    CadenceConfig config{};
    if (preference == CadencePreference::balanced) {
        config.one_enter_fraction = 1.10;
        config.one_exit_slow = false;
        config.one_exit_episodes = 3;        // 0071
        config.one_exit_sparse_episodes = 5; // 0071: was 3
        config.one_late_episode_gap = 250 * kMillisecond;
        config.one_max_failed = 3;
        config.up_late_min_fraction = 0.70; // 0072
        config.one_enter_cpu_fraction = 0.95; // 0075
        config.one_give_up_clean = 180 * kSecond; // 0075
    } else if (preference == CadencePreference::rate) {
        config.one_enter_fraction = 1.25;
        config.one_exit_slow = false;
        config.one_exit_episodes = 3;         // 0071
        config.one_exit_sparse_episodes = 10; // 0071
        config.one_late_episode_gap = 250 * kMillisecond;
        config.one_max_failed = 6;
        config.up_late_min_fraction = 0.70; // 0072
        config.one_enter_cpu_fraction = 0.95; // 0075
        config.one_give_up_clean = 180 * kSecond; // 0075
    }
    return config;
}

enum class CadenceEvent : std::uint32_t {
    none = 0,
    one_entered = 1,
    one_left_late = 2,
    one_left_slow = 3,
    one_left_scene = 4,
    one_left_stopped = 5,
    // DCS Control (0079): CadenceConfig::three_accountable. 3 left for 2
    // because it missed as many slots as 2 had (late_episodes: its own, from
    // three_settle on); and 2 left for 3 on the work while missed slots
    // alone were not counted, which counts them again.
    three_left_no_gain = 6,
    miss_hold_lifted = 7,
};

struct CadenceStep {
    // The cadence in force after this step (1, 2 or 3) and before it.
    std::uint32_t level{2};
    std::uint32_t previous{2};
    CadenceEvent event{CadenceEvent::none};
    // Over `window`: p90 of max(CPU, GPU), of CPU, and of GPU at 1X (the GPU
    // less synthesis); -1 without samples.
    Nanoseconds predicted{-1};
    Nanoseconds predicted_cpu{-1};
    Nanoseconds predicted_gpu_one{-1};
    // Missed-slot episodes over late_window, since the level was entered.
    std::uint32_t late_episodes{};
    // The run of decisions at 3 a return to 2 needs now.
    std::uint32_t run_required{};
    // The 1X backoff in force (0: none), and when 1X may next be entered.
    Nanoseconds backoff{};
    Nanoseconds one_allowed_at{};
    // DCS Control (0034): 2 -> 3 was due but 3 is not allowed yet (see
    // CadenceController::set_three_allowed): the level stays 2.
    bool three_held{};
    // DCS Control (0079): missed slots alone do not send 2 to 3 for now
    // (CadenceConfig::three_accountable).
    bool miss_hold{};
};

class CadenceController {
public:
    static constexpr std::size_t kSamples = 128;
    static constexpr std::size_t kLateEvents = 64;

    explicit CadenceController(CadenceConfig config = {}) noexcept;

    // Starts over at 2, forgetting everything, the 1X backoff included.
    void start(Nanoseconds now) noexcept;
    // One application frame: its CPU time, its GPU time (negative: not
    // measured) and, of that, the layer's synthesis (negative: none known).
    // A negative CPU time, or either time over the stall bound, is ignored.
    void add_frame(
        Nanoseconds at,
        Nanoseconds cpu,
        Nanoseconds gpu,
        Nanoseconds synthesis) noexcept;
    // Missed slots at `at`, counted as episodes (late_episode_gap).
    void add_late(Nanoseconds at, std::uint32_t count = 1) noexcept;
    // Once per application frame. A non-positive period decides nothing.
    CadenceStep decide(Nanoseconds now, Nanoseconds period) noexcept;
    // A scene change: 1X is left at once, and every sample and missed slot
    // is forgotten (the backoff is kept).
    CadenceStep scene_changed(Nanoseconds now) noexcept;
    // Cadence or generation stopped: 1X, if in force, is left; back to 2.
    CadenceStep stop(Nanoseconds now) noexcept;
    // DCS Control (0034): whether a frame of three may be decided (the
    // caller's second synthetic slot exists). While not, a 2 -> 3 that is
    // due leaves the level at 2 and says so (CadenceStep::three_held), and
    // nothing else of the decision changes; it is taken as soon as it is
    // allowed and still due. Allowed by default.
    void set_three_allowed(bool allowed) noexcept { three_allowed_ = allowed; }
    // DCS Control (0079): CadenceConfig::three_accountable, for a caller
    // that learns it after the configuration is made. Turned off, a hold
    // on missed slots in force is dropped.
    void set_three_accountable(bool accountable) noexcept {
        config_.three_accountable = accountable;
        if (!accountable) {
            miss_hold_ = false;
        }
    }
    [[nodiscard]] bool miss_hold() const noexcept {
        return config_.three_accountable && miss_hold_;
    }
    // DCS Control (0098): CadenceConfig::three_exit_learned, for a caller
    // that learns it after the configuration is made.
    void set_three_exit_learned(bool learned) noexcept {
        config_.three_exit_learned = learned;
    }
    // DCS Control (0098): the work's excess at 3 over 2 as measured (-1:
    // not yet), and the limit a return to 2 asks the work at 3 for now.
    [[nodiscard]] Nanoseconds three_excess() const noexcept { return three_excess_; }
    [[nodiscard]] Nanoseconds three_exit_limit(Nanoseconds period) const noexcept;

    [[nodiscard]] std::uint32_t level() const noexcept { return level_; }
    [[nodiscard]] Nanoseconds backoff() const noexcept { return backoff_; }
    // DCS Control (0071): 1X failed one_max_failed times in a row and is
    // not tried again until the scene changes.
    [[nodiscard]] bool one_given_up() const noexcept {
        return config_.one_max_failed != 0 &&
            failed_in_row_ >= config_.one_max_failed;
    }
    [[nodiscard]] Nanoseconds one_allowed_at() const noexcept {
        return one_allowed_at_;
    }

private:
    struct Sample {
        Nanoseconds at{};
        Nanoseconds cpu{};
        Nanoseconds gpu{-1};
        Nanoseconds synthesis{-1};
    };
    struct WindowStats {
        Nanoseconds judged{-1};
        Nanoseconds cpu{-1};
        Nanoseconds gpu_one{-1};
        std::uint32_t judged_samples{};
        std::uint32_t gpu_samples{};
    };
    [[nodiscard]] WindowStats window_stats(
        Nanoseconds from, Nanoseconds now) const noexcept;
    [[nodiscard]] std::uint32_t late_episodes_between(
        Nanoseconds from, Nanoseconds now) const noexcept;
    void leave_one(Nanoseconds now, CadenceEvent event, CadenceStep& step) noexcept;
    void fill(CadenceStep& step) const noexcept;

    CadenceConfig config_;
    std::uint32_t level_{2};
    std::uint32_t run_three_{};
    // When the level in force was entered; the last 3 -> 2 (-1: none); the
    // run of decisions at 3 a return to 2 needs (flap protection).
    Nanoseconds level_since_{};
    Nanoseconds last_down_at_{-1};
    std::uint32_t run_required_{};
    std::array<Sample, kSamples> samples_{};
    std::size_t sample_count_{};
    std::size_t sample_next_{};
    std::array<Nanoseconds, kLateEvents> late_at_{};
    std::size_t late_count_{};
    std::size_t late_next_{};
    // Since when the 1X entry test has held; -1 when it does not.
    Nanoseconds one_fit_since_{-1};
    Nanoseconds one_entered_at_{-1};
    Nanoseconds one_allowed_at_{};
    Nanoseconds backoff_{};
    // DCS Control (0071): attempts at 1X failed in a row (one_max_failed).
    std::uint32_t failed_in_row_{};
    // DCS Control (0075): 0072's rule in force (a 1X failed and 2 has not
    // been clean since), and the last missed slot fed (-1: none).
    bool late_gate_{};
    Nanoseconds last_late_at_{-1};
    bool three_allowed_{true}; // DCS Control (0034)
    // DCS Control (0079): the 3 in force was entered on missed slots alone;
    // and missed slots alone do not send 2 to 3 (three_accountable).
    bool three_on_misses_{};
    bool miss_hold_{};
    // DCS Control (0098): the work at 2 at the last move up (-1: not
    // enough samples then); the 3 in force has its excess still to measure;
    // the excess measured (-1: none yet); the 2 in force came from 3.
    Nanoseconds work_before_three_{-1};
    bool excess_pending_{};
    Nanoseconds three_excess_{-1};
    bool two_from_three_{};
};

// DCS Control (0032): the display time a frame of cadence `frames` is told,
// from the one the frame before was told (`previous`, 0 for none), the slots
// the presenter lost or gained since (`slip`, in periods: a slot the runtime
// skipped or one shown again is +1, a refresh it predicted twice
// (cadence_wait_slip) or a frame that queued one short of its cadence -1),
// and the presenter's own estimate (`estimate`: the prediction at the
// application's release plus the frame's periods). The estimate where there
// is no previous one, or where the two have drifted more than two periods
// apart; the advanced time otherwise.
[[nodiscard]] constexpr Nanoseconds cadence_told_time(
    Nanoseconds previous,
    std::uint32_t frames,
    std::int64_t slip,
    Nanoseconds estimate,
    Nanoseconds period) noexcept {
    if (previous <= 0 || period <= 0) {
        return estimate;
    }
    const Nanoseconds advanced = previous +
        (static_cast<Nanoseconds>(frames) + slip) * period;
    const Nanoseconds apart =
        advanced > estimate ? advanced - estimate : estimate - advanced;
    return apart > 2 * period || advanced < previous ? estimate : advanced;
}

// The slots between two of the runtime's predictions, `advance` apart, less
// the one that is due: every frame still queued lands that much later. -1: the
// same refresh predicted again (Pimax's comes a nanosecond on, another's may
// come a little earlier), where two submissions meet. 0 for what is no
// cadence: a step back of half a period and more, or eight periods on.
[[nodiscard]] constexpr std::int64_t cadence_wait_slip(
    Nanoseconds advance,
    Nanoseconds period) noexcept {
    return period <= 0 || advance <= -(period / 2) || advance >= 8 * period
        ? 0
        : (advance + period / 2) / period - 1;
}

// DCS Control (0032): how many of the presenter's submissions may still be
// outstanding when a frame of cadence `frames` is prepared after one of
// `previous` submissions, so that no private image it is about to write is
// still named by one. The current ring alternates two slots, so the frame
// before last must have gone (outstanding <= previous); the synthetic ring
// has two slots - a frame of 3 takes both, so the previous frame's
// synthetics must have gone as well (<= 1), and a frame of 2 after one of 3
// takes the slot that one's first synthetic took (<= previous - 1). The
// shallow pipeline keeps its bound of one.
[[nodiscard]] constexpr std::size_t cadence_admission_bound(
    std::uint32_t frames,
    std::uint32_t previous,
    bool deep_pipeline) noexcept {
    if (!deep_pipeline || previous == 0) {
        return 1;
    }
    std::size_t bound = previous;
    if (frames >= 3 && previous >= 2) {
        bound = 1;
    } else if (frames == 2 && previous >= 3) {
        bound = previous - 1;
    }
    return bound < 1 ? 1 : bound;
}

// DCS Control (0059): a real frame's residual - the display time of the slot
// it was shown in less the display time it was told - in whole display
// periods, signed: 0 under kResidualThreshold of a period either way, past it
// the nearest whole period with an exact half rounded down (1.5 periods is 1).
// 0048's frame_slot record rounded half up from zero, so a residual of exactly
// half a period - 5.6 ms at 90 Hz: a frame shown in the slot it was rendered
// for, the presenter's grid half a period off its told time - read as one
// period late. A non-positive period is 0.
inline constexpr Nanoseconds kResidualThresholdQuarters = 3; // 0.75 period
[[nodiscard]] constexpr std::int64_t residual_periods(
    Nanoseconds residual, Nanoseconds period) noexcept {
    if (period <= 0) {
        return 0;
    }
    const Nanoseconds size = residual < 0 ? -residual : residual;
    if (size * 4 < period * kResidualThresholdQuarters) {
        return 0;
    }
    const std::int64_t periods = (size * 2 + period - 1) / (period * 2);
    return residual < 0 ? -periods : periods;
}

// DCS Control (0059): how long after its slot's xrWaitFrame returned a frame
// at adaptive cadence's 1X may still be handed over, as a fraction of the
// period: half. R110 (DCS, Pimax 90 Hz): hand-overs 2-5.6 ms after the wait
// were shown in their slot (residual 0.1 ms), one 6.1 ms after it was not.
// Before it, a pipelined presenter waited for the frame without a bound, and
// its 2 ms late-submission line counted every one of those shown frames as a
// missed slot. Past it, under `[ofxr] pipelined_deep_hold`, the slot
// re-presents the last real frame (presenter_transition 407) and the frame
// takes the next one, with the period ahead of it.
[[nodiscard]] constexpr Nanoseconds cadence_one_deadline(Nanoseconds period) noexcept {
    return period > 0 ? period / 2 : 0;
}

// DCS Control (0138): the same at a steady 2X (`[ofxr] steady_2x_deadline`):
// three quarters of the period. Later than 1X's half: at a fixed 2X first
// synthetics are handed over up to 4.8 ms after their slot's wait (p99, a
// reporter's Pimax at 90 Hz, see cadence_leader_missed), within half a period
// of 11.1 ms in every second measured but not by much; three quarters (8.3 ms)
// leaves 3.5 ms past that p99 and is still inside the slot, so a slot it
// re-presents is not lost as well. Only a slot that finds nothing queued is
// judged by it.
[[nodiscard]] constexpr Nanoseconds steady_two_deadline(Nanoseconds period) noexcept {
    return period > 0 ? period / 4 * 3 : 0;
}

// DCS Control (0060): whether the application has gone idle for the 1X
// deadline: not inside an xrEndFrame, and none entered or left for more than
// kCadenceIdlePeriods display periods. R112: DCS stopped submitting while
// closing and the deadline re-presented every slot of its last ~3 s (407,
// ~240 per mission end), each counted a 1X slot missed. An idle application
// gets the presenter's wait without a bound, as before 0059, and the session's
// teardown wakes it. A frame held inside xrEndFrame (a slow prime: R110's
// 210 ms) is not idle: the deadline keeps the slots then. `last_activity` 0:
// no frame yet, not idle.
//
// DCS Control (0061): idle past max(kCadenceIdlePeriods periods,
// kCadenceIdleMinimum), not two periods alone. R113: a 95 ms DCS stall
// outside xrEndFrame at 1X passed the two periods (22 ms at 90 Hz), the
// deadline stood down (408), the presenter waited for the late frame and 1X
// was left on the slots it missed. The deadline keeps re-presenting (407)
// through such a stall now. `session_ending` (the runtime's STOPPING,
// LOSS_PENDING or EXITING seen for the session) is idle at once, as before.
inline constexpr Nanoseconds kCadenceIdlePeriods = 2;
inline constexpr Nanoseconds kCadenceIdleMinimum = 150 * kMillisecond; // 0061
[[nodiscard]] constexpr Nanoseconds cadence_idle_limit(Nanoseconds period) noexcept {
    return kCadenceIdlePeriods * period > kCadenceIdleMinimum
        ? kCadenceIdlePeriods * period
        : kCadenceIdleMinimum;
}
[[nodiscard]] constexpr bool cadence_application_idle(
    bool inside_end_frame,
    Nanoseconds last_activity,
    Nanoseconds now,
    Nanoseconds period,
    bool session_ending = false) noexcept {
    if (session_ending) {
        return true; // DCS Control (0061): moved here from the layer.
    }
    return !inside_end_frame && last_activity != 0 && period > 0 &&
        now - last_activity > cadence_idle_limit(period);
}

// DCS Control (0059): adaptive cadence's told time, resynchronised on where
// its real frames are shown. The told time follows the frames' own cadences
// and the slots the presenter lost (cadence_told_time), and the display time
// correction on top of it learns where real frames land - in two windows of
// thirty real frames that agree, and keyed by the pipeline's shape, which
// adaptive cadence does not change between 1X and 2. 1X's real frames land
// sooner (no synthetic held in front of them), so every stretch at 1X was
// first shown 2-3 periods before its told time (R110: 17 s at -22 ms), until
// the correction learned it, and then every exit to 2 was shown 2 periods
// late (late=2) until it learned 2 again: 43-44 late frames per exit.
//
// This keeps an offset in whole periods added to the told time: offset[1] for
// every level (what 2 and 3 - one queue shape, mixed frame by frame - are
// told), and offset[0] on top of it for 1X frames alone. A run of kConfirm
// real frames of one level shown the same whole number of periods off
// (residual_periods), all told after the last move, moves that level's own
// part by it. A frame told at or before settle_until is not judged: it was
// told before an offset moved or before the presenter lost or gained a slot,
// and lands off by that as designed. 1X's part is kept while 2 is in force,
// so 1X comes back where it was shown last time, and the common part moves
// both, so a 1X never visited starts where 2 is. Under presenter_mutex.
//
// DCS Control (0060): the common part (2 and 3) confirms over
// kConfirmCadence real frames, not kConfirm, and a move against the last one
// waits. R112 (DCS, Pimax 90 Hz, GPU bound at 2/3) moved it 15-17 times per
// mission start, 13 times in 25 s alternating +3 and -2 periods: GPU spikes
// put three frames in a row late by three periods, the move made the next
// ones early, and so on - more hitches a minute with adaptive cadence on (36)
// than off (17) in a mixed scene. Ten frames in a row the same whole number
// of periods off, with no slot lost between them (a lost slot settles, which
// starts the run again), is a shift, not a spike; every frame of the run
// agreeing is stricter than their median would be. Then hysteresis, as 0047's
// back-off for 3X: a move of the common part opposite to its last one waits
// kReverseHold (2 s) after it, doubled per back-off level up to
// kMaxReverseHold (16 s), and a run that comes sooner is dropped (it has to
// confirm again after the hold); an opposite move within kReversalWindow of
// the last raises the level, each kBackoffDecay without one takes a level
// off. The clock is the told display time. 1X's part keeps kConfirm and no
// hold: its resync is what makes its entries and exits clean (R112: 43 late
// slots per exit down to 2).
//
// DCS Control (0061): one offset per cadence level - 1X, 2 and 3 - each
// whole, none on top of another. R113 (DCS, mixed scene, cadence 2 and 3
// alternating with each 20 s view change): the 2/3 offset went 3 <-> 6
// periods every 20-40 s, each move up after 16-71 late slots. A 3 frame lands
// a different number of periods from its told time than a 2 frame, so the
// shared offset 0059 kept for them was right for one and three periods off
// for the other, and every change of cadence moved it back (0060's
// hysteresis only delayed that). Now each level confirms its own runs
// (kConfirm at 1X, kConfirmCadence at 2 and 3; a frame of another level
// between them breaks none), has its own hysteresis and back-off at 2 and 3
// (as 0060's, none at 1X) and its own settling after its move; a level
// entered again is told its own last offset at once, as 1X's was. A level
// not yet learnt (no frame of it judged since the reset) is told the offset
// of the level judged last, so a 1X or 3 never visited starts where 2 is, as
// before; its first judged frame makes that its own.
//
// DCS Control (0062): the 2 and 3 levels' hold is longer, and counts from the
// level's offset last confirmed, not only from its last move. R114 (DCS, mixed
// scene, its load swapped every 20 s): 3's landing went between 4 and 5
// periods with the load, and its offset moved +1, -1, +1, -2 in one mission
// start - 0061's 2 s hold (16 s at most) let every phase of the square wave
// through, and a hold from the move alone lets the opposite phase through
// once it has run (the phase lasts 20 s, from 20 s after the move). Now the
// hold is 30 s, doubled per back-off level up to 120 s (the reversal window
// and the decay 240 s, so the back-off can still rise and fall), and while
// the level's frames are on time at its offset (a run of kConfirmCadence, and
// every frame after it) the hold counts from the latest of them
// (CadenceResyncHysteresis::confirm_restarts_hold): a reversal has to
// persist the whole hold on its own, which a 20 s load phase does not. A
// genuine shift against the last move, every frame off from then on, moves
// once the hold since its start has run (30 s at back-off 0); one the same
// way as the last move is not held. 1X has no hold, as before.
struct CadenceResyncHysteresis {
    Nanoseconds reverse_hold;
    Nanoseconds max_reverse_hold;
    Nanoseconds reversal_window;
    Nanoseconds backoff_decay;
    std::uint32_t max_backoff;
    bool confirm_restarts_hold;
};
// DCS Control (0062): the hold in force, and 0060/0061's (for tests).
inline constexpr CadenceResyncHysteresis kCadenceResyncHysteresis{
    30 * kSecond, 120 * kSecond, 240 * kSecond, 240 * kSecond, 2, true};
inline constexpr CadenceResyncHysteresis kCadenceResyncHysteresis0061{
    2 * kSecond, 16 * kSecond, 30 * kSecond, 60 * kSecond, 3, false};

struct CadenceTimeResync {
    static constexpr std::uint32_t kConfirm = 3;
    static constexpr std::uint32_t kConfirmCadence = 10; // 0060
    static constexpr std::int64_t kMaxPeriods = 8;
    // DCS Control (0060): the 2/3 cadence's hysteresis (0061: per level;
    // 0062: kCadenceResyncHysteresis's, 30 s doubled up to 120 s).
    static constexpr Nanoseconds kReverseHold = kCadenceResyncHysteresis.reverse_hold;
    static constexpr Nanoseconds kMaxReverseHold = kCadenceResyncHysteresis.max_reverse_hold;
    static constexpr Nanoseconds kReversalWindow = kCadenceResyncHysteresis.reversal_window;
    static constexpr Nanoseconds kBackoffDecay = kCadenceResyncHysteresis.backoff_decay;
    // DCS Control (0062): the hysteresis this instance uses (tests set 0061's).
    CadenceResyncHysteresis hysteresis{kCadenceResyncHysteresis};
    // DCS Control (0061): the levels (1X, 2, 3), and at most one record of the
    // moves a level's hold blocked (adaptive_switch result=15) per
    // kBlockedRecordInterval of told time.
    static constexpr std::size_t kLevels = 3;
    static constexpr Nanoseconds kBlockedRecordInterval = kSecond;
    using PerLevel64 = std::array<std::int64_t, kLevels>;
    using PerLevel32 = std::array<std::uint32_t, kLevels>;
    // DCS Control (0061): per level, indexed by level_index.
    PerLevel64 offset{};
    std::array<bool, kLevels> learnt{};
    PerLevel64 candidate{};
    PerLevel32 streak{};
    std::array<Nanoseconds, kLevels> settle_until{};
    // DCS Control (0061): the level judged last (kLevels: none yet).
    std::size_t last_level{kLevels};
    std::uint32_t moves{};
    // DCS Control (0062): the moves per level (adaptive_switch result=14's c
    // bits 32-47 are the frame's level's).
    PerLevel32 level_moves{};
    // DCS Control (0062): where a level's hold counts from (its last move, or
    // its last frame on time in a confirmed run, if later), its frames on time
    // in a row (at most kConfirmCadence), and the runs on time that confirmed.
    std::array<Nanoseconds, kLevels> hold_from{};
    PerLevel32 on_time{};
    std::uint32_t hold_restarts{};
    // DCS Control (0060): a level's last move (told time, sign; 0 none), its
    // back-off level and when that level's decay counts from (0061: per
    // level), and the runs dropped by the holds.
    std::array<Nanoseconds, kLevels> last_move_at{};
    PerLevel64 last_move_sign{};
    PerLevel32 backoff{};
    std::array<Nanoseconds, kLevels> backoff_at{};
    std::uint32_t held{};
    // DCS Control (0061): a move the hold blocked, to be recorded
    // (adaptive_switch result=15): set by observe() when one is due (periods
    // 0: none this call). `count` the moves the level's hold blocked since its
    // last record, this one included; `backoff` its back-off level; `hold`
    // the hold in force.
    struct BlockedMove {
        std::size_t level{};
        std::int64_t periods{};
        std::uint32_t count{};
        std::uint32_t backoff{};
        Nanoseconds hold{};
    };
    BlockedMove blocked{};
    PerLevel32 blocked_since{};
    std::array<Nanoseconds, kLevels> blocked_recorded_at{};

    // DCS Control (0060): the confirmation a level needs.
    [[nodiscard]] static constexpr std::uint32_t confirm_for(
        std::size_t level) noexcept {
        return level == 0 ? kConfirm : kConfirmCadence;
    }
    // DCS Control (0060): a level's back-off level at `now` (decayed), and the
    // hold it puts on a move opposite to the last (0061: per level).
    [[nodiscard]] std::uint32_t backoff_level(
        std::size_t level, Nanoseconds now) const noexcept {
        if (level >= kLevels) {
            return 0;
        }
        if (backoff[level] == 0 || now <= backoff_at[level]) {
            return backoff[level];
        }
        // DCS Control (0062): the instance's hysteresis, not the constants.
        const Nanoseconds steps = (now - backoff_at[level]) / hysteresis.backoff_decay;
        return steps >= static_cast<Nanoseconds>(backoff[level])
            ? 0U
            : backoff[level] - static_cast<std::uint32_t>(steps);
    }
    [[nodiscard]] Nanoseconds reverse_hold(
        std::size_t level, Nanoseconds now) const noexcept {
        // DCS Control (0062): the instance's hysteresis.
        const Nanoseconds max_hold = hysteresis.max_reverse_hold;
        Nanoseconds hold = hysteresis.reverse_hold;
        const std::uint32_t steps = backoff_level(level, now);
        for (std::uint32_t i = 0; i < steps && hold < max_hold; ++i) {
            hold *= 2;
        }
        return hold < max_hold ? hold : max_hold;
    }

    // DCS Control (0061): 0 1X, 1 the 2 cadence, 2 the 3 cadence.
    [[nodiscard]] static constexpr std::size_t level_index(
        std::uint32_t frames) noexcept {
        return frames <= 1 ? 0U : frames == 2 ? 1U : 2U;
    }
    // The whole offset a frame of cadence `frames` is told, in periods.
    // DCS Control (0061): its level's own, or, not learnt yet, the offset of
    // the level judged last.
    [[nodiscard]] std::int64_t periods_for(std::uint32_t frames) const noexcept {
        const std::size_t level = level_index(frames);
        if (learnt[level]) {
            return offset[level];
        }
        return last_level < kLevels && learnt[last_level] ? offset[last_level] : 0;
    }
    [[nodiscard]] Nanoseconds offset_for(
        std::uint32_t frames, Nanoseconds period) const noexcept {
        return periods_for(frames) * period;
    }
    // DCS Control (0062): keeps the hysteresis it was given.
    void reset() noexcept {
        const CadenceResyncHysteresis kept = hysteresis;
        *this = CadenceTimeResync{};
        hysteresis = kept;
    }
    // Frames told up to `last_told` are not judged (0061: of every level).
    void settle(Nanoseconds last_told) noexcept {
        for (std::size_t level = 0; level < kLevels; ++level) {
            settle_level(level, last_told);
        }
    }
    // DCS Control (0061): one level's (its own move).
    void settle_level(std::size_t level, Nanoseconds last_told) noexcept {
        settle_until[level] =
            last_told > settle_until[level] ? last_told : settle_until[level];
        streak[level] = 0;
    }
    // DCS Control (0074): 1X was left (`last_told` the latest display time
    // told so far). Flown (issue #17, 0070-0073): the frames of 2 that follow
    // a 1X land one or two periods before the time the level's offset tells
    // them - the queue 1X leaves is a slot or two shorter than the one the
    // offset was learnt on - and that offset's last move was the other way
    // (+2 at the session's start), so the hold refused the correction for
    // 30 s and more (adaptive_switch result=15 a=2 b=-1 or -2, one a second)
    // while the application predicted its poses a refresh or two off. For
    // kRephaseWindow of told time after the exit, the first confirmed move
    // of 2 and of 3 (kConfirmCadence frames agreeing, as ever) is taken
    // whatever its direction and is not counted a reversal: it is the
    // transition's, not the load's square wave 0060-0062 hold against. Under
    // every preference, steady included: the exit is the same there. One
    // move per level per exit; a level found on time (a confirmed run) ends
    // its window. Everything else of the hysteresis is as it was. A told time
    // taken anew (next_base) opens the same window.
    static constexpr Nanoseconds kRephaseWindow = 10 * kSecond;
    std::array<Nanoseconds, kLevels> rephase_until{};
    void left_one(Nanoseconds last_told) noexcept {
        for (std::size_t level = 1; level < kLevels; ++level) {
            rephase_until[level] = last_told + kRephaseWindow;
            streak[level] = 0;
            on_time[level] = 0; // a confirmed run on time from here ends it
        }
    }
    // The base of the next frame's told time (cadence_told_time), `previous`
    // the one before's. Where the estimate was taken although there was one
    // before, every frame from here is off by what the estimate missed, so
    // the levels get the window a 1X exit opens.
    [[nodiscard]] Nanoseconds next_base(
        Nanoseconds previous,
        std::uint32_t frames,
        std::int64_t slip,
        Nanoseconds estimate,
        Nanoseconds period,
        Nanoseconds last_told) noexcept {
        const Nanoseconds base =
            cadence_told_time(previous, frames, slip, estimate, period);
        if (previous > 0 && period > 0 &&
            base != previous + (static_cast<Nanoseconds>(frames) + slip) * period) {
            left_one(last_told);
        }
        return base;
    }
    // A real frame of cadence `frames`, told `told`, shown `residual` after
    // it; `last_told` the latest display time told so far. Returns the
    // periods its level's offset moved (0: none).
    // DCS Control (0063): `told_periods`, the offset the frame was told with
    // (periods_for at its xrWaitFrame, carried to its xrEndFrame). A level
    // not yet learnt learns that, and a move is judged from it: the frame
    // shown `residual` off was told with it, not with whatever periods_for
    // gives by the time it is shown (another level judged meanwhile changes
    // what an unlearnt level would be told). Without it (tests before 0063),
    // periods_for at the call, as before.
    std::int64_t observe(
        std::uint32_t frames,
        Nanoseconds told,
        Nanoseconds residual,
        Nanoseconds period,
        Nanoseconds last_told,
        std::optional<std::int64_t> told_periods = std::nullopt) noexcept;
    // DCS Control (0063): a level's hold, capped at kUnanimousHold when every
    // judged frame of the level since hold_from was off by the same whole
    // number of periods (unanimous_since[level] set): a persistent shift,
    // not 0062's square wave, which puts frames on time between its phases.
    static constexpr Nanoseconds kUnanimousHold = 30 * kSecond;
    // DCS Control (0063): per level, the residual every judged frame since
    // hold_from agreed on (0: none yet, or they disagreed, or one was on
    // time), and whether that is still so.
    PerLevel64 unanimous_periods{};
    std::array<bool, kLevels> unanimous{};
    [[nodiscard]] Nanoseconds effective_hold(
        std::size_t level, Nanoseconds now) const noexcept {
        const Nanoseconds hold = reverse_hold(level, now);
        return level < kLevels && unanimous[level] && hold > kUnanimousHold
            ? kUnanimousHold
            : hold;
    }
};

// DCS Control (0063): adaptive_switch result=14's fields. A signed value in
// 32 bits, and c: the offset (bits 0-31, signed), the level's moves (32-47),
// its back-off level (48-55) and the moves held (56-63), each saturating at
// its field's largest value (the moves wrapped at 65,536 before 0063).
[[nodiscard]] inline std::uint64_t resync_record_signed(std::int64_t value) noexcept {
    return static_cast<std::uint64_t>(
        static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
}
[[nodiscard]] inline std::uint64_t resync_record_c(
    std::int64_t offset,
    std::uint32_t moves,
    std::uint32_t backoff,
    std::uint32_t held) noexcept {
    return resync_record_signed(offset) |
        (static_cast<std::uint64_t>(std::min<std::uint32_t>(moves, 0xFFFFU)) << 32) |
        (static_cast<std::uint64_t>(std::min<std::uint32_t>(backoff, 0xFFU)) << 48) |
        (static_cast<std::uint64_t>(std::min<std::uint32_t>(held, 0xFFU)) << 56);
}

// DCS Control (0063): the display period the presenter paces on is the
// smallest the runtime reports (a slow frame makes SteamVR report multiples),
// which a drop of the headset's refresh rate mid-session (90 to 72 Hz) never
// replaced: adaptive cadence's told times, 1X deadline, lost-slot counts and
// resync then ran on the old period. This takes a longer one once it has
// been reported for kWaits presenter waits in a row, each more than 5% above
// the period in force and within 5% of the run's own (the throttle's
// multiples jump about, a new refresh rate holds), and the headset's own
// scanout measurement, where there is one, agrees. observe returns the period
// to adopt (the smallest of the run), else nothing.
struct DisplayPeriodRise {
    static constexpr std::uint32_t kWaits = 90;
    Nanoseconds candidate{};
    std::uint32_t waits{};

    [[nodiscard]] static constexpr bool above(Nanoseconds value, Nanoseconds base) noexcept {
        return value * 100 > base * 105;
    }
    std::optional<Nanoseconds> observe(
        Nanoseconds current,
        Nanoseconds reported,
        std::optional<Nanoseconds> scanout) noexcept {
        if (current <= 0 || reported <= 0 || !above(reported, current) ||
            (scanout && !above(*scanout, current))) {
            waits = 0;
            return std::nullopt;
        }
        const Nanoseconds seen = scanout && *scanout < reported ? *scanout : reported;
        if (waits == 0 || above(seen, candidate) || above(candidate, seen)) {
            candidate = seen;
            waits = 1;
        } else {
            candidate = seen < candidate ? seen : candidate;
            ++waits;
        }
        if (waits < kWaits) {
            return std::nullopt;
        }
        waits = 0;
        return candidate;
    }
};

// DCS Control (0050): what the 2X deeper pipeline's hold re-presents for the
// slot it holds a synthetic back from. A presenter outside the pipelined mode
// keeps the frame it submitted last (`last_frame`); a pipelined one (DCS:
// wait and end on two threads) keeps none, because the application may
// destroy the handles a frame of its names as soon as its xrEndFrame
// returns, so without another frame the hold never engaged. The late-frame
// skip's copy (`skip_repeat`) is the last real frame, and only one made of
// the layer's own projection layers (private swapchains, chains stripped):
// nothing in it is the application's but the space, which a destroy settles
// first. Under `[ofxr] pipelined_deep_hold`, at 2X with the deeper pipeline
// on a pipelined presenter, the hold re-presents that.
enum class DeepHoldRepeat : std::uint8_t {
    none = 0,       // nothing to re-present: the synthetic goes now (402/405)
    last_frame = 1, // the presenter's own last frame (400/401)
    skip_repeat = 2 // the late-frame skip's copy (406)
};

// The shape of a frame a slot may re-present.
struct RepeatCandidate {
    bool present{};
    bool synthetic{};
    std::size_t composition_layers{}; // layers other than projections
    // DCS Control (0291): of those, the panels (quad, cylinder) a repeat may
    // carry (`[ofxr] pipelined_deep_hold_panels`).
    std::size_t panels{};
    std::size_t projections{};
    std::uint32_t layer_count{};
    // The application frame whose capture wrote the private images it names,
    // counted per frame from 1 (0: not known).
    std::uint64_t capture_epoch{};
};

// A real frame made of projection layers only (skip_repeat_safe's test), or,
// since 0291, of those and panels a repeat may carry.
[[nodiscard]] constexpr bool repeatable_real(const RepeatCandidate& frame) noexcept {
    return frame.present && !frame.synthetic && frame.composition_layers == frame.panels &&
        frame.projections != 0 && frame.layer_count == frame.projections + frame.panels;
}

// Whether a later frame's capture may already be writing the private images
// `frame_epoch`'s frame names: the current output alternates `slots` private
// swapchains, so the capture `slots` frames later takes the same one again,
// and a re-presented slot would then bind its new image (a newer frame shown
// out of order). `capture_epoch` is the latest frame whose capture began.
[[nodiscard]] constexpr bool capture_slot_reused(
    std::uint64_t frame_epoch,
    std::uint64_t capture_epoch,
    std::uint64_t slots) noexcept {
    return frame_epoch == 0 || capture_epoch >= frame_epoch + slots;
}

// DCS Control (0063): an application frame's capture once its wait for a
// re-presented slot is over (begin_capture_epoch). `still_blocked`: the slot
// the hold re-presents is still in the runtime's xrEndFrame and this capture
// would take its private image (the 50 ms bound ran out). Before 0063 the
// capture went ahead regardless and wrote the image being re-presented; now
// the frame passes through (no capture, epoch unchanged, so the next frame's
// capture takes the same number and checks it again).
struct CaptureEpochStep {
    std::uint64_t epoch{};
    bool capture{};
};
[[nodiscard]] constexpr CaptureEpochStep capture_epoch_step(
    std::uint64_t capture_epoch, bool still_blocked) noexcept {
    return still_blocked ? CaptureEpochStep{capture_epoch, false}
                         : CaptureEpochStep{capture_epoch + 1, true};
}

[[nodiscard]] constexpr DeepHoldRepeat deep_hold_repeat(
    bool last_frame,
    const RepeatCandidate& skip_repeat,
    bool enabled,
    bool deep_pipeline,
    std::uint32_t frames_per_application_frame,
    bool pipelined,
    std::uint64_t capture_epoch,
    std::uint64_t current_slots) noexcept {
    if (last_frame) {
        return DeepHoldRepeat::last_frame;
    }
    if (!enabled || !deep_pipeline || frames_per_application_frame > 2 ||
        !pipelined || !repeatable_real(skip_repeat) ||
        capture_slot_reused(skip_repeat.capture_epoch, capture_epoch, current_slots)) {
        return DeepHoldRepeat::none;
    }
    return DeepHoldRepeat::skip_repeat;
}

// ---------------------------------------------------------------------------
// DCS Control (0078): the first synthetic's hand-over on a runtime whose
// xrEndFrame waits for it (GitHub #23).
//
// At the shallow depth (`deep_pipeline=0`) the application is released so
// that its frame is queued just after the presenter took the real frame
// before it, and that frame's first synthetic is handed to the runtime a
// slot later, usually before its output is written: the runtime waits for it
// on the layer's queue and shows it if it is written in time (0009). That
// holds while the runtime's xrEndFrame returns at once. With the Pimax
// runtime's own quad views (one projection layer of four views) it does not:
// the call returns about 1.3 ms after the output is written. A live DCS
// flight (2026-11-15, 90 Hz, RTX 5090) had the first synthetic written
// 13.5-16.7 ms after its hand-over (the frame's D3D11 rendering, then
// synthesis), the presenter held in xrEndFrame for that long, and the
// runtime's next wait a display period later than its slot: 379 of 380
// frames in a 17 s stretch, every frame at cadence 3 lasting four periods
// (22.5 fps at 90 Hz), and at a fixed 2X about every other frame (36 fps).
// The same runtime with two views (the bundled Quad Views layer composes
// them) returned in 0.3 ms with the output written 2-12 ms later, and lost
// no slot. A call that returned up to 10 ms after its slot's wait lost
// almost none; one that returned 11 ms or more after it lost every one.
//
// HandOverBlock tells the two apart from what the presenter sees, one
// observation per first synthetic handed over unwritten. LeaderLead then
// moves the application's release earlier by what the first synthetic was
// late, so that it is written at its hand-over: the queue is that much
// deeper while the runtime waits, and no deeper once it stops.
// leader_lead_release turns the lead into the presenter frames the release
// no longer waits for and what is left of the release offset.
//
// A runtime that returns before the output is written never latches, and
// nothing changes for it.
//
// At a fixed 2X with adaptive control off and the buffer off (DCS Control
// 0131): a pair keeps a readiness fence only in the deeper pipeline, at 3X,
// or while adaptive control is active (prepare_frame_generation), so there
// the first synthetic read as written, nothing was observed and the 36 fps
// case above was answered under Auto only. With `leader_lead_fixed=1` (0133;
// off by default, so that case stays 0.7.2's until a flight shows a gain)
// the detector and the lead read the same value from a field of their own
// (GeneratedFrameEndInfo::leader_ready), which nothing else reads.
struct HandOverBlock {
    // Observations of a held call that lost its slot before the lead arms;
    // one that returned unwritten takes kFreeStep back, so a runtime that
    // does not wait disarms it at once.
    static constexpr std::uint32_t kLatch = 8;
    static constexpr std::uint32_t kCeiling = 16;
    static constexpr std::uint32_t kFreeStep = 8;
    // A call shorter than this was not held for the output, written or not.
    static constexpr Nanoseconds kHeldCall = 2 * kMillisecond;

    std::uint32_t score{};
    bool latched{};

    // `written_at_return`: the output was written when the runtime's
    // xrEndFrame returned; `call`: how long that call took; `slot_lost`: the
    // runtime's next wait skipped a display period. True when `latched`
    // changed.
    bool observe(bool written_at_return, Nanoseconds call, bool slot_lost) noexcept {
        const bool before = latched;
        if (!written_at_return) {
            score = score > kFreeStep ? score - kFreeStep : 0;
        } else if (call >= kHeldCall && slot_lost) {
            score = score < kCeiling ? score + 1 : kCeiling;
        }
        if (score >= kLatch) {
            latched = true;
        } else if (score == 0) {
            latched = false;
        }
        return latched != before;
    }
};

struct LeaderLead {
    static constexpr std::uint32_t kWindowFrames = 30;
    // Judged on the window's second-highest lateness (written minus handed
    // over; negative: written before). Above kRaiseAbove the lead grows by
    // that lateness, so the next window's is about zero; below kLowerBelow
    // it gives half of the room back. Between the two it holds: a first
    // synthetic written up to 2.5 ms after its hand-over keeps the
    // presenter about 4 ms, well inside its slot.
    static constexpr Nanoseconds kRaiseAbove = 2'500'000;
    static constexpr Nanoseconds kLowerBelow = -5 * kMillisecond;
    // A raise that did not bring the lateness down by half of itself bought
    // nothing (the frame is bound by something the release does not move):
    // it is taken back and none is tried for `hold` windows, doubling up to
    // kMaxHoldWindows while raises keep failing.
    static constexpr std::uint32_t kBaseHoldWindows = 10;
    static constexpr std::uint32_t kMaxHoldWindows = 80;
    // Frames still released under the lead before a step are not judged.
    static constexpr std::uint32_t kSettleFrames = 3;

    enum class Reason : std::uint32_t {
        hold = 0,
        raised = 1,
        lowered = 2,
        taken_back = 3,
        disarmed = 4,
    };
    struct Step {
        bool closed{};
        bool changed{};
        Nanoseconds lead{};
        Nanoseconds high{};
        Reason reason{Reason::hold};
    };

    Nanoseconds lead{0};
    std::array<Nanoseconds, kWindowFrames> window{};
    std::uint32_t count{};
    std::uint32_t settle{};
    std::uint32_t hold{};
    std::uint32_t backoff{kBaseHoldWindows};
    // The last raise, until the window after it has judged it.
    Nanoseconds raise_step{0};
    Nanoseconds raise_from{0};

    void reset() noexcept { *this = LeaderLead{}; }

    // A scene change (the layer's reset_triple_state_locked): the window
    // being filled is the old scene's, and so is the lateness a raise still
    // to be judged was measured against (bugfix round: it was kept, and the
    // new scene's first window could take the raise back and hold for ten
    // windows on that comparison). The lead and its hold stay.
    void scene_changed() noexcept {
        count = 0;
        raise_step = 0;
        raise_from = 0;
    }

    // The most the release can lead by: every presenter frame of the
    // application frame but one.
    [[nodiscard]] static constexpr Nanoseconds ceiling(
        Nanoseconds period, std::uint32_t frames) noexcept {
        return period > 0 && frames >= 2
            ? period * static_cast<Nanoseconds>(frames - 1)
            : 0;
    }

    // One first synthetic: `lateness` is when it was written less when it
    // was handed over. `frames`: the most presenter frames an application
    // frame takes in this shape (2, or 3 under adaptive cadence). Not armed
    // (HandOverBlock not latched), the lead goes back to zero.
    Step observe(
        Nanoseconds lateness,
        Nanoseconds period,
        std::uint32_t frames,
        bool armed) noexcept {
        Step step{};
        if (!armed || period <= 0 || frames < 2) {
            step.changed = lead != 0;
            step.closed = step.changed;
            step.reason = Reason::disarmed;
            reset();
            return step;
        }
        if (settle != 0) {
            --settle;
            return step;
        }
        window[count++] = lateness;
        if (count < kWindowFrames) {
            return step;
        }
        count = 0;
        auto sorted = window;
        std::sort(sorted.begin(), sorted.end());
        const Nanoseconds high = sorted[kWindowFrames - 2];
        const Nanoseconds limit = ceiling(period, frames);
        const Nanoseconds before = lead;
        step.closed = true;
        step.high = high;
        if (hold != 0) {
            --hold;
        }
        if (raise_step > 0) {
            // The window after a raise judges it.
            const bool bought = high <= raise_from - raise_step / 2;
            const Nanoseconds taken = raise_step;
            raise_step = 0;
            if (!bought) {
                lead = lead > taken ? lead - taken : 0;
                hold = backoff;
                backoff = backoff * 2 > kMaxHoldWindows ? kMaxHoldWindows : backoff * 2;
                step.reason = Reason::taken_back;
            } else {
                backoff = kBaseHoldWindows;
            }
        }
        if (step.reason == Reason::hold) {
            if (high > kRaiseAbove && hold == 0 && lead < limit) {
                const Nanoseconds raised = lead + high > limit ? limit : lead + high;
                raise_step = raised - lead;
                raise_from = high;
                lead = raised;
                step.reason = Reason::raised;
            } else if (high < kLowerBelow && lead > 0) {
                const Nanoseconds give = -high / 2;
                lead = lead > give ? lead - give : 0;
                step.reason = Reason::lowered;
            }
        }
        if (lead > limit) {
            lead = limit;
        }
        step.lead = lead;
        step.changed = lead != before;
        if (step.changed) {
            settle = kSettleFrames;
        }
        return step;
    }
};

// What a lead does to the once-per-pair hold: `turns` presenter frames it no
// longer waits for, and `delay` after the last one it does wait for (the
// release offset in force less the lead, carried into those frames). No
// lead, or a frame of one presenter frame: the offset, as before.
struct LeaderLeadRelease {
    std::uint32_t turns{};
    Nanoseconds delay{};
};
[[nodiscard]] constexpr LeaderLeadRelease leader_lead_release(
    Nanoseconds lead,
    Nanoseconds offset,
    Nanoseconds period,
    std::uint32_t frames) noexcept {
    if (offset < 0) {
        offset = 0;
    }
    if (lead <= 0 || period <= 0 || frames < 2) {
        return LeaderLeadRelease{0, offset};
    }
    if (lead <= offset) {
        return LeaderLeadRelease{0, offset - lead};
    }
    const Nanoseconds over = lead - offset;
    const Nanoseconds turns = (over + period - 1) / period;
    const Nanoseconds most = static_cast<Nanoseconds>(frames - 1);
    if (turns > most) {
        return LeaderLeadRelease{static_cast<std::uint32_t>(most), 0};
    }
    return LeaderLeadRelease{static_cast<std::uint32_t>(turns), turns * period - over};
}

// DCS Control (0079), GitHub #23: adaptive cadence at the shallow depth, off
// SteamVR (`[ofxr] cadence_accountable`, on unless set to 0). Three parts:
// CadenceConfig::three_accountable above, and the two below.
//
// Whether a frame's first synthetic handed over `wait_to_submit` after its
// slot's wait is a missed slot for adaptive cadence. With `deadline` (the
// key on, a frame of cadence 2 or 3): only from cadence_one_deadline on,
// half a period, as 0059 has it for 1X and for the same reason - the
// runtime shows a hand-over 2-5.6 ms after the wait in its slot. The same
// reporter at a fixed 2X in the good phase: 11% of first synthetics past
// the 2 ms line (p99 4.8 ms), two or more of them in 33 seconds of 36 - the
// rule that sends 2 to 3 - and two past half a period in none. Without
// `deadline`, the 2 ms line as before.
[[nodiscard]] constexpr bool cadence_leader_missed(
    Nanoseconds wait_to_submit,
    Nanoseconds period,
    bool deadline) noexcept {
    if (!deadline || period <= 0) {
        return submission_late(wait_to_submit);
    }
    return submission_late(wait_to_submit) &&
        wait_to_submit >= cadence_one_deadline(period);
}

// DCS Control (0241), GitHub #79: whether 0079's re-phase and its rule for
// misses that 3 does not cure apply: at the shallow depth, and in the deeper
// pipeline while its hold has nothing it may re-present (a panel of another
// program on every frame): the queue then never gets the period the depth is
// made of.
[[nodiscard]] constexpr bool cadence_paced_shallow(
    bool deep_pipeline, bool deep_hold_unavailable) noexcept {
    return !deep_pipeline || deep_hold_unavailable;
}

// Whether the hold has been refused its frame for long enough to call it
// unavailable, judged on each real frame. Eight refused frames in a row, or
// as little as one in eight for some 420 frames, turn it on; one in nine or
// fewer never does. Sixty clean frames in a row turn it off (a few more when
// a refused one falls among them): a panel that comes and goes must not make
// the controller forget, on one frame without it, what it has learned about
// 3. Once on, one refused frame in nine is enough to keep it on.
class DeepHoldRefusal final {
public:
    // in_use: a pipelined presenter with the hold on. Returns the state.
    constexpr bool real_frame(bool in_use, bool repeatable) noexcept {
        if (!in_use) {
            level_ = 0;
        } else if (!repeatable) {
            level_ = level_ + kRefused < kFull ? level_ + kRefused : kFull;
        } else if (level_ != 0) {
            --level_;
        }
        unavailable_ = level_ == kFull || (unavailable_ && level_ != 0);
        return unavailable_;
    }
    [[nodiscard]] constexpr bool unavailable() const noexcept { return unavailable_; }

private:
    static constexpr std::uint32_t kFull = 60;
    static constexpr std::uint32_t kRefused = 8;
    std::uint32_t level_ = 0;
    bool unavailable_ = false;
};

// The once-per-frame hold releases the application when the presenter has
// run the frame's cadence in frames since the last release, and which slot
// that count started from is whatever it was left at: by the start, by a
// slot with nothing fresh in it, by a visit to 1X. Counted from the slot of
// the frame's last-but-one submission the application's next frame is
// queued before its first synthetic is due, whatever the release offset;
// counted from the slot of its real frame, it arrives the release offset
// and its own time later, which past a period is after the first
// synthetic's slot has opened - the presenter waits there with nothing
// queued and hands every first synthetic over late - and nothing moves the
// count back: the release offset is steered modulo one period, and a
// change of cadence keeps the count where it is (measured: 98-99% of first
// synthetics late at 3, and every one of the 6-9 frames of each return to
// 2).
//
// So when kStreak first synthetics in a row were handed over late, one
// hold waits for one presenter frame less than the frame's cadence (and
// counts the next from where it then is): the release is a slot earlier
// from then on and the frame is queued ahead of its first synthetic's
// slot, at 2 and at 3, and through a change between them. The frame lands
// in the slots it would have; what is paid is the period of queue every
// on-time session has. The release is then a period further from where
// its frame lands, so the caller counts the told time's estimate from a
// period later from then on (an application that waits a frame ahead had
// the estimate two periods from the told time already, and a third
// restarted it: told times repeated, 42 frames shown off their time in
// the call chain's cadence scenario at the shallow depth). Where the hold
// was not waiting anyway (an application too slow for its cadence is late
// as well) it changes nothing, so it is not used again for
// kFirstInterval, and for twice the wait before each time it is needed
// again within twice that wait.
struct ReleaseRephase {
    static constexpr std::uint32_t kStreak = 8;
    static constexpr Nanoseconds kFirstInterval = 5 * kSecond;
    static constexpr Nanoseconds kMaxInterval = 80 * kSecond;

    Nanoseconds interval{kFirstInterval};
    Nanoseconds last{-1};
    std::uint32_t uses{};

    // Whether the hold entered at `now` waits one presenter frame less,
    // `streak` first synthetics in a row having been handed over late.
    [[nodiscard]] constexpr bool due(
        std::uint32_t streak, Nanoseconds now) const noexcept {
        return streak >= kStreak && (last < 0 || now - last >= interval);
    }
    // That hold released the application.
    constexpr void used(Nanoseconds now) noexcept {
        if (last >= 0 && now - last < 2 * interval) {
            interval = interval * 2 > kMaxInterval ? kMaxInterval : interval * 2;
        } else {
            interval = kFirstInterval;
        }
        last = now;
        ++uses;
    }
};

// DCS Control (0081): the 2X release offset against the frame it delays.
//
// The offset (SessionState::application_release_offset) is a sleep between
// the hold's release and the application's start, steered so that the
// application completes a quarter period after a pop instead of on it. It is
// stepped only from eight completions that agree, always by adding modulo
// one period, and it is slept on every release whatever the frame then
// takes. Two things follow, both measured in flight (deeper pipeline, 90
// Hz):
//  - a step taken while the frame is light stays when it is heavy again: 10.5
//    ms learnt on the F10 map (3 ms frames) beside a 12 ms frame is 24.4 ms a
//    frame against 22.2 for its two slots. The application then runs at 41
//    fps on the sleep alone, a slot is lost every 4-5 frames (406), and the
//    steering cannot undo it: a frame that drifts 2.2 ms a frame through the
//    cycle never gives eight phases that agree. 56 s of it, until chance.
//  - a step taken from the band below the boundary (a frame that ends 2 ms
//    before the pop) adds a quarter period and more, which puts a frame that
//    fitted its slots past them: 8.1 ms beside a 14 ms frame, a second of 42
//    fps.
//
// So the guard keeps the application's own time from each release to its
// next hold (its work and its xrEndFrame, the sleep left out), and
//  - `fits`: a step is not taken where it would put a frame that fits the
//    slots of its cadence past them (the longest of the last eight);
//  - `observe`: a release that found the application behind its count
//    (presenter_pair_release's surplus) with a frame that fitted its slots
//    alone and not with the offset is charged to the offset; kCharged of
//    them within kWindow releases and the offset is dropped to zero (the
//    steering then learns it again from frames released without it, as at a
//    session's start).
// Neither acts on a frame that does not fit its slots by itself: there the
// offset and its steering are as they were (until 0237, ReleaseOffsetUnfit
// below). A hold that waited (no surplus) charges nothing, so an offset that
// fits is never dropped.
//
// A known limit (review of 2026-11-15, flights of that day, not lifted):
// the "own time" the layer gives `note` runs from the release to the next
// hold, and with the Smoothness buffer on that stretch contains the wait
// for the presenter's capacity (wait_for_presenter_capacity after the
// hand-over: 7-9.5 ms of every frame in DCS at 90 Hz, where the hold itself
// then waits about nothing). Own time plus offset is then the slots of the
// cadence whatever the frame takes (19-21.5 ms noted beside 9-11 ms of
// work), so `fits` refuses every step that raises the offset while the
// buffer paces the application: 805 about once a second in steady 2X, and
// the offset stays where its first steps put it (1.7-3.6 ms in three
// flights; steps pass again on 3-4 ms frames, the map). No harm was seen
// from it: the completion sat 1.8-2.4 ms after the pop, 0-1 held slots per
// 10 s. Not changed, because the remedy is not plainly better: in the call
// chain, with that wait reproduced, an offset step did not move the
// completion at all (the offset is slept before the hand-over and only
// shortens the wait that follows), so steps let through followed one
// another (0 to 6.1 ms in four steps, the completion still 0.6-1.1 ms after
// the pop).
struct ReleaseOffsetGuard {
    static constexpr std::uint32_t kCharged = 3;
    static constexpr std::uint32_t kWindow = 64;
    static constexpr std::size_t kOwn = 8;

    Nanoseconds own[kOwn]{};
    std::uint32_t owns{};
    std::uint32_t judged{};
    std::uint32_t charged{};
    std::uint32_t drops{};
    std::uint32_t steps_refused{};

    // The application's own time before the release being judged.
    constexpr void note(Nanoseconds own_time) noexcept {
        own[owns % kOwn] = own_time;
        ++owns;
    }
    [[nodiscard]] constexpr Nanoseconds longest() const noexcept {
        Nanoseconds result = 0;
        const std::size_t count = owns < kOwn ? owns : kOwn;
        for (std::size_t index = 0; index < count; ++index) {
            result = own[index] > result ? own[index] : result;
        }
        return result;
    }
    // Whether the steering may step to `offset`: `budget` the slots of the
    // frame's cadence.
    [[nodiscard]] constexpr bool fits(
        Nanoseconds offset, Nanoseconds budget) const noexcept {
        const Nanoseconds frame = longest();
        return owns == 0 || frame > budget || frame + offset <= budget;
    }
    constexpr void refused() noexcept { ++steps_refused; }
    // One release with `offset` in force: `behind`, the application was
    // behind its count; `own_time`, as for note (0 when not known). True:
    // drop the offset.
    [[nodiscard]] constexpr bool observe(
        bool behind,
        Nanoseconds offset,
        Nanoseconds own_time,
        Nanoseconds budget) noexcept {
        if (offset <= 0) {
            judged = 0;
            charged = 0;
            return false;
        }
        ++judged;
        if (behind && own_time > 0 && own_time <= budget &&
            own_time + offset > budget) {
            ++charged;
        }
        if (charged >= kCharged) {
            judged = 0;
            charged = 0;
            ++drops;
            return true;
        }
        if (judged >= kWindow) {
            judged = 0;
            charged = 0;
        }
        return false;
    }
};

// DCS Control (0263). A submission the runtime refused for what was in it (an
// invalid layer, pose or image rectangle, too many layers) is one frame not
// shown: the frame loop itself is intact, and the presenter goes on with the
// next one. Not without end: a runtime that takes nothing for kMostInARow
// submissions in a row (over a second) ends generation as every other failure
// does, so the application hears of it. Counted by the presenter's thread.
struct RefusedSubmissions {
    static constexpr std::uint32_t kMostInARow = 120;
    std::uint32_t in_a_row{};
    // One submission's end: true when the presenter goes on. DCS Control
    // (0265): one without a layer (a slot left empty after a refusal) says
    // nothing about what the runtime takes: it neither counts nor starts the
    // count over.
    [[nodiscard]] constexpr bool goes_on(bool succeeded, bool content_refused, bool with_layers = true) noexcept {
        if (succeeded) {
            if (with_layers) in_a_row = 0;
            return true;
        }
        if (!content_refused || in_a_row >= kMostInARow) return false;
        ++in_a_row;
        return true;
    }
};

// DCS Control (0237): the 2X release offset beside a frame that does not
// fit its slots at all.
//
// The offset keeps the completion of an application that HOLDS its cadence
// off the pop boundary. An application that does not make its cadence drifts
// through the whole cycle whatever is slept, so there is nothing left to keep
// in place: every release is late already, and the sleep is added to each
// frame. Measured (2026-12-15, F-4E ramp, fixed 2X at 90 Hz): 1.4-1.7 ms of
// every 25-27 ms frame, for as long as the scene lasted, and one step of 4.9
// ms taken from eight phases that agreed by chance (33 frames a second for 3
// s).
// ReleaseOffsetGuard leaves that regime alone by its rule.
//
// Judged on releases that found the application behind its count (the hold
// did not wait) with a frame longer than its slots by itself, the sleep left
// out. An application that holds its cadence is not behind, so nothing here
// changes for it, whatever the waits inside its own time add up to.
//  - closed: kUnfit of the last kWindow releases were such. The offset is
//    not slept and the steering takes no step. Its value is kept.
//  - open again: `back` releases with at most one such in kRare, and at
//    most two in the last kWindow (not on a burst that begins). The offset
//    is slept again as it was, so an application that recovers is where it
//    would have been. `back` is kBack, and twice the last one where it
//    closes again within kSoon times the releases it took to open: at the
//    limit of the cadence it then stays closed instead of opening and
//    closing in turn.
// A change of the slots (the cadence changed) starts the count over and
// opens at once: the frame may well fit the new ones. The layer starts it
// over too (`restart`) with a new presenter and at a release that is not
// 2X's own: 1X, fixed 3X, the lead of 0078.
struct ReleaseOffsetUnfit {
    static constexpr std::uint32_t kWindow = 64;
    static constexpr std::uint32_t kUnfit = 8;
    static constexpr std::uint32_t kBack = 128;
    static constexpr std::uint32_t kMaxBack = 1024;
    static constexpr std::uint32_t kSoon = 8;
    static constexpr std::uint32_t kRare = 64;
    enum class Step : std::uint32_t { none, closed, opened };

    std::uint64_t history{}; // bit 0: the last release
    Nanoseconds budget{};
    bool closed{};
    std::uint32_t back{kBack};
    std::uint32_t clean{};       // releases of the run that opens it
    std::uint32_t missed{};      // and those of them behind with a long frame
    std::uint32_t since_open{};  // releases since it opened (saturates)
    std::uint32_t closings{};

    [[nodiscard]] constexpr std::uint32_t count() const noexcept {
        std::uint32_t result = 0;
        for (std::uint64_t bits = history; bits != 0; bits &= bits - 1) {
            ++result;
        }
        return result;
    }
    // Everything from zero. True: it was closed.
    constexpr bool restart() noexcept {
        const bool was = closed;
        *this = {};
        return was;
    }
    // One release: `behind` and `own_time` as for ReleaseOffsetGuard,
    // `slots` the time of the cadence's slots.
    [[nodiscard]] constexpr Step observe(
        bool behind, Nanoseconds own_time, Nanoseconds slots) noexcept {
        if (slots != budget) {
            const bool was = restart();
            budget = slots;
            if (was) {
                return Step::opened;
            }
        }
        const bool unfit = behind && own_time > slots;
        history = (history << 1U) | (unfit ? 1U : 0U);
        if (closed) {
            ++clean;
            missed += unfit ? 1U : 0U;
            if (missed > back / kRare) {
                clean = 0;
                missed = 0;
            }
            if (clean < back || count() > 2) {
                return Step::none;
            }
            closed = false;
            history = 0;
            since_open = 0;
            return Step::opened;
        }
        if (since_open < kSoon * kMaxBack) {
            ++since_open;
        }
        if (count() < kUnfit) {
            return Step::none;
        }
        back = closings != 0 && since_open < kSoon * back
            ? (back * 2 > kMaxBack ? kMaxBack : back * 2)
            : kBack;
        closed = true;
        clean = 0;
        missed = 0;
        ++closings;
        return Step::closed;
    }
};

} // namespace xrfg::latency
