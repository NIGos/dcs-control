// The item list TerrainRenderable::render walks, as DCS keeps it in memory [V edterrainGraphics41 2.9.33; the resolver's masked hash of
// that function gates every use]:
//   group   self+0x10 .. +0x18, 0x38 bytes each; its records [+0x20, +0x28). DCS reads both bounds at every step.
//   skip    a group is passed over when [ctx+0x380] has a nonzero byte at its index (index 0..49).
//   record  0x68 bytes, item at +0x58: read for every record of a group that runs.
//   item    +8 material: read for every item that is not null, before any test that can reject the item.
// Read by terrain_own.h and empty_item_skip.h. Pure: no Windows, no module state.
#pragma once

#include <cstdint>
#include <cstring>

namespace tahead {

constexpr uint32_t kGroups = 0x10, kGroupSize = 0x38, kGroupItems = 0x20, kRecSize = 0x68, kRecItem = 0x58, kItemMat = 8,
                   kCtxSkip = 0x380, kSkipGroups = 0x32;

template <typename T>
inline T Rd(const void* p, size_t off) {
  T v;
  memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
  return v;
}

}  // namespace tahead
