// DCS Control (0282): [ofxr] cockpit_head_mesh. A head that turns past a still
// cockpit and world with geometry fixed to it in front of the right and left
// eye: a dark ring like the AH-64D's monocle rim, 65 mm away, drawn in the
// cockpit pass (mask and depth hold it). Several pairs of the turn are composed
// (the pass starts when the resample's count of such geometry is read back) and
// the last pair's synthetics are held against the truth: the ring once, whole
// and opaque where the helmet symbology of that image stands, the still scene
// everywhere else.

constexpr UINT kHeadWidth = 640;
constexpr UINT kHeadHeight = 480;
constexpr UINT kHeadDivisor = 8;
constexpr float kHeadTanX = 0.7F;
constexpr float kHeadTanY = 0.525F;

struct HeadMeshCase {
    float step_degrees{3.0F};  // the turn between two real frames
    float depth{0.065F};       // the ring's, metres
    std::uint32_t quality{xrfg::kFgQualityHeadMesh};
    bool triple{};
    bool poses{true};          // the synthetics' display poses
    int pairs{4};
    int off_from{-1};          // the key taken away live before this pair
    bool ring{true};
    float ahead{};             // "Fast head-turn compensation": the last frame's views turned this far ahead of the head,
    float ahead_before{};      // and the frames before it: the ring stands beside the middle of the view by it
    float glass{1.0F};         // what the glass inside the ring leaves of the light behind it
    float shade{};             // and how much more it takes right at the ring, less and less to nothing 0.12 inside it
};

struct HeadMeshRun {
    std::array<std::vector<std::uint8_t>, 2> synthetic;
    std::vector<std::uint8_t> current;
    std::array<float, 2> display_degrees{}; // of the last pair's outputs
    float current_degrees{};
    float ahead{}, glass{1.0F}, shade{};
    std::uint64_t head_pixels{}, beyond_pixels{}, views{};
};

struct HeadMeshError {
    double torn{};    // the ring's pixels that are not the ring, percent
    double ghosts{};  // pixels beside it as dark as the ring, percent of the ring's
    double beside{};  // mean absolute error away from the ring, codes
};

float head_rad(float degrees) {
    return degrees * 3.14159265358979F / 180.0F;
}

xrfg::Quaternion head_yaw(float degrees) {
    return {0.0F, std::sin(head_rad(degrees) * 0.5F), 0.0F, std::cos(head_rad(degrees) * 0.5F)};
}

// The ring at eye tangents: 0 none, 1 whole; a pixel wide edge.
float head_ring(float tx, float ty) {
    const float pixel = 2.0F * kHeadTanX / kHeadWidth;
    const float r = std::sqrt((tx - 0.03F) * (tx - 0.03F) + ty * ty * 1.2F);
    return std::clamp(0.5F + (0.035F - std::abs(r - 0.30F)) / pixel, 0.0F, 1.0F);
}

// The still scene in a direction (x right, y up, z back), encoded 0 to 1:
// broad shapes, cockpit-like struts, fine texture; never as dark as the ring.
std::array<float, 3> head_scene(float x, float y, float z) {
    const float u = std::atan2(x, -z), v = std::atan2(y, std::sqrt(x * x + z * z));
    std::array<float, 3> c{};
    const float strut = std::abs(std::sin(u * 9.0F + v * 3.0F)) < 0.16F ? -0.16F : 0.0F;
    for (int i = 0; i < 3; ++i) {
        c[static_cast<std::size_t>(i)] = std::clamp(0.62F + 0.10F * std::sin(u * 13.0F + 1.3F * i) * std::cos(v * 11.0F + i) +
            0.05F * std::sin(u * 70.0F) * std::sin(v * 63.0F + i) + strut, 0.0F, 1.0F);
    }
    return c;
}

constexpr float kHeadRingValue = 0.09F;

// Inside the ring: behind the glass.
bool head_glass(float tx, float ty) {
    return std::sqrt((tx - 0.03F) * (tx - 0.03F) + ty * ty * 1.2F) < 0.30F;
}

// What the glass leaves there: darker towards the ring, as the AH-64D's.
float head_light(float tx, float ty, float glass, float shade) {
    if (!head_glass(tx, ty)) return 1.0F;
    const float inside = std::clamp((0.265F - std::sqrt((tx - 0.03F) * (tx - 0.03F) + ty * ty * 1.2F)) / 0.12F, 0.0F, 1.0F);
    return glass * (1.0F - shade * (1.0F - inside) * (1.0F - inside));
}

// One eye image pair (both eyes alike): the scene from a head at `degrees`,
// with the ring where a head at `ring_degrees` has it.
std::vector<std::uint8_t> head_image(float degrees, float ring_degrees, bool ring, float glass = 1.0F, float shade = 0.0F) {
    std::vector<std::uint8_t> image(static_cast<std::size_t>(kHeadWidth) * kHeadHeight * 4U, 255);
    const float c = std::cos(head_rad(degrees)), s = std::sin(head_rad(degrees));
    const float turn = head_rad(degrees - ring_degrees);
    const float rc = std::cos(turn), rs = std::sin(turn);
    for (UINT y = 0; y < kHeadHeight; ++y) {
        for (UINT x = 0; x < kHeadWidth; ++x) {
            const float tx = kHeadTanX * (2.0F * (x + 0.5F) / kHeadWidth - 1.0F);
            const float ty = kHeadTanY * (1.0F - 2.0F * (y + 0.5F) / kHeadHeight);
            // Yaw about y: (x, z) -> (c x + s z, -s x + c z).
            const auto scene = head_scene(c * tx - s, ty, -s * tx - c);
            const float hx = rc * tx - rs, hz = -rs * tx - rc;
            const float cover = ring && hz < 0.0F ? head_ring(hx / -hz, ty / -hz) : 0.0F;
            const float light = glass < 1.0F && hz < 0.0F ? head_light(hx / -hz, ty / -hz, glass, shade) : 1.0F;
            for (std::size_t i = 0; i < 3; ++i) {
                const float value = scene[i] * light * (1.0F - cover) + (kHeadRingValue + 0.01F * i) * cover;
                image[(static_cast<std::size_t>(y) * kHeadWidth + x) * 4U + i] =
                    static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
            }
        }
    }
    std::vector<std::uint8_t> both(image);
    both.insert(both.end(), image.begin(), image.end());
    return both;
}

std::array<xrfg::D3D12ReprojectionView, 2> head_views(float degrees, float ahead = 0.0F) {
    std::array<xrfg::D3D12ReprojectionView, 2> views{};
    for (UINT eye = 0; eye < 2; ++eye) {
        views[eye].pose.orientation = head_yaw(degrees);
        views[eye].pose.position.x = eye == 0 ? -0.032F : 0.032F;
        views[eye].fov = {-std::atan(kHeadTanX), std::atan(kHeadTanX), std::atan(kHeadTanY), -std::atan(kHeadTanY)};
        views[eye].array_slice = eye;
        views[eye].ahead = head_yaw(ahead);
    }
    return views;
}

// The frame's mask and depth: all cockpit (0.8 m), the ring at its own depth.
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> head_frame(Gpu& gpu, const HeadMeshCase& test, float degrees, float ahead,
    const std::shared_ptr<xrfg::CockpitMaskPairCounters>& counters) {
    constexpr UINT columns = kHeadWidth / kHeadDivisor, rows = kHeadHeight / kHeadDivisor;
    auto frame = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
    require_hresult(gpu.device->CreateFence(1, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(frame->ready_fence.GetAddressOf())),
        "head mesh: fence");
    frame->ready_value = 1;
    frame->counters = counters;
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(columns) * 2U * rows, 255);
    std::vector<std::uint8_t> depth(mask.size() * 4U, 0);
    for (UINT row = 0; row < rows; ++row) {
        for (UINT column = 0; column < columns; ++column) {
            float nearest = 0.8F;
            for (UINT y = row * kHeadDivisor; test.ring && y < (row + 1U) * kHeadDivisor; ++y) {
                for (UINT x = column * kHeadDivisor; x < (column + 1U) * kHeadDivisor; ++x) {
                    const float tx = kHeadTanX * (2.0F * (x + 0.5F) / kHeadWidth - 1.0F);
                    const float ty = kHeadTanY * (1.0F - 2.0F * (y + 0.5F) / kHeadHeight);
                    const float c = std::cos(head_rad(ahead)), s = std::sin(head_rad(ahead)), hz = -s * tx - c;
                    if (head_ring((c * tx - s) / -hz, ty / -hz) >= 0.5F) {
                        nearest = test.depth;
                    }
                }
            }
            const std::uint16_t value = hud_half(nearest), far_value = hud_half(0.8F);
            for (UINT eye = 0; eye < 2; ++eye) {
                const std::size_t at = (static_cast<std::size_t>(row) * columns * 2U + eye * columns + column) * 4U;
                std::memcpy(&depth[at], &value, 2);
                std::memcpy(&depth[at + 2U], &far_value, 2);
            }
        }
    }
    frame->texture = hud_texture(gpu, columns * 2U, rows, DXGI_FORMAT_R8_UNORM);
    frame->depth_texture = hud_texture(gpu, columns * 2U, rows, DXGI_FORMAT_R16G16_FLOAT);
    hud_upload(gpu, frame->texture.Get(), mask, columns * 2U);
    hud_upload(gpu, frame->depth_texture.Get(), depth, columns * 2U * 4U);
    frame->depth = true;
    frame->depth_space = 0x282;
    const auto views = head_views(degrees, ahead);
    for (UINT eye = 0; eye < 2; ++eye) {
        frame->views[eye].valid = true;
        frame->views[eye].x = eye * columns;
        frame->views[eye].width = columns;
        frame->views[eye].height = rows;
        frame->views[eye].fov_tan = {-kHeadTanX, kHeadTanX, kHeadTanY, -kHeadTanY};
        frame->depth_views[eye].valid = true;
        frame->depth_views[eye].orientation = views[eye].pose.orientation;
        frame->depth_views[eye].cockpit_position = views[eye].pose.position;
    }
    return frame;
}

HeadMeshRun head_run(Gpu& gpu, const HeadMeshCase& test,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHeadWidth, kHeadHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    std::array<ComPtr<ID3D12Resource>, 2> synthetic{image(), image()};
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 2> synthetic_out{synthetic[0].Get(), synthetic[1].Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "head mesh: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.cockpit_depth = true;
    options.fg_quality = test.quality;
    // As the consumer's ring in the layer: the frames live until the GPU is done
    // with them (the synthesizer lets the older one go as the pair is submitted).
    std::vector<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>> frames;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, backend, options),
        "head mesh: initialize");
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    HeadMeshRun run;
    for (int n = 0; n <= test.pairs; ++n) {
        // The view's direction; the head's own is `ahead` behind it.
        const float ahead = n == test.pairs ? test.ahead : test.ahead_before;
        const float head = test.step_degrees * (n - test.pairs);
        const float degrees = head + ahead;
        const UINT source = static_cast<UINT>(n) % 2U;
        hud_upload(gpu, sources[source].Get(), head_image(degrees, head, test.ring, test.glass, test.shade), kHeadWidth * 4U,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        xrfg::D3D12HistoryCaptureTicket ticket{};
        xrfg::D3D12FrameSynthesisTicket output{};
        require_hresult(history->capture(source, &ticket), "head mesh: capture");
        require_hresult(history->commit(ticket), "head mesh: commit");
        frames.push_back(head_frame(gpu, test, degrees, ahead, counters));
        synth.set_cockpit_mask(frames.back());
        const auto views = head_views(degrees, ahead);
        if (n == 0) {
            require_hresult(synth.submit_prime(ticket, views, 0, &output), "head mesh: prime");
            hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
            continue;
        }
        if (n == test.off_from) {
            synth.set_fg_quality(0U);
        }
        const std::array<float, 2> at = test.triple ? std::array<float, 2>{1.0F / 3.0F, 2.0F / 3.0F}
                                                    : std::array<float, 2>{0.5F, 0.5F};
        if (test.poses) {
            xrfg::D3D12HudDisplayPoses poses{};
            poses.requested = true;
            poses.valid = {true, test.triple};
            for (std::size_t which = 0; which < 2; ++which) {
                // Shown at `at` of the way, the real frame at its own head: the ring moves back by the head's turn between.
                run.display_degrees[which] = head - test.step_degrees * (1.0F - at[which]);
                poses.eyes[which] = {head_yaw(run.display_degrees[which]), head_yaw(run.display_degrees[which])};
            }
            poses.relative = true;
            poses.real = {head_yaw(head), head_yaw(head)};
            synth.set_hud_display_poses(poses);
        } else {
            run.display_degrees = {head, head};
        }
        run.current_degrees = degrees;
        run.ahead = ahead;
        run.glass = test.glass;
        run.shade = test.shade;
        require_hresult(synth.submit_pair(ticket, views, views, 0, 0, &output, std::nullopt, {}, false, at[0],
                            test.triple ? std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, at[1]})
                                        : std::nullopt),
            "head mesh: pair");
        hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // done before the next pair reads its counts
    }
    require_hresult(synth.wait_for_idle(), "head mesh: idle");
    for (std::size_t which = 0; which < (test.triple ? 2U : 1U); ++which) {
        run.synthetic[which] =
            hud_readback(gpu, synthetic[which].Get(), kHeadWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    run.current = hud_readback(gpu, current.Get(), kHeadWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    run.head_pixels = counters->head_pixels.load();
    run.beyond_pixels = counters->head_beyond_pixels.load();
    run.views = counters->head_views.load();
    return run;
}

// The synthetic against the truth, both eyes. The image is submitted with the
// current frame's pose, so its scene is that frame's; the ring stands where a
// head at the display pose has it. Not the strip the previous frame misses.
HeadMeshError head_error(const HeadMeshRun& run, std::size_t which, float step_degrees) {
    const auto truth = head_image(run.current_degrees, run.display_degrees[which], true, run.glass, run.shade);
    const auto bare = head_image(run.current_degrees, run.display_degrees[which], false, run.glass, run.shade);
    const UINT margin = 8U + static_cast<UINT>(head_rad(std::abs(step_degrees)) * kHeadWidth / (2.0F * kHeadTanX) * 1.6F);
    HeadMeshError error;
    std::size_t ring = 0, torn = 0, ghosts = 0, beside = 0;
    double total = 0.0;
    for (std::size_t at = 0; at < truth.size(); at += 4U) {
        const std::size_t pixel = at / 4U;
        const UINT x = static_cast<UINT>(pixel % kHeadWidth);
        const UINT y = static_cast<UINT>(pixel / kHeadWidth % kHeadHeight);
        if (x < margin || x + margin >= kHeadWidth || y < 8U || y + 8U >= kHeadHeight) continue;
        const auto covered = [&](int dx, int dy) {
            const std::size_t other = at + (static_cast<std::ptrdiff_t>(dy) * kHeadWidth + dx) * 4;
            return std::abs(int(truth[other]) - int(bare[other])) > 2;
        };
        const auto whole = [&](int dx, int dy) {
            return truth[at + (static_cast<std::ptrdiff_t>(dy) * kHeadWidth + dx) * 4 + 1] <= 28;
        };
        const int value = run.synthetic[which][at + 1U];
        const bool inside = whole(-2, 0) && whole(2, 0) && whole(0, -2) && whole(0, 2);
        const bool outside = !covered(0, 0) && !covered(-2, 0) && !covered(2, 0) && !covered(0, -2) && !covered(0, 2);
        if (inside) {
            ++ring;
            torn += value > 45;
        } else if (outside) {
            ++beside;
            ghosts += value < int(truth[at + 1U]) - 40;
            for (std::size_t i = 0; i < 3; ++i) {
                total += std::abs(int(run.synthetic[which][at + i]) - int(truth[at + i])) / 3.0;
            }
        }
    }
    error.torn = 100.0 * double(torn) / double(std::max<std::size_t>(ring, 1U));
    error.ghosts = 100.0 * double(ghosts) / double(std::max<std::size_t>(ring, 1U));
    error.beside = total / double(std::max<std::size_t>(beside, 1U));
    return error;
}

void head_dump(const HeadMeshRun& run, std::size_t which, const char* name) {
    char folder[512]{};
    std::size_t length = 0;
    if (getenv_s(&length, folder, "XRFG_TEST_HEAD_MESH_DUMP") != 0 || length == 0) return;
    std::ofstream file(std::filesystem::path(folder) / (std::string(name) + ".rgba"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(run.synthetic[which].data()), kHeadWidth * kHeadHeight * 4);
    const auto truth = head_image(run.current_degrees, run.display_degrees[which], true, run.glass, run.shade);
    std::ofstream expected(std::filesystem::path(folder) / (std::string(name) + " truth.rgba"), std::ios::binary);
    expected.write(reinterpret_cast<const char*>(truth.data()), kHeadWidth * kHeadHeight * 4);
}

void test_head_mesh_with(Gpu& gpu, xrfg::D3D12OpticalFlowBackend backend, const char* name) {
    const auto show = [&](const char* what, const HeadMeshError& e, const HeadMeshRun& run) {
        std::cout << "head mesh (" << name << ", " << what << "): ring torn " << e.torn << " %, ghosts " << e.ghosts
                  << " % of it, beside " << e.beside << " codes; " << run.head_pixels << " head-fixed px, " << run.views
                  << " view(s) drawn\n";
    };
    for (const float step : {6.0F, 3.0F, 0.8F, -3.0F}) {
        HeadMeshCase off;
        off.step_degrees = step;
        off.quality = 0U;
        const auto before = head_run(gpu, off, backend);
        const auto broken = head_error(before, 0, step);
        show("off", broken, before);
        head_dump(before, 0, step == 6.0F ? "off" : "off-other");
        HeadMeshCase on = off;
        on.quality = xrfg::kFgQualityHeadMesh;
        const auto after = head_run(gpu, on, backend);
        const auto fixed = head_error(after, 0, step);
        show("on", fixed, after);
        head_dump(after, 0, step == 6.0F ? "on" : "on-other");
        require(before.head_pixels == 0 && before.views == 0, "head mesh: the key off looks for nothing");
        require(broken.torn + broken.ghosts > (std::abs(step) < 2.0F ? 0.5 : 5.0),
            "head mesh: without the key the ring is no longer torn: this test shows nothing");
        require(after.head_pixels > 0 && after.views > 0, "head mesh: the ring was not found by its depth");
        require(fixed.torn < 0.5 && fixed.ghosts < 0.5, "head mesh: the ring is torn or doubled");
        require(fixed.beside < broken.beside + 0.05, "head mesh: the scene beside the ring got worse");
        require(after.current == before.current, "head mesh: the real frame's copy changed");
    }
    // 3X: each synthetic by its own display pose.
    HeadMeshCase triple;
    triple.triple = true;
    const auto three = head_run(gpu, triple, backend);
    for (std::size_t which = 0; which < 2; ++which) {
        const auto e = head_error(three, which, triple.step_degrees);
        show(which == 0 ? "3X first" : "3X second", e, three);
        require(e.torn < 0.5 && e.ghosts < 0.5, "head mesh: at 3X the ring is torn or doubled");
    }
    // The glass inside the ring darkens the scene: what is behind the ring's way comes from the frame that has it on the
    // same side. And views turned ahead by another angle in every frame: the ring is found, drawn once and whole.
    struct Turned {
        float step, ahead, before;
        const char* name;
        float shade{};
    };
    for (const Turned& turned : {Turned{3.0F, 0.0F, 0.0F, "glass"}, Turned{3.0F, 4.0F, 2.5F, "turned ahead"},
             Turned{3.0F, 1.0F, 4.0F, "turned ahead less"}, Turned{-3.0F, -5.0F, -2.0F, "turned ahead, other way"},
             Turned{3.0F, 0.0F, 0.0F, "shaded glass", 0.65F}, Turned{-3.0F, -4.0F, -2.5F, "shaded glass, ahead", 0.65F}}) {
        HeadMeshCase glass;
        glass.step_degrees = turned.step;
        glass.ahead = turned.ahead;
        glass.ahead_before = turned.before;
        glass.glass = 0.75F;
        glass.shade = turned.shade;
        glass.quality = 0U;
        const float span = turned.step + turned.ahead - turned.before;
        const auto without = head_error(head_run(gpu, glass, backend), 0, span);
        glass.quality = xrfg::kFgQualityHeadMesh;
        const auto run = head_run(gpu, glass, backend);
        const auto e = head_error(run, 0, span);
        show(turned.name, e, run);
        head_dump(run, 0, turned.name);
        std::cout << "head mesh: without the key torn " << without.torn << ", ghosts " << without.ghosts << ", beside " << without.beside << '\n';
        require(e.torn < 0.5 && e.ghosts < 0.5, "head mesh: behind glass or turned ahead the ring is torn or doubled");
        require(e.beside < without.beside, "head mesh: the scene beside the ring got worse");
        // The one frame that shows the scene there, under another part of the glass: 0.84 and 0.98 codes, blocks at the ring.
        require(turned.shade == 0.0F || e.beside < 0.7, "head mesh: the glass's shade is not the one at its place in this image");
    }
    // Without display poses: where the current frame has it, as its symbols.
    HeadMeshCase unposed;
    unposed.poses = false;
    const auto still = head_run(gpu, unposed, backend);
    const auto at_current = head_error(still, 0, unposed.step_degrees);
    show("no display pose", at_current, still);
    require(at_current.torn < 0.5 && at_current.ghosts < 0.5, "head mesh: without a display pose the ring is torn");
    // Nothing fixed to the head: the very bytes of the key off. A ring at
    // 0.4 m (a cockpit part), at 0.2 m (counted beyond the limit), none.
    for (const float depth : {0.4F, 0.2F, 0.0F}) {
        HeadMeshCase none;
        none.ring = depth > 0.0F;
        none.depth = depth;
        const auto with = head_run(gpu, none, backend);
        none.quality = 0U;
        const auto without = head_run(gpu, none, backend);
        require(with.synthetic[0] == without.synthetic[0] && with.views == 0 && with.head_pixels == 0,
            "head mesh: an image without head-fixed geometry changed");
        require((with.beyond_pixels != 0) == (depth == 0.2F), "head mesh: the count beyond the limit");
    }
    // The key taken away between two pairs: that pair already as without it.
    HeadMeshCase live;
    live.pairs = 6; // the pass is drawn from the fourth
    live.off_from = live.pairs;
    const auto taken = head_run(gpu, live, backend);
    live.off_from = -1;
    live.quality = 0U;
    require(taken.synthetic[0] == head_run(gpu, live, backend).synthetic[0] && taken.views > 0,
        "head mesh: the key is not live");
}

void test_head_mesh(Gpu& gpu) {
    test_head_mesh_with(gpu, xrfg::D3D12OpticalFlowBackend::fidelity_fx, "FidelityFX");
}

// XRFG_TEST_HEAD_MESH_NVIDIA=1: the same on the NVIDIA card and its flow, alone.
int run_head_mesh_nvidia() {
    ComPtr<IDXGIFactory6> factory;
    require_hresult(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf())), "head mesh: factory");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.ReleaseAndGetAddressOf()) == S_OK; ++index) {
        DXGI_ADAPTER_DESC1 description{};
        if (SUCCEEDED(adapter->GetDesc1(&description)) && description.VendorId == xrfg::kNvidiaVendorId) {
            Gpu gpu(adapter.Get());
            test_head_mesh_with(gpu, xrfg::D3D12OpticalFlowBackend::nvidia, "NVIDIA");
            return 0;
        }
    }
    std::cout << "head mesh: no NVIDIA adapter\n";
    return 77;
}
