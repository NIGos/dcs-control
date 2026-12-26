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

// DCS Control (0031): a cockpit mask as DCS Control's engine module shares it
// (xrfg::D3D12CockpitMaskFrame, R65 v1): `cockpit` (one byte per pixel, the
// same for both eyes) max-filtered into blocks of `divisor` x `divisor`
// pixels, one rect per eye side by side in an R8 atlas, each rect's edges the
// tangents of `views`' fields of view (extended where the last block reaches
// past the image), complete at once (its fence already signalled).
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> make_cockpit_mask_frame(D3D12WarpFixture& fixture,
    UINT width, UINT height, const std::vector<std::uint8_t>& cockpit, UINT divisor,
    const ReprojectionViews& views) {
    const UINT mask_width = (width + divisor - 1U) / divisor;
    const UINT mask_height = (height + divisor - 1U) / divisor;
    const UINT atlas_width = mask_width * kEyeCount;
    std::vector<std::uint8_t> atlas(static_cast<std::size_t>(atlas_width) * mask_height, 0);
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            if (!cockpit.empty() && cockpit[static_cast<std::size_t>(y) * width + x] != 0) {
                for (UINT eye = 0; eye < kEyeCount; ++eye) {
                    atlas[static_cast<std::size_t>(y / divisor) * atlas_width + eye * mask_width +
                        x / divisor] = 255;
                }
            }
        }
    }
    auto frame = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
    const D3D12_HEAP_PROPERTIES heap = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = atlas_width;
    description.Height = mask_height;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.Format = DXGI_FORMAT_R8_UNORM;
    description.SampleDesc.Count = 1;
    require_hresult(fixture.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(frame->texture.GetAddressOf())),
        "cockpit mask texture");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT rows = 0;
    UINT64 row_size = 0, total = 0;
    fixture.device()->GetCopyableFootprints(&description, 0, 1, 0, &layout, &rows, &row_size, &total);
    ComPtr<ID3D12Resource> upload =
        create_buffer(fixture, D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
    std::uint8_t* mapped = nullptr;
    require_hresult(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "cockpit mask upload");
    for (UINT y = 0; y < rows; ++y) {
        std::memcpy(mapped + layout.Offset + static_cast<std::size_t>(y) * layout.Footprint.RowPitch,
            atlas.data() + static_cast<std::size_t>(y) * atlas_width, atlas_width);
    }
    upload->Unmap(0, nullptr);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = frame->texture.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = upload.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint = layout;
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    });
    require_hresult(fixture.device()->CreateFence(1, D3D12_FENCE_FLAG_NONE,
                        IID_PPV_ARGS(frame->ready_fence.GetAddressOf())),
        "cockpit mask fence");
    frame->ready_value = 1;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        const float left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const float up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        auto& view = frame->views[eye];
        view.valid = true;
        view.x = eye * mask_width;
        view.y = 0;
        view.width = mask_width;
        view.height = mask_height;
        view.fov_tan = {left, left + (right - left) * float(mask_width * divisor) / float(width), up,
            up - (up - down) * float(mask_height * divisor) / float(height)};
    }
    return frame;
}

// DCS Control (0057): with XRFG_TEST_OUTPUT_HASHES set, each composed image's
// FNV-1a hash, printed with what made it, so two builds' images can be
// compared byte for byte (a clean-up that must not change a pixel).
template <typename Images>
void print_output_hash(const std::string& label, const Images& images) {
    if (GetEnvironmentVariableA("XRFG_TEST_OUTPUT_HASHES", nullptr, 0) == 0) {
        return;
    }
    std::uint64_t hash = 14695981039346656037ULL;
    for (const auto& eye : images) {
        for (const std::uint8_t byte : eye) {
            hash = (hash ^ byte) * 1099511628211ULL;
        }
    }
    std::cout << "output hash " << label << " " << std::hex << hash << std::dec << std::endl;
}

// The pair (a, b) composed halfway. DCS Control (0031): with `cockpit_mask`
// (a frame per capture: the same for both, the cockpit being still), and on
// either engine.
StereoPattern synthesize_nvidia_pair(D3D12WarpFixture& fixture, const StereoPattern& a,
    const StereoPattern& b, UINT width, UINT height,
    const xrfg::D3D12NvidiaOpticalFlowOptions& options,
    const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>& cockpit_mask = {},
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::nvidia,
    bool cockpit_mask_session = true,
    // DCS Control (0034): the previous capture's views, where they differ
    // from the current one's (a head that moved between the two).
    const ReprojectionViews* previous_views = nullptr,
    // DCS Control (0035): the current capture's views (and the target's),
    // where they are not make_reprojection_views()'.
    const ReprojectionViews* current_views = nullptr,
    // DCS Control (0104): the view the synthesizer reads the images through
    // (an sRGB one: the textures are made typeless; the bytes stay the same).
    DXGI_FORMAT view_format = kFormat) {
    const DXGI_FORMAT saved_texture_format = g_test_texture_format;
    g_test_texture_format = view_format == kFormat ? kFormat : DXGI_FORMAT_R8G8B8A8_TYPELESS;
    std::array<ComPtr<ID3D12Resource>, 2> sources{
        create_source_texture(fixture, width, height), create_source_texture(fixture, width, height)};
    auto current = create_source_texture(fixture, width, height);
    auto synthetic = create_source_texture(fixture, width, height);
    g_test_texture_format = saved_texture_format; // DCS Control (0104)
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()}, synthetic_out{synthetic.Get()};
    upload_pattern(fixture, sources[0].Get(), a);
    upload_pattern(fixture, sources[1].Get(), b);
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(fixture.device(), fixture.queue(), input,
        D3D12_RESOURCE_STATE_RENDER_TARGET), "occlusion history");
    // DCS Control (0031): [ofxr] cockpit_mask on: a pair without a mask still
    // takes the composition as before.
    xrfg::D3D12NvidiaOpticalFlowOptions session_options = options;
    session_options.cockpit_mask = cockpit_mask_session;
    // DCS Control (0104): XRFG_TEST_FG_QUALITY_ALL_PAIRS=<bits> composes every
    // pair of a run with those quality options (a run's A/B by environment).
    if (char bits[32]{}; session_options.fg_quality == 0U &&
        GetEnvironmentVariableA("XRFG_TEST_FG_QUALITY_ALL_PAIRS", bits, sizeof(bits)) != 0) {
        session_options.fg_quality = static_cast<std::uint32_t>(std::strtoul(bits, nullptr, 0));
    }
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(fixture.device(), fixture.queue(), history,
        current_out, synthetic_out, view_format, D3D12_RESOURCE_STATE_RENDER_TARGET,
        backend, session_options), "occlusion initialize");
    const auto views = current_views != nullptr ? *current_views : make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "occlusion A");
    require_hresult(history->commit(ca), "occlusion commit A");
    synth.set_cockpit_mask(cockpit_mask[0]); // DCS Control (0031)
    require_hresult(synth.submit_prime(ca, previous_views != nullptr ? *previous_views : views, 0, &output),
        "occlusion prime");
    fixture.execute_and_wait([](ID3D12GraphicsCommandList*) {});
    require_hresult(history->capture(1, &cb), "occlusion B");
    require_hresult(history->commit(cb), "occlusion commit B");
    synth.set_cockpit_mask(cockpit_mask[1]); // DCS Control (0031)
    require_hresult(synth.submit_pair(cb, views, views, 0, 0, &output), "occlusion pair");
    auto image = readback_pattern(fixture, synthetic.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    require_hresult(synth.wait_for_idle(), "occlusion drain");
    fixture.require_no_debug_errors();
    print_output_hash("pair " + std::to_string(width) + "x" + std::to_string(height) + " backend " + // 0057
            std::to_string(static_cast<int>(backend)) + " occlusion " + std::to_string(options.occlusion_aware) +
            " bidirectional " + std::to_string(options.bidirectional ? 1 : 0) + " motion " +
            std::to_string(options.dcs_motion ? 1 : 0) + " depth " + std::to_string(options.cockpit_depth ? 1 : 0) +
            " mask " + std::to_string(cockpit_mask[1] ? 1 : 0) + " quality " + // 0104
            std::to_string(session_options.fg_quality) + " view " + std::to_string(static_cast<int>(view_format)),
        image);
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

// DCS Control (0031): the cockpit mask on the composition (WARP: FidelityFX;
// on NVIDIA hardware as well, and the occlusion controls below). Thin, flat
// cockpit bars (a canopy bow and a sill) still over a textured world that
// moves further than they are wide, and a masked patch where the world moves
// at low contrast (the frames agree there within the cockpit rule's test):
// with the mask the cockpit pixels are the still frame itself and the patch
// is the two frames at the very pixel (no residual motion after the rotation
// pre-warp; without the mask it is composed along the flow), and the rest of
// the image is no worse; a mask bound that covers nothing, or only the
// previous frame's mask, leaves the composition byte for byte as without.
void test_cockpit_mask_composition(D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr UINT width = 320, height = 240;
    const auto cockpit_at = [](UINT x, UINT y) {
        return (x >= 150 && x < 156) || (y >= 170 && y < 175);
    };
    const auto patch_at = [](UINT x, UINT y) { return x >= 60 && x < 124 && y >= 60 && y < 124; };
    std::vector<std::uint8_t> cockpit(static_cast<std::size_t>(width) * height, 0);
    std::vector<std::uint8_t> patch(cockpit.size(), 0), masked_area(cockpit.size(), 0), rest(cockpit.size(), 0);
    const auto scene = [&](int half_steps) {
        StereoPattern image;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& bytes = image[eye];
            bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const bool still = cockpit_at(x, y);
                    auto texel = still ? std::array<std::uint8_t, 3>{200, 40, 40}
                                       : occlusion_texture(double(x) - 12.0 * half_steps, double(y), 0);
                    if (!still && patch_at(x, y)) {
                        for (auto& c : texel) c = static_cast<std::uint8_t>(120 + (int(c) - 128) / 3);
                    }
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    bytes[i] = texel[0];
                    bytes[i + 1] = texel[1];
                    bytes[i + 2] = texel[2];
                    bytes[i + 3] = 255;
                    const std::size_t at = static_cast<std::size_t>(y) * width + x;
                    cockpit[at] = still ? 1 : 0;
                    patch[at] = !still && patch_at(x, y) ? 1 : 0;
                    masked_area[at] = cockpit[at] | patch[at];
                    rest[at] = masked_area[at] ? 0 : 1;
                }
            }
        }
        return image;
    };
    const auto previous = scene(0);
    const auto middle = scene(1);
    const auto current = scene(2);
    const ReprojectionViews views = make_reprojection_views();
    const auto mask = make_cockpit_mask_frame(fixture, width, height, masked_area, 2, views);
    const auto empty = make_cockpit_mask_frame(fixture, width, height, {}, 2, views);
    const xrfg::D3D12NvidiaOpticalFlowOptions options{};
    const auto run = [&](std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames) {
        return synthesize_nvidia_pair(
            fixture, previous, current, width, height, options, frames, backend);
    };
    // The largest difference from `expected` where `where` is set; and the
    // two frames at the very pixel, halfway.
    const auto worst_on = [&](const StereoPattern& image, const StereoPattern& expected,
                              const std::vector<std::uint8_t>& where) {
        int worst = 0;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            for (UINT y = 32; y + 32 < height; ++y) {
                for (UINT x = 32; x + 32 < width; ++x) {
                    if (where[static_cast<std::size_t>(y) * width + x] == 0) continue;
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    for (UINT c = 0; c < 3; ++c) {
                        worst = std::max(worst, std::abs(int(image[eye][i + c]) - int(expected[eye][i + c])));
                    }
                }
            }
        }
        return worst;
    };
    const StereoPattern same_pixel = midpoint_pattern(previous, current);
    // The patch's pixels whose two frames agree well within the rule's test
    // (18 of its 21 levels): those the rule takes.
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * width + x;
            int difference = 0;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                for (UINT c = 0; c < 3; ++c) {
                    difference = std::max(difference,
                        std::abs(int(previous[eye][at * kBytesPerPixel + c]) - int(current[eye][at * kBytesPerPixel + c])));
                }
            }
            patch[at] = patch[at] != 0 && difference <= 18 ? 1 : 0;
        }
    }
    const auto none = run({});
    require(run({empty, empty}) == none, "cockpit mask: an empty mask changes the composition");
    require(run({mask, nullptr}) == none, "cockpit mask: the previous frame's mask alone is used");
    require(synthesize_nvidia_pair(fixture, previous, current, width, height, options, {mask, mask},
                backend, false) == none,
        "cockpit mask: a mask is used although [ofxr] cockpit_mask is off");
    const int worst_none = worst_on(none, middle, cockpit);
    const int patch_none = worst_on(none, same_pixel, patch);
    const double mae_none = masked_mae(none, middle, width, height, rest);
    const double still_none = masked_mae(none, middle, width, height, cockpit);
    for (const auto& frames :
        {std::array{mask, mask}, std::array{std::shared_ptr<xrfg::D3D12CockpitMaskFrame>{}, mask}}) {
        const auto masked = run(frames);
        const int worst = worst_on(masked, middle, cockpit);
        const int patch_worst = worst_on(masked, same_pixel, patch);
        const double mae_masked = masked_mae(masked, middle, width, height, rest);
        std::cout << "cockpit mask composition ("
                  << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
                  << (frames[0] ? ", both frames" : ", current frame only") << "): cockpit worst " << worst
                  << " mae " << masked_mae(masked, middle, width, height, cockpit) << " (without: worst "
                  << worst_none << " mae " << still_none << "); patch from the same pixel worst "
                  << patch_worst << " (without " << patch_none << "); the rest mae " << mae_masked
                  << " (without " << mae_none << ")" << std::endl;
        require(worst <= 1, "cockpit mask: masked pixels are not the still frame");
        require(patch_worst <= 1,
            "cockpit mask: a masked pixel is not composed from the same pixel of both frames");
        // FidelityFX on WARP finds no motion in the patch either; the
        // optical-flow engine does, so there the mask is what changes it.
        require(backend != xrfg::D3D12OpticalFlowBackend::nvidia || patch_none > 2,
            "cockpit mask: the patch is not composed along the flow without the mask");
        require(mae_masked <= mae_none * 1.02 + 0.01, "cockpit mask: the rest of the image is worse");
    }

    // DCS Control (0034): the cockpit's parallax gate. A head that moved
    // less than the rule allows (0.05 mm: 0.01 px at 0.6 m here) leaves the
    // masked composition byte for byte as a still head's. One that leaned 2 cm
    // (5.5 px) composes a masked pixel along its own flow where that stays in
    // the cockpit and agrees at its ends: the patch (which does move) comes
    // no further from the true middle frame than the frames at the very
    // pixel, the thin bars (whose flow, if any, is the world's) are still
    // the frames at the very pixel, and the rest is no worse.
    const auto still = run({mask, mask});
    ReprojectionViews nudged = views;
    for (auto& view : nudged) {
        view.pose.position.x -= 0.00005F;
    }
    require(synthesize_nvidia_pair(fixture, previous, current, width, height, options, {mask, mask}, backend,
                true, &nudged) == still,
        "cockpit parallax: a head still within the limit changes the composition");
    ReprojectionViews leaned = views;
    for (auto& view : leaned) {
        view.pose.position.x -= 0.02F;
    }
    const auto leaned_masked = synthesize_nvidia_pair(
        fixture, previous, current, width, height, options, {mask, mask}, backend, true, &leaned);
    // [ofxr] cockpit_parallax_limit=0: the gate off, 0031's rule whatever the
    // head did (the camera mapping is rotation alone: as a still head).
    xrfg::D3D12NvidiaOpticalFlowOptions ungated = options;
    ungated.cockpit_parallax_limit_pixels = 0.0F;
    require(synthesize_nvidia_pair(fixture, previous, current, width, height, ungated, {mask, mask}, backend,
                true, &leaned) == still,
        "cockpit parallax: the gate is not off with a limit of 0");
    const auto leaned_none = synthesize_nvidia_pair(
        fixture, previous, current, width, height, options, {}, backend, true, &leaned);
    std::vector<std::uint8_t> patch_inside(cockpit.size(), 0);
    for (UINT y = 76; y < 108; ++y) {
        for (UINT x = 76; x < 108; ++x) {
            patch_inside[static_cast<std::size_t>(y) * width + x] = 1;
        }
    }
    const int leaned_inside = worst_on(leaned_masked, leaned_none, patch_inside);
    const double leaned_rest = masked_mae(leaned_masked, middle, width, height, rest);
    const double leaned_rest_none = masked_mae(leaned_none, middle, width, height, rest);
    std::cout << "cockpit parallax ("
              << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << "): leaned 2 cm, patch against the unmasked composition worst " << leaned_inside
              << ", patch against the same pixel worst " << worst_on(leaned_masked, same_pixel, patch_inside)
              << " (still head " << worst_on(still, same_pixel, patch_inside) << "); the still bars worst "
              << worst_on(leaned_masked, middle, cockpit) << " (unmasked " << worst_on(leaned_none, middle, cockpit)
              << "); the rest mae "
              << leaned_rest << " (without a mask " << leaned_rest_none << ")" << std::endl;
    const double leaned_patch = masked_mae(leaned_masked, middle, width, height, patch_inside);
    const double still_patch = masked_mae(still, middle, width, height, patch_inside);
    std::cout << "cockpit parallax: the patch against the true middle frame mae " << leaned_patch
              << " leaned, " << still_patch << " still head (the same pixel)" << std::endl;
    require(leaned_patch <= still_patch + 1.0e-9,
        "cockpit parallax: a translated eye's masked pixels are no closer to the middle frame");
    // Where the flow left the cockpit (the thin bars, whose flow is the
    // world's on the optical-flow engine) the frames at the very pixel stay;
    // where it ends within the dilated mask beside a bar, its ends agree
    // with the bar within the rule's test (a few levels of the bilinear
    // sample at the bar's edge), never the world's 113.
    require(worst_on(leaned_masked, middle, cockpit) <= 8,
        "cockpit parallax: a thin still cockpit part takes the world's flow");
    require(leaned_rest <= leaned_rest_none * 1.02 + 0.01, "cockpit parallax: the rest of the image is worse");
}

// DCS Control (0132): the cockpit mask with Pupil shift on. DCS renders with
// the pupil shift layer's shifted FOV and the layer submits the image with
// the runtime's original FOV, so the mask (built from the same pixels as the
// colour) carries the shifted FOV's tangents. Mapped through them as they are
// it lands off the colour by the shift (delta tangent x width / tangent span
// pixels: a still bar's edge goes unmasked on one side, the moving world is
// masked on the other); relabelled to the original FOV (relabel_tangents,
// what the consumer does with Local\DcsVrPupilFov_v1) it lands on the colour
// as an unshifted one does. A narrow FOV makes the 0.003 tangent shift
// 4.8 pixels here (about 2 pixels of a 2600-pixel-wide eye image over a
// tangent span of 3.5).
void test_cockpit_mask_pupil_relabel(D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr UINT width = 320, height = 240;
    constexpr float kShift = 0.003F;
    constexpr UINT kBarLeft = 150, kBarRight = 156;
    const auto bar_at = [](UINT x) { return x >= kBarLeft && x < kBarRight; };
    std::vector<std::uint8_t> bar(static_cast<std::size_t>(width) * height, 0);
    const auto scene = [&](int half_steps) {
        StereoPattern image;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& bytes = image[eye];
            bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const auto texel = bar_at(x) ? std::array<std::uint8_t, 3>{200, 40, 40}
                                                 : occlusion_texture(double(x) - 12.0 * half_steps, double(y), 0);
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    bytes[i] = texel[0];
                    bytes[i + 1] = texel[1];
                    bytes[i + 2] = texel[2];
                    bytes[i + 3] = 255;
                    bar[static_cast<std::size_t>(y) * width + x] = bar_at(x) ? 1 : 0;
                }
            }
        }
        return image;
    };
    const auto previous = scene(0);
    const auto middle = scene(1);
    const auto current = scene(2);
    // The original (submitted) FOV, narrow, and DCS's: shifted by kShift in
    // tangent, both horizontal edges (the pupil shift moves the FOV sideways).
    ReprojectionViews views = make_reprojection_views();
    for (auto& view : views) {
        view.fov.angle_left = -0.1F;
        view.fov.angle_right = 0.1F;
        view.fov.angle_up = 0.075F;
        view.fov.angle_down = -0.075F;
    }
    ReprojectionViews shifted = views;
    for (auto& view : shifted) {
        view.fov.angle_left = std::atan(std::tan(view.fov.angle_left) + kShift);
        view.fov.angle_right = std::atan(std::tan(view.fov.angle_right) + kShift);
    }
    const float span = std::tan(views[0].fov.angle_right) - std::tan(views[0].fov.angle_left);
    const double expected_pixels = double(kShift) * width / span;
    const auto tangents_of = [](const ReprojectionViews& of, UINT eye) {
        const auto& fov = of[eye].fov;
        return std::array<float, 4>{std::tan(fov.angle_left), std::tan(fov.angle_right), std::tan(fov.angle_up),
            std::tan(fov.angle_down)};
    };
    const xrfg::D3D12NvidiaOpticalFlowOptions options{};
    const auto run = [&](const std::shared_ptr<xrfg::D3D12CockpitMaskFrame>& mask) {
        return synthesize_nvidia_pair(fixture, previous, current, width, height, options, {mask, mask},
            backend, true, nullptr, &views);
    };
    // Per column inside the margin: the largest difference from the true
    // middle frame over the rows (both eyes).
    const auto column_worst = [&](const StereoPattern& image) {
        std::vector<int> worst(width, 0);
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            for (UINT y = 32; y + 32 < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    for (UINT c = 0; c < 3; ++c) {
                        worst[x] = std::max(worst[x], std::abs(int(image[eye][i + c]) - int(middle[eye][i + c])));
                    }
                }
            }
        }
        return worst;
    };
    // The bar's columns that are not the still bar (unmasked), and the
    // world's columns right of it that are the still current frame (masked).
    struct Landing {
        int bar_bad{};
        int bar_worst{};
        int world_masked{};
    };
    const auto landing = [&](const StereoPattern& image) {
        const auto worst = column_worst(image);
        Landing result;
        for (UINT x = kBarLeft; x < kBarRight; ++x) {
            result.bar_worst = std::max(result.bar_worst, worst[x]);
            result.bar_bad += worst[x] > 1 ? 1 : 0;
        }
        for (UINT x = kBarRight; x < kBarRight + 16; ++x) {
            result.world_masked += worst[x] > 40 ? 1 : 0;
        }
        return result;
    };
    const auto aligned_mask = make_cockpit_mask_frame(fixture, width, height, bar, 1, views);
    const auto shifted_mask = make_cockpit_mask_frame(fixture, width, height, bar, 1, shifted);
    auto relabelled_mask = make_cockpit_mask_frame(fixture, width, height, bar, 1, shifted);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        relabelled_mask->views[eye].fov_tan = xrfg::relabel_tangents(
            relabelled_mask->views[eye].fov_tan, tangents_of(shifted, eye), tangents_of(views, eye));
    }
    const Landing aligned = landing(run(aligned_mask));
    const Landing off = landing(run(shifted_mask));
    const Landing relabelled = landing(run(relabelled_mask));
    const Landing none = landing(run(nullptr));
    // Where the shifted mask's bar edge lands: its left edge's tangent
    // through the original FOV.
    const float landed_left = (shifted_mask->views[0].fov_tan[0] - std::tan(views[0].fov.angle_left)) / span * width;
    std::cout << "cockpit mask pupil relabel: shift " << kShift << " tangent = " << expected_pixels
              << " px expected (mask's left edge maps to x " << landed_left << "); bar columns unmasked / bar worst"
              << " / masked world columns: aligned " << aligned.bar_bad << " / " << aligned.bar_worst << " / "
              << aligned.world_masked << ", shifted " << off.bar_bad << " / " << off.bar_worst << " / "
              << off.world_masked << ", relabelled " << relabelled.bar_bad << " / " << relabelled.bar_worst << " / "
              << relabelled.world_masked << ", no mask " << none.bar_bad << " / " << none.bar_worst << " / "
              << none.world_masked << std::endl;
    require(std::fabs(landed_left - expected_pixels) < 0.01,
        "cockpit mask pupil relabel: the shifted mask's edge is not where its tangents put it");
    require(std::fabs(relabelled_mask->views[0].fov_tan[0] - std::tan(views[0].fov.angle_left)) < 1.0e-5F &&
            std::fabs(relabelled_mask->views[1].fov_tan[1] - std::tan(views[1].fov.angle_right)) < 1.0e-5F,
        "cockpit mask pupil relabel: the relabelled tangents are not the submitted FOV's");
    require(aligned.bar_worst <= 1, "cockpit mask pupil relabel: an aligned mask does not hold the still bar");
    require(relabelled.bar_worst <= 1 && relabelled.world_masked == aligned.world_masked,
        "cockpit mask pupil relabel: the relabelled mask does not land as an aligned one");
    // FidelityFX on WARP holds the thin bar without a mask as well (no mask
    // shows there); the optical-flow engine drags it with the world.
    if (backend == xrfg::D3D12OpticalFlowBackend::nvidia) {
        require(none.bar_bad > 0, "cockpit mask pupil relabel: the bar holds without a mask");
        require(off.bar_bad > 0,
            "cockpit mask pupil relabel: a mask with the shifted FOV's tangents lands on the colour");
    }
}

// DCS Control (0035): the cockpit depth on the composition. A scene drawn
// exactly (ray traced, per eye, from each camera): a textured cockpit bar on
// a plane 0.5 m ahead, a sill 0.7 m ahead, and a textured world 5 m away;
// three cameras per eye: the previous capture's, the current one's and the
// true middle frame's (the current orientation, the centre halfway: R68's
// target camera). Masks and depth as DCS Control's engine module shares them
// (the mask max-filtered, the depth the nearest cockpit depth per texel of
// `divisor` x `divisor` pixels, R16G16_FLOAT), and per eye the camera.
std::uint16_t depth_test_half(float value) {
    if (!(value > 0.0F)) {
        return 0;
    }
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const int exponent = static_cast<int>((bits >> 23) & 0xffU) - 127 + 15;
    const std::uint32_t mantissa = bits & 0x7fffffU;
    if (exponent >= 31) {
        return 0x7bffU; // 65504, the contract's sky
    }
    if (exponent <= 0) {
        return 0;
    }
    std::uint32_t half = (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13);
    const std::uint32_t rest = mantissa & 0x1fffU;
    if (rest > 0x1000U || (rest == 0x1000U && (half & 1U) != 0U)) {
        ++half;
    }
    return static_cast<std::uint16_t>(half);
}

struct CockpitDepthScene {
    StereoPattern image;
    // Per eye and pixel: the cockpit's depth along the view axis (0: the
    // world), and every pixel's depth.
    std::array<std::vector<float>, kEyeCount> cockpit;
    std::array<std::vector<float>, kEyeCount> depth;
};

xrfg::Vec3 depth_test_rotate(const xrfg::Quaternion& q, const xrfg::Vec3& v) {
    const xrfg::Vec3 c1{q.y * v.z - q.z * v.y + q.w * v.x, q.z * v.x - q.x * v.z + q.w * v.y,
        q.x * v.y - q.y * v.x + q.w * v.z};
    return {v.x + 2.0F * (q.y * c1.z - q.z * c1.y), v.y + 2.0F * (q.z * c1.x - q.x * c1.z),
        v.z + 2.0F * (q.x * c1.y - q.y * c1.x)};
}

// The bar spans x from bar_left to bar_right (metres).
CockpitDepthScene cockpit_depth_scene(UINT width, UINT height, const ReprojectionViews& views,
    float bar_left = -0.035F, float bar_right = 0.005F) {
    CockpitDepthScene scene;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& view = views[eye];
        const double left = std::tan(view.fov.angle_left), right = std::tan(view.fov.angle_right);
        const double up = std::tan(view.fov.angle_up), down = std::tan(view.fov.angle_down);
        auto& bytes = scene.image[eye];
        bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
        scene.cockpit[eye].assign(static_cast<std::size_t>(width) * height, 0.0F);
        scene.depth[eye].assign(static_cast<std::size_t>(width) * height, 0.0F);
        const xrfg::Vec3 c = view.pose.position;
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const double tx = left + (x + 0.5) / width * (right - left);
                const double ty = up - (y + 0.5) / height * (up - down);
                const xrfg::Vec3 d = depth_test_rotate(
                    view.pose.orientation, {static_cast<float>(tx), static_cast<float>(ty), -1.0F});
                // The plane z = -plane: its ray parameter is the depth along
                // the view axis (d's component along the axis is 1).
                const auto hit = [&](double plane, double& px, double& py) {
                    const double s = (-plane - c.z) / d.z;
                    px = c.x + s * d.x;
                    py = c.y + s * d.y;
                    return s;
                };
                double px = 0.0, py = 0.0;
                std::array<std::uint8_t, 3> texel{};
                double depth = hit(0.5, px, py);
                bool cockpit = px >= bar_left && px < bar_right && py > -0.2 && py < 0.2;
                if (cockpit) {
                    texel = occlusion_texture(px * 2400.0, py * 2400.0, 1);
                } else {
                    depth = hit(0.7, px, py);
                    cockpit = py >= -0.13 && py < -0.07;
                    if (cockpit) {
                        texel = occlusion_texture(px * 2400.0 + 500.0, py * 2400.0, 1);
                    } else {
                        depth = hit(5.0, px, py);
                        texel = occlusion_texture(px * 240.0, py * 240.0, 0);
                    }
                }
                const std::size_t at = static_cast<std::size_t>(y) * width + x;
                scene.cockpit[eye][at] = cockpit ? static_cast<float>(depth) : 0.0F;
                scene.depth[eye][at] = static_cast<float>(depth);
                bytes[at * kBytesPerPixel] = texel[0];
                bytes[at * kBytesPerPixel + 1] = texel[1];
                bytes[at * kBytesPerPixel + 2] = texel[2];
                bytes[at * kBytesPerPixel + 3] = 255;
            }
        }
    }
    return scene;
}

ComPtr<ID3D12Resource> upload_depth_test_texture(D3D12WarpFixture& fixture, UINT width, UINT height,
    DXGI_FORMAT format, UINT texel_bytes, const std::vector<std::uint8_t>& bytes) {
    ComPtr<ID3D12Resource> texture;
    const D3D12_HEAP_PROPERTIES heap = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = width;
    description.Height = height;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.Format = format;
    description.SampleDesc.Count = 1;
    require_hresult(fixture.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())),
        "cockpit depth test texture");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT rows = 0;
    UINT64 row_size = 0, total = 0;
    fixture.device()->GetCopyableFootprints(&description, 0, 1, 0, &layout, &rows, &row_size, &total);
    ComPtr<ID3D12Resource> upload =
        create_buffer(fixture, D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
    std::uint8_t* mapped = nullptr;
    require_hresult(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "cockpit depth test upload");
    for (UINT y = 0; y < rows; ++y) {
        std::memcpy(mapped + layout.Offset + static_cast<std::size_t>(y) * layout.Footprint.RowPitch,
            bytes.data() + static_cast<std::size_t>(y) * width * texel_bytes, static_cast<std::size_t>(width) * texel_bytes);
    }
    upload->Unmap(0, nullptr);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = texture.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = upload.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint = layout;
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    });
    return texture;
}

// The frame's mask (and, with `with_depth`, its depth and cameras) as the
// consumer hands it on: both eyes side by side, complete at once.
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> make_cockpit_depth_frame(D3D12WarpFixture& fixture, UINT width,
    UINT height, const CockpitDepthScene& scene, UINT divisor, const ReprojectionViews& views, bool with_depth,
    const std::shared_ptr<xrfg::CockpitMaskPairCounters>& counters = {}) {
    const UINT mask_width = (width + divisor - 1U) / divisor;
    const UINT mask_height = (height + divisor - 1U) / divisor;
    const UINT atlas_width = mask_width * kEyeCount;
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(atlas_width) * mask_height, 0);
    std::vector<std::uint8_t> depth(static_cast<std::size_t>(atlas_width) * mask_height * 4U, 0);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (UINT row = 0; row < mask_height; ++row) {
            for (UINT column = 0; column < mask_width; ++column) {
                float nearest = 0.0F, farthest = 0.0F;
                for (UINT y = row * divisor; y < std::min(height, (row + 1U) * divisor); ++y) {
                    for (UINT x = column * divisor; x < std::min(width, (column + 1U) * divisor); ++x) {
                        const std::size_t at = static_cast<std::size_t>(y) * width + x;
                        const float cockpit = scene.cockpit[eye][at];
                        if (cockpit > 0.0F && (nearest == 0.0F || cockpit < nearest)) {
                            nearest = cockpit;
                        }
                        farthest = std::max(farthest, scene.depth[eye][at]);
                    }
                }
                const std::size_t texel = static_cast<std::size_t>(row) * atlas_width + eye * mask_width + column;
                mask[texel] = nearest > 0.0F ? 255 : 0;
                const std::uint16_t x = depth_test_half(nearest), y = depth_test_half(farthest);
                std::memcpy(&depth[texel * 4U], &x, 2);
                std::memcpy(&depth[texel * 4U + 2U], &y, 2);
            }
        }
    }
    auto frame = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
    frame->texture = upload_depth_test_texture(fixture, atlas_width, mask_height, DXGI_FORMAT_R8_UNORM, 1, mask);
    require_hresult(fixture.device()->CreateFence(1, D3D12_FENCE_FLAG_NONE,
                        IID_PPV_ARGS(frame->ready_fence.GetAddressOf())),
        "cockpit depth test fence");
    frame->ready_value = 1;
    frame->counters = counters;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        const float left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const float up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        auto& view = frame->views[eye];
        view.valid = true;
        view.x = eye * mask_width;
        view.y = 0;
        view.width = mask_width;
        view.height = mask_height;
        view.fov_tan = {left, left + (right - left) * float(mask_width * divisor) / float(width), up,
            up - (up - down) * float(mask_height * divisor) / float(height)};
    }
    if (with_depth) {
        frame->depth_texture =
            upload_depth_test_texture(fixture, atlas_width, mask_height, DXGI_FORMAT_R16G16_FLOAT, 4, depth);
        frame->depth = true;
        frame->depth_space = 0x5ace;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            frame->depth_views[eye].valid = true;
            frame->depth_views[eye].orientation = views[eye].pose.orientation;
            frame->depth_views[eye].cockpit_position = views[eye].pose.position;
        }
    }
    return frame;
}

// The cameras of one pair (previous, current, the true middle) for a head
// that moved: both eyes 64 mm apart about a pivot `pivot_back` metres behind
// them, turned by `yaw` radians (previous -yaw/2, current +yaw/2) and moved by
// `lean` metres along x (previous -lean/2, current +lean/2); every view's
// tangents +-tan_x x +-tan_y.
std::array<ReprojectionViews, 3> cockpit_depth_cameras(
    float yaw, float pivot_back, float lean, float tan_x = 0.3F, float tan_y = 0.225F) {
    std::array<ReprojectionViews, 3> cameras{};
    for (int which = 0; which < 3; ++which) {
        ReprojectionViews views = make_reprojection_views();
        const float side = which == 0 ? -0.5F : 0.5F;
        const float angle = yaw * side;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& view = views[eye];
            view.fov.angle_left = std::atan(-tan_x);
            view.fov.angle_right = std::atan(tan_x);
            view.fov.angle_up = std::atan(tan_y);
            view.fov.angle_down = std::atan(-tan_y);
            view.pose.orientation = {0.0F, std::sin(angle * 0.5F), 0.0F, std::cos(angle * 0.5F)};
            const xrfg::Vec3 arm = depth_test_rotate(
                view.pose.orientation, {eye == 0 ? -0.032F : 0.032F, 0.0F, -pivot_back});
            view.pose.position = {arm.x + lean * side, arm.y, arm.z + pivot_back};
        }
        cameras[static_cast<std::size_t>(which)] = views;
    }
    // The middle: the current orientation, the centre halfway.
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        auto& middle = cameras[2][eye];
        middle.pose.orientation = cameras[1][eye].pose.orientation;
        const xrfg::Vec3 a = cameras[0][eye].pose.position, b = cameras[1][eye].pose.position;
        middle.pose.position = {(a.x + b.x) * 0.5F, (a.y + b.y) * 0.5F, (a.z + b.z) * 0.5F};
    }
    return cameras;
}

// The mean absolute error and the 99th percentile of the largest channel
// error where `where` (per eye and pixel) holds, inside a 32 px margin.
struct DepthTestError {
    double mae{};
    int p99{};
    std::size_t pixels{};
};

DepthTestError depth_test_error(const StereoPattern& image, const StereoPattern& truth, UINT width, UINT height,
    const std::function<bool(UINT, UINT, UINT)>& where) {
    DepthTestError error;
    std::vector<int> worst;
    double total = 0.0;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        // The margin of the other tests: where the previous frame does not
        // cover a pixel (a head turn) it is the current frame's, depth or not.
        for (UINT y = 32; y + 32 < height; ++y) {
            for (UINT x = 32; x + 32 < width; ++x) {
                if (!where(eye, x, y)) continue;
                const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                int largest = 0;
                for (UINT c = 0; c < 3; ++c) {
                    const int e = std::abs(int(image[eye][i + c]) - int(truth[eye][i + c]));
                    total += e;
                    largest = std::max(largest, e);
                }
                worst.push_back(largest);
            }
        }
    }
    error.pixels = worst.size();
    if (!worst.empty()) {
        error.mae = total / (3.0 * double(worst.size()));
        std::sort(worst.begin(), worst.end());
        error.p99 = worst[std::min(worst.size() - 1, worst.size() * 99 / 100)];
    }
    return error;
}

// DCS Control (0035): 0034's composition (the masks alone) against 0035's
// (the masks with depth) for one head motion, against the true middle frame.
// Without [ofxr] cockpit_depth, or with it but frames without depth, the
// composition is byte for byte 0034's. With depth the cockpit's interior
// (its pixels three mask texels from any edge in the middle frame) is the
// true middle frame within the texture's own bilinear sampling, far closer
// than 0034's; every cockpit pixel is no further than 0034's on average (its
// edges are composed as 0034 does); the world is no worse; and the counters
// saw one pair and its pixels.
void test_cockpit_depth_motion(D3D12WarpFixture& fixture, xrfg::D3D12OpticalFlowBackend backend,
    const char* label, float yaw, float pivot_back, float lean) {
    constexpr UINT width = 320, height = 240, divisor = 2;
    const auto cameras = cockpit_depth_cameras(yaw, pivot_back, lean);
    const CockpitDepthScene previous = cockpit_depth_scene(width, height, cameras[0]);
    const CockpitDepthScene current = cockpit_depth_scene(width, height, cameras[1]);
    const CockpitDepthScene middle = cockpit_depth_scene(width, height, cameras[2]);
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    const auto mask_previous = make_cockpit_depth_frame(fixture, width, height, previous, divisor, cameras[0], false);
    const auto mask_current = make_cockpit_depth_frame(fixture, width, height, current, divisor, cameras[1], false);
    const auto depth_previous =
        make_cockpit_depth_frame(fixture, width, height, previous, divisor, cameras[0], true, counters);
    const auto depth_current =
        make_cockpit_depth_frame(fixture, width, height, current, divisor, cameras[1], true, counters);
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    const auto run = [&](const std::shared_ptr<xrfg::D3D12CockpitMaskFrame>& a,
                         const std::shared_ptr<xrfg::D3D12CockpitMaskFrame>& b, bool depth_session) {
        xrfg::D3D12NvidiaOpticalFlowOptions session = options;
        session.cockpit_depth = depth_session;
        return synthesize_nvidia_pair(fixture, previous.image, current.image, width, height, session, {a, b},
            backend, true, &cameras[0], &cameras[1]);
    };
    const StereoPattern masked = run(mask_previous, mask_current, false);
    require(run(depth_previous, depth_current, false) == masked,
        "cockpit depth: depth is used although [ofxr] cockpit_depth is off");
    require(run(mask_previous, mask_current, true) == masked,
        "cockpit depth: frames without depth do not compose as 0034");
    require(counters->depth_pairs.load() == 0, "cockpit depth: a pair counted without depth");
    const StereoPattern with_depth = run(depth_previous, depth_current, true);
    require(counters->depth_pairs.load() == 1 && counters->depth_pixels.load() > 0,
        "cockpit depth: the pair and its pixels are not counted");
    // The middle frame's cockpit, its interior, and the world.
    const auto cockpit_at = [&](UINT eye, UINT x, UINT y) {
        return middle.cockpit[eye][static_cast<std::size_t>(y) * width + x] > 0.0F;
    };
    const int reach = static_cast<int>(divisor) * 3;
    const auto interior_at = [&](UINT eye, UINT x, UINT y) {
        for (int dy = -reach; dy <= reach; ++dy) {
            for (int dx = -reach; dx <= reach; ++dx) {
                const int sx = std::clamp(int(x) + dx, 0, int(width) - 1);
                const int sy = std::clamp(int(y) + dy, 0, int(height) - 1);
                const float here = middle.cockpit[eye][static_cast<std::size_t>(y) * width + x];
                const float there = middle.cockpit[eye][static_cast<std::size_t>(sy) * width + sx];
                if (here <= 0.0F || there <= 0.0F || std::abs(there - here) > 0.05F) return false;
            }
        }
        return true;
    };
    const auto world_at = [&](UINT eye, UINT x, UINT y) { return !cockpit_at(eye, x, y); };
    const DepthTestError interior_masked = depth_test_error(masked, middle.image, width, height, interior_at);
    const DepthTestError interior_depth = depth_test_error(with_depth, middle.image, width, height, interior_at);
    const DepthTestError cockpit_masked = depth_test_error(masked, middle.image, width, height, cockpit_at);
    const DepthTestError cockpit_depth = depth_test_error(with_depth, middle.image, width, height, cockpit_at);
    const DepthTestError world_masked = depth_test_error(masked, middle.image, width, height, world_at);
    const DepthTestError world_depth = depth_test_error(with_depth, middle.image, width, height, world_at);
    std::cout << "cockpit depth (" << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << ", " << label << "): cockpit interior mae " << interior_depth.mae << " p99 " << interior_depth.p99
              << " (0034: mae " << interior_masked.mae << " p99 " << interior_masked.p99 << ", "
              << interior_depth.pixels << " px); every cockpit pixel mae " << cockpit_depth.mae << " p99 "
              << cockpit_depth.p99 << " (0034: mae " << cockpit_masked.mae << " p99 " << cockpit_masked.p99
              << "); the world mae " << world_depth.mae << " (0034: " << world_masked.mae << "); counted "
              << counters->depth_pixels.load() << " px with depth, " << counters->depth_fallback_pixels.load()
              << " without" << std::endl;
    require(interior_depth.pixels > 1000, "cockpit depth: the scene has no cockpit interior");
    require(interior_depth.mae <= 1.5 && interior_depth.p99 <= 6,
        "cockpit depth: the cockpit's interior is not the true middle frame");
    // (Much closer with a flow that misses the cockpit's parallax; on the
    // optical-flow engine 0034 can be close already for a head turn.)
    require(interior_depth.mae <= interior_masked.mae + 0.01,
        "cockpit depth: the cockpit's interior is further from the middle frame than 0034's");
    require(cockpit_depth.mae <= cockpit_masked.mae, "cockpit depth: the cockpit is further from the middle frame");
    require(world_depth.mae <= world_masked.mae * 1.02 + 0.01, "cockpit depth: the world is worse");
}

void test_cockpit_depth_composition(D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    // R68's normal lean: 0.3 m/s, a pair in 2X at 90 Hz (22.2 ms): 6.7 mm.
    test_cockpit_depth_motion(fixture, backend, "lean 0.3 m/s", 0.0F, 0.0F, 0.3F * 2.0F / 90.0F);
    // A head turn at 100 deg/s about a neck 9 cm behind the eyes: 2.2 deg
    // and, at the eyes, 3.5 mm a pair.
    test_cockpit_depth_motion(fixture, backend, "yaw 100 deg/s, neck pivot",
        100.0F * 3.14159265F / 180.0F * 2.0F / 90.0F, 0.09F, 0.0F);
}

// DCS Control (0035): the cockpit depth's GPU cost on hardware at a headset's
// eye image (XRFG_TEST_COCKPIT_DEPTH_BENCH). Two synthesizers on the same
// frames, interleaved pair by pair: the masks alone (0034) and the masks with
// depth; a head leaning at 0.3 m/s (2X at 90 Hz), 46 px per degree at the
// centre, a cockpit covering about half of each eye, mask and depth texels
// of 18 px (the periphery's /2 at 5424 px). The composition's time includes
// the resample (and the depth's), as the layer logs it.
void bench_cockpit_depth_composition(D3D12WarpFixture& fixture, UINT width, UINT height) {
    constexpr UINT kFrames = 3;
    constexpr int kPairs = 240;
    constexpr UINT kDivisor = 18;
    const float tan_x = float(width) * 0.5F / 2636.0F;
    const float tan_y = float(height) * 0.5F / 2636.0F;
    const auto pair = cockpit_depth_cameras(0.0F, 0.0F, 0.3F * 2.0F / 90.0F, tan_x, tan_y);
    // Frames A, B, A: every pair moves the head the same distance.
    const std::array<const ReprojectionViews*, kFrames> cameras{&pair[0], &pair[1], &pair[0]};
    std::array<CockpitDepthScene, kFrames> scenes{};
    scenes[0] = cockpit_depth_scene(width, height, pair[0], -0.45F, 0.05F);
    scenes[1] = cockpit_depth_scene(width, height, pair[1], -0.45F, 0.05F);
    scenes[2] = scenes[0];
    struct Pipeline {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 1> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, kFrames> masks{};
        std::vector<std::uint64_t> composition;
    };
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    std::array<Pipeline, 2> pipelines{};
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            upload_pattern(fixture, pipeline.sources[frame].Get(), scenes[frame].image);
            pipeline.masks[frame] = make_cockpit_depth_frame(
                fixture, width, height, scenes[frame], kDivisor, *cameras[frame], index == 1, counters);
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
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "depth bench: history");
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.cockpit_mask = true;
        options.cockpit_depth = index == 1;
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "depth bench: synthesizer");
    }
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (UINT index = 0; index < pipelines.size(); ++index) {
            Pipeline& pipeline = pipelines[index];
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "depth bench: capture");
            pipeline.synthesizer->set_cockpit_mask(pipeline.masks[slot]);
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, *cameras[slot], 0, &ticket)
                : pipeline.synthesizer->submit_pair(capture, *cameras[slot], *cameras[slot], 0,
                      static_cast<std::uint32_t>(frame % 2), &ticket, std::nullopt, {}, false, 0.5F);
            require(operation_succeeded(submitted), "depth bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "depth bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) continue;
                pipeline.composition.push_back(timing.composition_microseconds);
            }
        }
    }
    require(operation_succeeded(pipelines[0].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[1].synthesizer->wait_for_idle()), "depth bench: idle");
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    const std::uint64_t masked = median(pipelines[0].composition);
    const std::uint64_t depth = median(pipelines[1].composition);
    const double share = double(counters->depth_pixels.load()) /
        double(std::max<std::uint64_t>(1, counters->depth_pairs.load())) / (2.0 * width * height);
    std::cout << "cockpit depth bench " << width << "x" << height << " x2: composition median " << masked
              << " us with the masks alone, " << depth << " us with depth (" << (std::int64_t(depth) - std::int64_t(masked))
              << " us; " << pipelines[0].composition.size() << "/" << pipelines[1].composition.size()
              << " pairs timed); depth pairs " << counters->depth_pairs.load() << ", " << int(share * 100.0 + 0.5)
              << " % of the pixels masked with depth" << std::endl;
}

// DCS Control (0034): the moving focus edge. A still, textured world under
// Quad Views' focus inset (brighter here), which the gaze moved 12 px right
// and 6 px down between the two captures: a brightness edge that moves while
// nothing in the scene does. With both frames' insets given (as the cockpit
// mask's focus views carry them) the flow's confidence is lowered within 3 %
// of the width of both edges: there the composition comes no further from
// the two frames at the very pixel than without, and everywhere else it is
// byte for byte the composition without them. Without one frame's inset, or
// with insets that did not move, nothing changes at all.
void test_focus_edge_band(D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr UINT width = 320, height = 240;
    const ReprojectionViews views = make_reprojection_views();
    struct Inset {
        int left, top, right, bottom; // pixel edges
    };
    const Inset inset_a{100, 70, 200, 160};
    const Inset inset_b{112, 76, 212, 166};
    const auto scene = [&](const Inset& inset) {
        StereoPattern image;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            auto& bytes = image[eye];
            bytes.resize(static_cast<std::size_t>(width) * height * kBytesPerPixel);
            for (UINT y = 0; y < height; ++y) {
                for (UINT x = 0; x < width; ++x) {
                    auto texel = occlusion_texture(double(x), double(y), 0);
                    const bool inside = int(x) >= inset.left && int(x) < inset.right && int(y) >= inset.top &&
                        int(y) < inset.bottom;
                    if (inside) {
                        for (auto& c : texel) c = static_cast<std::uint8_t>(std::min(255, int(c) + 40));
                    }
                    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
                    bytes[i] = texel[0];
                    bytes[i + 1] = texel[1];
                    bytes[i + 2] = texel[2];
                    bytes[i + 3] = 255;
                }
            }
        }
        return image;
    };
    const auto previous = scene(inset_a);
    const auto current = scene(inset_b);
    const auto tangents_of = [&](const Inset& inset, UINT eye) {
        const auto& fov = views[eye].fov;
        const float left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const float up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        return std::array<float, 4>{left + (right - left) * float(inset.left) / float(width),
            left + (right - left) * float(inset.right) / float(width),
            up + (down - up) * float(inset.top) / float(height),
            up + (down - up) * float(inset.bottom) / float(height)};
    };
    // No cockpit in view: an empty mask, carrying the insets.
    const auto frame_with = [&](const Inset* inset) {
        auto frame = make_cockpit_mask_frame(fixture, width, height, {}, 2, views);
        for (UINT eye = 0; eye < kEyeCount && inset != nullptr; ++eye) {
            frame->focus[eye].valid = true;
            frame->focus[eye].fov_tan = tangents_of(*inset, eye);
        }
        return frame;
    };
    const xrfg::D3D12NvidiaOpticalFlowOptions options{};
    const auto run = [&](std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames) {
        return synthesize_nvidia_pair(fixture, previous, current, width, height, options, frames, backend);
    };
    const auto without = run({frame_with(nullptr), frame_with(nullptr)});
    const auto with = run({frame_with(&inset_a), frame_with(&inset_b)});
    require(run({frame_with(nullptr), frame_with(&inset_b)}) == without,
        "focus band: one frame's inset alone changes the composition");
    require(run({frame_with(&inset_b), frame_with(&inset_b)}) == without,
        "focus band: an inset that did not move changes the composition");
    // The band: within 3 % of the width (9.6 px) of either outline, and the
    // mask's cell (4 px) beyond, where its texel may reach.
    const float reach = xrfg::kFocusBandFraction * float(width) + 6.0F;
    const auto outline_distance = [](const Inset& inset, float x, float y) {
        const float cx = 0.5F * float(inset.left + inset.right), cy = 0.5F * float(inset.top + inset.bottom);
        const float qx = std::abs(x - cx) - 0.5F * float(inset.right - inset.left);
        const float qy = std::abs(y - cy) - 0.5F * float(inset.bottom - inset.top);
        const float outside = std::sqrt(std::max(qx, 0.0F) * std::max(qx, 0.0F) + std::max(qy, 0.0F) * std::max(qy, 0.0F));
        return outside + std::abs(std::min(std::max(qx, qy), 0.0F));
    };
    std::vector<std::uint8_t> band(static_cast<std::size_t>(width) * height, 0), away(band.size(), 0);
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const float px = float(x) + 0.5F, py = float(y) + 0.5F;
            const float distance = std::min(outline_distance(inset_a, px, py), outline_distance(inset_b, px, py));
            band[static_cast<std::size_t>(y) * width + x] = distance <= reach ? 1 : 0;
            away[static_cast<std::size_t>(y) * width + x] = distance > reach ? 1 : 0;
        }
    }
    const StereoPattern same_pixel = midpoint_pattern(previous, current);
    const double band_with = masked_mae(with, same_pixel, width, height, band);
    const double band_without = masked_mae(without, same_pixel, width, height, band);
    int away_worst = 0;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        for (std::size_t at = 0; at < away.size(); ++at) {
            if (away[at] == 0) continue;
            for (UINT c = 0; c < 3; ++c) {
                away_worst = std::max(away_worst,
                    std::abs(int(with[eye][at * kBytesPerPixel + c]) - int(without[eye][at * kBytesPerPixel + c])));
            }
        }
    }
    std::cout << "focus band (" << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << "): about the moving edge, from the same pixel mae " << band_with << " (without the insets "
              << band_without << "); away from it, against without, worst " << away_worst << std::endl;
    require(away_worst == 0, "focus band: the composition changed away from the moving edge");
    require(band_with <= band_without + 1.0e-9, "focus band: the moving edge is composed further from the frames");
}

// Bare views (D3D12ReprojectionView::bare_eye) of the two eyes in the order right, left: their cockpit masks and depth
// are those of their own eyes, whatever slice they lie on, on wide and focus images alike; and no focus edge is
// looked for inside them, though the frames name a moving one: they are made as without it.
void test_bare_views(D3D12WarpFixture& fixture,
    xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx) {
    constexpr UINT width = 320, height = 240, divisor = 2;
    const auto cameras = cockpit_depth_cameras(0.0F, 0.0F, 0.3F * 2.0F / 90.0F);
    const std::array<CockpitDepthScene, 2> scenes{
        cockpit_depth_scene(width, height, cameras[0]), cockpit_depth_scene(width, height, cameras[1])};
    const std::array<StereoPattern, 2> images{
        StereoPattern{scenes[0].image[1], scenes[0].image[0]}, StereoPattern{scenes[1].image[1], scenes[1].image[0]}};
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    // `swapped`: the frames name the eyes by the slices they lie on here. `insets`: they name each eye's focus image
    // too, moved between the two.
    const auto run = [&](bool depth, bool swapped, bool insets, std::optional<bool> marked_focus) {
        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames;
        std::array<ReprojectionViews, 2> views;
        for (std::size_t which = 0; which < frames.size(); ++which) {
            frames[which] = make_cockpit_depth_frame(
                fixture, width, height, scenes[which], divisor, cameras[which], depth, counters);
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                const float inset = 0.02F * static_cast<float>(which);
                frames[which]->focus[eye].valid = insets;
                frames[which]->focus[eye].fov_tan = {-0.1F + inset, 0.1F + inset, 0.1F, -0.1F};
            }
            if (swapped) {
                std::swap(frames[which]->views[0], frames[which]->views[1]);
                std::swap(frames[which]->depth_views[0], frames[which]->depth_views[1]);
            }
            views[which] = {cameras[which][1], cameras[which][0]};
            for (std::size_t slice = 0; slice < views[which].size() && marked_focus; ++slice) {
                xrfg::mark_bare_view(views[which][slice], (*marked_focus ? 3U : 1U) - slice, 4);
            }
        }
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.cockpit_depth = depth;
        return synthesize_nvidia_pair(
            fixture, images[0], images[1], width, height, options, frames, backend, true, &views[0], &views[1]);
    };
    for (const bool depth : {false, true}) {
        const StereoPattern expected = run(depth, true, false, std::nullopt);
        require(run(depth, false, false, std::nullopt) != expected,
            "bare views: the eyes' masks are alike, this proves nothing");
        require(counters->focus_band_eyes.load() == 0, "bare views: a focus edge without one in the frames");
        static_cast<void>(run(depth, true, true, std::nullopt));
        require(counters->focus_band_eyes.load() != 0, "bare views: no focus edge to look for");
        counters->focus_band_eyes = 0;
        for (const bool focus : {false, true}) {
            const StereoPattern made = run(depth, false, true, focus);
            require(counters->focus_band_eyes.load() == 0, "bare views: a focus edge is looked for inside a bare image");
            require(made == expected, depth ? "bare views: a view reads the other eye's cockpit depth"
                                            : "bare views: a view reads the other eye's cockpit mask");
        }
    }
    std::cout << "bare views (" << (backend == xrfg::D3D12OpticalFlowBackend::nvidia ? "NVIDIA" : "FidelityFX")
              << "): each its own eye's cockpit mask and depth, no focus edge inside\n";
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
// edges followed), for each preset and with and without the bidirectional
// flow; then the Fast/Medium controls above. Level 1 must stay within 2 % of
// level 0 everywhere (the engine is deterministic here; the allowance is for
// the few scenes where the followed vector is a hair worse).
// DCS Control (0031): each level without a mask and with one: the still
// canopy frame and HUD box (the scene a cockpit is) masked as the engine
// module masks it (blocks of 8 px, about its periphery mask's texel on a
// headset's eye image), the other scenes and the controls with a mask bound
// that covers nothing (a cockpit out of view). An empty mask changes nothing;
// the masked cockpit scene is no worse than unmasked at any level, and its
// cockpit pixels are the still frame.
// DCS Control (0057): levels 2 and 3 (the occlusion choice) are gone.
void run_nvidia_occlusion_controls() {
    D3D12WarpFixture fixture(true);
    constexpr UINT width = 1024, height = 768;
    constexpr UINT kMaskDivisor = 8;
    constexpr std::uint32_t kLevels = 2;
    const auto preset_name = [](xrfg::D3D12NvidiaPerformancePreset preset) {
        return preset == xrfg::D3D12NvidiaPerformancePreset::fast ? "fast" : "medium";
    };
    const ReprojectionViews mask_views = make_reprojection_views();
    const auto empty_mask = make_cockpit_mask_frame(fixture, width, height, {}, kMaskDivisor, mask_views);
    for (int kind = 0; kind < static_cast<int>(kOcclusionMotions.size()); ++kind) {
        const auto previous = occlusion_scene(width, height, kind, 0);
        const auto middle = occlusion_scene(width, height, kind, 1);
        const auto current = occlusion_scene(width, height, kind, 2);
        const auto edges = occlusion_edge_mask(kind, width, height);
        const std::string name = kOcclusionMotions[static_cast<std::size_t>(kind)].name;
        // The cockpit: the still foreground of the canopy scene; elsewhere
        // nothing (a mask is bound, but covers nothing).
        const bool cockpit_scene = name == "still_frame_moving_world";
        const auto mask = cockpit_scene
            ? make_cockpit_mask_frame(fixture, width, height, previous.foreground, kMaskDivisor, mask_views)
            : empty_mask;
        // The world within 24 px of the cockpit, where its flow is unsure.
        std::vector<std::uint8_t> beside(previous.foreground.size(), 0);
        if (cockpit_scene) {
            for (int y = 0; y < static_cast<int>(height); ++y) {
                for (int x = 0; x < static_cast<int>(width); ++x) {
                    if (previous.foreground[static_cast<std::size_t>(y) * width + x] != 0) continue;
                    bool close = false;
                    for (int d = -24; d <= 24 && !close; d += 2) {
                        for (int e = -24; e <= 24 && !close; e += 2) {
                            const int sx = x + d, sy = y + e;
                            close = sx >= 0 && sy >= 0 && sx < static_cast<int>(width) &&
                                sy < static_cast<int>(height) &&
                                previous.foreground[static_cast<std::size_t>(sy) * width + sx] != 0;
                        }
                    }
                    beside[static_cast<std::size_t>(y) * width + x] = close ? 1 : 0;
                }
            }
        }
        for (auto preset : {xrfg::D3D12NvidiaPerformancePreset::medium,
                            xrfg::D3D12NvidiaPerformancePreset::fast}) {
            for (bool bidirectional : {false, true}) {
                // [masked][level]
                std::array<std::array<double, kLevels>, 2> mae{}, edge{}, still{}, beside_world{};
                for (int masked = 0; masked < 2; ++masked) {
                    for (std::uint32_t level = 0; level < kLevels; ++level) {
                        xrfg::D3D12NvidiaOpticalFlowOptions options;
                        options.preset = preset;
                        options.bidirectional = bidirectional;
                        options.occlusion_aware = level;
                        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames{};
                        if (masked != 0) frames = {mask, mask};
                        const auto image = synthesize_nvidia_pair(
                            fixture, previous.image, current.image, width, height, options, frames);
                        mae[masked][level] = masked_mae(image, middle.image, width, height, {});
                        edge[masked][level] = masked_mae(image, middle.image, width, height, edges);
                        if (cockpit_scene) {
                            still[masked][level] =
                                masked_mae(image, middle.image, width, height, previous.foreground);
                            beside_world[masked][level] = masked_mae(image, middle.image, width, height, beside);
                        }
                    }
                }
                for (int masked = 0; masked < 2; ++masked) {
                    std::cout << "occlusion scene=" << name << " preset=" << preset_name(preset)
                              << " bidirectional=" << bidirectional
                              << (masked ? (cockpit_scene ? " mask=cockpit" : " mask=empty") : " mask=none")
                              << " L0-L1 mae " << mae[masked][0] << " / " << mae[masked][1] << " edge_mae "
                              << edge[masked][0] << " / " << edge[masked][1];
                    if (cockpit_scene) {
                        std::cout << " cockpit_mae " << still[masked][0] << " / " << still[masked][1]
                                  << " beside_mae " << beside_world[masked][0] << " / " << beside_world[masked][1];
                    }
                    std::cout << std::endl;
                }
                require(mae[0][1] <= mae[0][0] * 1.02 + 0.01 && edge[0][1] <= edge[0][0] * 1.02 + 0.05,
                    "moving-edge following is worse on " + name);
                if (!cockpit_scene) {
                    for (std::uint32_t level = 0; level < kLevels; ++level) {
                        require(mae[1][level] == mae[0][level],
                            "an empty mask changes level " + std::to_string(level) + " on " + name);
                    }
                } else {
                    for (std::uint32_t level = 0; level < kLevels; ++level) {
                        require(mae[1][level] <= mae[0][level] * 1.02 + 0.01,
                            "the cockpit mask is worse at level " + std::to_string(level));
                        require(still[1][level] <= 0.5,
                            "masked cockpit pixels are not the still frame at level " + std::to_string(level));
                    }
                }
            }
        }
    }
    constexpr UINT control_width = 1342, control_height = 1464;
    const auto control_empty_mask =
        make_cockpit_mask_frame(fixture, control_width, control_height, {}, kMaskDivisor, mask_views);
    for (int kind = 0; kind < 4; ++kind) {
        const auto a = fast_control_pattern(control_width, control_height, 0, kind);
        const auto b = fast_control_pattern(control_width, control_height, 24, kind);
        const auto expected = fast_control_pattern(control_width, control_height, 12, kind);
        for (auto preset : {xrfg::D3D12NvidiaPerformancePreset::fast,
                            xrfg::D3D12NvidiaPerformancePreset::medium}) {
            std::array<std::array<double, kLevels>, 2> mae{};
            std::array<std::array<std::size_t, kLevels>, 2> changed{};
            for (int masked = 0; masked < 2; ++masked) {
                for (std::uint32_t level = 0; level < kLevels; ++level) {
                    xrfg::D3D12NvidiaOpticalFlowOptions options;
                    options.preset = preset;
                    options.occlusion_aware = level;
                    std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames{};
                    if (masked != 0) frames = {control_empty_mask, control_empty_mask};
                    const auto image = synthesize_nvidia_pair(
                        fixture, a, b, control_width, control_height, options, frames);
                    mae[masked][level] = masked_mae(image, expected, control_width, control_height, {});
                    for (UINT eye = 0; eye < 2; ++eye) for (UINT y = 32; y + 32 < control_height; ++y)
                        for (UINT x = 32; x + 32 < control_width; ++x) {
                            const auto i = (static_cast<std::size_t>(y) * control_width + x) * 4;
                            if (a[eye][i] != b[eye][i] || b[eye][i] != expected[eye][i]) continue;
                            changed[masked][level] += std::abs(int(image[eye][i]) - int(expected[eye][i])) > 2;
                        }
                }
            }
            for (int masked = 0; masked < 2; ++masked) {
                std::cout << "control kind=" << kind << " preset=" << preset_name(preset)
                          << (masked ? " mask=empty" : " mask=none") << " L0-L1 mae " << mae[masked][0]
                          << " / " << mae[masked][1] << " stationary_changed " << changed[masked][0] << " / "
                          << changed[masked][1] << std::endl;
            }
            require(mae[0][1] <= mae[0][0] * 1.02 + 0.01,
                "moving-edge following is worse on control kind " + std::to_string(kind));
            require(mae[1][0] == mae[0][0] && mae[1][1] == mae[0][1],
                "an empty mask changes control kind " + std::to_string(kind));
            if (preset == xrfg::D3D12NvidiaPerformancePreset::fast && kind == 0) {
                require(changed[0][1] == 0,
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
// DCS Control (0031): with `with_mask`, both at `level`, the second with a
// cockpit mask bound (the roll's still frame bars, blocks of 8 px as the
// engine module's periphery mask is to a headset's eye image; the objects'
// scene a mask that covers nothing), two frames alternating so the previous
// frame's mask is resampled too: the mask's own cost.
void bench_occlusion_composition(D3D12WarpFixture& fixture, UINT width, UINT height, int scene,
    std::uint32_t level, bool with_mask = false) {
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
        options.occlusion_aware = index == 1 || with_mask ? level : 0U;
        options.cockpit_mask = with_mask; // DCS Control (0031)
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    kFormat, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "occlusion bench: synthesizer");
    }
    const ReprojectionViews views = make_reprojection_views();
    std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> masks{};
    if (with_mask) {
        std::vector<std::uint8_t> cockpit(static_cast<std::size_t>(width) * height, 0);
        for (UINT y = 0; y < height && scene == 0; ++y) {
            for (UINT x = 0; x < width; ++x) {
                cockpit[static_cast<std::size_t>(y) * width + x] =
                    (x >= width / 3 && x < width / 3 + 40) || (y >= height * 3 / 4 && y < height * 3 / 4 + 36);
            }
        }
        for (auto& mask : masks) mask = make_cockpit_mask_frame(fixture, width, height, cockpit, 8, views);
    }
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (UINT index = 0; index < pipelines.size(); ++index) {
            Pipeline& pipeline = pipelines[index];
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "occlusion bench: capture");
            if (with_mask && index == 1) {
                pipeline.synthesizer->set_cockpit_mask(masks[static_cast<std::size_t>(frame) % 2U]);
            }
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
    std::cout << "occlusion bench " << (scene == 0 ? "roll" : "objects") << " level " << level
              << (with_mask ? (scene == 0 ? " mask off/on (cockpit)" : " mask off/on (empty)") : "") << ' '
              << width << "x" << height
              << " x2 eyes: composition median off " << median(pipelines[0].composition) << " us, on "
              << median(pipelines[1].composition) << " us (" << pipelines[1].composition.size()
              << " pairs); whole pair median off " << median(pipelines[0].total) << " us, on "
              << median(pipelines[1].total) << " us" << std::endl;
}

// DCS Control (0036): DCS's motion vectors on the composition, against the true
// middle frame. Every scene is drawn exactly at the previous capture (s = 0),
// the current one (s = 1) and halfway (the truth), from layers that move
// rigidly (a roll about the image centre and a translation, both linear in s);
// the opaque layers are what DCS's G-buffer holds: the current frame's MVs (at
// the render resolution, `divisor` output pixels a texel: the front opaque
// layer's motion from the current frame to the previous one at the texel's
// centre, in render pixels) and its class (DCS's stencil composition, bit 7
// the sky). The transparent layers (smoke, a HUD) have no MVs, as the
// particles, glass and HUD DCS draws after the G-buffer. Each scene is composed
// three ways: the optical flow alone ([ofxr] dcs_motion off: the composition
// as before), the MVs without any check (XRFG_TEST_DCS_MOTION_ONLY), and the
// MVs with their checks and the flow behind them (the shipping composition).
struct DcsMotionLayer {
    int texture;      // occlusion_texture's layer
    double scale;     // texture coordinates per pixel
    double roll;      // radians at s = 1, about the image centre
    double dx, dy;    // pixels at s = 1
    int shape;
    std::uint8_t klass;
    double alpha;     // 1 opaque; below, a transparent overlay without MVs
    bool opaque;      // in the G-buffer (has MVs and a class)
    std::array<double, 3> tint;
    // DCS Control (0104): above 0, the layer's colour as stored (sRGB bytes)
    // taken to linear light, times this, and encoded again: a night scene's
    // levels (a sky near 0.002, a grey aircraft 0.02-0.06 in linear light).
    double linear_scale{0.0};
};

struct DcsMotionScene {
    std::vector<DcsMotionLayer> layers; // front first
    UINT divisor{2};
    // DCS Control (0104): the cockpit mask both frames carry (output pixels,
    // 1 the cockpit; empty: none), at the mask's 8 pixels a texel.
    std::vector<std::uint8_t> cockpit;
};

// Coverage of layer shape `shape` at texture point (u, v) of an image `w` x `h`.
double dcs_motion_cover(int shape, double u, double v, double w, double h) {
    switch (shape) {
    case 1: { // power lines (two, slightly sloped) and three pylons
        const double line1 = h * 0.30 + 0.05 * (u - w * 0.5);
        const double line2 = h * 0.52 - 0.03 * (u - w * 0.5);
        const double pylon = std::fmod(u + 1000.0, 180.0);
        return std::abs(v - line1) < 1.1 || std::abs(v - line2) < 0.9 ||
                (pylon >= 70.0 && pylon < 74.0 && v > h * 0.28 && v < h * 0.85)
            ? 1.0 : 0.0;
    }
    case 2: // an aircraft-sized box
        return u >= w * 0.3 && u < w * 0.3 + 120.0 && v >= h / 3.0 && v < h / 3.0 + 100.0 ? 1.0 : 0.0;
    case 3: { // a smoke puff: soft
        const double r = std::hypot(u - w * 0.55, v - h * 0.5) / 80.0;
        return r < 1.0 ? (1.0 - r * r) : 0.0;
    }
    case 4: { // HUD symbology: a box outline and a cross, 2 px strokes
        const bool box = u >= w * 0.18 && u < w * 0.45 && v >= h * 0.18 && v < h * 0.36 &&
            (u < w * 0.18 + 2.0 || u >= w * 0.45 - 2.0 || v < h * 0.18 + 2.0 || v >= h * 0.36 - 2.0);
        const bool cross = (std::abs(u - w * 0.7) < 1.0 && std::abs(v - h * 0.7) < 24.0) ||
            (std::abs(v - h * 0.7) < 1.0 && std::abs(u - w * 0.7) < 24.0);
        return box || cross ? 1.0 : 0.0;
    }
    case 5: // terrain below a horizon
        return v > h * 0.62 + 0.1 * (u - w * 0.5) ? 1.0 : 0.0;
    case 7: // DCS Control (0104): a contrail behind the box of shape 2, fading
        return u >= w * 0.3 - 160.0 && u < w * 0.3 && v >= h / 3.0 + 40.0 && v < h / 3.0 + 58.0
            ? 0.3 + 0.7 * (u - (w * 0.3 - 160.0)) / 160.0 : 0.0;
    case 6: // DCS Control (0104): a cockpit sill and a canopy post
        return (v >= 302.0 && v < 330.0) || (u >= 402.0 && u < 418.0 && v >= 60.0 && v < 302.0) ? 1.0 : 0.0;
    default:
        return 1.0;
    }
}

std::array<double, 2> dcs_motion_texture_point(const DcsMotionLayer& layer, double x, double y, double s,
    double w, double h) {
    const double a = -layer.roll * s;
    const double px = x - w * 0.5 - layer.dx * s;
    const double py = y - h * 0.5 - layer.dy * s;
    return {std::cos(a) * px - std::sin(a) * py + w * 0.5, std::sin(a) * px + std::cos(a) * py + h * 0.5};
}

std::array<double, 3> dcs_motion_layer_colour(const DcsMotionLayer& layer, double u, double v) {
    const auto texel = occlusion_texture(u * layer.scale, v * layer.scale, layer.texture);
    std::array<double, 3> colour{texel[0] * layer.tint[0], texel[1] * layer.tint[1], texel[2] * layer.tint[2]};
    if (layer.linear_scale > 0.0) { // DCS Control (0104)
        for (double& c : colour) {
            const double v = std::clamp(c / 255.0, 0.0, 1.0);
            const double linear = (v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4)) * layer.linear_scale;
            c = 255.0 * (linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055);
        }
    }
    return colour;
}

// The image at instant s (both eyes alike), and per pixel which layer is in
// front (opaque or not), for the error regions.
struct DcsMotionFrame {
    StereoPattern image;
    std::vector<std::int8_t> front;
};

DcsMotionFrame dcs_motion_frame(const DcsMotionScene& scene, UINT width, UINT height, double s) {
    DcsMotionFrame frame;
    frame.front.assign(static_cast<std::size_t>(width) * height, -1);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(width) * height * kBytesPerPixel);
    const double w = width, h = height;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const double cx = x + 0.5, cy = y + 0.5;
            std::array<double, 3> colour{0.0, 0.0, 0.0};
            std::size_t base = scene.layers.size();
            for (std::size_t index = 0; index < scene.layers.size(); ++index) {
                const DcsMotionLayer& layer = scene.layers[index];
                if (!layer.opaque) continue;
                const auto uv = dcs_motion_texture_point(layer, cx, cy, s, w, h);
                if (dcs_motion_cover(layer.shape, uv[0], uv[1], w, h) > 0.5) {
                    colour = dcs_motion_layer_colour(layer, uv[0], uv[1]);
                    base = index;
                    break;
                }
            }
            std::int8_t front = static_cast<std::int8_t>(base);
            for (std::size_t index = base; index-- > 0;) {
                const DcsMotionLayer& layer = scene.layers[index];
                if (layer.opaque) continue;
                const auto uv = dcs_motion_texture_point(layer, cx, cy, s, w, h);
                const double cover = dcs_motion_cover(layer.shape, uv[0], uv[1], w, h) * layer.alpha;
                if (cover > 0.0) {
                    const auto overlay = dcs_motion_layer_colour(layer, uv[0], uv[1]);
                    for (int c = 0; c < 3; ++c) colour[c] += (overlay[c] - colour[c]) * cover;
                    front = static_cast<std::int8_t>(index);
                }
            }
            frame.front[static_cast<std::size_t>(y) * width + x] = front;
            const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
            for (int c = 0; c < 3; ++c) {
                bytes[i + c] = static_cast<std::uint8_t>(std::clamp(colour[c], 0.0, 255.0) + 0.5);
            }
            bytes[i + 3] = 255;
        }
    }
    for (UINT eye = 0; eye < kEyeCount; ++eye) frame.image[eye] = bytes;
    return frame;
}

std::uint16_t dcs_motion_half(float value) {
    return value < 0.0F ? static_cast<std::uint16_t>(0x8000U | depth_test_half(-value)) : depth_test_half(value);
}

// Where texture point (u, v) of `layer` is drawn at instant s.
std::array<double, 2> dcs_motion_screen_point(const DcsMotionLayer& layer, double u, double v, double s,
    double w, double h) {
    const double a = layer.roll * s;
    const double px = u - w * 0.5, py = v - h * 0.5;
    return {std::cos(a) * px - std::sin(a) * py + w * 0.5 + layer.dx * s,
        std::sin(a) * px + std::cos(a) * py + h * 0.5 + layer.dy * s};
}

// The current frame's mask frame (no cockpit) with its MVs and classes as the
// consumer hands them on: both eyes side by side at the render resolution,
// pointing at `previous_display_time`. The current frame is the scene at
// instant `from`, the previous one at `to`.
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> make_dcs_motion_frame(D3D12WarpFixture& fixture,
    const DcsMotionScene& scene, UINT width, UINT height, const ReprojectionViews& views, std::int64_t display_time,
    std::int64_t previous_display_time, bool with_motion,
    const std::shared_ptr<xrfg::CockpitMaskPairCounters>& counters = {}, double from = 1.0, double to = 0.0) {
    auto frame = make_cockpit_mask_frame(fixture, width, height, scene.cockpit, 8, views); // 0104: its cockpit
    frame->display_time = display_time;
    frame->counters = counters;
    if (!with_motion) {
        return frame;
    }
    const UINT d = scene.divisor;
    const UINT rw = width / d, rh = height / d;
    std::vector<std::uint8_t> motion(static_cast<std::size_t>(rw) * kEyeCount * rh * 4U, 0);
    std::vector<std::uint8_t> classes(static_cast<std::size_t>(rw) * kEyeCount * rh, 0);
    const double w = width, h = height;
    for (UINT j = 0; j < rh; ++j) {
        for (UINT i = 0; i < rw; ++i) {
            const double x = (i + 0.5) * d, y = (j + 0.5) * d;
            float mx = 0.0F, my = 0.0F;
            std::uint8_t klass = 7;
            for (const DcsMotionLayer& layer : scene.layers) {
                if (!layer.opaque) continue;
                const auto uv = dcs_motion_texture_point(layer, x, y, from, w, h);
                if (dcs_motion_cover(layer.shape, uv[0], uv[1], w, h) > 0.5) {
                    const auto then = dcs_motion_screen_point(layer, uv[0], uv[1], to, w, h);
                    mx = static_cast<float>((then[0] - x) / d);
                    my = static_cast<float>((then[1] - y) / d);
                    klass = layer.klass;
                    break;
                }
            }
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                const std::size_t texel = static_cast<std::size_t>(j) * rw * kEyeCount + eye * rw + i;
                const std::uint16_t hx = dcs_motion_half(mx), hy = dcs_motion_half(my);
                std::memcpy(&motion[texel * 4U], &hx, 2);
                std::memcpy(&motion[texel * 4U + 2U], &hy, 2);
                classes[texel] = klass;
            }
        }
    }
    frame->motion_texture =
        upload_depth_test_texture(fixture, rw * kEyeCount, rh, DXGI_FORMAT_R16G16_FLOAT, 4, motion);
    frame->motion_class_texture = upload_depth_test_texture(fixture, rw * kEyeCount, rh, DXGI_FORMAT_R8_UINT, 1, classes);
    frame->motion = true;
    frame->motion_class = true;
    frame->motion_previous_display_time = previous_display_time;
    frame->motion_slot_flags = 0x80U | 0x40U | 0x3U;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        auto& view = frame->motion_views[eye];
        view.valid = true;
        view.x = eye * rw;
        view.y = 0;
        view.width = rw;
        view.height = rh;
        view.fov_tan = {std::tan(fov.angle_left), std::tan(fov.angle_right), std::tan(fov.angle_up),
            std::tan(fov.angle_down)};
    }
    return frame;
}

struct DcsMotionEnvironment {
    DcsMotionEnvironment(const char* only, const char* sky) {
        SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_ONLY", only);
        SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_SKY", sky);
    }
    ~DcsMotionEnvironment() {
        SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_ONLY", nullptr);
        SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_SKY", nullptr);
    }
};

// DCS Control (0104): the quality options of each scene's fourth and fifth
// composition: XRFG_TEST_FG_QUALITY=<bits>, all of them by default.
std::uint32_t dcs_motion_quality() {
    std::uint32_t quality = xrfg::kFgQualityAll;
    if (char bits[32]{}; GetEnvironmentVariableA("XRFG_TEST_FG_QUALITY", bits, sizeof(bits)) != 0) {
        quality = static_cast<std::uint32_t>(std::strtoul(bits, nullptr, 0));
    }
    return quality;
}

void run_dcs_motion_scene(D3D12WarpFixture& fixture, const char* name, const DcsMotionScene& scene,
    const std::vector<std::pair<const char*, std::function<bool(UINT, UINT)>>>& regions,
    const std::function<void(const std::vector<std::array<DepthTestError, 5>>&)>& judge,
    const char* sky = nullptr,
    // DCS Control (0104): an sRGB view (a periphery swapchain's: the frames
    // read in linear light); XRFG_TEST_SRGB_VIEW=1 gives every scene one.
    DXGI_FORMAT view_format = kFormat) {
    constexpr UINT width = 640, height = 480;
    if (GetEnvironmentVariableA("XRFG_TEST_SRGB_VIEW", nullptr, 0) != 0) {
        view_format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    }
    // DCS Control (0104): a fourth composition, the shipping one with the
    // quality options (XRFG_TEST_FG_QUALITY=<bits>, all of them by default).
    const std::uint32_t quality = dcs_motion_quality();

    const ReprojectionViews views = make_reprojection_views();
    const DcsMotionFrame a = dcs_motion_frame(scene, width, height, 0.0);
    const DcsMotionFrame b = dcs_motion_frame(scene, width, height, 1.0);
    const DcsMotionFrame truth = dcs_motion_frame(scene, width, height, 0.5);
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    const auto run = [&](bool session, std::int64_t points_at, bool with_motion, const char* only,
                         std::uint32_t fg_quality = 0U, bool foveated = false) {
        DcsMotionEnvironment environment(only, sky);
        xrfg::D3D12NvidiaOpticalFlowOptions session_options = options;
        session_options.dcs_motion = session;
        session_options.fg_quality = fg_quality; // DCS Control (0104)
        session_options.foveated_layers = foveated; // DCS Control (0141)
        const auto previous = make_dcs_motion_frame(fixture, scene, width, height, views, 1000, 0, false, counters);
        const auto current =
            make_dcs_motion_frame(fixture, scene, width, height, views, 2000, points_at, with_motion, counters);
        return synthesize_nvidia_pair(fixture, a.image, b.image, width, height, session_options, {previous, current},
            xrfg::D3D12OpticalFlowBackend::nvidia, true, nullptr, nullptr, view_format);
    };
    const StereoPattern flow = run(false, 1000, true, nullptr);
    // Without MVs that hold for the pair: the composition as before, byte for byte.
    require(run(true, 999, true, nullptr) == flow,
        std::string("dcs motion ") + name + ": MVs pointing at another frame are used");
    require(run(true, 1000, false, nullptr) == flow,
        std::string("dcs motion ") + name + ": a frame without MVs does not compose as before");
    require(counters->motion_pairs.load() == 0 && counters->motion_previous_mismatch.load() == 1,
        std::string("dcs motion ") + name + ": the pairs without MVs are not counted");
    const StereoPattern only = run(true, 1000, true, "1");
    const StereoPattern mixed = run(true, 1000, true, nullptr);
    require(counters->motion_pairs.load() == 2, std::string("dcs motion ") + name + ": the MV pairs are not counted");
    const std::uint64_t along_before = counters->motion_pixels.load();
    const std::uint64_t back_before = counters->motion_fallback_pixels.load();
    const StereoPattern improved = run(true, 1000, true, nullptr, quality); // DCS Control (0104)
    const std::uint64_t along_improved = counters->motion_pixels.load() - along_before;
    const std::uint64_t back_improved = counters->motion_fallback_pixels.load() - back_before;
    const StereoPattern flow_improved = run(false, 1000, true, nullptr, quality); // the flow alone, with them
    // Options that cannot act on a scene leave it byte for byte (no cockpit:
    // dcs_motion_mask_band; no sky: dcs_motion_sky_occlusion; a UNORM view:
    // dcs_motion_hud_guard): their gates hold.
    {
        const bool has_sky = std::any_of(scene.layers.begin(), scene.layers.end(),
            [](const DcsMotionLayer& layer) { return layer.opaque && (layer.klass & 0x80U) != 0U; });
        const std::uint32_t inert = (scene.cockpit.empty() ? xrfg::kFgQualityMaskBand : 0U) |
            (has_sky ? 0U : xrfg::kFgQualitySkyOcclusion) | (view_format == kFormat ? xrfg::kFgQualityHudGuard : 0U);
        if (inert != 0U) {
            require(run(true, 1000, true, nullptr, inert) == mixed,
                std::string("dcs motion ") + name + ": an option that cannot act changed the image");
            require(run(false, 1000, true, nullptr, inert) == flow,
                std::string("dcs motion ") + name + ": an option that cannot act changed the flow's image");
        }
    }
    // DCS Control (0141): sharp_composition acts with foveated layers only: without them every composition is the
    // same byte for byte; with them (a periphery layer's synthesizer) the frames are read sharper, and no worse.
    {
        constexpr std::uint32_t sharp = xrfg::kFgQualitySharpComposition;
        require(run(true, 1000, true, nullptr, sharp) == mixed && run(false, 1000, true, nullptr, sharp) == flow,
            std::string("dcs motion ") + name + ": sharp_composition changed a composition without foveated layers");
        const StereoPattern soft = run(true, 1000, true, nullptr, 0U, true);
        const StereoPattern sharpened = run(true, 1000, true, nullptr, sharp, true);
        const auto all = [](UINT, UINT, UINT) { return true; };
        const DepthTestError soft_error = depth_test_error(soft, truth.image, width, height, all);
        const DepthTestError sharp_error = depth_test_error(sharpened, truth.image, width, height, all);
        std::cout << "dcs motion " << name << ": foveated, bilinear mae " << soft_error.mae << " p99 " << soft_error.p99
                  << "; sharp mae " << sharp_error.mae << " p99 " << sharp_error.p99 << std::endl;
        require(sharpened != soft, std::string("dcs motion ") + name + ": sharp_composition did not act with foveated layers");
        require(sharp_error.mae <= soft_error.mae * 1.1 + 0.05,
            std::string("dcs motion ") + name + ": sharp_composition made the composition worse");
    }    // DCS Control (0104): XRFG_TEST_DUMP_DIR=<folder>: the first eye of the
    // truth and of each composition as PPM files, for a look.
    if (char folder[512]{}; GetEnvironmentVariableA("XRFG_TEST_DUMP_DIR", folder, sizeof(folder)) != 0) {
        const auto dump = [&](const StereoPattern& image, const char* what) {
            std::string file = std::string(folder) + "\\" + name + " - " + what + ".ppm";
            for (char& c : file) if (c == ',') c = '_';
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << width << ' ' << height << "\n255\n";
            for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
                out.write(reinterpret_cast<const char*>(&image[0][i * kBytesPerPixel]), 3);
            }
        };
        dump(truth.image, "truth");
        dump(flow, "flow");
        dump(mixed, "mixed");
        dump(improved, "quality");
        dump(flow_improved, "flow quality");
    }
    std::vector<std::array<DepthTestError, 5>> errors;
    for (const auto& [label, where] : regions) {
        const auto at = [&](UINT, UINT x, UINT y) { return where(x, y); };
        errors.push_back({depth_test_error(flow, truth.image, width, height, at),
            depth_test_error(only, truth.image, width, height, at),
            depth_test_error(mixed, truth.image, width, height, at),
            depth_test_error(improved, truth.image, width, height, at),
            depth_test_error(flow_improved, truth.image, width, height, at)});
        const auto& e = errors.back();
        std::cout << "dcs motion " << name << " / " << label << " (" << e[0].pixels << " px): flow mae "
                  << e[0].mae << " p99 " << e[0].p99 << "; MV mae " << e[1].mae << " p99 " << e[1].p99
                  << "; mixed mae " << e[2].mae << " p99 " << e[2].p99 << "; quality " << quality << " mae "
                  << e[3].mae << " p99 " << e[3].p99 << "; flow quality mae " << e[4].mae << " p99 " << e[4].p99
                  << std::endl;
    }
    std::cout << "dcs motion " << name << ": counted " << along_before << " px along MVs, "
              << back_before << " px back to the flow; quality " << quality << ": " << along_improved
              << " along, " << back_improved << " back ("
              << (along_improved + back_improved ? 100.0 * double(back_improved) / double(along_improved + back_improved) : 0.0)
              << " %)" << std::endl;
    judge(errors);
    // Silence an unused warning when a scene has no use for the frames' fronts.
    static_cast<void>(a.front.size() + b.front.size());
}

void run_dcs_motion_fixtures() {
    D3D12WarpFixture fixture(true);
    constexpr UINT width = 640, height = 480;
    const double pi = 3.14159265358979;
    // Regions on the true middle frame (`truth`), dilated by `grow` pixels.
    const auto region = [&](const DcsMotionScene& scene, std::function<bool(std::int8_t)> of, int grow) {
        const DcsMotionFrame truth = dcs_motion_frame(scene, width, height, 0.5);
        auto mask = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(width) * height, 0);
        for (int y = 0; y < int(height); ++y) {
            for (int x = 0; x < int(width); ++x) {
                if (!of(truth.front[static_cast<std::size_t>(y) * width + x])) continue;
                for (int dy = -grow; dy <= grow; ++dy) {
                    for (int dx = -grow; dx <= grow; ++dx) {
                        const int sx = std::clamp(x + dx, 0, int(width) - 1), sy = std::clamp(y + dy, 0, int(height) - 1);
                        (*mask)[static_cast<std::size_t>(sy) * width + sx] = 1;
                    }
                }
            }
        }
        return std::function<bool(UINT, UINT)>(
            [mask](UINT x, UINT y) { return (*mask)[static_cast<std::size_t>(y) * width + x] != 0; });
    };
    const auto everywhere = std::function<bool(UINT, UINT)>([](UINT, UINT) { return true; });
    const auto outside = [](std::function<bool(UINT, UINT)> inner) {
        return std::function<bool(UINT, UINT)>([inner](UINT x, UINT y) { return !inner(x, y); });
    };

    // 1. Thin geometry over a rolling world: power lines and pylons nearer
    // than the terrain (parallax), the whole view rolling 2 degrees a pair.
    {
        DcsMotionScene scene;
        const double roll = 2.0 * pi / 180.0;
        scene.layers = {
            {1, 1.0, roll, 18.0, -4.0, 1, 1, 1.0, true, {0.35, 0.35, 0.35}},
            {0, 1.0, roll, 0.0, 6.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
        };
        const auto thin = region(scene, [](std::int8_t f) { return f == 0; }, 2);
        run_dcs_motion_scene(fixture, "thin wires, rolling world", scene,
            {{"wires", thin}, {"rest", outside(thin)}, {"all", everywhere}},
            [](const std::vector<std::array<DepthTestError, 5>>& e) {
                require(e[0][2].mae < e[0][0].mae, "dcs motion: the wires are not closer to the truth than the flow's");
                require(e[1][2].mae <= e[1][0].mae * 1.05 + 0.5, "dcs motion: the world beside the wires is worse");
            });
    }
    // 2. Occlusion: a textured object passing 24 px over a still background.
    {
        DcsMotionScene scene;
        scene.layers = {
            {1, 1.0, 0.0, 24.0, 0.0, 2, 1, 1.0, true, {1.0, 1.0, 1.0}},
            {0, 1.0, 0.0, 0.0, 0.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
        };
        const auto edges = region(scene, [](std::int8_t f) { return f == 0; }, 30);
        run_dcs_motion_scene(fixture, "occlusion", scene,
            {{"object and its edges", edges}, {"rest", outside(edges)}, {"all", everywhere}},
            [](const std::vector<std::array<DepthTestError, 5>>& e) {
                require(e[0][2].mae <= e[0][0].mae * 1.05 + 0.5, "dcs motion: the occlusion is worse than the flow's");
                require(e[1][2].mae <= e[1][0].mae * 1.05 + 0.5, "dcs motion: the background is worse");
            });
    }
    // DCS Control (0104): 2b. The occlusion at night (the pilot's 2X ghost on
    // the Kola intercept): a grey aircraft (0.02-0.06 in linear light) passing
    // 30 px over a near-black sky (about 0.002, the sky bit, the camera
    // turning 3 px), its MVs coarse as the focus layer gets them (a texel per
    // `divisor` pixels). Regions: the aircraft at the true instant, where it
    // was in the previous frame only (its trailing copy) and where it is in
    // the current frame only (leading), and the sky away from it. Once read
    // as a UNORM image (Quad Views' focus layer: the bytes are the encoded
    // values), once through an sRGB view (the periphery: linear light).
    const std::uint32_t quality = dcs_motion_quality();
    for (const UINT divisor : {10U, 3U}) {
        for (const DXGI_FORMAT view : {kFormat, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}) {
            DcsMotionScene scene;
            scene.divisor = divisor;
            scene.layers = {
                {1, 1.0, 0.0, 30.0, -4.0, 2, 1, 1.0, true, {0.8, 0.8, 0.8}, 0.07},
                {3, 0.35, 0.0, 3.0, 0.0, 0, 0x80, 1.0, true, {0.6, 0.75, 1.1}, 0.006},
            };
            const auto at_instant = [&](double s, int grow) {
                const DcsMotionFrame frame = dcs_motion_frame(scene, width, height, s);
                auto mask = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(width) * height, 0);
                for (int y = 0; y < int(height); ++y) {
                    for (int x = 0; x < int(width); ++x) {
                        if (frame.front[static_cast<std::size_t>(y) * width + x] != 0) continue;
                        for (int dy = -grow; dy <= grow; ++dy) {
                            for (int dx = -grow; dx <= grow; ++dx) {
                                const int sx = std::clamp(x + dx, 0, int(width) - 1);
                                const int sy = std::clamp(y + dy, 0, int(height) - 1);
                                (*mask)[static_cast<std::size_t>(sy) * width + sx] = 1;
                            }
                        }
                    }
                }
                return mask;
            };
            const auto object = at_instant(0.5, 0);
            const auto before = at_instant(0.0, 0);
            const auto after = at_instant(1.0, 0);
            const auto near_object = at_instant(0.5, 40);
            const auto make = [](auto f) { return std::function<bool(UINT, UINT)>(f); };
            const auto index = [](UINT x, UINT y) { return static_cast<std::size_t>(y) * width + x; };
            const std::string name = std::string("dark occlusion, divisor ") + std::to_string(divisor) +
                (view == kFormat ? ", UNORM view" : ", sRGB view");
            run_dcs_motion_scene(fixture, name.c_str(), scene,
                {{"aircraft", make([=](UINT x, UINT y) { return (*object)[index(x, y)] != 0; })},
                    {"trailing", make([=](UINT x, UINT y) {
                        return (*before)[index(x, y)] != 0 && (*object)[index(x, y)] == 0; })},
                    {"leading", make([=](UINT x, UINT y) {
                        return (*after)[index(x, y)] != 0 && (*object)[index(x, y)] == 0; })},
                    {"sky", make([=](UINT x, UINT y) { return (*near_object)[index(x, y)] == 0; })},
                    {"all", everywhere}},
                [quality](const std::vector<std::array<DepthTestError, 5>>& e) {
                    // The quality options never make the sky worse, and the
                    // aircraft with its trail no worse than the shipping
                    // composition (the A/B numbers are printed).
                    require(e[3][3].mae <= e[3][2].mae + 0.25, "dcs motion dark: the quality options worsen the sky");
                    // dcs_motion_sky_occlusion (on in the default quality
                    // run): the trailing copy at most a quarter of before.
                    if ((quality & xrfg::kFgQualitySkyOcclusion) != 0U) {
                        require(e[1][3].mae <= 0.25 * e[1][2].mae + 0.1,
                            "dcs motion dark: the trailing copy is not gone with dcs_motion_sky_occlusion");
                        require(e[0][3].mae <= e[0][2].mae * 1.2 + 0.1,
                            "dcs motion dark: the aircraft worse with dcs_motion_sky_occlusion");
                    }
                },
                nullptr, view);
        }
    }
    // DCS Control (0104): 2c. The world beside the cockpit: a textured world
    // moving 12 px under a still cockpit sill and canopy post (DCS's cockpit
    // composition 5, no motion), the pair's cockpit mask made of them at 8
    // pixels a texel (its blocks reach up to 7 px into the world). Regions:
    // the world inside the mask's blocks (the band dcs_motion_mask_band opens
    // to the MVs), the cockpit itself, the world elsewhere.
    {
        DcsMotionScene scene;
        scene.layers = {
            {2, 1.0, 0.0, 0.0, 0.0, 6, 5, 1.0, true, {0.45, 0.45, 0.5}},
            {0, 1.0, 0.0, 12.0, 5.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
        };
        scene.cockpit.assign(static_cast<std::size_t>(width) * height, 0);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                scene.cockpit[static_cast<std::size_t>(y) * width + x] =
                    dcs_motion_cover(6, x + 0.5, y + 0.5, width, height) > 0.5 ? 1 : 0;
            }
        }
        auto blocks = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(width) * height, 0);
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                bool any = false;
                for (UINT by = (y / 8) * 8; by < std::min(height, (y / 8) * 8 + 8) && !any; ++by) {
                    for (UINT bx = (x / 8) * 8; bx < std::min(width, (x / 8) * 8 + 8) && !any; ++bx) {
                        any = scene.cockpit[static_cast<std::size_t>(by) * width + bx] != 0;
                    }
                }
                (*blocks)[static_cast<std::size_t>(y) * width + x] = any ? 1 : 0;
            }
        }
        const auto cockpit = std::make_shared<std::vector<std::uint8_t>>(scene.cockpit);
        const auto index = [](UINT x, UINT y) { return static_cast<std::size_t>(y) * width + x; };
        run_dcs_motion_scene(fixture, "world beside the cockpit", scene,
            {{"band", std::function<bool(UINT, UINT)>([=](UINT x, UINT y) {
                 return (*blocks)[index(x, y)] != 0 && (*cockpit)[index(x, y)] == 0; })},
                {"cockpit", std::function<bool(UINT, UINT)>([=](UINT x, UINT y) { return (*cockpit)[index(x, y)] != 0; })},
                {"world", std::function<bool(UINT, UINT)>([=](UINT x, UINT y) { return (*blocks)[index(x, y)] == 0; })},
                {"all", everywhere}},
            [](const std::vector<std::array<DepthTestError, 5>>& e) {
                require(e[1][3].mae <= e[1][2].mae + 0.25, "dcs motion: the quality options move the cockpit");
            });
    }
    // DCS Control (0104, review): 2d. What the G-buffer does not hold over a
    // dark sky that rolls 3 degrees: a still HUD (bright green strokes, no MVs,
    // the sky's class under it), then a contrail drifting slower than the
    // aircraft at its head (a G-buffer surface beside it). Neither may be moved
    // with the sky's vector or forced to one frame by dcs_motion_sky_occlusion.
    for (const DXGI_FORMAT view : {kFormat, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}) {
        const std::uint32_t quality = dcs_motion_quality();
        const double roll = 3.0 * pi / 180.0;
        const std::string suffix = view == kFormat ? ", UNORM view" : ", sRGB view";
        for (const bool night : {true, false}) {
            DcsMotionScene scene;
            scene.layers = {
                {2, 1.0, 0.0, 0.0, 0.0, 4, 0, 1.0, false, {0.3, 1.1, 0.3}, night ? 0.25 : 0.0},
                {3, 0.35, roll, 0.0, 0.0, 0, 0x80, 1.0, true, {0.6, 0.75, 1.1}, night ? 0.006 : 0.0},
            };
            const auto hud = region(scene, [](std::int8_t f) { return f == 0; }, 1);
            const std::string label = std::string("HUD over a ") + (night ? "dark" : "bright") + " rolling sky" + suffix;
            run_dcs_motion_scene(fixture, label.c_str(), scene,
                {{"HUD", hud}, {"sky", outside(hud)}, {"all", everywhere}},
                [quality](const std::vector<std::array<DepthTestError, 5>>& e) {
                    require(e[0][3].mae <= e[0][2].mae + 0.25, "dcs motion: the quality options move the HUD over the sky");
                    require(e[1][3].mae <= e[1][2].mae + 0.25, "dcs motion: the quality options worsen the sky under a HUD");
                    // dcs_motion_hud_guard: the HUD no worse than the flow
                    // alone gives it (14.8 against 0.97 at night on an sRGB
                    // view without the key).
                    if ((quality & xrfg::kFgQualityHudGuard) != 0U) {
                        require(e[0][3].mae <= e[0][0].mae * 1.5 + 0.5,
                            "dcs motion: the HUD over the sky is still smeared with dcs_motion_hud_guard");
                    }
                },
                nullptr, view);
        }
        {
            DcsMotionScene scene;
            scene.divisor = 3;
            scene.layers = {
                {1, 0.5, 0.0, 10.0, 0.0, 7, 0, 0.6, false, {0.9, 0.9, 0.95}, 0.12},
                {1, 1.0, 0.0, 24.0, 0.0, 2, 1, 1.0, true, {0.8, 0.8, 0.8}, 0.07},
                {3, 0.35, roll, 0.0, 0.0, 0, 0x80, 1.0, true, {0.6, 0.75, 1.1}, 0.006},
            };
            const auto contrail = region(scene, [](std::int8_t f) { return f == 0; }, 1);
            const auto aircraft = region(scene, [](std::int8_t f) { return f == 1; }, 0);
            run_dcs_motion_scene(fixture, ("contrail at an aircraft over a dark rolling sky" + suffix).c_str(), scene,
                {{"contrail", contrail}, {"aircraft", aircraft}, {"all", everywhere}},
                [](const std::vector<std::array<DepthTestError, 5>>& e) {
                    require(e[0][3].mae <= e[0][2].mae + 0.25, "dcs motion: the quality options move the contrail wrongly");
                    require(e[2][3].mae <= e[2][2].mae + 0.1, "dcs motion: the contrail scene worse with the quality options");
                },
                nullptr, view);
        }
    }
    // 3. Transparent overlays without MVs over a moving textured surface: a
    // smoke puff drifting the other way, and still HUD symbology.
    {
        DcsMotionScene scene;
        scene.layers = {
            {2, 1.0, 0.0, 0.0, 0.0, 4, 0, 1.0, false, {0.3, 1.1, 0.3}},
            {1, 0.5, 0.0, -10.0, 0.0, 3, 0, 0.6, false, {1.2, 1.2, 1.2}},
            {0, 1.0, 0.0, 12.0, 5.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
        };
        const auto hud = region(scene, [](std::int8_t f) { return f == 0; }, 1);
        const auto smoke = region(scene, [](std::int8_t f) { return f == 1; }, 0);
        run_dcs_motion_scene(fixture, "transparent overlays", scene,
            {{"HUD", hud}, {"smoke", smoke}, {"all", everywhere}},
            [](const std::vector<std::array<DepthTestError, 5>>& e) {
                // The colour checks fall back where the MVs are not the content's.
                require(e[0][2].mae < e[0][1].mae, "dcs motion: the HUD takes the MVs of the surface below");
                require(e[0][2].mae <= e[0][0].mae * 1.1 + 1.0, "dcs motion: the HUD is worse than the flow's");
                require(e[1][2].mae <= e[1][1].mae + 0.5, "dcs motion: the smoke is worse than the MVs' alone");
            });
    }
    // 4. Sky: the view rolling 3 degrees a pair, clouds at infinity (the sky
    // bit, its MVs the camera's motion at infinity) above far terrain. Once
    // with the sky's MVs, once with its flow.
    for (const char* sky : {"1", "0"}) {
        DcsMotionScene scene;
        const double roll = 3.0 * pi / 180.0;
        scene.layers = {
            {0, 1.0, roll, 0.0, 0.0, 5, 0, 1.0, true, {1.0, 1.0, 1.0}},
            {3, 0.35, roll, 0.0, 0.0, 0, 0x80, 1.0, true, {0.6, 0.75, 1.1}},
        };
        const auto sky_region = region(scene, [](std::int8_t f) { return f == 1; }, 0);
        run_dcs_motion_scene(fixture, sky[0] == '1' ? "sky (its MVs)" : "sky (its flow)", scene,
            {{"sky", sky_region}, {"terrain", outside(sky_region)}, {"all", everywhere}},
            [](const std::vector<std::array<DepthTestError, 5>>& e) {
                require(e[2][2].mae <= e[2][0].mae * 1.05 + 0.5, "dcs motion: the sky scene is worse than the flow's");
            },
            sky);
    }
    fixture.require_no_debug_errors();
}

// DCS Control (0036): the MVs' GPU cost on hardware at a headset's eye image
// (XRFG_TEST_DCS_MOTION_BENCH). Two synthesizers on the same frames,
// interleaved pair by pair: the masks without MVs and the masks with them; the
// thin-wire scene's world rolling. The composition's time includes the
// resample and the scatter, as the layer logs it.
// DCS Control (0128): `frame` (make_dcs_motion_frame's) given the focus views'
// MVs over the image's middle half each way at `divisor` output pixels a texel
// (both eyes side by side below the periphery's rows of one new atlas), their
// classes and a depth plane (1000 m, the sky 65504), as a revision 4
// producer exports them.
void add_dcs_motion_focus(D3D12WarpFixture& fixture, const DcsMotionScene& scene, UINT width, UINT height,
    const ReprojectionViews& views, xrfg::D3D12CockpitMaskFrame& frame, UINT divisor, double from = 1.0,
    double to = 0.0) {
    const double w = width, h = height;
    const UINT pd = scene.divisor, rw = width / pd, rh = height / pd;
    const UINT ix = width / 4U, iy = height / 4U, fw = width / 2U / divisor, fh = height / 2U / divisor;
    const UINT atlas_w = std::max(rw, fw) * kEyeCount, atlas_h = rh + fh;
    std::vector<std::uint8_t> motion(static_cast<std::size_t>(atlas_w) * atlas_h * 4U, 0);
    std::vector<std::uint8_t> classes(static_cast<std::size_t>(atlas_w) * atlas_h, 7);
    std::vector<std::uint8_t> depth(static_cast<std::size_t>(atlas_w) * atlas_h * 2U, 0);
    const auto put = [&](UINT x0, UINT y0, UINT ox, UINT oy, UINT tw, UINT th, UINT d) {
        for (UINT j = 0; j < th; ++j) {
            for (UINT i = 0; i < tw; ++i) {
                const double x = ox + (i + 0.5) * d, y = oy + (j + 0.5) * d;
                float mx = 0.0F, my = 0.0F, metres = 65504.0F;
                std::uint8_t klass = 7;
                for (const DcsMotionLayer& layer : scene.layers) {
                    if (!layer.opaque) continue;
                    const auto uv = dcs_motion_texture_point(layer, x, y, from, w, h);
                    if (dcs_motion_cover(layer.shape, uv[0], uv[1], w, h) > 0.5) {
                        const auto then = dcs_motion_screen_point(layer, uv[0], uv[1], to, w, h);
                        mx = static_cast<float>((then[0] - x) / d);
                        my = static_cast<float>((then[1] - y) / d);
                        klass = layer.klass;
                        metres = (klass & 0x80U) != 0U ? 65504.0F : 1000.0F;
                        break;
                    }
                }
                for (UINT eye = 0; eye < kEyeCount; ++eye) {
                    const std::size_t t = static_cast<std::size_t>(y0 + j) * atlas_w + eye * tw + x0 + i;
                    const std::uint16_t hx = dcs_motion_half(mx), hy = dcs_motion_half(my);
                    const std::uint16_t hd = depth_test_half(metres);
                    std::memcpy(&motion[t * 4U], &hx, 2);
                    std::memcpy(&motion[t * 4U + 2U], &hy, 2);
                    std::memcpy(&depth[t * 2U], &hd, 2);
                    classes[t] = klass;
                }
            }
        }
    };
    put(0, 0, 0, 0, rw, rh, pd);
    put(0, rh, ix, iy, fw, fh, divisor);
    frame.motion_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R16G16_FLOAT, 4, motion);
    frame.motion_class_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R8_UINT, 1, classes);
    frame.motion_depth_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R16_FLOAT, 2, depth);
    frame.motion_depth = true;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        const float left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const float up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        frame.motion_views[eye].x = eye * rw;
        auto& focus = frame.motion_focus_views[eye];
        focus.valid = true;
        focus.x = eye * fw;
        focus.y = rh;
        focus.width = fw;
        focus.height = fh;
        focus.fov_tan = {left + (right - left) * float(ix) / float(width),
            left + (right - left) * float(ix + fw * divisor) / float(width), up - (up - down) * float(iy) / float(height),
            up - (up - down) * float(iy + fh * divisor) / float(height)};
        focus.depth = true;
    }
}

void bench_dcs_motion_composition(D3D12WarpFixture& fixture, UINT width, UINT height) {
    constexpr UINT kFrames = 4;
    constexpr int kPairs = 240;
    // DCS Control (0128): XRFG_TEST_DCS_MOTION_BENCH_FOCUS=1: both pipelines
    // with the MVs and the frames with the focus views' (divisor 2 over the
    // middle half), the second with [ofxr] dcs_motion_focus.
    const bool focus_bench = GetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_BENCH_FOCUS", nullptr, 0) != 0;
    const double pi = 3.14159265358979;
    DcsMotionScene scene;
    scene.divisor = 9; // DCS's periphery render texel on a 5424 px eye image
    scene.layers = {
        {1, 1.0, 1.0 * pi / 180.0, 18.0, -4.0, 1, 1, 1.0, true, {0.35, 0.35, 0.35}},
        {0, 0.25, 1.0 * pi / 180.0, 0.0, 6.0, 0, 0, 1.0, true, {1.0, 1.0, 1.0}},
    };
    // DCS Control (0130): XRFG_TEST_DCS_MOTION_BENCH_SKY=1: the world behind
    // the aircraft is the sky (its class, so the sky's paths run: the worst
    // case for dcs_motion_cover's composition side).
    if (GetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_BENCH_SKY", nullptr, 0) != 0) {
        scene.layers[1].klass = 0x80;
    }
    const ReprojectionViews views = make_reprojection_views();
    const DcsMotionFrame a = dcs_motion_frame(scene, width, height, 0.0);
    const DcsMotionFrame b = dcs_motion_frame(scene, width, height, 1.0);
    // Frames A, B, A, B...: every pair has the same motion either way; the
    // MVs of B point at A and those of A at B.
    struct Pipeline {
        std::array<ComPtr<ID3D12Resource>, kFrames> sources{};
        std::array<ComPtr<ID3D12Resource>, 2> currents{};
        std::array<ComPtr<ID3D12Resource>, 1> synthetics{};
        std::shared_ptr<xrfg::D3D12SwapchainHistory> history;
        std::unique_ptr<xrfg::D3D12FrameSynthesizer> synthesizer;
        std::vector<std::uint64_t> composition;
        std::vector<std::uint64_t> pack, flow, total; // DCS Control (0104)
    };
    // DCS Control (0104): XRFG_TEST_FG_QUALITY_BENCH=<bits>: both pipelines with
    // the MVs, the second with those quality options; XRFG_TEST_SRGB_VIEW=1:
    // the images read through an sRGB view (a periphery swapchain's).
    std::uint32_t quality_bits = 0U;
    bool quality_bench = false;
    if (char bits[32]{}; GetEnvironmentVariableA("XRFG_TEST_FG_QUALITY_BENCH", bits, sizeof(bits)) != 0) {
        quality_bits = static_cast<std::uint32_t>(std::strtoul(bits, nullptr, 0));
        quality_bench = true;
    }
    const DXGI_FORMAT view_format = GetEnvironmentVariableA("XRFG_TEST_SRGB_VIEW", nullptr, 0) != 0
        ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : kFormat;
    auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    std::array<Pipeline, 2> pipelines{};
    const DXGI_FORMAT saved_texture_format = g_test_texture_format;
    g_test_texture_format = view_format == kFormat ? kFormat : DXGI_FORMAT_R8G8B8A8_TYPELESS;
    for (UINT index = 0; index < pipelines.size(); ++index) {
        Pipeline& pipeline = pipelines[index];
        for (UINT frame = 0; frame < kFrames; ++frame) {
            pipeline.sources[frame] = create_source_texture(fixture, width, height);
            upload_pattern(fixture, pipeline.sources[frame].Get(), frame % 2U == 0U ? a.image : b.image);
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
                    D3D12_RESOURCE_STATE_RENDER_TARGET)), "motion bench: history");
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.cockpit_mask = true;
        options.dcs_motion = index == 1 || quality_bench || focus_bench;
        options.dcs_motion_focus = focus_bench && index == 1; // DCS Control (0128)
        options.fg_quality = index == 1 ? quality_bits : 0U; // DCS Control (0104)
        pipeline.synthesizer = std::make_unique<xrfg::D3D12FrameSynthesizer>();
        require(operation_succeeded(pipeline.synthesizer->initialize(fixture.device(), fixture.queue(),
                    pipeline.history,
                    std::span<ID3D12Resource* const>(current_pointers.data(), current_pointers.size()),
                    std::span<ID3D12Resource* const>(synthetic_pointers.data(), synthetic_pointers.size()),
                    view_format, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    xrfg::D3D12OpticalFlowBackend::nvidia, options, true)), "motion bench: synthesizer");
    }
    g_test_texture_format = saved_texture_format;
    // Two mask frames with MVs, A's pointing at B's display time and B's at
    // A's, made afresh per pair (their display times advance).
    const auto with_mvs_b = make_dcs_motion_frame(fixture, scene, width, height, views, 0, 0, true, counters);
    const auto with_mvs_a =
        make_dcs_motion_frame(fixture, scene, width, height, views, 0, 0, true, counters, 0.0, 1.0);
    if (focus_bench) { // DCS Control (0128)
        add_dcs_motion_focus(fixture, scene, width, height, views, *with_mvs_b, 2);
        add_dcs_motion_focus(fixture, scene, width, height, views, *with_mvs_a, 2, 0.0, 1.0);
    }
    for (int frame = 0; frame <= kPairs; ++frame) {
        const UINT slot = static_cast<UINT>(frame) % kFrames;
        for (UINT index = 0; index < pipelines.size(); ++index) {
            Pipeline& pipeline = pipelines[index];
            xrfg::D3D12HistoryCaptureTicket capture{};
            xrfg::D3D12FrameSynthesisTicket ticket{};
            require(operation_succeeded(pipeline.history->capture(slot, &capture)) &&
                        operation_succeeded(pipeline.history->commit(capture)), "motion bench: capture");
            // The frame's mask (copied: frames are shared by the two
            // synthesizers and must not be mutated under a pair in flight).
            auto mask = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
            const auto& source = slot % 2U == 0U ? with_mvs_a : with_mvs_b;
            mask->texture = source->texture;
            mask->ready_fence = source->ready_fence;
            mask->ready_value = source->ready_value;
            mask->views = source->views;
            mask->counters = counters;
            mask->motion_texture = source->motion_texture;
            mask->motion_class_texture = source->motion_class_texture;
            mask->motion = frame > 0;
            mask->motion_class = true;
            mask->motion_views = source->motion_views;
            mask->motion_focus_views = source->motion_focus_views; // DCS Control (0128)
            mask->motion_depth_texture = source->motion_depth_texture;
            mask->motion_depth = source->motion_depth;
            mask->display_time = 1000 + frame;
            mask->motion_previous_display_time = 999 + frame;
            pipeline.synthesizer->set_cockpit_mask(mask);
            const HRESULT submitted = frame == 0
                ? pipeline.synthesizer->submit_prime(capture, views, 0, &ticket)
                : pipeline.synthesizer->submit_pair(capture, views, views, 0,
                      static_cast<std::uint32_t>(frame % 2), &ticket, std::nullopt, {}, false, 0.5F);
            require(operation_succeeded(submitted), "motion bench: submission");
            require_frame_start_gate(*pipeline.synthesizer, "motion bench: frame-start gate");
            xrfg::D3D12NvidiaGpuTiming timing{};
            while (pipeline.synthesizer->consume_nvidia_gpu_timing(&timing) == S_OK) {
                if (timing.previous_serial == 0) continue;
                pipeline.composition.push_back(timing.composition_microseconds);
                pipeline.pack.push_back(timing.pack_microseconds); // DCS Control (0104)
                pipeline.flow.push_back(timing.optical_flow_microseconds);
                pipeline.total.push_back(timing.total_microseconds);
            }
        }
    }
    require(operation_succeeded(pipelines[0].synthesizer->wait_for_idle()) &&
                operation_succeeded(pipelines[1].synthesizer->wait_for_idle()), "motion bench: idle");
    const auto median = [](std::vector<std::uint64_t> values) -> std::uint64_t {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    if (focus_bench) { // DCS Control (0128)
        std::cout << "dcs motion focus bench " << width << "x" << height << " x2: composition median "
                  << median(pipelines[0].composition) << " / " << median(pipelines[1].composition)
                  << " us, whole pair " << median(pipelines[0].total) << " / " << median(pipelines[1].total)
                  << " us (today / focus MVs, " << pipelines[1].composition.size() << " pairs)" << std::endl;
        return;
    }
    if (quality_bench) { // DCS Control (0104)
        std::cout << "fg quality bench " << width << "x" << height << " x2 "
                  << (view_format == kFormat ? "UNORM" : "sRGB") << " view, quality " << quality_bits
                  << ": composition median " << median(pipelines[0].composition) << " / " << median(pipelines[1].composition)
                  << " us, pack " << median(pipelines[0].pack) << " / " << median(pipelines[1].pack)
                  << " us, flow (both eyes) " << median(pipelines[0].flow) << " / " << median(pipelines[1].flow)
                  << " us, whole pair " << median(pipelines[0].total) << " / " << median(pipelines[1].total)
                  << " us (off / on, " << pipelines[1].composition.size() << " pairs)" << std::endl;
        return;
    }
    const std::uint64_t masked = median(pipelines[0].composition);
    const std::uint64_t motion = median(pipelines[1].composition);
    const double pixels = 2.0 * width * height * double(std::max<std::uint64_t>(1, counters->motion_pairs.load()));
    std::cout << "dcs motion bench " << width << "x" << height << " x2: composition median " << masked
              << " us without MVs, " << motion << " us with them (" << (std::int64_t(motion) - std::int64_t(masked))
              << " us; " << pipelines[0].composition.size() << "/" << pipelines[1].composition.size()
              << " pairs timed); MV pairs " << counters->motion_pairs.load() << ", "
              << int(100.0 * double(counters->motion_pixels.load()) / pixels + 0.5) << " % of the pixels along MVs, "
              << int(100.0 * double(counters->motion_fallback_pixels.load()) / pixels + 0.5) << " % back to the flow"
              << std::endl;
}
