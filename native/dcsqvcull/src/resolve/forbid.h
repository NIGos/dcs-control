// Content-gated resolution (update-robust plan §2.2 `forbid`, §6 "What stays exact by design"): forbidden zones.
//
// The terrain zone check in edterrainGraphics41 is ED protection code: never patched, hooked, timed, cached, skipped
// or fed different inputs, in any build (reading it is fine). A module's ForbidSet holds
//   - the hard RVA ranges of the analysed builds (applied on every build: on another build they can only refuse more);
//   - the extent of every anchor function found by content (masked-hash signature over the .pdata index, unique), the
//     extents of its out-of-function callees, and the span between two anchors;
//   - `all`: an anchor was not found exactly as often as on the analysed builds (once; the walk 13 times: 12 other
//     functions have the same code, and with the walk itself changed those 12 would still be found), so the zone
//     cannot be located on this build and every kWrite dependency of the module refuses. The protection never depends on finding the helper.
// Header-only, C++17.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "dep.h"
#include "pe.h"

namespace resolve {

struct ForbidSet {
  bool defined = false;  // the module has a ForbidDef
  bool all = false;      // the zone could not be located: every kWrite dependency refuses
  std::string why;       // for `all`
  std::vector<Zone> zones;
  bool Overlaps(uint32_t begin, uint32_t end) const {
    if (all) return true;
    for (const Zone& z : zones)
      if (begin < z.end && z.begin < end) return true;
    return false;
  }
};

// Anchor outcome: every place it was found and verified at (an anchor whose signature matches several identical
// functions forbids them all; their number must be the analysed builds'), empty when not found.
template <typename AnchorPlaces>
ForbidSet BuildForbid(const uint8_t* base, const pe::FnIndex& idx, const ForbidDef& def, const Dep* deps,
                      AnchorPlaces&& anchorPlaces) {
  ForbidSet s;
  s.defined = true;
  for (uint8_t i = 0; i < def.hardCount; ++i) s.zones.push_back(def.hard[i]);
  for (uint8_t i = 0; i < def.anchorCount; ++i) {
    const uint16_t a = def.anchors[i];
    const std::vector<uint32_t> places = anchorPlaces(a);
    if (places.empty()) {
      s.all = true;
      s.why = std::string("zone anchor ") + deps[a].id + " not found";
      continue;
    }
    if (places.size() != def.anchorCopies[i]) {  // one of them changed, or one more: which is the check is not known
      s.all = true;
      s.why = std::string("zone anchor ") + deps[a].id + " found " + std::to_string(places.size()) + " times, not " +
              std::to_string(def.anchorCopies[i]);
      continue;
    }
    for (uint32_t rva : places) {
      const pe::Fn* f = idx.At(rva);
      if (!f) {
        s.all = true;
        s.why = std::string("zone anchor ") + deps[a].id + " has no function extent";
        continue;
      }
      s.zones.push_back({f->begin, f->end});
      const FnSig& sig = deps[a].sig;  // its out-of-function calls: the helpers it runs are part of the zone
      for (uint16_t m = 0; m < sig.maskCount; ++m) {
        if (sig.masks[m].kind != kCall) continue;
        const uint32_t t = pe::RipTarget(base, f->begin + sig.masks[m].at, 0);
        if (const pe::Fn* c = idx.Containing(t)) s.zones.push_back({c->begin, c->end});
        else s.zones.push_back({t, t + 1});
      }
    }
  }
  if (def.spanFrom != kNoDep && def.spanTo != kNoDep) {
    const std::vector<uint32_t> from = anchorPlaces(static_cast<uint16_t>(def.spanFrom));
    const std::vector<uint32_t> to = anchorPlaces(static_cast<uint16_t>(def.spanTo));
    uint32_t lo = 0xffffffffu, hi = 0;
    for (uint32_t r : from) lo = std::min(lo, r);
    for (uint32_t r : to)
      if (const pe::Fn* f = idx.At(r)) hi = std::max(hi, f->end);
    if (!from.empty() && hi && lo < hi) s.zones.push_back({lo, hi});
    else if (!s.all) s.all = true, s.why = "zone span anchors out of order";
  }
  return s;
}

}  // namespace resolve
