// The rows of DCS's terrain constants that differ between two of the four views of a frame: b11 (TerrainContext) and b7
// (cPerView), over both pairings (left / right periphery, periphery / focus of one eye) of four recorded frames
// (2026-11, DCS 2.9.30). What the two surface shaders read beside them was the same in every pair; tools/sps_bench says so when it is not.
#pragma once
#include <utility>
#include <vector>
#include "per_eye_pass.h"

namespace spsrows {
inline std::vector<pep::ViewRow> Of(std::initializer_list<std::pair<uint32_t, uint32_t>> r) {
  std::vector<pep::ViewRow> o;
  for (const auto& x : r)
    for (uint32_t k = x.first; k <= x.second; ++k) o.push_back({k, 0xf});
  return o;
}
inline std::vector<pep::ViewRow> Rows11() {
  auto r = Of({{0, 14}, {16, 17}, {20, 25}, {28, 33}, {36, 39}, {69, 70}});
  r.push_back({44, 0xc});  // x and y are the same in both; the shaders branch on x
  r.push_back({132, 0x3});
  return r;
}
inline std::vector<pep::ViewRow> Rows7() {
  return Of({{8, 14}, {16, 17}, {20, 21}, {24, 25}, {27, 37}, {39, 39}, {98, 98}, {100, 100}, {106, 107}, {109, 110}, {112, 113}});
}
}  // namespace spsrows
