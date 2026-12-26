// Runtime probe, edge mode: the way back from a pixel of the panel mirror to the direction it shows. The lens is not known;
// it is learnt from the dots of the picture that was handed over straight: their directions are known, their pixels are
// seen, and a smooth map (cubic radial functions and a second-degree part) is laid through all of them. On the stored
// captures of 2026-11-15 it finds the dots of pictures turned by up to 2 degrees within 0.01 degrees in the median, and a
// column of dots it was not given, 2 degrees further out than the rest, within 0.12 degrees.
#pragma once
#include "edge_pattern.h"
#include "scene_pattern.h"
#include <algorithm>
#include <numeric>

struct Point { double x = 0, y = 0; };
struct Dot { Point at; double weight = 0; };

// The bright spots of one eye in one colour, in pixels of that eye. Spots at the panel's border are left out: they are cut.
inline std::vector<Dot> FindDots(const Image& im, int eye, int colour) {
  int W = im.w / 2, H = im.h; std::vector<Dot> out; std::vector<uint8_t> seen(size_t(W) * H, 0); std::vector<int> stack;
  auto code = [&](int x, int y) { return int(im.at(eye * W + x, y)[colour]); };
  auto weight = [&](int x, int y) { return (code(x, y) - kGrey) / double(kBright - kGrey); };
  for (int y0 = 0; y0 < H; ++y0) for (int x0 = 0; x0 < W; ++x0) {
    if (seen[size_t(y0) * W + x0] || weight(x0, y0) < 0.3) continue;
    double sum = 0, sx = 0, sy = 0; int area = 0, left = x0, right = x0, top = y0, bottom = y0; stack.assign(1, y0 * W + x0); seen[size_t(y0) * W + x0] = 1;
    while (!stack.empty()) { int i = stack.back(), x = i % W, y = i / W; stack.pop_back(); double w = weight(x, y);
      sum += w; sx += w * x; sy += w * y; ++area; left = std::min(left, x); right = std::max(right, x); top = std::min(top, y); bottom = std::max(bottom, y);
      for (int k = 0; k < 8; ++k) { static const int dx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, dy[8] = {0, 0, 1, -1, 1, -1, 1, -1}; int u = x + dx[k], v = y + dy[k];
        if (u < 0 || v < 0 || u >= W || v >= H || seen[size_t(v) * W + u] || weight(u, v) < 0.3) continue;
        seen[size_t(v) * W + u] = 1; stack.push_back(v * W + u); } }
    left -= 6; right += 6; top -= 6; bottom += 6;
    if (area < 4 || left < 0 || top < 0 || right >= W || bottom >= H) continue;
    if (std::min({code(left, y0), code(right, y0), code((left + right) / 2, top), code((left + right) / 2, bottom)}) < kGrey / 2) continue;
    out.push_back({{sx / sum, sy / sum}, sum});
  }
  return out;
}
// The biggest spot near the middle: direction (0, 0) of the picture.
inline const Dot* CentreDot(const std::vector<Dot>& dots, int W, int H) {
  const Dot* best = nullptr;
  for (auto& d : dots) if (fabs(d.at.x - W / 2) < W * 0.3 && fabs(d.at.y - H / 2) < H * 0.2 && (!best || d.weight > best->weight)) best = &d;
  return best;
}
// Which dot of the lattice each spot is: walked outwards from the middle, each step guessed from the steps before it.
inline void NameDots(const std::vector<Dot>& dots, const Point& centre, std::vector<Point>& pixel, std::vector<Point>& tangent) {
  std::map<std::pair<int, int>, Point> known; std::vector<uint8_t> used(dots.size(), 0); std::vector<std::pair<int, int>> front = {{0, 0}}, next; known[{0, 0}] = centre;
  const int D[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  auto take = [&](std::pair<int, int> q, Point guess, double reach) { double best = reach; int k = -1;
    for (size_t i = 0; i < dots.size(); ++i) { double r = hypot(dots[i].at.x - guess.x, dots[i].at.y - guess.y); if (!used[i] && r < best) { best = r; k = int(i); } }
    if (k >= 0) { used[size_t(k)] = 1; known[q] = dots[size_t(k)].at; next.push_back(q); } };
  for (size_t i = 0; i < dots.size(); ++i) if (hypot(dots[i].at.x - centre.x, dots[i].at.y - centre.y) < 1) used[i] = 1;
  // The first four: the nearest spot in each direction.
  for (auto& d : D) { double best = 1e9; Point p; for (auto& s : dots) { double x = s.at.x - centre.x, y = centre.y - s.at.y, along = x * d[0] + y * d[1], across = fabs(x * d[1]) + fabs(y * d[0]);
      if (along > 4 && across < along * 0.3 && along < best) { best = along; p = s.at; } }
    if (best < 1e9) take({d[0], d[1]}, p, 1); }
  for (front = next, next.clear(); !front.empty(); front = next, next.clear()) for (auto& at : front) for (auto& d : D) {
    std::pair<int, int> q = {at.first + d[0], at.second + d[1]}, b = {at.first - d[0], at.second - d[1]}, b2 = {b.first - d[0], b.second - d[1]}; if (known.count(q)) continue;
    Point p = known[at], step; bool have = false;
    if (known.count(b)) { step = {p.x - known[b].x, p.y - known[b].y}; have = true;
      if (known.count(b2)) { step.x += 0.8 * (step.x - (known[b].x - known[b2].x)); step.y += 0.8 * (step.y - (known[b].y - known[b2].y)); } }
    for (int side = -1; side <= 1 && !have; side += 2) { std::pair<int, int> a = {at.first + side * d[1], at.second + side * d[0]}, c = {a.first + d[0], a.second + d[1]};
      if (known.count(a) && known.count(c)) { step = {known[c].x - known[a].x, known[c].y - known[a].y}; have = true; } }
    if (have) take(q, {p.x + step.x, p.y + step.y}, std::max(4.0, 0.3 * hypot(step.x, step.y))); }
  for (auto& k : known) { tangent.push_back({k.first.first * kEdgeDotStep, k.first.second * kEdgeDotStep}); pixel.push_back(k.second); }
}

class Lens {
 public:
  bool Fit(const std::vector<Point>& pixel, const std::vector<Point>& tangent) {
    size_t n = pixel.size(), m = n + 6; at_.clear(); for (auto& p : pixel) at_.push_back({p.x / 1000, p.y / 1000});
    if (n < 30) return false;
    std::vector<double> a(m * m, 0), b(m * 2, 0); double poly[6];
    for (size_t i = 0; i < n; ++i) {
      for (size_t j = 0; j < n; ++j) a[i * m + j] = Radial(at_[i], at_[j]) + (i == j ? 1e-7 : 0);
      Poly(at_[i], poly); for (size_t k = 0; k < 6; ++k) a[i * m + n + k] = a[(n + k) * m + i] = poly[k];
      b[i * 2] = tangent[i].x; b[i * 2 + 1] = tangent[i].y;
    }
    for (size_t c = 0; c < m; ++c) { // elimination with the largest pivot
      size_t p = c; for (size_t r = c + 1; r < m; ++r) if (fabs(a[r * m + c]) > fabs(a[p * m + c])) p = r;
      if (fabs(a[p * m + c]) < 1e-14) return false;
      if (p != c) { std::swap_ranges(&a[p * m], &a[p * m] + m, &a[c * m]); std::swap_ranges(&b[p * 2], &b[p * 2] + 2, &b[c * 2]); }
      for (size_t r = c + 1; r < m; ++r) { double f = a[r * m + c] / a[c * m + c]; if (f == 0) continue;
        for (size_t k = c; k < m; ++k) a[r * m + k] -= f * a[c * m + k]; b[r * 2] -= f * b[c * 2]; b[r * 2 + 1] -= f * b[c * 2 + 1]; }
    }
    for (size_t c = m; c-- > 0;) for (int k = 0; k < 2; ++k) { double v = b[c * 2 + k]; for (size_t j = c + 1; j < m; ++j) v -= a[c * m + j] * b[j * 2 + k]; b[c * 2 + k] = v / a[c * m + c]; }
    weight_ = b; return true;
  }
  Point At(double x, double y) const {
    Point p{x / 1000, y / 1000}, t; double poly[6]; size_t n = at_.size();
    for (size_t i = 0; i < n; ++i) { double r = Radial(p, at_[i]); t.x += r * weight_[i * 2]; t.y += r * weight_[i * 2 + 1]; }
    Poly(p, poly); for (size_t k = 0; k < 6; ++k) { t.x += poly[k] * weight_[(n + k) * 2]; t.y += poly[k] * weight_[(n + k) * 2 + 1]; }
    return t;
  }

 private:
  static double Radial(const Point& a, const Point& b) { double r2 = (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); return r2 * sqrt(r2); }
  static void Poly(const Point& p, double o[6]) { o[0] = 1; o[1] = p.x; o[2] = p.y; o[3] = p.x * p.x; o[4] = p.x * p.y; o[5] = p.y * p.y; }
  std::vector<Point> at_; std::vector<double> weight_;
};
// A lens read once at every eighth pixel; between them it is straight enough (0.001 degrees).
class LensGrid {
 public:
  void Read(const Lens& lens, int w, int h) {
    n_ = w / kStep + 2; int rows = h / kStep + 2; v_.resize(size_t(n_) * rows);
    SceneRows(rows, [&](int j) { for (int i = 0; i < n_; ++i) v_[size_t(j) * n_ + i] = lens.At(i * kStep, j * kStep); });
  }
  Point At(double x, double y) const {
    double u = std::max(0.0, x / kStep), v = std::max(0.0, y / kStep); int i = std::min(int(u), n_ - 2), j = std::min(int(v), int(v_.size() / size_t(n_)) - 2); double a = u - i, b = v - j;
    const Point* p = &v_[size_t(j) * n_ + i]; const Point* q = p + n_;
    return {(p[0].x * (1 - a) + p[1].x * a) * (1 - b) + (q[0].x * (1 - a) + q[1].x * a) * b, (p[0].y * (1 - a) + p[1].y * a) * (1 - b) + (q[0].y * (1 - a) + q[1].y * a) * b};
  }

 private:
  static constexpr int kStep = 8; int n_ = 0; std::vector<Point> v_;
};
