// Part of foveated_composer_tests.cpp: the soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md).

// The left and the right eye of a Pimax Crystal Super.
constexpr std::array<xrfg::edge_rim::Tangents, 2> kRimEyes{{{-1.5293f, 1.0324f, 1.2648f, -1.2648f}, {-1.0324f, 1.5293f, 1.2648f, -1.2648f}}};

bool rim_size_checks() {
    using xrfg::edge_rim::Pixels;
    const auto is = [](const Pixels& got, std::uint32_t left, std::uint32_t right) { return got.left == left && got.right == right; };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto two = xrfg::edge_rim::pixels(kRimEyes[0], 5424, 2.0), other = xrfg::edge_rim::pixels(kRimEyes[1], 5424, 2.0);
    const auto wide = xrfg::edge_rim::widened(kRimEyes[0], 5424, two);
    const double degrees = 57.29577951, pitch = (1.0324 + 1.5293) / 5424, wide_pitch = (static_cast<double>(wide[1]) - wide[0]) / (5424 + two.both());
    const bool ok = is(two, 261, 158) && is(other, 158, 261) && is(xrfg::edge_rim::pixels(kRimEyes[0], 5424, 0.0), 0, 0) &&
        is(xrfg::edge_rim::pixels({-5.0f, 1.0f, 1.0f, -1.0f}, 5424, 2.0), 0, 0) && is(xrfg::edge_rim::pixels({nan, 1.0f, 1.0f, -1.0f}, 5424, 2.0), 0, 0) &&
        is(xrfg::edge_rim::pixels({1.0f, 1.0f, 1.0f, -1.0f}, 5424, 2.0), 0, 0) &&
        std::abs((std::atan(-wide[0]) - std::atan(1.5293)) * degrees - 2.0) < 0.004 && std::abs((std::atan(wide[1]) - std::atan(1.0324)) * degrees - 2.0) < 0.007 &&
        wide[2] == 1.2648f && wide[3] == -1.2648f &&
        // Where the picture's first and last pixel stand, in pixels.
        std::abs(wide[0] + two.left * wide_pitch + 1.5293) < 0.01 * pitch && std::abs(wide[0] + (two.left + 5424) * wide_pitch - 1.0324) < 0.01 * pitch;
    // Beside a rim of 419 pixels at 5424: as wide as it is, narrower to fit, never below what the runtime recommends.
    using xrfg::edge_rim::width_within;
    const std::uint32_t narrowed = width_within(8000, 618, 8192, 5424);
    const bool fits = width_within(5424, 419, 8192, 5424) == 5424 && width_within(5424, 419, 5424, 5424) == 5424 && width_within(8000, 0, 8192, 5424) == 8000 &&
        narrowed > 7600 && narrowed + xrfg::edge_rim::pixels(kRimEyes[0], narrowed, 2.0).both() <= 8192 && width_within(6000, 464, 5500, 5424) == 5424;
    std::printf("rim, within the runtime's limit: %u -> %s\n", narrowed, fits ? "ok" : "FAILED");
    std::printf("rim, its size: %u and %u pixels for 2 degrees -> %s\n", two.left, two.right, ok ? "ok" : "FAILED");
    return ok && fits;
}

struct RimPicture {
    Gpu& gpu;
    std::uint32_t pw, ph, fw, fh, ow, oh;
    DXGI_FORMAT format;
    ComPtr<ID3D12Resource> periphery, focus;
    xrfg::D3D12FoveatedComposer composer;
    std::array<xrfg::edge_rim::Pixels, 2> rim{};

    RimPicture(Gpu& device, const Image& around, const Image& middle, std::uint32_t width, std::uint32_t height, DXGI_FORMAT images, double degrees)
        : gpu(device), pw(around.width), ph(around.height), fw(middle.width), fh(middle.height), ow(width), oh(height), format(images),
          periphery(make_texture(gpu, pw, ph, 2, images)), focus(make_texture(gpu, fw, fh, 2, images)) {
        upload(gpu, periphery.Get(), around);
        upload(gpu, focus.Get(), middle);
        check(composer.initialize(gpu.device.Get()), "composer");
        check(composer.prepare_rim(images), "the rim");
        for (std::uint32_t eye = 0; eye < 2; ++eye) rim[eye] = xrfg::edge_rim::pixels(kRimEyes[eye], ow, degrees);
    }
    // Both eyes, `extra` pixels wider than the picture, with or without the rim.
    [[nodiscard]] Image compose(std::uint32_t extra, bool with_rim) {
        auto target = make_texture(gpu, ow + extra, oh, 2, format);
        std::array<xrfg::D3D12FoveatedComposeView, 2> views{};
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            views[eye] = make_view(periphery.Get(), focus.Get(), eye, pw, ph, fw, fh, xrfg::D3D12FoveatedFocusAlpha::unpremultiplied);
            views[eye].periphery.tangents = kRimEyes[eye];
            if (with_rim) views[eye].rim = rim[eye];
        }
        check(composer.compose(gpu.queue.Get(), {target.Get(), ow, oh}, views), "compose with a rim");
        check(composer.wait_idle(), "wait");
        return read_back(gpu, target.Get());
    }
};
int code(std::uint32_t texel, int channel) { return static_cast<int>((texel >> (8 * channel)) & 255U); }
int apart(std::uint32_t a, std::uint32_t b) {
    int most = 0;
    for (int ch = 0; ch < 3; ++ch) most = std::max(most, std::abs(code(a, ch) - code(b, ch)));
    return most;
}

// At the size a flight has: the picture itself, what stands in the rim, and the seam.
bool rim_picture_checks(Gpu& gpu) {
    constexpr std::uint32_t ow = 5424, oh = 5356;
    const Image around = make_content(1076, 1060, 2, 7, false);
    RimPicture with(gpu, around, make_content(1952, 1928, 2, 8, true), ow, oh, DXGI_FORMAT_R8G8B8A8_TYPELESS, 2.0);
    const std::uint32_t extra = with.rim[0].both();
    const Image today = with.compose(0, false);
    std::size_t off_wrong = 0;
    {
        const Image off = with.compose(extra, false); // switched off while the images are already wider
        for (std::uint32_t s = 0; s < 2; ++s)
            for (std::uint32_t y = 0; y < oh; ++y)
                off_wrong += std::memcmp(&off.texels[(static_cast<std::size_t>(s) * oh + y) * off.width], &today.texels[(static_cast<std::size_t>(s) * oh + y) * ow],
                                 ow * 4) != 0 ? 1U : 0U;
    }
    const Image out = with.compose(extra, true);
    std::size_t equal = 0, black = 0, opaque_wrong = 0;
    int worst = 0, seam = 0, step = 0;
    int darkest = 255, brightest = 0;
    for (const std::uint32_t texel : around.texels)
        for (int ch = 0; ch < 3; ++ch) darkest = std::min(darkest, code(texel, ch)), brightest = std::max(brightest, code(texel, ch));
    for (std::uint32_t s = 0; s < 2; ++s) {
        const std::uint32_t first = with.rim[s].left, end = first + ow;
        for (std::uint32_t y = 0; y < oh; ++y) {
            for (std::uint32_t x = 0; x < out.width; ++x) {
                const std::uint32_t texel = out.at(x, y, s);
                opaque_wrong += texel >> 24 != 255U ? 1U : 0U;
                if (x >= first && x < end) {
                    const std::uint32_t was = today.at(x - first, y, s);
                    equal += texel == was ? 1U : 0U;
                    worst = std::max(worst, apart(texel, was));
                    continue;
                }
                for (int ch = 0; ch < 3; ++ch) black += code(texel, ch) < darkest - 1 || code(texel, ch) > brightest + 1 ? 1U : 0U;
                if (x + 1 != first && x + 1 != out.width) step = std::max(step, apart(texel, out.at(x + 1, y, s)));
            }
            seam = std::max({seam, apart(out.at(first - 1, y, s), out.at(first, y, s)), apart(out.at(end, y, s), out.at(end - 1, y, s))});
        }
    }
    const double share = 100.0 * static_cast<double>(equal) / (2.0 * ow * oh);
    const bool ok = off_wrong == 0 && share >= 94.0 && worst <= 2 && black == 0 && opaque_wrong == 0 && seam <= 2 && step <= 2;
    std::printf("rim, full size: switched off %zu rows differ; the picture %.3f %% equal, worst %d codes; rim: %zu texels darker or brighter than anything in "
                "the picture (%d to %d), seam %d codes, neighbours %d, alpha not 255: %zu -> %s\n",
        off_wrong, share, worst, black, darkest, brightest, seam, step, opaque_wrong, ok ? "ok" : "FAILED");
    return ok;
}

// A horizon in the picture: where it goes on in the rim, how soft it is there, and in which light the two colours are mixed.
bool rim_paint_checks(Gpu& gpu) {
    bool all = true;
    for (const DXGI_FORMAT format : {DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}) {
        constexpr std::uint32_t pw = 1076, ph = 1060, ow = 1356, oh = 5356;
        constexpr double kHeight = 0.6; // tangent
        const auto edge = static_cast<std::uint32_t>(std::lround((1.2648 - kHeight) / (2 * 1.2648) * ph));
        Image around{pw, ph, 2, std::vector<std::uint32_t>(static_cast<std::size_t>(pw) * ph * 2, 0xFF3C3C3CU)};
        for (std::uint32_t s = 0; s < 2; ++s)
            std::fill_n(around.texels.begin() + static_cast<std::ptrdiff_t>(s) * pw * ph, static_cast<std::size_t>(edge) * pw, 0xFFC8C8C8U);
        RimPicture with(gpu, around, make_content(96, 88, 2, 8, true), ow, oh, format, 2.0);
        const Image out = with.compose(with.rim[0].both(), true);
        const float light_low = srgb_decode(60 / 255.f), light_high = srgb_decode(200 / 255.f);
        // Rows whose light is between a tenth and nine tenths of the way, and the row in the middle.
        const auto soft = [&](std::uint32_t x, std::uint32_t s, double& middle) {
            int rows = 0;
            bool bright = true;
            for (std::uint32_t y = 0; y < oh; ++y) {
                const float part = (srgb_decode(static_cast<float>(code(out.at(x, y, s), 1)) / 255.f) - light_low) / (light_high - light_low);
                rows += part > 0.1f && part < 0.9f ? 1 : 0;
                if (bright && part < 0.5f) {
                    middle = 1.2648 - (y + 0.0) / oh * 2 * 1.2648;
                    bright = false;
                }
            }
            return rows;
        };
        double at_outside = 0, at_border = 0, at_nose = 0;
        const int outside = soft(0, 0, at_outside), border = soft(with.rim[0].left - 1, 0, at_border);
        static_cast<void>(soft(out.width - 1, 0, at_nose));
        // The nearest point by angle: 0.6 on the border goes on at 0.6339 two degrees further out, and on the nose side at 0.6224.
        const bool ok = std::abs(at_outside - 0.6339) < 0.004 && std::abs(at_border - kHeight) < 0.003 && std::abs(at_nose - 0.6224) < 0.004 &&
            outside > 4 * border && code(out.at(0, 0, 0), 1) == 200 && code(out.at(0, oh - 1, 0), 1) == 60;
        std::printf("rim, a horizon %s: at tangent %.4f outside, %.4f at the border, %.4f on the nose side; %d rows soft outside, %d at the border -> %s\n",
            format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? "in stored bytes" : "through sRGB views", at_outside, at_border, at_nose, outside, border, ok ? "ok" : "FAILED");
        all = all && ok;
    }
    return all;
}

bool rim_checks() {
    Gpu gpu = make_gpu(false);
    const bool sizes = rim_size_checks(), paint = rim_paint_checks(gpu), picture = rim_picture_checks(gpu);
    xrfg::D3D12FoveatedComposer without;
    check(without.initialize(gpu.device.Get()), "composer");
    auto target = make_texture(gpu, 80, 64, 2, DXGI_FORMAT_R8G8B8A8_TYPELESS), source = make_texture(gpu, 72, 64, 2, DXGI_FORMAT_R8G8B8A8_TYPELESS);
    std::array<xrfg::D3D12FoveatedComposeView, 1> views{make_view(source.Get(), source.Get(), 0, 72, 64, 72, 64, xrfg::D3D12FoveatedFocusAlpha::opaque)};
    views[0].rim = {4, 4};
    const bool refused = without.compose(gpu.queue.Get(), {target.Get(), 72, 64}, views) == E_NOT_VALID_STATE;
    std::printf("rim, not prepared: %s\n", refused ? "refused -> ok" : "NOT REFUSED -> FAILED");
    return sizes && paint && picture && refused;
}
