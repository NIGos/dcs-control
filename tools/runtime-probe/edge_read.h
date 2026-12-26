// Runtime probe, edge mode: what the captures say (EDGE.md). Shared by probe_edge.cpp and nothing else; kept apart from it so
// that the reading and the verdicts stand in two files.
#pragma once
#include "edge_lens.h"
#include <thread>

struct EdgeShot { Case c; Image im; bool layers = false; double yaw = 0; std::string picture; };
struct EdgeEye { Fov today, wide; LensGrid lens[3]; int dots = 0; double lensError = 99; std::vector<float> light[3]; }; // light: how bright the mirror shows our grey there, 1 = fully; it fades towards the border

inline bool CalibrateColour(EdgeEye& eye, const EdgeShot& rest, const EdgeShot& flat, int e, int c, std::string* why) {
  int W = rest.im.w / 2, H = rest.im.h;
  // The dots are looked for in a picture without the fade at the border, which would pull the outer ones inwards.
  std::vector<float>& light = eye.light[c]; light.resize(size_t(W) * H); Image even = rest.im;
  for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { float l = light[size_t(y) * W + x] = flat.im.at(e * W + x, y)[c] / float(kGrey); uint8_t& p = even.at(e * W + x, y)[c]; p = l < 0.25f ? 0 : uint8_t(std::min(255.f, p / l + 0.5f)); }
  std::vector<Dot> dots = FindDots(even, e, c); const Dot* centre = CentreDot(dots, W, H); std::vector<Point> pixel, tangent; Lens lens;
  if (centre) NameDots(dots, centre->at, pixel, tangent);
  if (pixel.size() < 300 || !lens.Fit(pixel, tangent)) { *why = "eye " + std::to_string(e) + ": only " + std::to_string(pixel.size()) + " dots found in the picture at rest"; return false; }
  if (c == 1) { // how far a column is missed that the lens was not told about: the last one of each side
    eye.dots = int(pixel.size()); double left = 0, right = 0; for (auto& t : tangent) { left = std::min(left, t.x); right = std::max(right, t.x); }
    auto last = [&](const Point& t) { return t.x < left + 0.01 || t.x > right - 0.01; };
    std::vector<Point> p, t; for (size_t i = 0; i < pixel.size(); ++i) if (!last(tangent[i])) { p.push_back(pixel[i]); t.push_back(tangent[i]); }
    Lens less; if (!less.Fit(p, t)) { *why = "no lens"; return false; }
    std::vector<double> miss; for (size_t i = 0; i < pixel.size(); ++i) if (last(tangent[i]) && fabs(Degrees(tangent[i].y)) < 20) miss.push_back(fabs(Degrees(less.At(pixel[i].x, pixel[i].y).x) - Degrees(tangent[i].x)));
    std::sort(miss.begin(), miss.end()); if (!miss.empty()) eye.lensError = miss[miss.size() * 9 / 10];
  }
  eye.lens[c].Read(lens, W, H); return true;
}
inline bool Calibrate(EdgeEye eyes[2], const EdgeShot& rest, const EdgeShot& flat, std::string* why) {
  std::string wrong[6]; std::vector<std::thread> work;
  for (int i = 0; i < 6; ++i) work.emplace_back([&, i] { CalibrateColour(eyes[i / 3], rest, flat, i / 3, i % 3, &wrong[i]); });
  for (auto& t : work) t.join();
  for (auto& w : wrong) if (!w.empty()) { *why = w; return false; }
  return true;
}

// ---- one side of one eye in one capture ----
struct SeenLine { int number = 0; double at = 0, error = 0; };
struct EdgeSide {
  std::vector<SeenLine> lines;  // lines the panel shows, by the greys beside them; `at` is where they stand, in degrees beyond today's edge
  double reach = 0;             // how far beyond today's edge the panel looks at mid height, in degrees
  int covered = 0, black = 0;   // pixels the picture must fill, and those of them that are black
  int blackRows = 0; double blackRun = 0; // rows with a black run of 4 pixels or more, and the longest in degrees
  int past = 0, pastBlack = 0;  // the same beyond today's edge only
  int empty = 0, panel = 0;     // pixels of the panel this picture cannot reach, and all of them
  double line = 0, lineAt = 0;  // the largest share of rows that show a wrong colour at one place, and that place
};
constexpr int kBins = 140; // 0.05 degrees each, from 1 degree inside today's edge to 6 beyond it
inline double BinAt(int i) { return -1 + (i + 0.5) * 0.05; }

inline void ReadLines(EdgeSide& s, const std::vector<double>& sum, const std::vector<int>& count) {
  std::vector<double> p(kBins, -1); for (int i = 0; i < kBins; ++i) if (count[size_t(i)] >= 50) { p[size_t(i)] = sum[size_t(i)] / count[size_t(i)]; s.reach = BinAt(i) + 0.025; }
  auto grey = [&](double from, double to) { std::vector<double> v; for (int i = 0; i < kBins; ++i) if (BinAt(i) > from && BinAt(i) < to && p[size_t(i)] >= 0) v.push_back(p[size_t(i)]); if (v.size() < 3) return -1.0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
  // How much brighter a line's width around each place is than the greys at both sides of it; the best place within half a degree.
  std::vector<double> stands(kBins, 0), left(kBins, 0), right(kBins, 0);
  for (int i = 3; i + 3 < kBins; ++i) {
    double v = 0; bool all = true; for (int k = -3; k <= 3; ++k) { v += p[size_t(i + k)] / 7; all = all && p[size_t(i + k)] >= 0; }
    double a = BinAt(i); left[size_t(i)] = grey(a - 0.67, a - 0.38); right[size_t(i)] = grey(a + 0.38, a + 0.67);
    if (all && left[size_t(i)] >= 0 && right[size_t(i)] >= 0) stands[size_t(i)] = v - std::max(left[size_t(i)], right[size_t(i)]);
  }
  for (int i = 0; i < kBins; ++i) {
    double v = stands[size_t(i)]; bool top = v > 25; for (int k = -10; k <= 10 && top; ++k) if (i + k >= 0 && i + k < kBins && (stands[size_t(i + k)] > v || (k < 0 && stands[size_t(i + k)] == v))) top = false;
    if (!top) continue;
    double w = 0, at = 0; for (int k = -7; k <= 7; ++k) if (i + k >= 0 && i + k < kBins) { double q = p[size_t(i + k)] - (k < 0 ? left : right)[size_t(i)]; if (q > 0) { w += q; at += q * BinAt(i + k); } }
    SeenLine l; l.at = at / w; l.number = int(floor((kGrey + kGreyStep / 2.0 - (left[size_t(i)] + right[size_t(i)]) / 2) / kGreyStep + 0.5)); l.error = l.at - l.number; s.lines.push_back(l);
  }
}
// `flat`: how many degrees a pixel must be away from anything drawn before its colour is judged.
inline void ReadSides(const EdgeEye& eye, const EdgeShot& shot, int e, const Fov& picture, EdgeSide out[2], double flat = 0.25) {
  int W = shot.im.w / 2, H = shot.im.h; double todayLeft = Degrees(eye.today.l), todayRight = Degrees(eye.today.r);
  std::vector<double> sum[2]; std::vector<int> count[2], judged[2], wrong[2];
  for (int s = 0; s < 2; ++s) { sum[s].assign(kBins, 0); count[s].assign(kBins, 0); judged[s].assign(kBins, 0); wrong[s].assign(kBins, 0); out[s] = EdgeSide(); }
  for (int y = 0; y < H; ++y) {
    int run[2] = {}, longest[2] = {}; double runFrom[2] = {}, longestAngle[2] = {};
    std::vector<double> rowSum[2]; std::vector<int> rowCount[2], rowJudged[2], rowWrong[2];
    for (int s = 0; s < 2; ++s) { rowSum[s].assign(kBins, 0); rowCount[s].assign(kBins, 0); rowJudged[s].assign(kBins, 0); rowWrong[s].assign(kBins, 0); }
    for (int x = 0; x < W; ++x) {
      const uint8_t* p = shot.im.at(e * W + x, y); double seen[3], px[3], py[3]; float light = 1; bool inside = true, black = true;
      for (int c = 0; c < 3; ++c) { light = std::min(light, eye.light[c][size_t(y) * W + x]); if (light < 0.25f) break; }
      if (light < 0.25f) { for (int s = 0; s < 2; ++s) run[s] = 0; continue; }
      double angle = 0; bool ahead = true;
      for (int c = 0; c < 3; ++c) { Point t = eye.lens[c].At(x, y); if (c == 1) angle = Degrees(t.x); ahead = ahead && ToPicture(shot.yaw, t.x, t.y, &px[c], &py[c]); if (!ahead) break; seen[c] = p[c] / double(eye.light[c][size_t(y) * W + x]);
        // half a degree of doubt about where the picture ends
        Fov f = {Tangent(Degrees(picture.l) + 0.5), Tangent(Degrees(picture.r) - 0.5), Tangent(Degrees(picture.u) - 0.5), Tangent(Degrees(picture.d) + 0.5)};
        inside = inside && Inside(f, px[c], py[c]); black = black && seen[c] < BandGrey(kEdgeLines) / 2; }
      if (!ahead) continue;
      double b = Beyond(eye.today, px[1]); int s = Degrees(px[1]) - todayRight > todayLeft - Degrees(px[1]) ? 1 : 0, bin = int(floor((b + 1) / 0.05));
      EdgeSide& side = out[s]; bool bright = light > 0.5f; if (bright) { ++side.panel; if (!Inside(picture, px[1], py[1])) ++side.empty; }
      bool mid = fabs(Degrees(py[1])) < 14; // between the numbers, where the lens is known best
      if (mid && bin >= 0 && bin < kBins) { rowSum[s][size_t(bin)] += seen[1]; ++rowCount[s][size_t(bin)]; }
      if (!inside || !bright) { run[s] = 0; continue; }
      ++side.covered; side.black += black; if (b > 0.3) { ++side.past; side.pastBlack += black; }
      if (black) { if (!run[s]++) runFrom[s] = angle; if (run[s] > longest[s]) { longest[s] = run[s]; longestAngle[s] = angle - runFrom[s]; } } else run[s] = 0;
      if (bin < 0 || bin >= kBins || !mid) continue;
      int code[3]; bool isFlat = true; for (int c = 0; c < 3; ++c) { code[c] = FlatCode(eye.today, px[c], py[c], flat); isFlat = isFlat && code[c] > 0 && code[c] == code[0]; }
      if (!isFlat) continue;
      double high = std::max({seen[0], seen[1], seen[2]}), low = std::min({seen[0], seen[1], seen[2]}); ++rowJudged[s][size_t(bin)]; rowWrong[s][size_t(bin)] += high - low > 14;
    }
    for (int s = 0; s < 2; ++s) { if (longest[s] >= 4) { ++out[s].blackRows; out[s].blackRun = std::max(out[s].blackRun, fabs(longestAngle[s])); }
      for (size_t i = 0; i < size_t(kBins); ++i) { if (rowCount[s][i]) { sum[s][i] += rowSum[s][i] / rowCount[s][i]; ++count[s][i]; } if (rowJudged[s][i]) { ++judged[s][i]; wrong[s][i] += rowWrong[s][i] > 0; } } }
  }
  for (int s = 0; s < 2; ++s) { ReadLines(out[s], sum[s], count[s]);
    for (int i = 0; i + 2 < kBins; ++i) { int n = 0, k = 0; for (int j = i; j < i + 3; ++j) { n = std::max(n, judged[s][size_t(j)]); k += wrong[s][size_t(j)]; } // three bins: a line is not bound to one
      if (n >= 50 && std::min(1.0, double(k) / n) > out[s].line) { out[s].line = std::min(1.0, double(k) / n); out[s].lineAt = BinAt(i + 1); } } }
}
// How far the picture was really turned: where its middle stands.
inline double FoundTurn(const EdgeEye& eye, const EdgeShot& shot, int e) {
  std::vector<Dot> dots = FindDots(shot.im, e, 1); const Dot* c = CentreDot(dots, shot.im.w / 2, shot.im.h); return c ? -Degrees(eye.lens[1].At(c->at.x, c->at.y).x) : 0;
}
