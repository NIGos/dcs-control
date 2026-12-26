// Runtime probe, edge mode (EDGE.md): the test picture and the geometry of a turned picture. Shared by the capture side
// (edge_run.h), the reader (edge_read.h) and the fake runtime of the tests. No Windows, no graphics.
//
// The picture is one grey with dots on a tangent lattice, from which the reader learns the lens. Beyond today's edge,
// at the left and at the right, a bright line stands at every whole degree, with its number, and the grey gets one step
// darker behind each line: so a line that is seen says by its two greys which one it is, wherever it lands. Nothing marks
// today's edge itself: a line of the compositor's own there would stand alone on the grey.
#pragma once
#include "common.h"

constexpr double kDegrees = 57.29577951308232;
constexpr int kGrey = 120, kBright = 235, kGreyStep = 12, kEdgeLines = 5;
// The lattice is chosen so that its last columns stand within a degree of the panel's border at both sides.
constexpr double kEdgeDotStep = 0.08, kEdgeDotRadius = 0.010, kEdgeCentreRadius = 0.032; // tangent
constexpr double kEdgeLineHalf = 0.15;                                                   // degrees
constexpr double kEdgeWide = 6, kEdgeRim = 2, kEdgeSoft = 16;                            // degrees per side

inline double Degrees(double tangent) { return atan(tangent) * kDegrees; }
inline double Tangent(double degrees) { return tan(degrees / kDegrees); }

// Degrees beyond the left or right side of `today`; negative inside it.
inline double Beyond(const Fov& today, double x) {
  double a = Degrees(x), left = Degrees(today.l) - a, right = a - Degrees(today.r);
  return left > right ? left : right;
}
inline int BandGrey(int band) { return kGrey - kGreyStep * (band < 0 ? 0 : (band > kEdgeLines ? kEdgeLines : band)); }

// The number of a line, 3 x 5 cells, in the band behind it, at four heights.
inline bool InDigit(int n, double across, double y) {
  static const char* kShape[kEdgeLines] = {".#.##..#..#.###", "##...#.#.#..###", "##...#.#...###.", "#.##.####..#..#", "####..##...###."};
  double u = (across - 0.2) / 0.6, height = fabs(fabs(Degrees(y)) - 24);
  if (n < 1 || n > kEdgeLines || u < 0 || u >= 1 || height > 8) return false;
  double from = Degrees(y) > 0 ? 24 - Degrees(y) : -24 - Degrees(y); // down is positive, from the middle of the pair
  double v = (fmod(from + 24, 8) - 2) / 2.5;
  if (v < 0 || v >= 1) return false;
  return kShape[n - 1][int(v * 5) * 3 + int(u * 3)] == '#';
}
// The code (0-255, all three colours alike) the picture shows in direction (x, y), in tangents.
inline int EdgeCode(const Fov& today, double x, double y) {
  double beyond = Beyond(today, x);
  if (beyond >= 0) {
    int band = int(beyond), line = int(beyond + 0.5);
    if (line >= 1 && line <= kEdgeLines && fabs(beyond - line) < kEdgeLineHalf) return kBright;
    double across = beyond - band;
    if (InDigit(band, Degrees(x) > 0 ? across : 1 - across, y)) return kBright;
    return BandGrey(band);
  }
  if (x * x + y * y < kEdgeCentreRadius * kEdgeCentreRadius) return kBright;
  double cx = floor(x / kEdgeDotStep + 0.5) * kEdgeDotStep, cy = floor(y / kEdgeDotStep + 0.5) * kEdgeDotStep;
  bool dot = (cx * cx + cy * cy > 1e-9) && Beyond(today, cx) < -1 && cy < today.u - 0.03 && cy > today.d + 0.03;
  if (dot && (x - cx) * (x - cx) + (y - cy) * (y - cy) < kEdgeDotRadius * kEdgeDotRadius) return kBright;
  return kGrey;
}

// The same where the picture is one flat grey for `margin` degrees around (x, y), and -1 near a line, a number or a dot.
inline int FlatCode(const Fov& today, double x, double y, double margin) {
  double beyond = Beyond(today, x);
  if (beyond >= 0) {
    int band = int(beyond), line = int(beyond + 0.5);
    if (line >= 1 && line <= kEdgeLines && fabs(beyond - line) < kEdgeLineHalf + margin) return -1;
    return band >= 1 && band <= kEdgeLines && fabs(fabs(Degrees(y)) - 24) < 8 + margin ? -1 : BandGrey(band);
  }
  double wide = margin / kDegrees * (1 + x * x + y * y), r = kEdgeCentreRadius + wide;
  if (x * x + y * y < r * r) return -1;
  double cx = floor(x / kEdgeDotStep + 0.5) * kEdgeDotStep, cy = floor(y / kEdgeDotStep + 0.5) * kEdgeDotStep; r = kEdgeDotRadius + wide;
  return Beyond(today, cx) < -1 && (x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r ? -1 : kGrey;
}

// `today`, `width` pixels wide, with whole pixels added at both sides, at least `degrees` each: the pixels stay as large
// as they were and the field of view grows by exactly the pixels that were added.
struct Widened { int width = 0, left = 0, right = 0; Fov fov; };
inline Widened WidenSides(const Fov& today, int width, double degrees) {
  double perPixel = (today.r - today.l) / width;
  Widened w; w.fov = today;
  w.left = int(ceil((today.l - Tangent(Degrees(today.l) - degrees)) / perPixel));
  w.right = int(ceil((Tangent(Degrees(today.r) + degrees) - today.r) / perPixel));
  w.width = width + w.left + w.right;
  w.fov.l = today.l - w.left * perPixel; w.fov.r = today.r + w.right * perPixel;
  return w;
}
inline Fov WidenAll(const Fov& f, double degrees) {
  return {Tangent(Degrees(f.l) - degrees), Tangent(Degrees(f.r) + degrees), Tangent(Degrees(f.u) + degrees), Tangent(Degrees(f.d) - degrees)};
}
inline bool Inside(const Fov& f, double x, double y) { return x > f.l && x < f.r && y > f.d && y < f.u; }

// A picture handed over turned to the left by `yaw` degrees: the direction of the picture seen in direction (x, y) of the head.
inline bool ToPicture(double yaw, double x, double y, double* px, double* py) {
  double c = cos(yaw / kDegrees), s = sin(yaw / kDegrees), depth = c - x * s;
  if (depth <= 1e-3) return false;
  *px = (x * c + s) / depth; *py = y / depth;
  return true;
}
