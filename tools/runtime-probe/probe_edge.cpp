// Runtime probe, edge mode, reading side (EDGE.md): reads the captures of `probe_run --edge` and says PASS, FAIL or NO VERDICT
// for each point of the plan for a picture with soft sides ("Clear edges").
//   probe_edge <outdir>          exit code 0 all points pass, 1 one fails, 2 no verdict on one
// Build with build.bat.
#include "edge_read.h"
#include <array>
#include <cstdarg>
#include <cstdio>

enum Verdict { kPass, kFail, kNone };
static FILE* g_report = nullptr; static bool g_failed = false, g_open = false;
static void Say(const char* f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); printf("%s\n", b); if (g_report) fprintf(g_report, "%s\n", b); }
static void Point_(int n, Verdict v, const char* what, const std::string& detail) {
  Say("%d  %-10s  %s%s%s", n, v == kPass ? "PASS" : (v == kFail ? "FAIL" : "NO VERDICT"), what, detail.empty() ? "" : ": ", detail.c_str()); g_failed |= v == kFail; g_open |= v == kNone;
}
static std::string Form(const char* f, ...) { char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); return b; }
static const char* SideName(int eye, int side) { return eye == side ? "temple" : "nose"; } // the left eye's left side is at the temple
static const char* EyeName(int eye) { return eye ? "right eye" : "left eye"; }
static Fov FovOf(const Case& c, const std::string& p) { return {Num(c, (p + "l").c_str()), Num(c, (p + "r").c_str()), Num(c, (p + "u").c_str()), Num(c, (p + "d").c_str())}; }
static Case Load(const std::string& path) { Case c; LoadCase(path, c); return c; }

// The compositor's time of `way` against today's picture, round by round, and twice the uncertainty of the mean.
struct Dearer { int rounds = 0; double today = 0, more = 0, doubt = 0; std::string trouble; };
static Dearer Compare(const std::vector<Case>& timings, const std::string& way) {
  std::map<int, double> base, other; Dearer d; double lowClock = 1e9, highClock = 0;
  for (auto& c : timings) { std::string p = Str(c, "picture"); if (p != "today" && p != way) continue;
    if (Num(c, "end_failures") > 0) d.trouble = "xrEndFrame failed during the timing";
    if (Num(c, "frames") < 0.9 * Num(c, "refreshes")) d.trouble = "the probe did not hold the headset's rate";
    double mhz = Num(c, "core_mhz"); if (mhz > 0) { lowClock = std::min(lowClock, mhz); highClock = std::max(highClock, mhz); }
    (p == "today" ? base : other)[int(Num(c, "round"))] = Num(c, "ms"); }
  std::vector<double> diff; for (auto& b : base) if (other.count(b.first)) { diff.push_back(other[b.first] - b.second); d.today += b.second; }
  d.rounds = int(diff.size()); if (!d.rounds) { d.trouble = "no times"; return d; }
  d.today /= d.rounds; for (double x : diff) d.more += x / d.rounds; double var = 0; for (double x : diff) var += (x - d.more) * (x - d.more);
  d.doubt = d.rounds > 1 ? 2 * sqrt(var / (d.rounds - 1) / d.rounds) : 99;
  if (d.trouble.empty() && d.rounds < 4) d.trouble = "too few rounds";
  if (d.trouble.empty() && d.today < 0.05) d.trouble = "the counter does not see the compositor's work";
  if (d.trouble.empty() && highClock > lowClock * 1.1) d.trouble = Form("the card's clock moved between %.0f and %.0f MHz", lowClock, highClock);
  return d;
}
static Verdict Judge(const Dearer& d, double limit) { return !d.trouble.empty() ? kNone : (d.more + d.doubt <= limit ? kPass : (d.more - d.doubt > limit ? kFail : kNone)); }
static std::string Tell(const Dearer& d, double limit) {
  if (!d.rounds) return d.trouble;
  std::string s = Form("%+.3f ms a refresh (+-%.3f, limit %.2f, today's picture %.3f, %d rounds)", d.more, d.doubt, limit, d.today, d.rounds); return d.trouble.empty() ? s : s + "; " + d.trouble;
}

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: probe_edge <outdir>\n"); return 2; }
  CoInitializeEx(nullptr, COINIT_MULTITHREADED); std::string dir = argv[1]; g_report = fopen((dir + "\\edge.txt").c_str(), "w");
  std::vector<EdgeShot> shots; std::vector<Case> timings; Case run = Load(dir + "\\run.txt");
  WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(Wide(dir + "\\*.txt").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) { do { std::string name; for (const wchar_t* c = fd.cFileName; *c; ++c) name += char(*c);
      if (name.rfind("timing_", 0) == 0) { timings.push_back(Load(dir + "\\" + name)); continue; }
      if (name.rfind("case", 0) != 0) continue;
      EdgeShot s; s.c = Load(dir + "\\" + name); s.picture = Str(s.c, "picture"); s.layers = s.picture == "layers"; s.yaw = Num(s.c, "yaw");
      if (Str(s.c, "kind") == "edge-wide" && Str(s.c, "mirror") == "screen" && LoadPng(Wide(dir + "\\" + name.substr(0, name.size() - 4) + ".png"), s.im)) shots.push_back(std::move(s));
    } while (FindNextFileW(h, &fd)); FindClose(h); }
  auto find = [&](const std::string& picture, double yaw) -> const EdgeShot* { for (auto& s : shots) if (s.picture == picture && fabs(s.yaw - yaw) < 0.01) return &s; return nullptr; };

  Say("Picture %s, wider %s, with the rim %s; display %s (left eye: left, right, up, down)", Str(run, "today").c_str(), Str(run, "wide").c_str(), Str(run, "rim").c_str(), Str(run, "fov0").c_str());
  Say("Runtime: field of view may change: %s; hidden mesh: %s; largest picture %s; frames refused: %s%s", Str(run, "fov_mutable") == "1" ? "yes" : (Str(run, "fov_mutable") == "0" ? "no" : Str(run, "fov_mutable").c_str()), Str(run, "mesh").c_str(),
      Str(run, "max_image").c_str(), Str(run, "end_failures").c_str(), Num(run, "end_failures") > 0 ? (", last error " + Str(run, "end_error")).c_str() : "");

  static EdgeEye eyes[2]; const EdgeShot *rest = find("wide", 0), *flat = find("flat", 0); std::string why = rest && flat ? "" : "no capture of the picture at rest"; bool ready = rest && flat;
  for (int e = 0; e < 2 && ready; ++e) { eyes[e].today = FovOf(rest->c, "eye" + std::to_string(e)); eyes[e].wide = FovOf(rest->c, "fovA" + std::to_string(e)); }
  ready = ready && Calibrate(eyes, *rest, *flat, &why);
  if (ready) Say("Lens learnt from %d and %d dots; a column of dots it was not told about is missed by %.2f and %.2f degrees", eyes[0].dots, eyes[1].dots, eyes[0].lensError, eyes[1].lensError);
  double lensError = std::max(eyes[0].lensError, eyes[1].lensError);

  // The points that the captures decide, over every turned picture.
  double worstLine = 0; std::string worstLineAt, missing, blackAt, colourAt, layerAt; int linesSeen = 0, turned = 0, sidesAtFive = 0, controls = 0, controlsBlack = 0, cut = 0; double colour = 0, layerColour = 0; bool black = false;
  std::vector<std::array<EdgeSide, 2>> read(shots.size() * 2); std::vector<std::thread> work;
  for (size_t i = 0; i < read.size() && ready; ++i) work.emplace_back([&, i] { const EdgeShot& s = shots[i / 2]; const EdgeEye& eye = eyes[i % 2];
    ReadSides(eye, s, int(i % 2), s.layers || s.picture == "flat" ? WidenAll(eye.today, kEdgeSoft) : (s.picture == "wide" ? eye.wide : eye.today), read[i].data()); });
  for (auto& t : work) t.join();
  for (size_t i = 0; i < read.size() && ready; ++i) {
    const EdgeShot& s = shots[i / 2]; int e = int(i % 2); const auto& side = read[i];
    int out = s.yaw < 0 ? 0 : 1; // turned to the left, the picture shows what lies past its right side
    std::string who = Form("%s, %s, turned %+.0f", EyeName(e), SideName(e, out), s.yaw); const EdgeSide& o = side[size_t(out)];
    if (s.picture == "today" && s.yaw != 0) { // the comparison: here the panel has to show black past the picture
      ++controls; double share = o.panel ? double(o.empty) / o.panel : 0; std::vector<int> n(2, 0); int W = s.im.w / 2;
      for (int y = s.im.h / 3; y < s.im.h * 2 / 3; y += 4) for (int x = 0; x < W; ++x) { Point t = eyes[e].lens[1].At(x, y); double px, py; if (eyes[e].light[1][size_t(y) * W + x] < 0.5f || !ToPicture(s.yaw, t.x, t.y, &px, &py) || Beyond(eyes[e].today, px) < 0.5) continue;
        ++n[0]; n[1] += s.im.at(e * W + x, y)[1] < 20; }
      bool dark = n[0] > 100 && n[1] > n[0] * 0.8; controlsBlack += dark; Say("   today's picture  %-30s %.1f %% of the side past it, %s", who.c_str(), share * 100, dark ? "black as expected" : "NOT black"); continue;
    }
    if (s.layers) { for (const EdgeSide& d : side) if (d.line > layerColour) { layerColour = d.line; layerAt = Form("%s, turned %+.0f, %.1f degrees from the edge", EyeName(e), s.yaw, d.lineAt); } continue; }
    if (s.picture != "wide") continue;
    for (int k = 0; k < 2; ++k) if (side[size_t(k)].line > colour) { colour = side[size_t(k)].line; colourAt = Form("%s, %s, turned %+.0f, %.1f degrees from today's edge", EyeName(e), SideName(e, k), s.yaw, side[size_t(k)].lineAt); }
    if (s.yaw == 0) continue;
    ++turned; std::string seen; int nearest = 0;
    for (auto& l : o.lines) { ++linesSeen; nearest = std::max(nearest, l.number); seen += Form(" %d at %.2f", l.number, l.at); if (fabs(l.error) > worstLine) { worstLine = fabs(l.error); worstLineAt = who; } }
    // Every line has to be there that the panel can show with a third of a degree to spare behind it.
    for (int n = 1; n <= kEdgeLines && n + 0.9 < o.reach; ++n) { bool have = false; for (auto& l : o.lines) have |= l.number == n; if (!have) missing += (missing.empty() ? "" : ", ") + Form("line %d (%s)", n, who.c_str()); }
    if (fabs(s.yaw) == 5) { sidesAtFive += nearest > 0; cut += o.past > 100 && o.pastBlack > o.past * 0.8; if (side[0].blackRows + side[1].blackRows > 10) { black = true; blackAt = Form("%s, up to %.1f degrees wide", who.c_str(), std::max(side[0].blackRun, side[1].blackRun)); } }
    Say("   wider picture    %-30s turned %.2f, panel looks %.1f past the edge, lines%s; black %.2f %%; corners it cannot reach %.1f %%", who.c_str(), FoundTurn(eyes[e], s, e), o.reach, seen.empty() ? " none" : seen.c_str(),
        o.covered ? 100.0 * o.black / o.covered : 0, o.panel ? 100.0 * o.empty / o.panel : 0);
  }
  bool all = ready && turned == 12 && controls == 4; if (ready && !all) why = "captures are missing";
  if (cut) Say("   The runtime cuts the picture at its own field of view (%d of 4 sides at 5 degrees).", cut);

  Say("");
  if (!all) for (int n = 1; n <= 3; ++n) { static const char* kWhat[] = {"", "lines beyond today's edge", "no black at 5 degrees", "no coloured line"}; Point_(n, kNone, kWhat[n], why); }
  else {
    std::string detail = Form("%d seen, worst %.2f degrees off%s%s", linesSeen, worstLine, worstLineAt.empty() ? "" : ", ", worstLineAt.c_str());
    if (!missing.empty()) detail += "; missing: " + (missing.size() > 200 ? missing.substr(0, missing.rfind(", ", 200)) + " and more" : missing); if (sidesAtFive < 4) detail += Form("; at 5 degrees only %d of 4 sides show one", sidesAtFive);
    Verdict v = worstLine <= 0.5 && missing.empty() && sidesAtFive == 4 ? kPass : kFail;
    // That column lies further from the dots left to it than any place read here lies from the last dots.
    if (lensError > 0.5) { v = kNone; detail += "; the lens is not known well enough"; }
    Point_(1, v, "lines beyond today's edge within 0.5 degrees of their place", detail);
    Point_(2, black ? kFail : (controlsBlack == 4 ? kPass : kNone), "no black at 5 degrees", black ? blackAt : (controlsBlack == 4 ? "today's picture shows it, the wider one does not" : "today's picture shows none either"));
    // A picture that stands elsewhere, or is cut, puts its own lines where flat grey is expected: no colour to judge then.
    if (worstLine > 0.3 || !missing.empty()) Point_(3, kNone, "no coloured line", "the picture is not where it should be");
    else Point_(3, colour > 0.3 ? kFail : kPass, "no coloured line", Form("at most %.0f %% of the rows at one place%s%s", colour * 100, colour > 0.3 ? ", " : "", colour > 0.3 ? colourAt.c_str() : ""));
  }
  Dearer rim = Compare(timings, "rim"), layers = Compare(timings, "layers");
  Point_(4, Judge(rim, 0.05), "compositor at most 0.05 ms dearer", Tell(rim, 0.05));
  Verdict side = Judge(layers, 0.15); Say("-  aside       soft picture below today's: %s, %s", side == kPass ? "of interest" : (side == kFail ? "too dear" : "no verdict on its time"), Tell(layers, 0.15).c_str());
  if (all && worstLine <= 0.3 && missing.empty()) Say("               its border: %s", layerColour > 0.3 ? ("a coloured line, " + layerAt).c_str() : "no coloured line");
  Say(""); Say(g_failed ? "The soft rim: FAIL" : (g_open ? "The soft rim: NO VERDICT, run it again" : "The soft rim: PASS"));
  if (g_report) fclose(g_report); return g_failed ? 1 : (g_open ? 2 : 0);
}
