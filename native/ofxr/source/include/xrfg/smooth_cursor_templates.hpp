#pragma once

// DCS VR Control (0010): the cursor images the smooth cursor matches. They are
// not shipped: DCS keeps its cursors as Windows cursor resources in its own
// bin\Visualizer.dll (32x32, 32-bit with alpha), and they are read from the
// copy the running game has loaded, or from the file in a directory the ini
// names, at the moment the synthesis is set up. A built-in arrow stands in
// where neither is found.

#include "xrfg/d3d12_frame_synthesizer.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace xrfg {

enum class CursorTemplateSource : std::uint32_t {
    none = 0,
    // Visualizer.dll as loaded in this process (the game itself).
    dcs_process = 1,
    // Visualizer.dll in the directory `[ofxr] cursor_templates` names.
    dcs_file = 2,
    built_in = 3,
};

struct CursorTemplateSet {
    std::vector<D3D12CursorTemplate> templates;
    CursorTemplateSource source{CursorTemplateSource::none};
};

// The cursor resources a VR pilot moves (by resource id in Visualizer.dll):
// the cockpit's yellow cross (147) and green sight (145), and the menus'
// white dot (149). In the cockpit DCS draws them as a 2-degree spot
// projected into the scene (enlight's RayCursor; 0011).
[[nodiscard]] std::span<const std::uint16_t> dcs_cockpit_cursor_ids() noexcept;

// Decodes the bits of one RT_CURSOR resource (a hotspot, then a DIB with its
// AND mask) into a 32x32 template. 32-bit images keep their alpha; 1, 4, 8
// and 24-bit ones take it from the AND mask. False for any other size or
// format, or a malformed resource.
[[nodiscard]] bool decode_cursor_resource(
    std::span<const std::uint8_t> bits,
    D3D12CursorTemplate* output) noexcept;

// A plain arrow, white with a dark outline, about 12x19 texels, in the
// manner of every desktop pointer.
[[nodiscard]] D3D12CursorTemplate built_in_arrow_template() noexcept;

// The game's own module first, then `directory`\Visualizer.dll when one is
// given, then the built-in arrow.
[[nodiscard]] CursorTemplateSet load_dcs_cursor_templates(
    const std::filesystem::path& directory) noexcept;

}  // namespace xrfg
