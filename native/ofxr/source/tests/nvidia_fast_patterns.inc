// Deterministic high-contrast controls for the Fast/Medium headset comparison.
// Included inside the history test namespace to reuse its GPU ownership helpers.
StereoPattern fast_control_pattern(UINT width, UINT height, int shift, int kind) {
    StereoPattern pattern;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = pattern[eye];
        bytes.resize(static_cast<std::size_t>(width) * height * 4);
        for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < width; ++x) {
            const int shifted = static_cast<int>(x) - (eye ? -shift : shift);
            const auto sx = static_cast<UINT>(std::max(0, shifted));
            unsigned value = 8;
            if (kind == 0) {
                // Identical high-contrast structure on each advancing capture.
                value = ((x / 13 + y / 17) % 2) ? 210 : 12;
                if (x > width / 3 && x < width / 3 + 50) value = 60 + eye * 100;
            } else if (kind == 1) {
                value = 20 + ((sx / 7 + y / 9) % 2) * 45;
                // Static HUD over moving background, with repeated white strokes.
                if (x > width / 6 && x < width * 5 / 6 && y > height / 3 && y < height * 2 / 3)
                    value = (x % 25 < 3 || y % 31 < 3) ? 245 : 4;
            } else if (kind == 2) {
                // Sparse moving objects surrounded by a large unchanged dark area.
                if ((sx > width / 3 && sx < width / 3 + 56 && y > height / 3 && y < height / 3 + 160) ||
                    (sx > width * 2 / 3 && sx < width * 2 / 3 + 100 && y > height / 2 && y < height / 2 + 64)) value = 235;
            } else {
                // Repeated narrow high-contrast structures, translated as a group.
                value = (sx % 97 < 5 || (sx % 191 < 8 && y % 103 < 64)) ? 230 : 5;
            }
            const auto i = (static_cast<std::size_t>(y) * width + x) * 4;
            bytes[i] = bytes[i + 1] = bytes[i + 2] = static_cast<std::uint8_t>(value);
            bytes[i + 3] = 255;
        }
    }
    return pattern;
}

void run_nvidia_fast_controls() {
    D3D12WarpFixture fixture(true);
    constexpr UINT width = 1342, height = 1464;
    for (int kind = 0; kind < 4; ++kind) {
        const auto a = fast_control_pattern(width, height, 0, kind);
        const auto b = fast_control_pattern(width, height, 24, kind);
        const auto expected = fast_control_pattern(width, height, 12, kind);
        for (auto preset : {xrfg::D3D12NvidiaPerformancePreset::fast,
                            xrfg::D3D12NvidiaPerformancePreset::medium}) {
            std::array<ComPtr<ID3D12Resource>, 2> sources{
                create_source_texture(fixture, width, height), create_source_texture(fixture, width, height)};
            auto current = create_source_texture(fixture, width, height);
            auto synthetic = create_source_texture(fixture, width, height);
            std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
            std::array<ID3D12Resource*, 1> current_out{current.Get()}, synthetic_out{synthetic.Get()};
            upload_pattern(fixture, sources[0].Get(), a);
            upload_pattern(fixture, sources[1].Get(), b);
            auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
            require_hresult(history->initialize(fixture.device(), fixture.queue(), input,
                D3D12_RESOURCE_STATE_RENDER_TARGET), "fast control history");
            xrfg::D3D12FrameSynthesizer synth;
            xrfg::D3D12NvidiaOpticalFlowOptions options;
            options.preset = preset;
            options.input_scale = xrfg::D3D12NvidiaInputScale::half;
            require_hresult(synth.initialize(fixture.device(), fixture.queue(), history,
                current_out, synthetic_out, kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                xrfg::D3D12OpticalFlowBackend::nvidia, options), "fast control initialize");
            const auto views = make_reprojection_views();
            xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
            xrfg::D3D12FrameSynthesisTicket output{};
            require_hresult(history->capture(0, &ca), "fast control A");
            require_hresult(history->commit(ca), "fast control commit A");
            require_hresult(synth.submit_prime(ca, views, 0, &output), "fast control prime");
            fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
            require_hresult(history->capture(1, &cb), "fast control B");
            require_hresult(history->commit(cb), "fast control commit B");
            require_hresult(synth.submit_pair(cb, views, views, 0, 0, &output), "fast control pair");
            const auto image = readback_pattern(fixture, synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            std::size_t stationary{}, changed{}, strong{}, impossible{};
            for (UINT eye = 0; eye < 2; ++eye) for (UINT y = 32; y + 32 < height; ++y)
                for (UINT x = 32; x + 32 < width; ++x) {
                    const auto i = (static_cast<std::size_t>(y) * width + x) * 4;
                    if (a[eye][i] != b[eye][i] || b[eye][i] != expected[eye][i]) continue;
                    ++stationary;
                    const int error = std::abs(int(image[eye][i]) - int(expected[eye][i]));
                    changed += error > 2;
                    strong += error > 32;
                    if (kind == 2 && expected[eye][i] == 8 && error > 32 &&
                        (x < width / 3 - 64 || x > width * 2 / 3 + 164)) ++impossible;
                }
            std::cout << "quality kind=" << kind << " preset=" << (preset == xrfg::D3D12NvidiaPerformancePreset::fast ? "fast" : "medium")
                << " mae=" << mean_absolute_rgb_error(image, expected, width, height, 0, 32)
                << " stationary=" << stationary << " changed=" << changed << " strong=" << strong
                << " distant_ghost=" << impossible << std::endl;
            if (preset == xrfg::D3D12NvidiaPerformancePreset::fast && kind == 0) {
                require(stationary > 3000000 && changed == 0,
                    "Fast must not invent motion in identical high-contrast captures");
            }
            require_hresult(synth.wait_for_idle(), "fast control drain");
            fixture.require_no_debug_errors();
        }
    }
}

// DCS Control (0030): the moving-edge and occlusion handling against the true
// in-between frame. Each scene is drawn at the previous capture, the current
// capture and exactly halfway, from smooth non-repeating textures (sums of
// sines at unrelated frequencies) that move rigidly with their layer, so a
// sample taken from the wrong place or the wrong frame is an error, and the
// flow has structure to match without repeated patterns to alias on.
struct OcclusionScene {
    StereoPattern image;
    std::vector<std::uint8_t> foreground;
};

struct OcclusionMotion {
    const char* name;
    int foreground_dx, foreground_dy, background_dx, background_dy;
};

constexpr std::array<OcclusionMotion, 5> kOcclusionMotions{{
    // A textured object passing over a textured, still background.
    {"object", 24, 0, 0, 0},
    // A thin bar (a canopy frame) sweeping across a still background.
    {"thin_bar", 12, 0, 0, 0},
    // A still canopy frame and HUD box while the world moves behind (a roll).
    {"still_frame_moving_world", 0, 0, 20, -8},
    // Both layers moving, in different directions (an aircraft passing by
    // while the view turns).
    {"both_moving", 20, 0, 0, -12},
    // A bar moving further than its own width: no flow vector at the
    // in-between position belongs to it (the limit of a one-pair method).
    {"fast_thin_bar", 24, 0, 0, 0},
}};

// Hashed value noise, smoothly interpolated: structure at every position
// with no period for the flow to alias on.
double occlusion_noise(double x, double y, double cell, std::uint32_t seed) noexcept {
    const double fx = x / cell, fy = y / cell;
    const double ix = std::floor(fx), iy = std::floor(fy);
    const auto hash = [seed](std::int64_t a, std::int64_t b) {
        std::uint32_t h = static_cast<std::uint32_t>(a) * 0x8da6b343U ^
            static_cast<std::uint32_t>(b) * 0xd8163841U ^ seed * 0xcb1ab31fU;
        h ^= h >> 13; h *= 0x5bd1e995U; h ^= h >> 15;
        return static_cast<double>(h & 0xffffU) / 65535.0;
    };
    const auto smooth = [](double t) { return t * t * (3.0 - 2.0 * t); };
    const double tx = smooth(fx - ix), ty = smooth(fy - iy);
    const auto a = static_cast<std::int64_t>(ix), b = static_cast<std::int64_t>(iy);
    const double top = hash(a, b) + (hash(a + 1, b) - hash(a, b)) * tx;
    const double bottom = hash(a, b + 1) + (hash(a + 1, b + 1) - hash(a, b + 1)) * tx;
    return top + (bottom - top) * ty;
}

std::array<std::uint8_t, 3> occlusion_texture(double x, double y, int layer) noexcept {
    std::array<std::uint8_t, 3> texel{};
    for (std::uint32_t c = 0; c < 3; ++c) {
        const std::uint32_t seed = static_cast<std::uint32_t>(layer) * 7U + c + 1U;
        double value = 0.55 * occlusion_noise(x, y, 41.0, seed) +
            0.30 * occlusion_noise(x, y, 13.0, seed + 17U) +
            0.15 * occlusion_noise(x, y, 5.0, seed + 31U);
        // The foreground darker on red, brighter on blue: an object over a scene.
        value = layer == 0 ? 30.0 + 200.0 * value
                           : (c == 0 ? 10.0 + 120.0 * value : c == 1 ? 40.0 + 150.0 * value : 90.0 + 160.0 * value);
        texel[c] = static_cast<std::uint8_t>(std::clamp(value, 0.0, 255.0) + 0.5);
    }
    return texel;
}

bool occlusion_foreground(int kind, int x, int y, int width, int height) noexcept {
    switch (kind) {
    case 0:
    case 3:
        return x >= width * 3 / 10 && x < width * 3 / 10 + 240 && y >= height / 3 &&
            y < height / 3 + 200;
    case 1:
        return x >= width * 2 / 5 && x < width * 2 / 5 + 16;
    case 2:
        // A canopy bow and a sill, and a HUD combiner's frame.
        return (x >= width / 3 && x < width / 3 + 16) ||
            (y >= height * 3 / 4 && y < height * 3 / 4 + 14) ||
            (x >= width * 3 / 5 && x < width * 3 / 5 + 180 && y >= height / 4 &&
                y < height / 4 + 140 &&
                (x < width * 3 / 5 + 6 || x >= width * 3 / 5 + 174 || y < height / 4 + 6 ||
                    y >= height / 4 + 134));
    default:
        return x >= width * 2 / 5 && x < width * 2 / 5 + 10;
    }
}

// half_steps: 0 at the previous capture, 1 halfway, 2 at the current one.
OcclusionScene occlusion_scene(UINT width, UINT height, int kind, int half_steps) {
    const OcclusionMotion& motion = kOcclusionMotions[static_cast<std::size_t>(kind)];
    const int fx = motion.foreground_dx * half_steps / 2;
    const int fy = motion.foreground_dy * half_steps / 2;
    const int bx = motion.background_dx * half_steps / 2;
    const int by = motion.background_dy * half_steps / 2;
    OcclusionScene scene;
    scene.foreground.assign(static_cast<std::size_t>(width) * height, 0);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& bytes = scene.image[eye];
        bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const int ix = static_cast<int>(x);
                const int iy = static_cast<int>(y);
                const bool front = occlusion_foreground(kind, ix - fx, iy - fy,
                    static_cast<int>(width), static_cast<int>(height));
                const auto texel = front
                    ? occlusion_texture(ix - fx, iy - fy, 1)
                    : occlusion_texture(ix - bx, iy - by, 0);
                const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                bytes[i] = texel[0];
                bytes[i + 1] = texel[1];
                bytes[i + 2] = texel[2];
                bytes[i + 3] = 255;
                if (eye == 0) {
                    scene.foreground[static_cast<std::size_t>(y) * width + x] = front ? 1 : 0;
                }
            }
        }
    }
    return scene;
}

StereoPattern synthesize_nvidia_pair(D3D12WarpFixture& fixture, const StereoPattern& a,
    const StereoPattern& b, UINT width, UINT height,
    const xrfg::D3D12NvidiaOpticalFlowOptions& options) {
    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, width, height), create_source_texture(fixture, width, height)};
    auto current = create_source_texture(fixture, width, height);
    auto synthetic = create_source_texture(fixture, width, height);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()}, synthetic_out{synthetic.Get()};
    upload_pattern(fixture, sources[0].Get(), a);
    upload_pattern(fixture, sources[1].Get(), b);
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(fixture.device(), fixture.queue(), input,
        D3D12_RESOURCE_STATE_RENDER_TARGET), "occlusion history");
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(fixture.device(), fixture.queue(), history,
        current_out, synthetic_out, kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
        xrfg::D3D12OpticalFlowBackend::nvidia, options), "occlusion initialize");
    const auto views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "occlusion A");
    require_hresult(history->commit(ca), "occlusion commit A");
    require_hresult(synth.submit_prime(ca, views, 0, &output), "occlusion prime");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    require_hresult(history->capture(1, &cb), "occlusion B");
    require_hresult(history->commit(cb), "occlusion commit B");
    require_hresult(synth.submit_pair(cb, views, views, 0, 0, &output), "occlusion pair");
    auto image = readback_pattern(fixture, synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    require_hresult(synth.wait_for_idle(), "occlusion drain");
    fixture.require_no_debug_errors();
    return image;
}

// Mean absolute RGB error over both eyes, inside the margin, where `mask` is
// set (or everywhere for an empty mask).
double masked_mae(const StereoPattern& actual, const StereoPattern& expected, UINT width,
    UINT height, const std::vector<std::uint8_t>& mask, UINT margin = 32) {
    double total = 0.0;
    std::size_t count = 0;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (UINT y = margin; y + margin < height; ++y) {
            for (UINT x = margin; x + margin < width; ++x) {
                if (!mask.empty() && mask[static_cast<std::size_t>(y) * width + x] == 0) continue;
                const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                for (UINT c = 0; c < 3; ++c) {
                    total += std::abs(int(actual[eye][i + c]) - int(expected[eye][i + c]));
                }
                count += 3;
            }
        }
    }
    return count == 0 ? 0.0 : total / static_cast<double>(count);
}

// The moving-edge region: where the foreground covers a pixel at some of the
// three instants but not all, and where the background seen halfway is hidden
// behind the foreground in either capture; grown by 4 px for the filtering
// around it.
std::vector<std::uint8_t> occlusion_edge_mask(int kind, UINT width, UINT height) {
    const OcclusionMotion& motion = kOcclusionMotions[static_cast<std::size_t>(kind)];
    const int w = static_cast<int>(width), h = static_cast<int>(height);
    const auto front = [&](int x, int y, int fx, int fy) {
        return occlusion_foreground(kind, x - fx, y - fy, w, h);
    };
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(width) * height, 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const bool previous = front(x, y, 0, 0);
            const bool middle = front(x, y, motion.foreground_dx / 2, motion.foreground_dy / 2);
            const bool current = front(x, y, motion.foreground_dx, motion.foreground_dy);
            bool edge = previous != middle || current != middle;
            if (!middle) {
                // The background point seen here halfway, in each capture.
                const int ux = x - motion.background_dx / 2, uy = y - motion.background_dy / 2;
                edge = edge || front(ux, uy, 0, 0) ||
                    front(ux + motion.background_dx, uy + motion.background_dy,
                        motion.foreground_dx, motion.foreground_dy);
            }
            raw[static_cast<std::size_t>(y) * width + x] = edge ? 1 : 0;
        }
    }
    std::vector<std::uint8_t> grown(raw.size(), 0);
    constexpr int kGrow = 4;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            bool any = false;
            for (int dy = -kGrow; dy <= kGrow && !any; ++dy) {
                for (int dx = -kGrow; dx <= kGrow && !any; ++dx) {
                    const int sx = x + dx, sy = y + dy;
                    any = sx >= 0 && sy >= 0 && sx < w && sy < h &&
                        raw[static_cast<std::size_t>(sy) * width + sx] != 0;
                }
            }
            grown[static_cast<std::size_t>(y) * width + x] = any ? 1 : 0;
        }
    }
    return grown;
}

// XRFG_TEST_NVIDIA_OCCLUSION_QUALITY=1 on NVIDIA hardware: every scene at
// each nvidia_occlusion_aware level (0 the composition as before, 1 moving
// edges followed, 2 with the occlusion choice), for each preset and with and
// without the bidirectional flow; then the Fast/Medium controls above. Level
// 1 must stay within 2 % of level 0 everywhere (the engine is deterministic
// here; the allowance is for the few scenes where the followed vector is a
// hair worse); level 2 must be better at the edges of the moving objects it
// is for. Its cost on the still canopy frame over a moving world is printed,
// not required: it is why level 2 is not the default.
void run_nvidia_occlusion_controls() {
    D3D12WarpFixture fixture(true);
    constexpr UINT width = 1024, height = 768;
    const auto preset_name = [](xrfg::D3D12NvidiaPerformancePreset preset) {
        return preset == xrfg::D3D12NvidiaPerformancePreset::fast ? "fast" : "medium";
    };
    for (int kind = 0; kind < static_cast<int>(kOcclusionMotions.size()); ++kind) {
        const auto previous = occlusion_scene(width, height, kind, 0);
        const auto middle = occlusion_scene(width, height, kind, 1);
        const auto current = occlusion_scene(width, height, kind, 2);
        const auto edges = occlusion_edge_mask(kind, width, height);
        const std::string name = kOcclusionMotions[static_cast<std::size_t>(kind)].name;
        for (auto preset : {xrfg::D3D12NvidiaPerformancePreset::medium,
                            xrfg::D3D12NvidiaPerformancePreset::fast}) {
            for (bool bidirectional : {false, true}) {
                std::array<double, 3> mae{}, edge{};
                for (std::uint32_t level = 0; level < 3; ++level) {
                    xrfg::D3D12NvidiaOpticalFlowOptions options;
                    options.preset = preset;
                    options.bidirectional = bidirectional;
                    options.occlusion_aware = level;
                    const auto image = synthesize_nvidia_pair(
                        fixture, previous.image, current.image, width, height, options);
                    mae[level] = masked_mae(image, middle.image, width, height, {});
                    edge[level] = masked_mae(image, middle.image, width, height, edges);
                }
                std::cout << "occlusion scene=" << name << " preset=" << preset_name(preset)
                          << " bidirectional=" << bidirectional << " mae " << mae[0] << " / "
                          << mae[1] << " / " << mae[2] << " edge_mae " << edge[0] << " / "
                          << edge[1] << " / " << edge[2] << std::endl;
                require(mae[1] <= mae[0] * 1.02 + 0.01 && edge[1] <= edge[0] * 1.02 + 0.05,
                    "moving-edge following is worse on " + name);
                if (name == "object" || name == "thin_bar" || name == "both_moving") {
                    require(edge[2] < edge[0] && mae[2] < mae[0],
                        "the occlusion choice does not help on " + name);
                }
            }
        }
    }
    constexpr UINT control_width = 1342, control_height = 1464;
    for (int kind = 0; kind < 4; ++kind) {
        const auto a = fast_control_pattern(control_width, control_height, 0, kind);
        const auto b = fast_control_pattern(control_width, control_height, 24, kind);
        const auto expected = fast_control_pattern(control_width, control_height, 12, kind);
        for (auto preset : {xrfg::D3D12NvidiaPerformancePreset::fast,
                            xrfg::D3D12NvidiaPerformancePreset::medium}) {
            std::array<double, 3> mae{};
            std::array<std::size_t, 3> changed{};
            for (std::uint32_t level = 0; level < 3; ++level) {
                xrfg::D3D12NvidiaOpticalFlowOptions options;
                options.preset = preset;
                options.occlusion_aware = level;
                const auto image = synthesize_nvidia_pair(
                    fixture, a, b, control_width, control_height, options);
                mae[level] = masked_mae(image, expected, control_width, control_height, {});
                for (UINT eye = 0; eye < 2; ++eye) for (UINT y = 32; y + 32 < control_height; ++y)
                    for (UINT x = 32; x + 32 < control_width; ++x) {
                        const auto i = (static_cast<std::size_t>(y) * control_width + x) * 4;
                        if (a[eye][i] != b[eye][i] || b[eye][i] != expected[eye][i]) continue;
                        changed[level] += std::abs(int(image[eye][i]) - int(expected[eye][i])) > 2;
                    }
            }
            std::cout << "control kind=" << kind << " preset=" << preset_name(preset) << " mae "
                      << mae[0] << " / " << mae[1] << " / " << mae[2] << " stationary_changed "
                      << changed[0] << " / " << changed[1] << " / " << changed[2] << std::endl;
            require(mae[1] <= mae[0] * 1.02 + 0.01,
                "moving-edge following is worse on control kind " + std::to_string(kind));
            if (preset == xrfg::D3D12NvidiaPerformancePreset::fast && kind == 0) {
                require(changed[1] == 0 && changed[2] == 0,
                    "Fast must not invent motion in identical high-contrast captures");
            }
        }
    }
}

// XRFG_TEST_OCCLUSION_BENCH=1 on NVIDIA hardware: the 2X composition's GPU
// time per pair at level 0 and at `level`, at a headset's resolution,
// driven alternately so both see the same clocks. Two scenes: the world
// rolling behind a still canopy frame and HUD box (a spatially varying
// field: the fixed point runs over most of the image), and many textured
// objects crossing a moving background (many occlusion edges).
void bench_occlusion_composition(
    D3D12WarpFixture& fixture, UINT width, UINT height, int scene, std::uint32_t level) {
    constexpr UINT kFrames = 3;
    constexpr int kPairs = 240;
    struct Pipeline {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 1> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint64_t> composition;
        std::vector<std::uint64_t> total;
    };
    std::array<StereoPattern, kFrames> frames{};
    const double cx = width * 0.5, cy = height * 0.5;
    for (UINT frame = 0; frame < kFrames; ++frame) {
        // Roll: 0.4 degrees a frame (about 19 px at the image's edge).
        const double angle = 0.4 * 3.14159265358979 / 180.0 * frame;
        const double ca = std::cos(angle), sa = std::sin(angle);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& bytes = frames[frame][eye];
            bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    std::array<std::uint8_t, 3> texel;
                    if (scene == 0) {
                        const bool frame_bar = (x >= width / 3 && x < width / 3 + 40) ||
                            (y >= height * 3 / 4 && y < height * 3 / 4 + 36);
                        if (frame_bar) {
                            texel = occlusion_texture(x, y, 1);
                        } else {
                            const double dx = x - cx, dy = y - cy;
                            texel = occlusion_texture(cx + ca * dx - sa * dy, cy + sa * dx + ca * dy, 0);
                        }
                    } else {
                        // A grid of 160 px objects, every other column moving
                        // the other way, over a background drifting down.
                        const int shift = static_cast<int>(frame) * 20;
                        const int column = static_cast<int>(x) / 320;
                        const int ox = static_cast<int>(x) - (column % 2 ? -shift : shift);
                        const bool front = (ox % 320 + 320) % 320 < 160 && (static_cast<int>(y) % 400) < 160;
                        texel = front ? occlusion_texture(ox, y, 1)
                                      : occlusion_texture(x, static_cast<double>(y) - frame * 10.0, 0);
                    }
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    bytes[i] = texel[0];
                    bytes[i + 1] = texel[1];
                    bytes[i + 2] = texel[2];
                    bytes[i + 3] = 255;
                }
            }
        }
    }
    std::array<Pipeline, 2> pipelines{};
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            upload_pattern(fixture, pipeline.sources[frame].Get(), frames[frame]);
        }
        for (auto& c : pipeline.currents) c = create_source_texture(fixture, width, height);
        for (auto& s : pipeline.synthetics) s = create_source_texture(fixture, width, height);
        std::array<ID3D12Resource*, kFrames> source_pointers{};
        for (UINT i = 0; i < kFrames; ++i) source_pointers[i] = pipeline.sources[i].Get();
        std::array<ID3D12Resource*, 2> current_pointers{pipeline.currents[0].Get(), pipeline.currents[1].Get()};
        std::array<ID3D12Resource*, 1> synthetic_pointers{pipeline.synthetics[0].Get()};
        pipeline.history = std::make_shared<xrfg::D3D12SwapchainHistory>();
        require(operation_succeeded(pipeline.history->initialize(fixture.device(), fixture.queue(),
                    std::span<ID3D12Resource* const>(source_pointers.data(), source_pointers.size()),
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "occlusion bench: history");
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.occlusion_aware = index == 1 ? level : 0U;
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "occlusion bench: synthesizer");
    }
    const ReprojectionViews views = make_reprojection_views();
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (Pipeline& pipeline : pipelines) {
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "occlusion bench: capture");
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                : pipeline.synthesizer->submit_pair(capture, views, views, 0,
                      static_cast<std::uint32_t>(frame % 2), &ticket, std::nullopt, {}, false, 0.5F);
            require(operation_succeeded(submitted), "occlusion bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "occlusion bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) continue;
                pipeline.composition.push_back(timing.composition_microseconds);
                pipeline.total.push_back(timing.total_microseconds);
            }
        }
    }
    require(operation_succeeded(pipelines[0].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[1].synthesizer->wait_for_idle()), "occlusion bench: idle");
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    std::cout << "occlusion bench " << (scene == 0 ? "roll" : "objects") << " level " << level << ' '
              << width << "x" << height
              << " x2 eyes: composition median off " << median(pipelines[0].composition) << " us, on "
              << median(pipelines[1].composition) << " us (" << pipelines[1].composition.size()
              << " pairs); whole pair median off " << median(pipelines[0].total) << " us, on "
              << median(pipelines[1].total) << " us" << std::endl;
}
