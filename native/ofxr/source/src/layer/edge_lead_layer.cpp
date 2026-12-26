#include <windows.h>
#include <openxr/openxr.h>

#include "xrfg/edge_lead_layer.hpp"
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/dcsvr_edge_lead.h"
#include "xrfg/edge_lead.hpp"
#include "xrfg/edge_lead_stats.hpp"
#include "xrfg/embedded_control.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace xrfg::edge_lead::layer {
namespace {
namespace modes = dcsvr_edge_lead::modes;

// xrConvertWin32PerformanceCounterToTimeKHR; openxr_platform.h would want every graphics API's headers for this one type.
using CounterToTime = XrResult(XRAPI_PTR*)(XrInstance, const LARGE_INTEGER*, XrTime*);

// The runtime's functions. One process has one runtime below this layer, so the newest instance's serve every session.
struct Next {
    std::atomic<XrInstance> instance{XR_NULL_HANDLE};
    std::atomic<PFN_xrLocateViews> locate_views{};
    std::atomic<PFN_xrLocateSpace> locate_space{};
    std::atomic<PFN_xrCreateReferenceSpace> create_space{};
    std::atomic<PFN_xrDestroySpace> destroy_space{};
    std::atomic<CounterToTime> to_time{}; // only with its extension (the layer asks for it if the option is on at the start)
    std::atomic<PFN_xrGetVisibilityMaskKHR> mask{}; // likewise
    std::atomic<PFN_xrGetSystem> system{};
    std::atomic<PFN_xrGetViewConfigurationProperties> view_properties{};
} g_next;

// Whether some session turns, calculates or still has answers to keep.
std::atomic<bool> g_active{false};
[[nodiscard]] bool active() noexcept { return g_active.load(std::memory_order_relaxed); }

[[nodiscard]] std::int64_t counter() noexcept {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}
[[nodiscard]] std::int64_t nanoseconds(std::int64_t ticks) noexcept {
    static const std::int64_t frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value.QuadPart;
    }();
    return ticks / frequency * 1'000'000'000 + ticks % frequency * 1'000'000'000 / frequency;
}
[[nodiscard]] Quat quat(const XrQuaternionf& q) noexcept { return {q.x, q.y, q.z, q.w}; }
[[nodiscard]] Vec vec(const XrVector3f& v) noexcept { return {v.x, v.y, v.z}; }
[[nodiscard]] XrVector3f vector(Vec v) noexcept {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
[[nodiscard]] XrQuaternionf quaternion(Quat q) noexcept {
    return {static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z), static_cast<float>(q.w)};
}
constexpr XrPosef kIdentity{{0.0F, 0.0F, 0.0F, 1.0F}, {0.0F, 0.0F, 0.0F}};

// ---- One session with the option on ----------------------------------------------------------------------------------

class Session {
public:
    explicit Session(XrSession handle) : handle_(handle) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] XrSession handle() const noexcept { return handle_; }

    // The spaces the layer asks the head in, DCS's own may be moved or destroyed. Before the session is known to anybody.
    // Without them nothing is done for it.
    void open() {
        const auto create = g_next.create_space.load();
        if (create == nullptr || g_next.locate_views.load() == nullptr || g_next.locate_space.load() == nullptr) {
            return;
        }
        XrReferenceSpaceCreateInfo info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        info.poseInReferenceSpace = kIdentity;
        info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        const bool view = XR_SUCCEEDED(create(handle_, &info, &view_));
        info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        open_ = XR_SUCCEEDED(create(handle_, &info, &local_)) && view;
        rim_fits_ = open_ && rim_fits();
    }
    // Before the runtime's xrDestroySession.
    void close() {
        std::scoped_lock lock(mutex_);
        write_log();
        if (auto* const block = block_.get()) {
            dcsvr_edge_lead::start_session(block, GetCurrentProcessId(), modes::off); // the next session's times find nothing old
        }
        if (const auto destroy = g_next.destroy_space.load()) {
            for (const XrSpace space : {view_, local_}) {
                if (space != XR_NULL_HANDLE) {
                    static_cast<void>(destroy(space));
                }
            }
        }
    }

    // False: nothing of this session is left to do.
    [[nodiscard]] bool waited(const embedded::EdgeLeadKeys& keys, const XrFrameState& frame) {
        {
            std::scoped_lock lock(mutex_);
            if (!(keys == keys_)) {
                follow(keys, frame.predictedDisplayTime);
            }
            if (!open_ || (keys_.mode == modes::off && ++off_frames_ > kKeptAnswers)) {
                return false;
            }
        }
        sample();
        const std::uint64_t ms = GetTickCount64();
        std::scoped_lock lock(mutex_);
        if (ms - logged_ms_ >= 10'000) {
            write_log();
        }
        return true;
    }

    [[nodiscard]] double rim() const noexcept { return rim_.load(std::memory_order_relaxed); }

    void recentred(XrTime change) {
        std::scoped_lock lock(mutex_);
        recentre_ = std::max<XrTime>(change, 1);
    }

    // The runtime's answer for these views, turned in place.
    void views(const XrViewLocateInfo& info, std::uint32_t count, XrView* views) {
        configuration_.store(info.viewConfigurationType, std::memory_order_relaxed);
        Answer answer;
        if (!answer_for(info.displayTime, answer)) {
            return;
        }
        for (std::uint32_t i = 0; answer.drawn && i < count; ++i) {
            float q[4]{views[i].pose.orientation.x, views[i].pose.orientation.y, views[i].pose.orientation.z, views[i].pose.orientation.w};
            turn_view(answer.turn, answer.eyes[i & 1U], q);
            views[i].pose.orientation = {q[0], q[1], q[2], q[3]};
        }
        if (count >= 2) {
            std::scoped_lock lock(mutex_);
            if (Answer* const kept = find(info.displayTime)) {
                auto& given = kept->given[kept->given[0].space == XR_NULL_HANDLE || kept->given[0].space == info.space ? 0 : 1];
                given = {info.space, {views[0].pose, views[1].pose}};
                sides_ = {-views[0].fov.angleLeft * kDegreesPerRadian, views[0].fov.angleRight * kDegreesPerRadian};
            }
        }
    }
    // The turn for this display time; not on: leave everything as it is.
    [[nodiscard]] Turn turn(XrTime told) {
        Answer answer;
        return answer_for(told, answer) && answer.drawn ? answer.turn : Turn{};
    }

    void submitted(const XrFrameEndInfo& frame) {
        std::scoped_lock lock(mutex_);
        const Answer* const answer = find(frame.displayTime);
        for (std::uint32_t l = 0; frame.layers != nullptr && l < frame.layerCount; ++l) {
            const auto* const layer = reinterpret_cast<const XrCompositionLayerProjection*>(frame.layers[l]);
            if (layer == nullptr || layer->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION || layer->views == nullptr) {
                continue;
            }
            const Given* given = nullptr;
            for (std::size_t i = 0; answer != nullptr && i < answer->given.size(); ++i) {
                given = answer->given[i].space == layer->space ? &answer->given[i] : given;
            }
            for (std::uint32_t v = 0; v < layer->viewCount; ++v) {
                if (given == nullptr) {
                    ++stats_.unknown;
                    continue;
                }
                const XrPosef& was = given->views[v & 1U];
                const XrPosef& is = layer->views[v].pose;
                ++stats_.views;
                if (std::memcmp(&was.position, &is.position, sizeof(XrVector3f)) != 0) {
                    ++stats_.moved;
                    stats_.most_moved_um = std::max(stats_.most_moved_um, length(vec(is.position) - vec(was.position)) * 1e6);
                }
                if (std::memcmp(&was.orientation, &is.orientation, sizeof(XrQuaternionf)) != 0) {
                    ++stats_.redirected;
                    stats_.most_redirected_deg = std::max(stats_.most_redirected_deg,
                        length(to_vector(multiply(conjugate(quat(was.orientation)), quat(is.orientation)))) * kDegreesPerRadian);
                }
            }
        }
    }

    void handed_over(const HandOver& picture) {
        follow_clock(picture);
        const XrTime at = time_of(picture.at);
        {
            std::scoped_lock lock(mutex_);
            if (picture.real && at != 0) {
                lead_.shown(picture.told, at);
                if (const Answer* const answer = find(picture.told); answer != nullptr && answer->expected != 0) {
                    stats_.handed_over(static_cast<double>(at - answer->expected) * 1e-6);
                }
            }
        }
        // Once per refresh, and where the headset now has to turn the picture to.
        const Head head = sample();
        if (!head.known) {
            return;
        }
        std::scoped_lock lock(mutex_);
        const double ms = static_cast<double>(head.at - shown_head_.at) * 1e-6;
        if (shown_head_.known && ms > 4.0 && ms < 40.0) {
            if (const Answer* const answer = find(picture.told); answer != nullptr && answer->asked_head) {
                const double speed = length(to_vector(multiply(conjugate(shown_head_.pose), head.pose))) * kDegreesPerRadian / ms * 1e3;
                stats_.shown(speed, missing_strip(answer->head, head.pose, sides_),
                             missing_strip(multiply(answer->head, answer->turn.by), head.pose, sides_));
            }
        }
        shown_head_ = head;
    }

private:
    static constexpr std::size_t kKeptAnswers = 16; // as EdgeLead and the block keep them
    static constexpr std::int64_t kSampleApart = 7'000'000; // one per refresh or two; closer ones add only noise

    struct Head {
        XrTime at{};
        Quat pose{};
        bool known{};
    };
    struct Given {
        XrSpace space{XR_NULL_HANDLE};
        std::array<XrPosef, 2> views{};
    };
    struct Answer {
        XrTime told{};
        Turn turn{};
        std::array<Quat, 2> eyes{};    // in the head
        bool drawn{};                  // mode 1: DCS gets the turn, it is not only counted
        Quat head{};                   // the runtime's answer for this display time
        bool asked_head{};             // it had one
        XrTime expected{};             // when its picture should be handed over, 0 without a forecast
        std::array<Given, 2> given{};  // what DCS got, in up to two spaces
    };

    [[nodiscard]] bool rim_fits() const noexcept {
        constexpr auto kStereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        XrVisibilityMaskKHR mesh{XR_TYPE_VISIBILITY_MASK_KHR};
        if (const auto mask = g_next.mask.load();
            mask != nullptr && XR_SUCCEEDED(mask(handle_, kStereo, 0, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &mesh)) && mesh.indexCountOutput != 0) {
            return false;
        }
        const auto instance = g_next.instance.load();
        const auto system = g_next.system.load();
        const auto properties = g_next.view_properties.load();
        XrSystemGetInfo headset{XR_TYPE_SYSTEM_GET_INFO};
        headset.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId id = XR_NULL_SYSTEM_ID;
        XrViewConfigurationProperties view{XR_TYPE_VIEW_CONFIGURATION_PROPERTIES};
        return system == nullptr || properties == nullptr || XR_FAILED(system(instance, &headset, &id)) ||
            XR_FAILED(properties(instance, id, kStereo, &view)) || view.fovMutable == XR_TRUE;
    }

    // The runtime's clock for a time of the performance counter; 0 while it is not known.
    [[nodiscard]] XrTime time_of(std::int64_t ticks) const noexcept {
        if (const auto convert = g_next.to_time.load(std::memory_order_relaxed)) {
            LARGE_INTEGER value{};
            value.QuadPart = ticks;
            XrTime time = 0;
            if (XR_SUCCEEDED(convert(g_next.instance.load(std::memory_order_relaxed), &value, &time)) && time > 0) {
                return time;
            }
        }
        const std::int64_t clock = clock_.load(std::memory_order_relaxed);
        return clock != 0 ? nanoseconds(ticks) + clock : 0;
    }
    // Without the extension: a picture's hand-over counts as the display time the runtime named for it. This clock runs a little
    // ahead of the runtime's, never behind: from a "now" already past, the runtime's answer for a later time would look like a
    // prediction. The difference of the two is a constant, so a slow mean takes the jitter out.
    void follow_clock(const HandOver& picture) noexcept {
        if (g_next.to_time.load(std::memory_order_relaxed) != nullptr || picture.shown <= 0) {
            return;
        }
        std::scoped_lock lock(mutex_);
        const std::int64_t now = picture.shown - nanoseconds(picture.at), was = clock_.load(std::memory_order_relaxed);
        clock_pictures_ = std::abs(now - was) > 100'000'000 ? 1 : std::min<std::int64_t>(clock_pictures_ + 1, 256);
        clock_.store(was + (now - was) / clock_pictures_, std::memory_order_relaxed);
    }

    // One question to the runtime: the head at this time, in LOCAL. Never under the lock.
    [[nodiscard]] Head ask(XrTime at, std::int64_t& ns) const noexcept {
        const std::int64_t from = counter();
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        const XrResult result = g_next.locate_space.load(std::memory_order_relaxed)(view_, local_, at, &location);
        ns = nanoseconds(counter() - from);
        return {at, quat(location.pose.orientation),
                XR_SUCCEEDED(result) && (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0};
    }
    Head sample() {
        const XrTime now = time_of(counter());
        if (now == 0) {
            return {};
        }
        std::int64_t ns = 0;
        const Head head = ask(now, ns);
        std::scoped_lock lock(mutex_);
        stats_.query(ns, head.known);
        take(head);
        return head;
    }
    // Under the lock. The head's path gets this answer unless it is too close to the last one.
    void take(const Head& head) noexcept {
        if (recentre_ != 0 && head.at >= recentre_) {
            recentre_ = 0;
            lead_.recentred();
            shown_head_ = {};
            for (Answer& answer : answers_) {
                answer.asked_head = false; // in the old world
            }
        }
        if (head.known && (head.at - sampled_ >= kSampleApart || head.at < sampled_)) {
            sampled_ = head.at;
            lead_.sample(head.at, head.pose);
        }
    }

    // The directions of the eyes in the head; a headset does not change them.
    [[nodiscard]] bool find_eyes(XrTime at, std::array<Quat, 2>& eyes) const {
        XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
        info.viewConfigurationType = configuration_.load(std::memory_order_relaxed);
        info.displayTime = at;
        info.space = view_;
        XrViewState state{XR_TYPE_VIEW_STATE};
        std::array<XrView, 8> views{};
        views.fill({XR_TYPE_VIEW});
        std::uint32_t count = 0;
        if (XR_FAILED(g_next.locate_views.load()(handle_, &info, &state, static_cast<std::uint32_t>(views.size()), &count, views.data())) ||
            count < 2 || (state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) == 0) {
            return false;
        }
        eyes = {quat(views[0].pose.orientation), quat(views[1].pose.orientation)};
        return usable(eyes[0]) && usable(eyes[1]);
    }

    [[nodiscard]] Answer* find(XrTime told) noexcept {
        for (Answer& answer : answers_) {
            if (answer.told == told && told != 0) {
                return &answer;
            }
        }
        return nullptr;
    }
    // The one answer for a display time, made at the first question. False: the runtime's own answer stands.
    [[nodiscard]] bool answer_for(XrTime told, Answer& out) {
        std::array<Quat, 2> eyes{};
        bool have_eyes = false, recentring = false;
        const XrTime now = time_of(counter());
        {
            std::scoped_lock lock(mutex_);
            if (const Answer* const kept = find(told)) {
                out = *kept;
                return true;
            }
            if (mode_of(told) == modes::off || now == 0 || told <= now) {
                return false;
            }
            eyes = eyes_;
            have_eyes = have_eyes_;
            recentring = recentre_ != 0 && told >= recentre_ && now < recentre_; // the two answers would be from two worlds
        }
        std::int64_t ns_now = 0, ns_told = 0;
        const Head at_now = ask(now, ns_now), at_told = ask(told, ns_told);
        const bool found_eyes = !have_eyes && find_eyes(told, eyes);

        std::scoped_lock lock(mutex_);
        if (const Answer* const kept = find(told)) { // another thread was first
            out = *kept;
            return true;
        }
        stats_.query(ns_now, at_now.known);
        stats_.query(ns_told, at_told.known);
        if (found_eyes) {
            eyes_ = eyes;
            have_eyes_ = have_eyes = true;
        }
        take(at_now);
        Answer& made = answers_[made_++ % answers_.size()];
        made = {};
        made.told = told;
        made.eyes = eyes;
        made.head = at_told.pose;
        made.asked_head = at_told.known && !recentring;
        made.drawn = mode_of(told) == modes::on;
        constexpr Quat kNone{0.0, 0.0, 0.0, 0.0};
        const bool whole = at_now.known && made.asked_head && have_eyes;
        made.turn = lead_.turn(told, now, whole ? at_now.pose : kNone, whole ? at_told.pose : kNone);
        if (made.turn.lead_ms > 0.0 && made.turn.lead_ms < settings_.longest_ms) {
            made.expected = now + static_cast<XrTime>((made.turn.lead_ms / (1.0 - lead_.share()) - settings_.light_ms) * 1e6);
        }
        stats_.answer(made.turn);
        if (made.drawn && made.turn.on) {
            publish(made);
        }
        out = made;
        return true;
    }
    [[nodiscard]] std::uint32_t mode_of(XrTime told) const noexcept {
        return static_cast<std::uint32_t>(told >= followed_from_ ? keys_.mode : mode_before_);
    }
    void publish(const Answer& answer) noexcept {
        auto* const block = block_.get();
        if (block == nullptr) {
            return;
        }
        const auto put = [](Quat q, float to[4]) {
            const XrQuaternionf f = quaternion(q);
            to[0] = f.x;
            to[1] = f.y;
            to[2] = f.z;
            to[3] = f.w;
        };
        dcsvr_edge_lead::Entry entry{};
        entry.displayTime = answer.told;
        entry.degrees = static_cast<float>(answer.turn.degrees);
        put(answer.turn.by, entry.turn);
        put(turn_of(answer.turn, answer.eyes[0]), entry.eyeTurn[0]);
        put(turn_of(answer.turn, answer.eyes[1]), entry.eyeTurn[1]);
        entry.leadMs = static_cast<float>(answer.turn.lead_ms);
        entry.speedDegS = static_cast<float>(answer.turn.speed);
        dcsvr_edge_lead::publish(block, entry);
    }

    // The keys count from the display time DCS was just given: no time before it gets a second, other answer.
    void follow(const embedded::EdgeLeadKeys& keys, XrTime from) {
        write_log();
        stats_ = {};
        if (keys.mode != keys_.mode) {
            mode_before_ = keys_.mode;
            followed_from_ = from;
            off_frames_ = 0;
        }
        keys_ = keys;
        const int rim = rim_fits_ ? keys.rim : 0;
        rim_.store(keys.mode == modes::on ? rim : 0, std::memory_order_relaxed);
        settings_ = rim > 0 ? Settings::calm() : Settings::designed();
        settings_.light_ms = keys.light_ms;
        lead_.settings(settings_);
        if (block_.get() != nullptr) {
            dcsvr_edge_lead::set_mode(block_.get(), static_cast<std::uint32_t>(keys.mode));
        } else if (open_ && keys.mode != modes::off && block_.open(block_suffix().c_str())) {
            dcsvr_edge_lead::start_session(block_.get(), GetCurrentProcessId(), static_cast<std::uint32_t>(keys.mode));
        }
        bridge_flight_logger().event(BridgeFlightOperation::edge_lead, 1,
            static_cast<std::uint64_t>(keys.mode) | (static_cast<std::uint64_t>(static_cast<std::uint16_t>(keys.light_ms)) << 16) |
                (static_cast<std::uint64_t>(keys.rim) << 32),
            static_cast<std::uint64_t>(from),
            (g_next.to_time.load() != nullptr ? 1U : 0U) | (block_.get() != nullptr ? 2U : 0U) | (open_ ? 0U : 4U) | (rim_fits_ ? 0U : 8U));
    }
    [[nodiscard]] static std::wstring block_suffix() { // the tests' own block, as for the perception block
        std::array<wchar_t, 64> text{};
        const DWORD length = GetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", text.data(), static_cast<DWORD>(text.size()));
        return length < text.size() ? std::wstring(text.data(), length) : std::wstring();
    }

    // edge_lead results 2 to 8 (bridge_flight_logger.hpp), under the lock.
    void write_log() noexcept {
        logged_ms_ = GetTickCount64();
        auto& log = bridge_flight_logger();
        if (!log.enabled() || keys_.mode == modes::off || stats_.queries == 0) {
            return;
        }
        const auto pair = [](double low, double high) {
            const auto part = [](double value) { return static_cast<std::uint64_t>(std::clamp(value, 0.0, 4294967295.0)); };
            return part(low) | (part(high) << 32);
        };
        const auto mean = [](double sum, std::uint32_t count) { return count != 0 ? sum / count : 0.0; };
        const auto milli = [](const Angles& angles, double part) { return angles.share(part) * 1e3; };
        using Op = BridgeFlightOperation;
        log.event(Op::edge_lead, 2, pair(stats_.asked, stats_.turned), pair(mean(stats_.degrees, stats_.turned) * 1e3, stats_.most_degrees * 1e3),
                  pair(lead_.noise_deg() * 1e6, lead_.share() * 1e3));
        log.event(Op::edge_lead, 3, pair(stats_.looked, stats_.right), pair(mean(stats_.off_ms, stats_.looked) * 1e3, stats_.most_off_ms * 1e3),
                  static_cast<std::uint32_t>(static_cast<std::int32_t>(mean(stats_.late_ms, stats_.looked) * 1e3)));
        log.event(Op::edge_lead, 4, pair(stats_.queries, stats_.refused),
                  pair(mean(static_cast<double>(stats_.query_ns), stats_.queries), static_cast<double>(stats_.most_query_ns)));
        log.event(Op::edge_lead, 5, pair(stats_.views, stats_.unknown), pair(stats_.moved, stats_.redirected),
                  pair(stats_.most_moved_um, stats_.most_redirected_deg * 1e3));
        for (std::size_t i = 0; i < stats_.strips.size(); ++i) {
            const auto& [today, turned] = stats_.strips[i];
            if (today.count() != 0) {
                log.timed_event(Op::edge_lead, 6 + static_cast<std::int64_t>(i), today.count(), pair(milli(today, 0.5), milli(today, 0.9)),
                                pair(milli(turned, 0.5), milli(turned, 0.9)), pair(today.most() * 1e3, turned.most() * 1e3));
            }
        }
    }

    const XrSession handle_;
    XrSpace view_{XR_NULL_HANDLE}, local_{XR_NULL_HANDLE};
    bool open_{}, rim_fits_{};
    std::atomic<int> rim_{};
    std::atomic<XrViewConfigurationType> configuration_{XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO}; // DCS's
    std::atomic<std::int64_t> clock_{}; // the runtime's clock minus the counter's, ns; 0 unknown
    std::mutex mutex_; // everything below; never held across a call to the runtime
    embedded::EdgeLeadKeys keys_{};
    Settings settings_{};
    EdgeLead lead_{};
    std::int8_t mode_before_{};
    XrTime followed_from_{};
    std::size_t off_frames_{};
    std::int64_t clock_pictures_{};
    std::array<Quat, 2> eyes_{};
    bool have_eyes_{};
    XrTime sampled_{}, recentre_{};
    std::array<Answer, kKeptAnswers> answers_{};
    std::size_t made_{};
    Head shown_head_{};
    Sides sides_{45.0, 45.0};
    dcsvr_edge_lead::Mapping block_;
    Stats stats_{};
    std::uint64_t logged_ms_{};
};

// ---- The layer's sessions and VIEW spaces -----------------------------------------------------------------------------

struct ViewSpace {
    XrSpace space{};
    XrSession session{};
    XrPosef offset{};
};
struct Known {
    std::shared_mutex mutex;
    std::vector<ViewSpace> view_spaces;
    std::vector<std::shared_ptr<Session>> sessions;
} g_known;

[[nodiscard]] std::shared_ptr<Session> find_session(XrSession handle) {
    std::shared_lock lock(g_known.mutex);
    for (const auto& session : g_known.sessions) {
        if (session->handle() == handle) {
            return session;
        }
    }
    return {};
}
[[nodiscard]] bool is_view(XrSpace space, ViewSpace& out) {
    std::shared_lock lock(g_known.mutex);
    for (const ViewSpace& known : g_known.view_spaces) {
        if (known.space == space) {
            out = known;
            return true;
        }
    }
    return false;
}

// A VIEW space with an offset of its own moves about the head: the turn in its axes, and how far that carries its origin.
struct OffsetTurn {
    Quat by{};
    Vec moved{};
};
[[nodiscard]] OffsetTurn offset_turn(const Turn& turn, const XrPosef& offset) noexcept {
    const Quat o = quat(offset.orientation);
    const Vec p = vec(offset.position);
    return {turn_of(turn, o), rotate(conjugate(o), rotate(turn.by, p) - p)};
}
[[nodiscard]] bool same(const XrPosef& a, const XrPosef& b) noexcept { return std::memcmp(&a, &b, sizeof(XrPosef)) == 0; }

void turn_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation& location) {
    ViewSpace head;
    const bool in_view = is_view(base, head);
    if (ViewSpace other; is_view(space, other)) {
        if (in_view) {
            return; // fixed to the head, both of them
        }
        head = other;
    } else if (!in_view) {
        return;
    }
    if ((location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) == 0) {
        return;
    }
    const auto session = find_session(head.session);
    const Turn turn = session ? session->turn(time) : Turn{};
    if (!turn.on) {
        return;
    }
    XrPosef& pose = location.pose;
    const Quat given = quat(pose.orientation);
    const bool offset = !same(head.offset, kIdentity);
    const OffsetTurn by = offset ? offset_turn(turn, head.offset) : OffsetTurn{turn.by, {}};
    if (!in_view) {
        pose.orientation = quaternion(multiply(given, by.by));
        if (offset) {
            pose.position = vector(vec(pose.position) + rotate(given, by.moved));
        }
        return;
    }
    const Quat back = conjugate(by.by);
    pose.position = vector(rotate(back, vec(pose.position) - by.moved));
    pose.orientation = quaternion(multiply(back, given));
    for (auto* next = static_cast<XrBaseOutStructure*>(location.next); next != nullptr; next = next->next) {
        if (next->type == XR_TYPE_SPACE_VELOCITY) {
            auto& velocity = *reinterpret_cast<XrSpaceVelocity*>(next);
            velocity.linearVelocity = vector(rotate(back, vec(velocity.linearVelocity)));
            velocity.angularVelocity = vector(rotate(back, vec(velocity.angularVelocity)));
        }
    }
}

// Nothing of this may reach DCS as an exception: the runtime's answer stands then.
template <class Work>
void guarded(Work&& work) noexcept {
    try {
        work();
    } catch (...) {
    }
}

XRAPI_ATTR XrResult XRAPI_CALL locate_views(XrSession session, const XrViewLocateInfo* info, XrViewState* state, std::uint32_t capacity,
                                            std::uint32_t* count, XrView* views) {
    const XrResult result = g_next.locate_views.load(std::memory_order_relaxed)(session, info, state, capacity, count, views);
    if (active() && XR_SUCCEEDED(result) && capacity != 0 && (state->viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0) {
        guarded([&] {
            ViewSpace head;
            const auto known = is_view(info->space, head) ? nullptr : find_session(session);
            if (known) {
                known->views(*info, std::min(capacity, *count), views);
            }
        });
    }
    return result;
}
XRAPI_ATTR XrResult XRAPI_CALL locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
    const XrResult result = g_next.locate_space.load(std::memory_order_relaxed)(space, base, time, location);
    if (active() && XR_SUCCEEDED(result)) {
        guarded([&] { turn_space(space, base, time, *location); });
    }
    return result;
}
// Always noted, since the option may be switched on long after DCS made its spaces.
XRAPI_ATTR XrResult XRAPI_CALL create_reference_space(XrSession session, const XrReferenceSpaceCreateInfo* info, XrSpace* space) {
    const XrResult result = g_next.create_space.load()(session, info, space);
    if (XR_SUCCEEDED(result)) {
        guarded([&] {
            std::unique_lock lock(g_known.mutex);
            std::erase_if(g_known.view_spaces, [&](const ViewSpace& known) { return known.space == *space; });
            if (info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW) {
                g_known.view_spaces.push_back({*space, session, info->poseInReferenceSpace});
            }
        });
    }
    return result;
}
} // namespace

void attach(XrInstance instance, PFN_xrGetInstanceProcAddr next) noexcept {
    const auto load = [&](const char* name, auto& function) {
        PFN_xrVoidFunction found = nullptr;
        function.store(XR_SUCCEEDED(next(instance, name, &found)) ? reinterpret_cast<decltype(function.load())>(found) : nullptr);
    };
    g_next.instance.store(instance);
    load("xrLocateViews", g_next.locate_views);
    load("xrLocateSpace", g_next.locate_space);
    load("xrCreateReferenceSpace", g_next.create_space);
    load("xrDestroySpace", g_next.destroy_space);
    load("xrConvertWin32PerformanceCounterToTimeKHR", g_next.to_time);
    load("xrGetVisibilityMaskKHR", g_next.mask);
    load("xrGetSystem", g_next.system);
    load("xrGetViewConfigurationProperties", g_next.view_properties);
}

PFN_xrVoidFunction intercept(const char* name) noexcept {
    const auto own = [&](const char* text, const auto& next, auto* function) {
        return std::strcmp(name, text) == 0 && next.load() != nullptr ? reinterpret_cast<PFN_xrVoidFunction>(function) : nullptr;
    };
    if (const auto function = own("xrLocateViews", g_next.locate_views, locate_views)) {
        return function;
    }
    if (const auto function = own("xrLocateSpace", g_next.locate_space, locate_space)) {
        return function;
    }
    return own("xrCreateReferenceSpace", g_next.create_space, create_reference_space);
}

void destroy_space(XrSpace space) noexcept {
    guarded([&] {
        std::unique_lock lock(g_known.mutex);
        std::erase_if(g_known.view_spaces, [&](const ViewSpace& known) { return known.space == space; });
    });
}

void destroy_session(XrSession handle) noexcept {
    guarded([&] {
        const auto session = find_session(handle);
        {
            std::unique_lock lock(g_known.mutex);
            std::erase_if(g_known.view_spaces, [&](const ViewSpace& known) { return known.session == handle; });
            std::erase(g_known.sessions, session);
        }
        if (session) {
            session->close();
            g_active.store(false);
        }
    });
}

void recentred(XrSession handle, XrTime change) noexcept {
    if (active()) {
        guarded([&] {
            if (const auto session = find_session(handle)) {
                session->recentred(change);
            }
        });
    }
}

void waited(XrSession handle, const XrFrameState& frame) noexcept {
    const embedded::EdgeLeadKeys keys = embedded::live_edge_lead();
    if (keys.mode == modes::off && !active()) {
        return;
    }
    guarded([&] {
        auto session = find_session(handle);
        if (!session) {
            session = std::make_shared<Session>(handle);
            session->open();
            std::unique_lock lock(g_known.mutex);
            g_known.sessions.push_back(session);
        }
        g_active.store(session->waited(keys, frame));
    });
}

void submitted(XrSession handle, const XrFrameEndInfo* frame) noexcept {
    if (active() && frame != nullptr) {
        guarded([&] {
            if (const auto session = find_session(handle)) {
                session->submitted(*frame);
            }
        });
    }
}

double rim(XrSession handle) noexcept {
    double degrees = 0.0;
    if (active()) {
        guarded([&] {
            if (const auto session = find_session(handle)) {
                degrees = session->rim();
            }
        });
    }
    return degrees;
}

std::int64_t handing_over() noexcept { return active() ? counter() : 0; }

void handed_over(XrSession handle, const HandOver& picture, XrResult result) noexcept {
    if (picture.at != 0 && XR_SUCCEEDED(result)) {
        guarded([&] {
            if (const auto session = find_session(handle)) {
                session->handed_over(picture);
            }
        });
    }
}

} // namespace xrfg::edge_lead::layer
