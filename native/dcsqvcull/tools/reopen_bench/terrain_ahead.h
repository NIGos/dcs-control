// Read-ahead on the terrain item list, not built: failed its bench rule on 2026-12-15 (docs/MEASUREMENTS.md, terrain item prefetch;
// result-2026-12-15-prefetch-loop.txt). Bench only: no part of the module includes it. TerrainRenderable::render walks its
// groups' item records; each item, its material and the item's later fields are cache misses. At an item's draw call (the
// material's vt[8], which terrain_items.h can hook) the next items' lines are asked for with prefetch instructions.
//
// Hints only: no write to DCS's memory, no changed call, argument, order or result. A prefetch never faults.
// Finding the addresses takes reads, and every one is a read DCS's loop makes itself, in the same call on the same thread
// [V edterrainGraphics41 2.9.33 TerrainRenderable::render; the function's masked hash would gate the hook]:
//   group   self+0x10 .. +0x18, 0x38 bytes each; its records [+0x20, +0x28). DCS reads both bounds at every step.
//   skip    a group is passed over when [ctx+0x380] has a nonzero byte at its index (index 0..49): same test here, so no
//           record of a skipped group is read.
//   record  0x68 bytes, item at +0x58: read for every record of a group that runs.
//   item    +8 material: read for every item that is not null, before any test that can reject the item.
// What lies behind the tests (the material's binders and buffers) is never read here, so it is not fetched.
// Only the group that is drawing is read ahead: DCS has no exit from it before its last record.
//
// Stages, so that no read here waits for memory: the record `ahead` items on is read, its item's lines are asked for; the
// item `ahead / 2` on is read (asked for at an earlier step), its material's line is asked for.
// Pure: no Windows, no module state.
#pragma once

#include <immintrin.h>

#include <cstdint>
#include <cstring>

namespace tahead {

constexpr uint32_t kGroups = 0x10, kGroupSize = 0x38, kGroupItems = 0x20, kRecSize = 0x68, kRecItem = 0x58, kItemMat = 8,
                   kItemLate = 0xa0, kCtxSkip = 0x380, kSkipGroups = 0x32;
constexpr int kMaxAhead = 32;

template <typename T>
inline T Rd(const void* p, size_t off) {
  T v;
  memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
  return v;
}
inline void Hint(const void* p, size_t off = 0) {
  _mm_prefetch(reinterpret_cast<const char*>(reinterpret_cast<uintptr_t>(p) + off), _MM_HINT_T0);
}

struct Cursor {  // one render call
  const uint8_t* self = nullptr;  // null: no call, or the position was lost (nothing more is read in this call)
  size_t group = 0, next = 0;     // the first record not passed yet
  size_t items = 0, mats = 0;     // records of `group` below these: item lines asked for, material line asked for
};
struct Stats {
  uint64_t steps = 0, hinted = 0, lost = 0;
};

inline void Begin(Cursor& c, const void* self) {
  c = Cursor{};
  c.self = static_cast<const uint8_t*>(self);
}

// DCS is about to draw `item`.
inline void Step(Cursor& c, const void* item, const void* ctx, size_t ahead, Stats& st) {
  if (!c.self) return;
  const uint8_t *recs, *end;
  size_t n;
  for (;;) {  // to the item's record: over records and groups DCS has passed (rejected items, skipped groups)
    const uint8_t* g = Rd<const uint8_t*>(c.self, kGroups) + c.group * kGroupSize;
    if (g >= Rd<const uint8_t*>(c.self, kGroups + 8)) {
      c.self = nullptr;
      ++st.lost;
      return;
    }
    recs = Rd<const uint8_t*>(g, kGroupItems), end = Rd<const uint8_t*>(g, kGroupItems + 8);
    n = static_cast<size_t>(end - recs) / kRecSize;
    const uint8_t* skip = Rd<const uint8_t*>(ctx, kCtxSkip);
    if (!(skip && c.group < kSkipGroups && skip[c.group])) {
      size_t i = c.next;
      while (i < n && Rd<const void*>(recs + i * kRecSize, kRecItem) != item) ++i;
      if (i < n) {
        c.next = i + 1;
        break;
      }
    }
    ++c.group;
    c.next = c.items = c.mats = 0;
  }
  ++st.steps;
  const size_t known = c.items;  // asked for at an earlier step
  size_t to = c.next + ahead < n ? c.next + ahead : n;
  size_t i = c.items > c.next ? c.items : c.next;
  for (; i < to; ++i) {
    const void* it = Rd<const void*>(recs + i * kRecSize, kRecItem);
    if (it) Hint(it, kItemMat), Hint(it, kItemLate), ++st.hinted;
  }
  if (to < n) Hint(recs + to * kRecSize, kRecItem);
  if (i > c.items) c.items = i;
  to = c.next + (ahead + 1) / 2 < known ? c.next + (ahead + 1) / 2 : known;
  i = c.mats > c.next ? c.mats : c.next;
  for (; i < to && i < n; ++i) {
    const void* it = Rd<const void*>(recs + i * kRecSize, kRecItem);
    if (it) Hint(Rd<const void*>(it, kItemMat));
  }
  if (i > c.mats) c.mats = i;
}

}  // namespace tahead
