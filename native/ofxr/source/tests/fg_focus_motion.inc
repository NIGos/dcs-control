// DCS Control (0128): fixtures for [ofxr] dcs_motion_focus (motion contract
// revision 4: the focus views' own MVs and class, the per-pixel depth plane).
// XRFG_TEST_FG_FOCUS_MOTION=1 on NVIDIA hardware (ctest
// xrfg_d3d12_fg_focus_motion). Every scene is drawn exactly at the previous
// capture (s = 0), the current one (s = 1) and halfway (the truth), from rigid
// layers (front first). Each frame carries what the engine module exports:
// the periphery's MVs and classes over the whole image at the periphery's
// texel (10 output pixels a texel), and the focus view's over the inset (the
// image's middle half each way, 2 output pixels a texel; "d1": 1) with its
// per-pixel linear depth. The resample's cell is forced to 8 (the headset's
// eye image's) for every composition along the MVs, so the fine grid is 4.
// Compositions:
//   flow          the optical flow alone ([ofxr] dcs_motion off)
//   today         the MVs, key off (the focus data in the frame, left out)
//   focus         key on, focus MVs + class + depth (the edge-aware filter)
//   focus-class   key on, focus MVs + class, no depth plane
// and two that must equal `today` byte for byte: key off without focus data,
// and key on with a frame from an older producer (no focus data). Errors in
// sRGB units (0-255) per region of the true middle frame:
//   model     an aircraft (DCS's model class) and 4 px around it
//   trailing  what a model covers in one real frame but not at the middle one
//   behind / ahead   its disocclusion / occlusion zones
//   wires     power lines, 2 px around them
//   inset     every pixel inside the focus inset; outside: every other pixel
//   rest      everything else; all: every pixel.
// Scenes, each by day and in the dark (a quarter of the light):
//   flight  the 0120 flight scene (sky and terrain rolling 1.5 degrees,
//           wires, an aircraft over the terrain in the inset, one in the sky
//           in the periphery)
//   orbit   the F2 orbit: an aircraft still in the middle of the inset, the
//           world behind it sliding 18 px and rolling half a degree a pair
//   small   distant aircraft of 1 to 3 periphery texels (12-30 px), two in
//           the inset (one 12 px with a 2 px light-sized tail fin), one in the
//           periphery, crossing a rolling world
// Options in the variable's value: "x4" (2560 x 1920, the motion four times
// as many pixels: the flow's search range at a headset's scale), "d1" (the
// focus MVs per output pixel too), "dump" with XRFG_TEST_DUMP_DIR.

struct FmLayer {
    int texture;
    double scale;
    double roll;   // radians at s = 1, about the image centre
    double dx, dy; // pixels at s = 1
    int shape;
    std::uint8_t klass;
    double depth;  // metres (the depth plane), 65504 the sky
    std::array<double, 3> tint;
};

enum FmShape : int {
    kFmFull = 0, kFmWires = 1, kFmModelLow = 2, kFmModelHigh = 3, kFmTerrain = 4, kFmOrbit = 5,
    kFmSmallA = 6, kFmSmallB = 7, kFmSmallC = 8,
};

double fm_cover(int shape, double u, double v, double w, double h) {
    const auto aircraft = [&](double cx, double cy, double half_length, double half_body, double half_span) {
        const bool body = std::abs(v - cy) < half_body && std::abs(u - cx) < half_length;
        const bool wing = std::abs(u - cx + half_length * 0.1) < std::max(1.0, half_length * 0.22) &&
            std::abs(v - cy) < half_span;
        const bool tail = std::abs(u - cx + half_length * 0.88) < std::max(1.0, half_length * 0.12) &&
            std::abs(v - cy) < std::max(1.5, half_span * 0.45);
        return body || wing || tail;
    };
    switch (shape) {
    case kFmWires: {
        const double line1 = h * 0.40 + 0.06 * (u - w * 0.5);
        const double line2 = h * 0.58 - 0.04 * (u - w * 0.5);
        return std::abs(v - line1) < 0.9 || std::abs(v - line2) < 0.7 ? 1.0 : 0.0;
    }
    case kFmModelLow: // an aircraft over the terrain, inside the inset
        return aircraft(w * 0.40, h * 0.62, 52.0, 9.0, 40.0) ? 1.0 : 0.0;
    case kFmModelHigh: // another one in the sky, in the periphery
        return aircraft(w * 0.62, h * 0.16, 40.0, 7.0, 30.0) ? 1.0 : 0.0;
    case kFmTerrain:
        return v > h * 0.45 + 0.08 * (u - w * 0.5) ? 1.0 : 0.0;
    case kFmOrbit: // the orbited aircraft, filling much of the inset
        return aircraft(w * 0.5, h * 0.5, 70.0, 11.0, 52.0) ? 1.0 : 0.0;
    case kFmSmallA: // 12 px: about one periphery texel
        return aircraft(w * 0.42, h * 0.40, 6.0, 1.5, 5.0) ? 1.0 : 0.0;
    case kFmSmallB: // 30 px: three periphery texels
        return aircraft(w * 0.60, h * 0.58, 15.0, 2.5, 11.0) ? 1.0 : 0.0;
    case kFmSmallC: // 20 px in the periphery
        return aircraft(w * 0.14, h * 0.18, 10.0, 2.0, 8.0) ? 1.0 : 0.0;
    default:
        return 1.0;
    }
}

std::array<double, 2> fm_texture_point(const FmLayer& layer, double x, double y, double s, double w, double h) {
    const double a = -layer.roll * s;
    const double px = x - w * 0.5 - layer.dx * s;
    const double py = y - h * 0.5 - layer.dy * s;
    return {std::cos(a) * px - std::sin(a) * py + w * 0.5, std::sin(a) * px + std::cos(a) * py + h * 0.5};
}

std::array<double, 2> fm_screen_point(const FmLayer& layer, double u, double v, double s, double w, double h) {
    const double a = layer.roll * s;
    const double px = u - w * 0.5, py = v - h * 0.5;
    return {std::cos(a) * px - std::sin(a) * py + w * 0.5 + layer.dx * s,
        std::sin(a) * px + std::cos(a) * py + h * 0.5 + layer.dy * s};
}

// The front layer at output point (x, y) at instant s, and its texture point.
int fm_front(const std::vector<FmLayer>& layers, double x, double y, double s, double w, double h,
    std::array<double, 2>& uv) {
    for (std::size_t index = 0; index < layers.size(); ++index) {
        uv = fm_texture_point(layers[index], x, y, s, w, h);
        if (fm_cover(layers[index].shape, uv[0], uv[1], w, h) > 0.5) return static_cast<int>(index);
    }
    return -1;
}

struct FmFrame {
    StereoPattern image;
    std::vector<std::int8_t> front;
};

FmFrame fm_frame(const std::vector<FmLayer>& layers, UINT width, UINT height, double s) {
    FmFrame frame;
    frame.front.assign(static_cast<std::size_t>(width) * height, -1);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(width) * height * kBytesPerPixel);
    const double w = width, h = height;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            std::array<double, 2> uv{};
            const int index = fm_front(layers, x + 0.5, y + 0.5, s, w, h, uv);
            std::array<double, 3> colour{0.0, 0.0, 0.0};
            if (index >= 0) {
                const FmLayer& layer = layers[static_cast<std::size_t>(index)];
                const auto texel = occlusion_texture(uv[0] * layer.scale, uv[1] * layer.scale, layer.texture);
                colour = {texel[0] * layer.tint[0], texel[1] * layer.tint[1], texel[2] * layer.tint[2]};
            }
            frame.front[static_cast<std::size_t>(y) * width + x] = static_cast<std::int8_t>(index);
            const std::size_t i = (static_cast<std::size_t>(y) * width + x) * kBytesPerPixel;
            for (int c = 0; c < 3; ++c) bytes[i + c] = static_cast<std::uint8_t>(std::clamp(colour[c], 0.0, 255.0) + 0.5);
            bytes[i + 3] = 255;
        }
    }
    for (UINT eye = 0; eye < kEyeCount; ++eye) frame.image[eye] = bytes;
    return frame;
}

// The focus inset in output pixels: the image's middle half each way.
struct FmInset {
    UINT x, y, width, height;
    [[nodiscard]] bool inside(UINT px, UINT py) const noexcept {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
};

FmInset fm_inset(UINT width, UINT height) {
    return {width / 4U, height / 4U, width / 2U, height / 2U};
}

// One MV grid (MVs in its own texels, class, depth) over output rect (ox, oy,
// texels w x h of `divisor` pixels) of the scene from instant `from` to `to`.
struct FmGrid {
    UINT width{}, height{};
    std::vector<float> mx, my, depth;
    std::vector<std::uint8_t> klass;
};

FmGrid fm_grid(const std::vector<FmLayer>& layers, UINT width, UINT height, UINT ox, UINT oy, UINT texels_x,
    UINT texels_y, UINT divisor, double from, double to) {
    FmGrid grid;
    grid.width = texels_x;
    grid.height = texels_y;
    const std::size_t n = static_cast<std::size_t>(texels_x) * texels_y;
    grid.mx.assign(n, 0.0F);
    grid.my.assign(n, 0.0F);
    grid.depth.assign(n, 65504.0F);
    grid.klass.assign(n, 7);
    const double w = width, h = height, d = divisor;
    for (UINT j = 0; j < texels_y; ++j) {
        for (UINT i = 0; i < texels_x; ++i) {
            const double x = ox + (i + 0.5) * d, y = oy + (j + 0.5) * d;
            std::array<double, 2> uv{};
            const int index = fm_front(layers, x, y, from, w, h, uv);
            if (index < 0) continue;
            const FmLayer& layer = layers[static_cast<std::size_t>(index)];
            const auto then = fm_screen_point(layer, uv[0], uv[1], to, w, h);
            const std::size_t t = static_cast<std::size_t>(j) * texels_x + i;
            grid.mx[t] = static_cast<float>((then[0] - x) / d);
            grid.my[t] = static_cast<float>((then[1] - y) / d);
            grid.klass[t] = layer.klass;
            grid.depth[t] = static_cast<float>(layer.depth);
        }
    }
    return grid;
}

struct FmFrameData {
    bool motion{};
    UINT focus_divisor{}; // 0: no focus data (an older producer)
    bool depth{};
    bool depth_checker{}; // the plane's texels alternate 10 m / 1000 m (a test that it is read)
};

// The current frame's mask frame as the consumer hands it on: no cockpit, the
// periphery's MVs (divisor 10) over the whole image, both eyes side by side
// in the atlas's first rows, and with `data.focus_divisor` the focus view's
// over the inset below them (with `data.depth` its depth plane), pointing at
// `previous_display_time`; the current frame is the scene at `from`, the
// previous one at `to`.
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> fm_mask_frame(D3D12WarpFixture& fixture, const std::vector<FmLayer>& layers,
    UINT width, UINT height, const ReprojectionViews& views, std::int64_t display_time,
    std::int64_t previous_display_time, const FmFrameData& data,
    const std::shared_ptr<xrfg::CockpitMaskPairCounters>& counters, double from = 1.0, double to = 0.0) {
    auto frame = make_cockpit_mask_frame(fixture, width, height, {}, 8, views);
    frame->display_time = display_time;
    frame->counters = counters;
    if (!data.motion) return frame;
    constexpr UINT kPeriphery = 10;
    const UINT rw = (width + kPeriphery - 1U) / kPeriphery, rh = (height + kPeriphery - 1U) / kPeriphery;
    const FmGrid periphery = fm_grid(layers, width, height, 0, 0, rw, rh, kPeriphery, from, to);
    const FmInset inset = fm_inset(width, height);
    const UINT fd = std::max(data.focus_divisor, 1U);
    const UINT fw = data.focus_divisor != 0 ? inset.width / fd : 0U;
    const UINT fh = data.focus_divisor != 0 ? inset.height / fd : 0U;
    const FmGrid focus = data.focus_divisor != 0
        ? fm_grid(layers, width, height, inset.x, inset.y, fw, fh, fd, from, to)
        : FmGrid{};
    const UINT atlas_w = std::max(rw * kEyeCount, fw * kEyeCount), atlas_h = rh + fh;
    std::vector<std::uint8_t> motion(static_cast<std::size_t>(atlas_w) * atlas_h * 4U, 0);
    std::vector<std::uint8_t> classes(static_cast<std::size_t>(atlas_w) * atlas_h, 7);
    std::vector<std::uint8_t> depth(static_cast<std::size_t>(atlas_w) * atlas_h * 2U, 0);
    const auto put = [&](const FmGrid& grid, UINT x0, UINT y0, bool checker) {
        for (UINT j = 0; j < grid.height; ++j) {
            for (UINT i = 0; i < grid.width; ++i) {
                const std::size_t s = static_cast<std::size_t>(j) * grid.width + i;
                const std::size_t t = static_cast<std::size_t>(y0 + j) * atlas_w + x0 + i;
                const std::uint16_t hx = dcs_motion_half(grid.mx[s]), hy = dcs_motion_half(grid.my[s]);
                const std::uint16_t hd = depth_test_half(checker && ((i + j) & 1U) != 0U ? 10.0F : (checker ? 1000.0F : grid.depth[s]));
                std::memcpy(&motion[t * 4U], &hx, 2);
                std::memcpy(&motion[t * 4U + 2U], &hy, 2);
                std::memcpy(&depth[t * 2U], &hd, 2);
                classes[t] = grid.klass[s];
            }
        }
    };
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        put(periphery, eye * rw, 0, false);
        if (data.focus_divisor != 0) put(focus, eye * fw, rh, data.depth_checker);
    }
    frame->motion_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R16G16_FLOAT, 4, motion);
    frame->motion_class_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R8_UINT, 1, classes);
    frame->motion = true;
    frame->motion_class = true;
    frame->motion_previous_display_time = previous_display_time;
    frame->motion_slot_flags = 0x80U | 0x40U | 0x3U;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const auto& fov = views[eye].fov;
        const float left = std::tan(fov.angle_left), right = std::tan(fov.angle_right);
        const float up = std::tan(fov.angle_up), down = std::tan(fov.angle_down);
        auto& view = frame->motion_views[eye];
        view.valid = true;
        view.x = eye * rw;
        view.y = 0;
        view.width = rw;
        view.height = rh;
        view.fov_tan = {left, left + (right - left) * float(rw * kPeriphery) / float(width), up,
            up - (up - down) * float(rh * kPeriphery) / float(height)};
        if (data.focus_divisor != 0) {
            auto& focus_view = frame->motion_focus_views[eye];
            focus_view.valid = true;
            focus_view.x = eye * fw;
            focus_view.y = rh;
            focus_view.width = fw;
            focus_view.height = fh;
            focus_view.fov_tan = {left + (right - left) * float(inset.x) / float(width),
                left + (right - left) * float(inset.x + fw * fd) / float(width),
                up - (up - down) * float(inset.y) / float(height),
                up - (up - down) * float(inset.y + fh * fd) / float(height)};
            focus_view.depth = data.depth;
        }
    }
    if (data.focus_divisor != 0 && data.depth) {
        frame->motion_depth_texture = upload_depth_test_texture(fixture, atlas_w, atlas_h, DXGI_FORMAT_R16_FLOAT, 2, depth);
        frame->motion_depth = true;
    }
    return frame;
}

struct FmCase {
    std::string name;
    std::vector<FmLayer> layers;
};

std::vector<FmCase> fm_cases(double factor) {
    const double pi = 3.14159265358979;
    std::vector<FmCase> cases;
    for (const bool dark : {false, true}) {
        const double k = dark ? 0.25 : 1.0;
        const std::string light = dark ? " dark" : " day";
        const std::array<double, 3> sky{0.6 * k, 0.75 * k, 1.1 * k};
        const double roll = 1.5 * pi / 180.0;
        cases.push_back({"flight" + light, {
            {1, 1.0, roll, 26.0, -6.0, kFmModelLow, 1, 400.0, {0.8 * k, 0.8 * k, 0.9 * k}},
            {1, 1.0, roll, -30.0, 8.0, kFmModelHigh, 1, 900.0, {0.6 * k, 0.6 * k, 0.65 * k}},
            {1, 1.0, roll, 14.0, 7.0, kFmWires, 0, 1500.0, {0.3 * k, 0.3 * k, 0.3 * k}},
            {0, 1.0, roll, 6.0, 9.0, kFmTerrain, 0, 3000.0, {k, k, k}},
            {3, 0.35, roll, 0.0, 0.0, kFmFull, 0x80, 65504.0, sky},
        }});
        const double orbit = 0.5 * pi / 180.0;
        cases.push_back({"orbit" + light, {
            {1, 1.0, 0.0, 0.0, 0.0, kFmOrbit, 1, 30.0, {0.8 * k, 0.8 * k, 0.85 * k}},
            {0, 1.0, orbit, 18.0, 2.0, kFmTerrain, 0, 2500.0, {k, k, k}},
            {3, 0.35, orbit, 18.0, 2.0, kFmFull, 0x80, 65504.0, sky},
        }});
        cases.push_back({"small" + light, {
            {1, 1.0, roll, 12.0, -3.0, kFmSmallA, 1, 2500.0, {0.85 * k, 0.85 * k, 0.9 * k}},
            {1, 1.0, roll, -10.0, 4.0, kFmSmallB, 1, 1800.0, {0.7 * k, 0.7 * k, 0.75 * k}},
            {1, 1.0, roll, 9.0, 5.0, kFmSmallC, 1, 2200.0, {0.75 * k, 0.75 * k, 0.8 * k}},
            {0, 1.0, roll, 6.0, 9.0, kFmTerrain, 0, 3000.0, {k, k, k}},
            {3, 0.35, roll, 0.0, 0.0, kFmFull, 0x80, 65504.0, sky},
        }});
    }
    for (FmCase& scene : cases) {
        for (FmLayer& layer : scene.layers) {
            layer.dx *= factor;
            layer.dy *= factor;
        }
    }
    return cases;
}

struct FmRegions {
    std::vector<std::string> names;
    std::vector<std::vector<std::uint8_t>> masks;
};

FmRegions fm_regions(const FmCase& scene, UINT width, UINT height) {
    const FmFrame f0 = fm_frame(scene.layers, width, height, 0.0);
    const FmFrame fm = fm_frame(scene.layers, width, height, 0.5);
    const FmFrame f1 = fm_frame(scene.layers, width, height, 1.0);
    const std::size_t n = static_cast<std::size_t>(width) * height;
    const auto shape_at = [&](const FmFrame& f, std::size_t i) {
        return f.front[i] < 0 ? -1 : scene.layers[static_cast<std::size_t>(f.front[i])].shape;
    };
    const auto is_model = [&](const FmFrame& f, std::size_t i) {
        return f.front[i] >= 0 && scene.layers[static_cast<std::size_t>(f.front[i])].klass == 1U;
    };
    const auto grow = [&](const std::function<bool(std::size_t)>& of, int r) {
        std::vector<std::uint8_t> mask(n, 0);
        for (int y = 0; y < int(height); ++y) {
            for (int x = 0; x < int(width); ++x) {
                if (!of(static_cast<std::size_t>(y) * width + x)) continue;
                for (int dy = -r; dy <= r; ++dy) {
                    for (int dx = -r; dx <= r; ++dx) {
                        const int sx = x + dx, sy = y + dy;
                        if (sx < 0 || sy < 0 || sx >= int(width) || sy >= int(height)) continue;
                        mask[static_cast<std::size_t>(sy) * width + sx] = 1;
                    }
                }
            }
        }
        return mask;
    };
    const FmInset inset = fm_inset(width, height);
    auto model = grow([&](std::size_t i) { return is_model(fm, i); }, 4);
    std::vector<std::uint8_t> trailing(n, 0), behind(n, 0), ahead(n, 0), inside(n, 0), outside(n, 0), rest(n, 0),
        all(n, 1);
    for (std::size_t i = 0; i < n; ++i) {
        trailing[i] = !is_model(fm, i) && (is_model(f0, i) || is_model(f1, i));
        behind[i] = !is_model(fm, i) && is_model(f0, i) && !is_model(f1, i);
        ahead[i] = !is_model(fm, i) && is_model(f1, i) && !is_model(f0, i);
        inside[i] = inset.inside(static_cast<UINT>(i % width), static_cast<UINT>(i / width));
        outside[i] = !inside[i];
    }
    auto wires = grow([&](std::size_t i) { return shape_at(fm, i) == kFmWires; }, 2);
    for (std::size_t i = 0; i < n; ++i) rest[i] = !(model[i] || trailing[i] || wires[i]);
    // The model band split by where it is (the focus inset or the periphery).
    std::vector<std::uint8_t> model_in(n, 0), model_out(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        model_in[i] = model[i] && inside[i];
        model_out[i] = model[i] && !inside[i];
    }
    const std::array<std::pair<const char*, std::vector<std::uint8_t>*>, 11> list{{{"model", &model},
        {"model-inset", &model_in}, {"model-periphery", &model_out}, {"trailing", &trailing}, {"behind", &behind},
        {"ahead", &ahead}, {"wires", &wires}, {"inset", &inside}, {"outside", &outside}, {"rest", &rest},
        {"all", &all}}};
    FmRegions regions;
    for (const auto& [name, mask] : list) {
        std::size_t count = 0;
        for (std::size_t i = 32U * width; i + 32U * width < n; ++i) count += (*mask)[i];
        if (count == 0) continue;
        regions.names.emplace_back(name);
        regions.masks.push_back(*mask);
    }
    return regions;
}

struct FmVariant {
    std::string name;
    bool motion{};       // [ofxr] dcs_motion
    bool key{};          // [ofxr] dcs_motion_focus
    FmFrameData data{};  // what the frames carry
};

StereoPattern fm_run(D3D12WarpFixture& fixture, const FmCase& scene, const FmVariant& variant, UINT width,
    UINT height, const std::shared_ptr<xrfg::CockpitMaskPairCounters>& counters, const FmFrame& a, const FmFrame& b) {
    const ReprojectionViews views = make_reprojection_views();
    // The previous frame carries its own MVs too (every DCS frame does),
    // pointing at the frame before it.
    const auto previous =
        fm_mask_frame(fixture, scene.layers, width, height, views, 1000, 500, variant.data, counters, 0.0, -1.0);
    const auto current = fm_mask_frame(fixture, scene.layers, width, height, views, 2000, 1000, variant.data, counters);
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.occlusion_aware = 1; // the app's default for Medium, one-way flow
    options.dcs_motion = variant.motion;
    options.dcs_motion_focus = variant.key;
    // The headset's eye image's cell (8) for the periphery; the fine grid 4.
    SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_CELL", variant.motion ? "8" : nullptr);
    StereoPattern image = synthesize_nvidia_pair(fixture, a.image, b.image, width, height, options, {previous, current});
    SetEnvironmentVariableA("XRFG_TEST_DCS_MOTION_CELL", nullptr);
    return image;
}

void fm_dump(const std::string& name, const StereoPattern& image, UINT width, UINT height) {
    char folder[512]{};
    if (GetEnvironmentVariableA("XRFG_TEST_DUMP_DIR", folder, sizeof(folder)) == 0) return;
    std::string file = std::string(folder) + "\\" + name + ".ppm";
    for (char& c : file) if (c == ',') c = '_';
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << width << ' ' << height << "\n255\n";
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
        out.write(reinterpret_cast<const char*>(&image[0][i * kBytesPerPixel]), 3);
    }
}

void run_fg_focus_motion_fixtures() {
    D3D12WarpFixture fixture(true);
    char which_buffer[256]{};
    GetEnvironmentVariableA("XRFG_TEST_FG_FOCUS_MOTION", which_buffer, sizeof(which_buffer));
    const std::string which = which_buffer;
    const UINT factor = which.find("x4") != std::string::npos ? 4U : 1U;
    const UINT width = 640U * factor, height = 480U * factor;
    const UINT fd = which.find("d1") != std::string::npos ? 1U : 2U;
    std::cout << "fm " << width << "x" << height << ", periphery MVs d10 (cell 8), focus MVs d" << fd
              << " over the middle half (fine cell 4)" << std::endl;
    for (const FmCase& scene : fm_cases(double(factor))) {
        const FmRegions regions = fm_regions(scene, width, height);
        const FmFrame a = fm_frame(scene.layers, width, height, 0.0);
        const FmFrame b = fm_frame(scene.layers, width, height, 1.0);
        const FmFrame truth = fm_frame(scene.layers, width, height, 0.5);
        auto counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
        const FmFrameData full{true, fd, true};
        const std::vector<FmVariant> variants{
            {"flow", false, false, full},
            {"today", true, false, full},
            {"focus", true, true, full},
            {"focus-class", true, true, {true, fd, false}},
        };
        std::vector<StereoPattern> images;
        std::vector<std::vector<DepthTestError>> errors;
        for (const FmVariant& variant : variants) {
            const std::uint64_t along_before = counters->motion_pixels.load();
            const std::uint64_t back_before = counters->motion_fallback_pixels.load();
            images.push_back(fm_run(fixture, scene, variant, width, height, counters, a, b));
            const std::uint64_t along = counters->motion_pixels.load() - along_before;
            const std::uint64_t back = counters->motion_fallback_pixels.load() - back_before;
            errors.emplace_back();
            std::cout << "fm " << scene.name << " " << variant.name;
            for (std::size_t r = 0; r < regions.names.size(); ++r) {
                const auto& mask = regions.masks[r];
                errors.back().push_back(depth_test_error(images.back(), truth.image, width, height,
                    [&](UINT, UINT x, UINT y) { return mask[static_cast<std::size_t>(y) * width + x] != 0; }));
                char mae[32]{};
                std::snprintf(mae, sizeof(mae), "%.2f", errors.back().back().mae);
                std::cout << " | " << regions.names[r] << " " << mae << " p99 " << errors.back().back().p99;
            }
            const double pixels = 2.0 * width * height;
            std::cout << " | along " << int(100.0 * double(along) / pixels + 0.5) << "% fallback "
                      << int(100.0 * double(back) / pixels + 0.5) << "%" << std::endl;
            fm_dump(scene.name + " - " + variant.name, images.back(), width, height);
        }
        fm_dump(scene.name + " - truth", truth.image, width, height);
        // The depth plane is read: a plane whose texels alternate 10 m and 1000 m
        // (every texel its own surface) changes the focus composition.
        const StereoPattern checker = fm_run(fixture, scene, {"focus-checker-depth", true, true, {true, fd, true, true}},
            width, height, counters, a, b);
        require(checker != images[2], "fg focus motion " + scene.name + ": the depth plane is not read");
        // Today's path exactly: the key off with the focus data in the frame
        // and without it, and the key on with a frame from an older producer.
        const StereoPattern bare = fm_run(fixture, scene, {"today-bare", true, false, {true, 0, false}}, width,
            height, counters, a, b);
        require(bare == images[1], "fg focus motion " + scene.name + ": the key off reads the focus data");
        const StereoPattern older = fm_run(fixture, scene, {"older-producer", true, true, {true, 0, false}}, width,
            height, counters, a, b);
        require(older == images[1],
            "fg focus motion " + scene.name + ": the key on without focus data is not today's composition");
        const auto at = [&](const char* name) {
            for (std::size_t r = 0; r < regions.names.size(); ++r) {
                if (regions.names[r] == name) return static_cast<int>(r);
            }
            return -1;
        };
        const int all = at("all"), outside = at("outside"), inset = at("inset");
        // Summary: focus against today, per region.
        std::cout << "fm " << scene.name << " focus vs today:";
        for (std::size_t r = 0; r < regions.names.size(); ++r) {
            char text[64]{};
            std::snprintf(text, sizeof(text), " %s %.2f->%.2f", regions.names[r].c_str(), errors[1][r].mae,
                errors[2][r].mae);
            std::cout << text;
        }
        std::cout << std::endl;
        // Gates: the periphery (outside the inset) as today within the
        // finer grid's interpolation, and no region of the image overall
        // worse than today's by more than the colour checks' blend allows.
        require(errors[2][static_cast<std::size_t>(outside)].mae <=
                    errors[1][static_cast<std::size_t>(outside)].mae * 1.05 + 0.25,
            "fg focus motion " + scene.name + ": the periphery is worse than today's");
        require(errors[2][static_cast<std::size_t>(all)].mae <= errors[1][static_cast<std::size_t>(all)].mae * 1.10 + 0.5,
            "fg focus motion " + scene.name + ": worse than today's overall");
        require(errors[2][static_cast<std::size_t>(inset)].mae <=
                    errors[1][static_cast<std::size_t>(inset)].mae * 1.10 + 0.5,
            "fg focus motion " + scene.name + ": the inset is worse than today's");
    }
    fixture.require_no_debug_errors();
}
