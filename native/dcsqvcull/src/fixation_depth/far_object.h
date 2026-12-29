// The distance of what the eyes look at among the far samples of the gaze cone (DepthIn farMedianM, docs/FIXATION_DEPTH.md).
// Included by the engine module's summary and by the pupil shift harness's stand-in for it.
#ifndef DCSVR_FAR_OBJECT_H
#define DCSVR_FAR_OBJECT_H
#include <algorithm>
#include <vector>

namespace dcsvr_far_object {
constexpr float kShare = 0.12f;  // an object fills this much of the cone: a fighter's tail at 140 m does, stray samples do not
constexpr float kGap = 1.5f;     // a jump of this factor in distance ends one surface and starts the next
constexpr float kOwnM = 15.0f;   // nearer samples may be the own nose or wing, which the eyes look past

// far_m: the cone's far samples, in any order (sorted here). cone: the number of all samples in the cone. The median,
// unless a surface in front of the rest fills kShare of the cone: then that surface's median, so a thin aircraft counts
// and not the sky around it. Continuous ground is one surface and keeps its median. 0 without far samples.
inline float Distance(std::vector<float>& far_m, int cone) {
  if (far_m.empty()) return 0;
  std::sort(far_m.begin(), far_m.end());
  const auto median = [&](size_t from, size_t to) {
    const size_t mid = from + (to - from) / 2;
    return (to - from) % 2 ? far_m[mid] : 0.5f * (far_m[mid - 1] + far_m[mid]);
  };
  const float all = median(0, far_m.size());
  for (size_t from = 0, to = 0; from < far_m.size(); from = to) {
    for (to = from + 1; to < far_m.size() && far_m[to] < far_m[to - 1] * kGap;) ++to;
    if (far_m[from] >= kOwnM && static_cast<float>(to - from) >= kShare * static_cast<float>(cone)) return std::min(all, median(from, to));
  }
  return all;
}
}  // namespace dcsvr_far_object
#endif
