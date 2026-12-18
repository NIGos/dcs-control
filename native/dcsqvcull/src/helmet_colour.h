#pragma once
// A VIEW pixel for one *specific* pair of finished images. The clean and
// direct inputs must already have identical exposure, projection, sampling,
// effects and quantization. Neither an HDR stroke nor a signed emission is a
// compositor colour. A different background requires another solve.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace helmet_colour {
struct Pixel {
  uint8_t rgb[3]{}, alpha{};
};
inline double linear(uint8_t code) {
  const double v = code / 255.;
  return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
}
inline uint8_t encode(double light) {
  const double v = std::clamp(light, 0., 1.);
  return static_cast<uint8_t>(std::lround(255 * (v <= .0031308 ? 12.92*v : 1.055*std::pow(v,1./2.4)-.055)));
}
// Linear-light premultiplied over. Find the smallest shared alpha such
// that 0 <= F - (1-a) C <= a for all channels, including negative deltas.
// Round alpha UP before solving RGB. Requires an sRGB texture, not UNORM.
inline Pixel solve(const uint8_t* direct, const uint8_t* clean) {
  double f[3], c[3], alpha = 0;
  for (int k = 0; k < 3; ++k) {
    f[k] = linear(direct[k]);
    c[k] = linear(clean[k]);
    if (f[k] < c[k]) alpha = std::max(alpha, (c[k]-f[k]) / c[k]);
    if (f[k] > c[k]) alpha = std::max(alpha, (f[k]-c[k]) / (1-c[k]));
  }
  Pixel p;
  p.alpha = static_cast<uint8_t>(std::ceil(255*alpha));
  const double a = p.alpha / 255.;
  for (int k = 0; k < 3; ++k) {
    auto code = encode(f[k] - (1-a)*c[k]);
    if (code && linear(code) > a) --code;
    p.rgb[k] = code;
  }
  return p;
}
}  // namespace helmet_colour
