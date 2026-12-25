// The two eyes' views as headset settings make them (Pimax lens offsets and crops, canted runtimes): tangents left, right,
// up, down per eye, and the outward cant. Used by the view tests: nothing in the module may need two equal, mirrored eyes.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace eyelay {

struct Eye {
  double l, r, u, d;
  double W() const { return r - l; }
  double H() const { return u - d; }
};
struct Layout {
  const char* name;
  Eye e[2];
  double cantDeg;  // each eye turned outward
};
constexpr Eye Mirror(Eye e) { return {-e.r, -e.l, e.u, e.d}; }
constexpr Eye Moved(Eye e, double dy) { return {e.l, e.r, e.u + dy, e.d + dy}; }
constexpr Eye Cut(Eye e, double l, double r, double u, double d) { return {e.l * l, e.r * r, e.u * u, e.d * d}; }
constexpr Eye kA{-1.5293, 1.0324, 1.2648, -1.2648}, kB{-2.465, 1.045, 1.643, -1.643};
constexpr Eye kBr{-1.045, 2.2215, 1.643, -1.643};  // GitHub #78: 1824 against 1960 px of focus width
constexpr Eye kF{-1.2, 1.1, 1.2, -1.2}, kG{-0.6, 0.6, 0.6, -0.6};
constexpr Layout kLayouts[] = {
    {"A equal, mirrored", {kA, Mirror(kA)}, 0},
    {"B one eye wider (#78)", {kB, kBr}, 0},
    {"C one eye higher", {Moved(kA, 0.05), Moved(Mirror(kA), -0.05)}, 0},
    {"C one eye taller", {kA, {-1.0324, 1.5293, 1.18, -1.18}}, 0},  // how Pimax's runtime gives a vertical offset
    {"D wider and higher", {Moved(kB, 0.05), Moved(kBr, -0.05)}, 0},
    {"E crop per eye", {Cut(kA, 0.9, 0.8, 0.9, 0.7), Cut(Mirror(kA), 0.6, 0.7, 0.6, 0.8)}, 0},
    {"E crop, the other eye", {Cut(kA, 0.7, 0.6, 0.6, 0.8), Cut(Mirror(kA), 0.8, 0.9, 0.9, 0.7)}, 0},
    {"E crop, one eye 40 %", {Cut(kA, 0.9, 0.9, 0.9, 0.9), Cut(Mirror(kA), 0.6, 0.6, 0.6, 0.6)}, 0},
    {"F canted 5 degrees", {kF, Mirror(kF)}, 5},
    {"G narrow, symmetric", {kG, kG}, 0},
};

// The focus view of an eye: `section` of its width and height around the direction (tx, ty) (tangents of the eye's own
// frame), moved inside the eye's view.
inline Eye Focus(const Eye& e, double section, double tx, double ty) {
  const double w = e.W() * section, h = e.H() * section;
  const double l = std::clamp(tx - w / 2, e.l, e.r - w), d = std::clamp(ty - h / 2, e.d, e.u - h);
  return {l, l + w, d + h, d};
}

// Pixel widths of the four views (periphery L, R, focus L, R): one density for each pair, even sizes.
inline void Widths(const Layout& y, double section, double periPx, double focusPx, uint32_t (&w)[4]) {
  for (int k = 0; k < 2; ++k) {
    w[k] = static_cast<uint32_t>(y.e[k].W() * periPx / 2 + 0.5) * 2;
    w[2 + k] = static_cast<uint32_t>(y.e[k].W() * section * focusPx / 2 + 0.5) * 2;
  }
}

}  // namespace eyelay
