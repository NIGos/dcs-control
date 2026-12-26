// Part of d3d12_history_tests.cpp (XRFG_TEST_EDGE_LEAD_FRAMES=1): what the larger steps between two frames cost a generated
// picture when "Fast head-turn compensation" (docs/EDGE_LEAD.md) leads their views. A head turns over the moving world of foveated_quality.inc,
// once with today's views and once with the forecast; the motion of every pixel is known, so NVIDIA's optical flow is not in here.
// XRFG_TEST_EDGE_LEAD_HEAD: a text file "ms degrees" of a recorded turn instead of the made-up one.

namespace edge_lead_frames {
using namespace fovq;
namespace lead = xrfg::edge_lead;

struct Turning { // yaw in degrees over milliseconds
    std::vector<std::pair<double, double>> path;
    [[nodiscard]] double at(double ms) const {
        const auto next = std::upper_bound(path.begin(), path.end(), ms, [](double t, const auto& p) { return t < p.first; });
        if (next == path.begin()) return path.front().second;
        if (next == path.end()) return path.back().second;
        const auto was = std::prev(next);
        return was->second + (next->second - was->second) * (ms - was->first) / (next->first - was->first);
    }
};
Turning turning() {
    char file[512]{};
    Turning turn;
    if (GetEnvironmentVariableA("XRFG_TEST_EDGE_LEAD_HEAD", file, sizeof(file)) > 0) {
        std::ifstream in(file);
        for (double ms = 0, degrees = 0; in >> ms >> degrees;) turn.path.emplace_back(ms, degrees);
        require(turn.path.size() > 100, "the recorded turn");
        return turn;
    }
    // A look to the side of 70 degrees, back at once, and a slower one.
    constexpr double kMoves[3][3]{{300, 850, 70}, {1250, 700, -80}, {2100, 900, 45}};
    for (double ms = 0; ms < 3300; ms += 5) {
        double degrees = 0;
        for (const auto& [start, length, by] : kMoves) {
            const double s = std::clamp((ms - start) / length, 0.0, 1.0);
            degrees += by * s * s * s * (10.0 + s * (-15.0 + 6.0 * s));
        }
        turn.path.emplace_back(ms, degrees);
    }
    return turn;
}

struct View {
    double today{}, led{}; // yaw, radians
};
// The views of DCS's frames, `apart` ms each, drawn `ahead` ms before their hand-over; the runtime gives the head of now.
std::vector<View> views_of(const Turning& turn, double apart, double ahead) {
    constexpr double kMs = 1e6, kRefresh = 1000.0 / 90.0;
    const auto head = [&](double ms) { return lead::to_quat({0.0, turn.at(ms) / lead::kDegreesPerRadian, 0.0}); };
    const auto told = [&](double ms) { return static_cast<std::int64_t>((ms + ahead + kRefresh) * kMs); };
    lead::EdgeLead forecast(lead::Settings::designed());
    std::vector<View> views;
    double sampled = turn.path.front().first, asked = sampled;
    for (double ms = turn.path.front().first; ms < turn.path.back().first; ms += apart) {
        for (; sampled < ms; sampled += kRefresh) forecast.sample(static_cast<std::int64_t>(sampled * kMs), head(sampled));
        for (; asked + ahead < ms; asked += apart) forecast.shown(told(asked), static_cast<std::int64_t>((asked + ahead) * kMs));
        const auto by = forecast.turn(told(ms), static_cast<std::int64_t>(ms * kMs), head(ms), head(ms));
        const double yaw = turn.at(ms) / lead::kDegreesPerRadian;
        views.push_back({yaw, yaw + (by.on ? lead::to_vector(by.by).y : 0.0)});
    }
    return views;
}

// The picture the layer generates between two frames, in the second one's view.
StereoPattern generated(D3D12WarpFixture& fixture, UINT width, UINT height, const std::array<ReprojectionViews, 2>& views,
                        const std::array<StereoPattern, 2>& frames, const ComPtr<ID3D12Resource>& motion, float fraction) {
    std::array<ComPtr<ID3D12Resource>, 5> images; // two sources, two copies, the generated one
    for (auto& image : images) image = create_source_texture(fixture, width, height);
    std::array<ID3D12Resource*, 5> raw{};
    std::ranges::transform(images, raw.begin(), [](const auto& image) { return image.Get(); });
    const std::span<ID3D12Resource* const> all(raw);
    upload_pattern(fixture, raw[0], frames[0]);
    upload_pattern(fixture, raw[1], frames[1]);
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require(operation_succeeded(history->initialize(fixture.device(), fixture.queue(), all.first(2), D3D12_RESOURCE_STATE_RENDER_TARGET)), "history");
    xrfg::D3D12FrameSynthesizer synthesizer;
    require(operation_succeeded(synthesizer.initialize(fixture.device(), fixture.queue(), history, all.subspan(2, 2), all.subspan(4, 1), kFormat,
                                                       D3D12_RESOURCE_STATE_RENDER_TARGET)), "synthesizer");
    const auto game = [&](std::uint64_t serial) {
        auto set = std::make_shared<xrfg::DlssMotionVectorSet>();
        set->eye_count = kEyeCount;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto of_eye = std::make_shared<xrfg::DlssMotionVectorFrame>();
            of_eye->stream = 41 + eye;
            of_eye->epoch = 1;
            of_eye->previous_serial = serial - 1;
            of_eye->serial = serial;
            of_eye->motion_vectors = motion;
            of_eye->motion_slice = eye;
            of_eye->producer_queue = fixture.queue();
            of_eye->output_width = of_eye->motion_width = width;
            of_eye->output_height = of_eye->motion_height = height;
            of_eye->resource_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            set->eyes[eye] = of_eye;
        }
        return set;
    };
    std::array<xrfg::D3D12HistoryCaptureTicket, 2> captures{};
    xrfg::D3D12FrameSynthesisTicket ticket{};
    require(operation_succeeded(history->capture(0, &captures[0])) && operation_succeeded(history->commit(captures[0])) &&
                operation_succeeded(synthesizer.submit_prime(captures[0], views[0], 0, &ticket, game(1))), "the first frame");
    require_frame_start_gate(synthesizer, "the first frame's gate");
    require(operation_succeeded(history->capture(1, &captures[1])) && operation_succeeded(history->commit(captures[1])) &&
                operation_succeeded(synthesizer.submit_pair(captures[1], views[1], views[1], 0, 1, &ticket, std::nullopt, game(2), false, fraction)) &&
                operation_succeeded(synthesizer.wait_for_idle()), "the generated picture");
    StereoPattern out = readback_pattern(fixture, raw[4], D3D12_RESOURCE_STATE_RENDER_TARGET);
    require(operation_succeeded(history->invalidate()), "history end");
    return out;
}

struct Errors {
    std::array<std::uint64_t, 256> count{}; // of the largest channel's error, 8-bit codes
    std::uint64_t pixels{};
    void add(int error) { ++count[static_cast<std::size_t>(error)], ++pixels; }
    [[nodiscard]] double mean() const {
        double sum = 0;
        for (std::size_t i = 0; i < count.size(); ++i) sum += static_cast<double>(i) * static_cast<double>(count[i]);
        return sum / static_cast<double>(pixels);
    }
    [[nodiscard]] double worst_hundredth() const { // its mean
        double left = static_cast<double>(pixels) / 100, all = left, sum = 0;
        for (std::size_t i = count.size(); i-- > 0 && left > 0;) {
            const double here = std::min(left, static_cast<double>(count[i]));
            sum += here * static_cast<double>(i);
            left -= here;
        }
        return sum / all;
    }
};

// One pair of frames, the view turning by `to` (radians) between them; adds the pixels both frames show. The first view looks
// straight at the world, which is a plane. `repeated`: the second frame shown instead of a generated one.
void judge(D3D12WarpFixture& fixture, const World& world, const Scene& scene, double to, float fraction, Errors& errors, Errors& repeated) {
    constexpr UINT kWide = 520, kHigh = 516;
    const std::array<double, 2> yaw{0.0, to};
    const std::array<ReprojectionViews, 2> views{views_for(kEyeFov, 0.0), views_for(kEyeFov, to)};
    std::array<StereoPattern, 2> frames;
    StereoPattern truth;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (std::size_t f = 0; f < 2; ++f) render(world, scene, static_cast<double>(f), kEyeFov[eye], yaw[f], kWide, kHigh, false, &frames[f][eye]);
        render(world, scene, fraction, kEyeFov[eye], to, kWide, kHigh, false, &truth[eye]);
    }
    // Where a pixel of the second frame was in the first, by render()'s own geometry.
    const auto was = [&](UINT eye, double x, double y) {
        const Fov& fov = kEyeFov[eye];
        const double tx = fov.l + (x + 0.5) / kWide * (fov.r - fov.l), ty = fov.u - (y + 0.5) / kHigh * (fov.u - fov.d);
        const double depth = tx * std::sin(to) + std::cos(to), ax = (tx * std::cos(to) - std::sin(to)) / depth - scene.world_x, ay = ty / depth - scene.world_y;
        return std::array<double, 2>{(ax - fov.l) / (fov.r - fov.l) * kWide - 0.5, (fov.u - ay) / (fov.u - fov.d) * kHigh - 0.5};
    };
    const auto motion = create_and_upload_game_motion_field(fixture, kWide, kHigh, [&](UINT eye, UINT x, UINT y) {
        const auto [ax, ay] = was(eye, x, y);
        return std::array<float, 2>{static_cast<float>(ax - x), static_cast<float>(ay - y)};
    });
    const StereoPattern out = generated(fixture, kWide, kHigh, views, frames, motion, fraction);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (UINT y = 4; y < kHigh - 4; ++y) {
            for (UINT x = 4; x < kWide - 4; ++x) {
                const auto [ax, ay] = was(eye, x, y);
                if (ax < 4 || ay < 4 || ax > kWide - 5 || ay > kHigh - 5) continue;
                const std::size_t at = (static_cast<std::size_t>(y) * kWide + x) * kBytesPerPixel;
                const auto off = [&](const StereoPattern& picture) {
                    int worst = 0;
                    for (std::size_t ch = 0; ch < 3; ++ch) worst = std::max(worst, std::abs(int{picture[eye][at + ch]} - int{truth[eye][at + ch]}));
                    return worst;
                };
                errors.add(off(out));
                repeated.add(off(frames[1]));
            }
        }
    }
}

void run() {
    const Turning turn = turning();
    D3D12WarpFixture fixture;
    const Scene scene{.world_x = 0.012, .world_y = 0.005};
    struct Rate {
        const char* name;
        double apart, ahead;
        float fraction;
    };
    for (const Rate& rate : {Rate{"2X", 2000.0 / 90.0, 74, 1.0F / 2}, Rate{"3X", 3000.0 / 90.0, 95, 1.0F / 3}}) {
        const auto views = views_of(turn, rate.apart, rate.ahead);
        // The pairs whose view turns the farthest with the forecast, and every eighth of the others that turn at all.
        const auto step = [&](std::size_t i, double View::*yaw) { return std::abs(views[i].*yaw - views[i - 1].*yaw) * lead::kDegreesPerRadian; };
        std::vector<std::size_t> pairs;
        for (std::size_t i = 1; i < views.size(); ++i) {
            if (step(i, &View::led) > 0.2) pairs.push_back(i);
        }
        std::ranges::sort(pairs, std::greater{}, [&](std::size_t i) { return step(i, &View::led); });
        std::vector<std::size_t> judged;
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            if (i < 6 || i % 8 == 0) judged.push_back(pairs[i]);
        }
        Errors today, led, today_repeated, led_repeated;
        double today_step = 0, led_step = 0;
        for (const std::size_t i : judged) {
            const World world(static_cast<std::uint32_t>(i));
            judge(fixture, world, scene, views[i].today - views[i - 1].today, rate.fraction, today, today_repeated);
            judge(fixture, world, scene, views[i].led - views[i - 1].led, rate.fraction, led, led_repeated);
            today_step = std::max(today_step, step(i, &View::today));
            led_step = std::max(led_step, step(i, &View::led));
        }
        std::cout << "edge lead, generated pictures at " << rate.name << ": " << judged.size() << " of " << pairs.size() << " pairs; the view turns up to "
                  << today_step << " degrees between them, led " << led_step << "; error in codes: mean " << today.mean() << ", led " << led.mean()
                  << "; worst hundredth " << today.worst_hundredth() << ", led " << led.worst_hundredth() << "; the frame repeated instead: mean " << today_repeated.mean() << " and " << led_repeated.mean() << "; " << today.pixels << " and " << led.pixels
                  << " pixels both frames show\n";
        require(judged.size() >= 8 && led_step > 1.2 * today_step, "the forecast makes larger steps than today");
        require(today.mean() < 0.6 * today_repeated.mean() && led.mean() < 0.6 * led_repeated.mean(), "the pictures are generated, not repeated");
        require(led.mean() <= 1.10 * today.mean() && led.worst_hundredth() <= 1.25 * today.worst_hundredth(),
                "generated pictures are worse with the forecast's larger steps");
    }
}
} // namespace edge_lead_frames
