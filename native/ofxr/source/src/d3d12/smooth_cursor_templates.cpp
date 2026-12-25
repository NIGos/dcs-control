#include "xrfg/smooth_cursor_templates.hpp"

#include <windows.h>

#include <array>
#include <cstring>

namespace xrfg {
namespace {

// (0011) The cursors a VR pilot moves: the yellow cross (147) and the green
// sight (145) DCS swaps between in the cockpit, and the white dot (149) of
// the menus (as seen in the headset). The control markers DCS shows over a
// switch last only while the mouse rests on it, when there is nothing to
// smooth, and every image searched costs a pass and is one more look-alike.
// In the cockpit DCS draws them as a 2-degree spot projected into the scene
// (enlight's RayCursor). DCS Control (0016): the unused accessor
// dcs_cockpit_cursor_ids() is gone; the ids live only here.
constexpr std::array<std::uint16_t, 3> kCockpitCursorIds{147, 145, 149};

[[nodiscard]] std::uint32_t read_u32(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    return static_cast<std::uint32_t>(bytes[at]) |
        (static_cast<std::uint32_t>(bytes[at + 1]) << 8U) |
        (static_cast<std::uint32_t>(bytes[at + 2]) << 16U) |
        (static_cast<std::uint32_t>(bytes[at + 3]) << 24U);
}

[[nodiscard]] std::uint16_t read_u16(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    return static_cast<std::uint16_t>(
        bytes[at] | (static_cast<std::uint16_t>(bytes[at + 1]) << 8U));
}

[[nodiscard]] std::span<const std::uint8_t> resource_bytes(
    HMODULE module, LPCWSTR name, LPCWSTR type) noexcept {
    HRSRC found = FindResourceW(module, name, type);
    if (found == nullptr) {
        return {};
    }
    HGLOBAL loaded = LoadResource(module, found);
    const DWORD size = SizeofResource(module, found);
    const void* data = loaded == nullptr ? nullptr : LockResource(loaded);
    if (data == nullptr || size == 0) {
        return {};
    }
    return {static_cast<const std::uint8_t*>(data), size};
}

// One cursor group's 32x32 image, decoded.
[[nodiscard]] bool load_group(HMODULE module, std::uint16_t id, D3D12CursorTemplate* output) noexcept {
    const auto group = resource_bytes(
        module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(12) /* RT_GROUP_CURSOR */);
    if (group.size() < 6U || read_u16(group, 2) != 2U) {
        return false;
    }
    const std::uint16_t count = read_u16(group, 4);
    for (std::uint16_t entry = 0; entry < count; ++entry) {
        const std::size_t at = 6U + static_cast<std::size_t>(entry) * 14U;
        if (at + 14U > group.size()) {
            break;
        }
        // CURSORDIR: width, height (doubled), planes, bit count, bytes, id.
        if (read_u16(group, at) != kD3D12CursorTemplateSize) {
            continue;
        }
        const std::uint16_t image = read_u16(group, at + 12U);
        const auto bits = resource_bytes(
            module, MAKEINTRESOURCEW(image), MAKEINTRESOURCEW(1) /* RT_CURSOR */);
        if (decode_cursor_resource(bits, output)) {
            output->source_id = id;
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::vector<D3D12CursorTemplate> load_module(HMODULE module) noexcept {
    std::vector<D3D12CursorTemplate> templates;
    try {
        for (const std::uint16_t id : kCockpitCursorIds) {
            D3D12CursorTemplate decoded{};
            if (load_group(module, id, &decoded)) {
                templates.push_back(decoded);
            }
        }
    } catch (...) {
        templates.clear();
    }
    return templates;
}

}  // namespace

bool decode_cursor_resource(
    std::span<const std::uint8_t> bits,
    D3D12CursorTemplate* output) noexcept {
    if (output == nullptr || bits.size() < 4U + 40U) {
        return false;
    }
    // A hotspot (two words), then BITMAPINFOHEADER with the height doubled
    // (XOR image above the AND mask). A PNG cursor is not decoded.
    const auto dib = bits.subspan(4U);
    const std::uint32_t header_size = read_u32(dib, 0);
    const auto width = static_cast<std::int32_t>(read_u32(dib, 4));
    const auto doubled_height = static_cast<std::int32_t>(read_u32(dib, 8));
    const std::uint16_t bit_count = read_u16(dib, 14);
    const std::uint32_t compression = read_u32(dib, 16);
    std::uint32_t colours_used = read_u32(dib, 32);
    constexpr auto kSize = static_cast<std::int32_t>(kD3D12CursorTemplateSize);
    if (header_size < 40U || width != kSize || doubled_height != 2 * kSize ||
        compression != 0U /* BI_RGB */ ||
        (bit_count != 1U && bit_count != 4U && bit_count != 8U &&
         bit_count != 24U && bit_count != 32U)) {
        return false;
    }
    if (colours_used == 0U && bit_count <= 8U) {
        colours_used = 1U << bit_count;
    }
    const std::size_t palette_at = header_size;
    const std::size_t pixels_at = palette_at + static_cast<std::size_t>(colours_used) * 4U;
    const std::size_t stride = ((static_cast<std::size_t>(kSize) * bit_count + 31U) / 32U) * 4U;
    const std::size_t mask_at = pixels_at + stride * kSize;
    const std::size_t mask_stride = ((static_cast<std::size_t>(kSize) + 31U) / 32U) * 4U;
    if (dib.size() < mask_at + mask_stride * kSize) {
        return false;
    }
    bool any_alpha = false;
    std::array<std::uint32_t, kD3D12CursorTemplateSize * kD3D12CursorTemplateSize> rgba{};
    std::array<bool, kD3D12CursorTemplateSize * kD3D12CursorTemplateSize> masked{};
    for (std::int32_t y = 0; y < kSize; ++y) {
        // Bottom-up rows.
        const std::size_t row = pixels_at + stride * static_cast<std::size_t>(kSize - 1 - y);
        const std::size_t mask_row = mask_at + mask_stride * static_cast<std::size_t>(kSize - 1 - y);
        for (std::int32_t x = 0; x < kSize; ++x) {
            std::uint32_t r = 0;
            std::uint32_t g = 0;
            std::uint32_t b = 0;
            std::uint32_t a = 255;
            if (bit_count == 32U) {
                const std::size_t at = row + static_cast<std::size_t>(x) * 4U;
                b = dib[at];
                g = dib[at + 1];
                r = dib[at + 2];
                a = dib[at + 3];
                any_alpha = any_alpha || a != 0U;
            } else if (bit_count == 24U) {
                const std::size_t at = row + static_cast<std::size_t>(x) * 3U;
                b = dib[at];
                g = dib[at + 1];
                r = dib[at + 2];
            } else {
                const std::size_t bit = static_cast<std::size_t>(x) * bit_count;
                const std::uint8_t byte = dib[row + bit / 8U];
                const std::uint32_t index = (byte >> (8U - bit_count - (bit % 8U))) &
                    ((1U << bit_count) - 1U);
                if (index >= colours_used) {
                    return false;
                }
                const std::size_t at = palette_at + static_cast<std::size_t>(index) * 4U;
                b = dib[at];
                g = dib[at + 1];
                r = dib[at + 2];
            }
            const std::size_t texel = static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x);
            masked[texel] = ((dib[mask_row + static_cast<std::size_t>(x) / 8U] >>
                                 (7U - static_cast<std::uint32_t>(x) % 8U)) & 1U) != 0U;
            rgba[texel] = r | (g << 8U) | (b << 16U) | (a << 24U);
        }
    }
    for (std::size_t texel = 0; texel < rgba.size(); ++texel) {
        // Without alpha the AND mask says what is transparent. (An inverting
        // pixel - mask set, colour non-zero - is left out: DCS has none.)
        if (!any_alpha || bit_count != 32U) {
            const std::uint32_t alpha = masked[texel] ? 0U : 255U;
            rgba[texel] = (rgba[texel] & 0x00ffffffU) | (alpha << 24U);
        }
    }
    output->rgba = rgba;
    return true;
}

D3D12CursorTemplate built_in_arrow_template() noexcept {
    // The arrow's body: rows 0-15 widen one texel per row; the tail runs
    // down from the notch. Outlined by one dark texel.
    constexpr auto kSize = static_cast<int>(kD3D12CursorTemplateSize);
    std::array<bool, kD3D12CursorTemplateSize * kD3D12CursorTemplateSize> body{};
    const auto inside = [](int x, int y) {
        const bool head = y >= 1 && y <= 16 && x >= 1 && x <= 1 + (y - 1) * 6 / 10;
        const bool tail = y >= 12 && y <= 19 && x >= 4 + (y - 12) / 2 && x <= 6 + (y - 12) / 2;
        return head || tail;
    };
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            body[static_cast<std::size_t>(y * kSize + x)] = inside(x, y);
        }
    }
    D3D12CursorTemplate output{};
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const std::size_t texel = static_cast<std::size_t>(y * kSize + x);
            bool outline = false;
            for (int dy = -1; dy <= 1 && !body[texel]; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx;
                    const int ny = y + dy;
                    if (nx >= 0 && ny >= 0 && nx < kSize && ny < kSize &&
                        body[static_cast<std::size_t>(ny * kSize + nx)]) {
                        outline = true;
                    }
                }
            }
            output.rgba[texel] = body[texel] ? 0xffffffffU : (outline ? 0xff141414U : 0U);
        }
    }
    output.source_id = 0;
    return output;
}

CursorTemplateSet load_dcs_cursor_templates(const std::filesystem::path& directory) noexcept {
    CursorTemplateSet output{};
    if (HMODULE in_process = GetModuleHandleW(L"Visualizer.dll"); in_process != nullptr) {
        output.templates = load_module(in_process);
        if (!output.templates.empty()) {
            output.source = CursorTemplateSource::dcs_process;
            return output;
        }
    }
    try {
        if (!directory.empty()) {
            const std::filesystem::path file = directory / L"Visualizer.dll";
            HMODULE data = LoadLibraryExW(file.c_str(), nullptr,
                LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
            if (data != nullptr) {
                output.templates = load_module(data);
                FreeLibrary(data);
                if (!output.templates.empty()) {
                    output.source = CursorTemplateSource::dcs_file;
                    return output;
                }
            }
        }
        output.templates.assign(1, built_in_arrow_template());
        output.source = CursorTemplateSource::built_in;
    } catch (...) {
        output.templates.clear();
        output.source = CursorTemplateSource::none;
    }
    return output;
}

}  // namespace xrfg
