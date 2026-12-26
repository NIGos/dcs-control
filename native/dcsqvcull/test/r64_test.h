// GitHub #64 (helmet symbology ghosting with frame generation; live 2026-12-04, AH-64D run 20261204-0245): the pure
// parts of the fix (symbology.h). The pipeline's SymbologyHelmetOnly and cut-window checks are in r95_pipe_run.h.
//  1. HelmetClipWindow: an axis that fits keeps ChooseWindow's window; one that does not is cut to the capacity around
//     the view's centre, inside the helmet's extent (with the margin) and the view;
//  2. DecideWindow with the helmet alone above the capacity (the AH-64D's IHADSS in a Pimax-density focus view, 1952 x
//     1928 at ~65 px / deg: live 1965 overflows in 1994 commits): a cut window, present, no overflow; with a HUD in view
//     the R97 HUD-only fallback is unchanged;
//  3. the cut window's edges hit the symbols by design: no wider margin, no scan request; the scans come every
//     kScanFallback frames (the extent is learnt from them);
//  4. a head sweep (the helmet head-locked: the same view pixels every frame): the window stays the same every frame
//     (OFXR 0049 pairs two real frames only when both carry the same views).
#pragma once

namespace r64test {

using namespace fixdepth;
namespace sy = fixdepth::cmask::sym;
using sy::Box;
using sy::Pose;

constexpr uint32_t kFW = 1952, kFH = 1928;  // the live focus view (Quad Views' recommended focus resolution)
constexpr uint32_t kPW = 1074, kPH = 1060;  // its periphery view
// The IHADSS's symbology in the right focus view (~65 px / deg): the heading tape at the top, the speed and altitude
// columns at the sides, the LOS reticle in the centre: ~25 x 20 deg.
const Box kIhadssFocus{true, 160, 300, 1790, 1610};
// In the periphery view (~13 px / deg): it fits the 512 capacity.
const Box kIhadssPeri{true, 380, 400, 700, 660};

inline Pose StillPose() {
  Pose p;
  p.ok = true;
  p.tan[0] = -0.27f, p.tan[1] = 0.27f, p.tan[2] = 0.27f, p.tan[3] = -0.27f;
  return p;
}

void TestClipWindow() {
  const uint32_t cap = 1024;
  // Fits: the same as ChooseWindow's.
  const sy::WinOut a = sy::HelmetClipWindow(kIhadssPeri, kPW, kPH, 512, 0);
  const sy::WinOut a0 = sy::ChooseWindow(Box{}, kIhadssPeri, kPW, kPH, 512, 512, 0);
  const bool fits = a.any && !a0.overflow && a.x == a0.x && a.y == a0.y && a.w == a0.w && a.h == a0.h;
  // Too large on both axes: the capacity around the view's centre, inside the extent.
  const sy::WinOut b = sy::HelmetClipWindow(kIhadssFocus, kFW, kFH, cap, 0);
  const sy::WinOut b0 = sy::ChooseWindow(Box{}, kIhadssFocus, kFW, kFH, cap, cap, 0);
  const bool cut = b0.overflow && b.any && !b.overflow && b.w == cap && b.h == cap && b.x == kFW / 2 - cap / 2 &&
                   b.y == kFH / 2 - cap / 2;
  // Too large on x only, the helmet low in the view: x cut around the centre, y the helmet's own window.
  const Box low{true, 100, 1500, 1800, 1700};
  const sy::WinOut c = sy::HelmetClipWindow(low, kFW, kFH, cap, 0);
  const sy::WinOut c0 = sy::ChooseWindow(Box{}, Box{true, 900, 1500, 1000, 1700}, kFW, kFH, cap, cap, 0);
  const bool oneAxis = c.any && c.w == cap && c.x == kFW / 2 - cap / 2 && c.y == c0.y && c.h == c0.h;
  // Off-centre: the helmet's extent all on the left (0..1300): the cut window moved inside it (not around the centre).
  const Box left{true, 0, 300, 1300, 1610};
  const sy::WinOut d = sy::HelmetClipWindow(left, kFW, kFH, cap, 0);
  const int m = int(std::ceil(0.05 * 1300)) + 4;
  const bool inside = d.any && d.w == cap && int(d.x + d.w) == 1300 + m && d.x < kFW / 2 - cap / 2;
  // Nothing in view; a zero capacity.
  const bool none = !sy::HelmetClipWindow(Box{}, kFW, kFH, cap, 0).any &&
                    !sy::HelmetClipWindow(Box{true, 3000, 3000, 3100, 3100}, kFW, kFH, cap, 0).any &&
                    !sy::HelmetClipWindow(kIhadssFocus, kFW, kFH, 0, 0).any;
  char what[600];
  sprintf_s(what,
            "#64 HelmetClipWindow: an axis that fits keeps ChooseWindow's window %d; the IHADSS in the focus view "
            "(%dx%d px, ChooseWindow: overflow %d) cut to %ux%u at (%u, %u) around the view's centre %d; one axis cut, "
            "the other the helmet's own %d; an extent off the centre: the window inside it (x %u..%u) %d; none outside "
            "the view or at capacity 0 %d",
            fits, kIhadssFocus.x1 - kIhadssFocus.x0, kIhadssFocus.y1 - kIhadssFocus.y0, b0.overflow, b.w, b.h, b.x, b.y,
            cut, oneAxis, d.x, d.x + d.w, inside, none);
  Check(fits && cut && oneAxis && inside && none, what);
}

void TestDecide() {
  const Pose p = StillPose();
  // The helmet alone (AH-64D: no HUD; or SymbologyHelmetOnly: no HUD field learnt), larger than the focus capacity.
  sy::Field F;
  sy::NoteHelmet(F, kIhadssFocus, 1);
  const sy::WinOut w = sy::DecideWindow(F, p, kFW, kFH, 1024, 2);
  const bool cut = w.any && !w.overflow && w.w == 1024 && w.h == 1024 && F.helClip && !F.hudOnly;
  // Fitting in the periphery: the helmet's whole window, not cut.
  sy::Field P;
  sy::NoteHelmet(P, kIhadssPeri, 1);
  const sy::WinOut wp = sy::DecideWindow(P, p, kPW, kPH, 512, 2);
  const bool whole = wp.any && !wp.overflow && !P.helClip && wp.w < 512 && int(wp.x) < kIhadssPeri.x0 &&
                     int(wp.x + wp.w) > kIhadssPeri.x1;
  // R2 #4: a HUD in view whose union with the helmet overflows (Sharp HUD on): the helmet kept in its own (cut)
  // window, the HUD's runs left in the image (helFirst), not R97's HUD-only fallback; the union back after
  // kHelmetBack fitting frames; with g_helmetFirst off (R97's replays) the HUD-only fallback as before.
  sy::Field H;
  H.col.ok = true;
  H.col.az0 = -4 * 3.14159265358979 / 180, H.col.az1 = 4 * 3.14159265358979 / 180;
  H.col.el0 = -4 * 3.14159265358979 / 180, H.col.el1 = 4 * 3.14159265358979 / 180;
  sy::NoteHelmet(H, kIhadssFocus, 1);
  const sy::WinOut wh = sy::DecideWindow(H, p, kFW, kFH, 1024, 2);
  const bool helFirst = wh.any && !wh.overflow && H.helFirst && !H.hudOnly && H.helClip && wh.w == 1024;
  sy::Field H2 = H;
  sy::ForgetHelmet(H2);
  sy::NoteHelmet(H2, Box{true, 900, 900, 1000, 1000}, 3);  // the helmet small again: the union fits
  int still = 0;
  uint64_t hf = 3;
  for (; hf < 3 + sy::kHelmetBack - 1; ++hf) sy::DecideWindow(H2, p, kFW, kFH, 1024, hf), still += H2.helFirst;
  sy::DecideWindow(H2, p, kFW, kFH, 1024, hf);
  const bool back = still == sy::kHelmetBack - 1 && !H2.helFirst;
  sy::Field H3 = H;
  H3.helFirst = false;
  sy::g_helmetFirst = false;
  const sy::WinOut wh3 = sy::DecideWindow(H3, p, kFW, kFH, 1024, 2);
  sy::g_helmetFirst = true;
  const bool r97 = wh3.any && !wh3.overflow && H3.hudOnly && !H3.helFirst;
  const bool hudOnly = helFirst && back && r97;
  // Leaving: the helmet out of the view (its extent decays away): no window, the cut flag cleared.
  sy::Field G = F;
  for (int i = 0; i < sy::kHelBuckets; ++i) G.helK[i] = 0;
  const sy::WinOut wg = sy::DecideWindow(G, p, kFW, kFH, 1024, 2 + sy::kHelBucket * (sy::kHelBuckets + 1));
  const bool gone = !wg.any && !wg.overflow && !G.helClip;
  // The scans of a cut window: every kScanFallback frames (as the fallback / overflow), staggered by view.
  sy::Field S = F;
  S.scanReq = false;
  int scans = 0, normal = 0;
  for (uint64_t f = 1; f <= 640; ++f) scans += sy::ScanDue(S, f, 3, true);
  S.helClip = false;
  for (uint64_t f = 1; f <= 640; ++f) normal += sy::ScanDue(S, f, 3, true);
  char what[700];
  sprintf_s(what,
            "#64 DecideWindow: the IHADSS alone above the focus capacity -> a cut %ux%u window, present (overflow %d, "
            "helClip %d) %d; in the periphery the whole helmet window (%ux%u) %d; a HUD in view, the union over: the "
            "helmet kept (R2 #4) %d (helFirst %d, back after %d frames %d, R97's HUD-only with the switch off %d); the helmet gone: no window %d; scans of a cut window %d / 640 frames (normal %d)",
            w.w, w.h, w.overflow, F.helClip, cut, wp.w, wp.h, whole, hudOnly, helFirst, still, back, r97, gone, scans,
            normal);
  Check(cut && whole && hudOnly && gone && scans == 90 && normal == 10, what);
}

// R2 #3: the cut window centred on the head's direction, not the view's pixel centre: a canted periphery (the view's
// axis 10 deg outward of the head), a fixed focus moved by an offset (its axis off its pixel centre), a focus clamped
// at the edge (the head direction outside the view: the nearest edge).
void TestCentre() {
  const double kD = 3.14159265358979 / 180;
  Pose p;  // a view rotated 10 deg to the right (yaw -10 about +y), symmetric tangents
  p.ok = true;
  p.q[0] = 0, p.q[1] = float(std::sin(-5 * kD)), p.q[2] = 0, p.q[3] = float(std::cos(-5 * kD));
  p.tan[0] = -0.6f, p.tan[1] = 0.6f, p.tan[2] = 0.6f, p.tan[3] = -0.6f;
  const double head[3] = {0, 0, -1};
  int cx, cy;
  sy::HeadPixel(p, 1000, 1000, head, cx, cy);
  const bool canted = std::abs(cx - (500 - int(std::lround(std::tan(10 * kD) / 1.2 * 1000)))) <= 1 && std::abs(cy - 500) <= 1;
  // An asymmetric focus (tangents -0.1 .. 0.5: the offset moved it right): the axis at x = 1/6 of the view.
  Pose f;
  f.ok = true;
  f.tan[0] = -0.1f, f.tan[1] = 0.5f, f.tan[2] = 0.3f, f.tan[3] = -0.3f;
  sy::HeadPixel(f, 1200, 1200, nullptr, cx, cy);
  const bool offset = std::abs(cx - 200) <= 1 && std::abs(cy - 600) <= 1;
  const sy::WinOut w = sy::HelmetClipWindow(Box{true, 0, 0, 1200, 1200}, 1200, 1200, 512, 0, cx, cy);
  const bool winAt = w.any && w.x == 0 && w.w == 512 && w.y == 600 - 256;  // centred at 200, clamped into the view
  // Clamped: the head direction outside the view (tangents 0.2 .. 0.8): the left edge.
  Pose e;
  e.ok = true;
  e.tan[0] = 0.2f, e.tan[1] = 0.8f, e.tan[2] = 0.3f, e.tan[3] = -0.3f;
  int ex, ey;
  sy::HeadPixel(e, 1200, 1200, head, ex, ey);
  const bool edge = ex == 0 && std::abs(ey - 600) <= 1;
  // HeadDir: two eyes canted +-10 deg: the head straight ahead.
  Pose l = p, r = p;
  r.q[1] = float(std::sin(5 * kD));
  double d[3];
  const bool mid = sy::HeadDir(l, r, d) && std::fabs(d[0]) < 1e-6 && std::fabs(d[2] + 1) < 1e-6;
  char what[400];
  sprintf_s(what, "#64 R2 #3 cut window centre: a canted view (head 10 deg off its axis) %d; an offset focus (axis at x = "
                  "%d) %d, its window clamped at the view (x %u) %d; the head outside the view: the edge %d; the head "
                  "between two canted eyes %d",
            canted, cx, offset, w.x, winAt, edge, mid);
  Check(canted && offset && winAt && edge && mid, what);
}

// REVIEW_R3 #1: a focus view (2 / 3) with eye tracking centres the cut window on the gaze, not on the head: with the
// gaze off-axis the window centred on the head left the point looked at at its edge or outside it. The periphery (0 / 1)
// and a focus view without a gaze stay on the head's direction.
void TestGazeCentre() {
  Pose p;  // a focus view straight ahead, tangents +-0.6 over 1200 px (1000 px per unit of tangent)
  p.ok = true;
  p.tan[0] = -0.6f, p.tan[1] = 0.6f, p.tan[2] = 0.6f, p.tan[3] = -0.6f;
  const double head[3] = {0, 0, -1};
  const float gaze[2] = {0.3f, -0.2f};  // ~17 deg right, ~11 deg down: pixel (900, 800)
  auto window = [&](int v, const float* g) {
    sy::Field F;
    sy::NoteHelmet(F, Box{true, 0, 0, 1200, 1200}, 1);  // a helmet display over the whole view
    double out[3];
    const double* c = sy::WindowCentreDir(v, p, g, head, out);
    const sy::WinOut w = sy::DecideWindow(F, p, 1200, 1200, 512, 2, c);
    return std::make_pair(w, F.helClip);
  };
  const auto [wf, cf] = window(2, gaze);
  const auto [wr, cr] = window(3, gaze);
  const bool onGaze = cf && cr && wf.any && wf.w == 512 && wf.h == 512 && wf.x == 900 - 256 && wf.y == 800 - 256 &&
                      wr.x == wf.x && wr.y == wf.y;
  const bool gazeInside = wf.x < 900 && wf.x + wf.w > 900 && wf.y < 800 && wf.y + wf.h > 800;
  const auto [wp, cp] = window(0, gaze);  // the periphery: the head, whatever the gaze
  const auto [wn, cn] = window(2, nullptr);  // no eye tracking: the head
  const bool onHead = cp && cn && wp.x == 600 - 256 && wp.y == 600 - 256 && wn.x == wp.x && wn.y == wp.y;
  // Before (the head in every view): the gaze pixel x = 900 outside the window 344..856.
  const bool wasOutside = !(wp.x < 900 && wp.x + wp.w > 900);
  // A non-finite gaze: the head.
  const float bad[2] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
  double out[3];
  const bool badHead = sy::WindowCentreDir(2, p, bad, head, out) == head && sy::WindowCentreDir(1, p, gaze, nullptr, out) == nullptr;
  char what[400];
  sprintf_s(what, "REVIEW_R3 #1 cut window centre with eye tracking: focus views on the gaze (window x %u, y %u) %d, the "
                  "gaze inside it %d; periphery / no gaze on the head (x %u, y %u) %d, where the gaze was outside %d; "
                  "an unusable gaze: the head %d",
            wf.x, wf.y, onGaze, gazeInside, wp.x, wp.y, onHead, wasOutside, badHead);
  Check(onGaze && gazeInside && onHead && wasOutside && badHead, what);
  // RC live: the centres reach the symbology cost line (CentresText), per view, focus / periphery, gaze / head.
  for (int v = 0; v < sy::kViews; ++v) sy::g_ctrSrc[v] = 0;
  const std::string none = sy::CentresText();
  sy::g_ctrX[0] = 600, sy::g_ctrY[0] = 600, sy::g_ctrSrc[0] = 1;
  sy::g_ctrX[2] = 900, sy::g_ctrY[2] = 800, sy::g_ctrSrc[2] = 2;
  const std::string two = sy::CentresText();
  for (int v = 0; v < sy::kViews; ++v) sy::g_ctrSrc[v] = 0;
  Check(none == "none yet" && two == "0 periphery head (600, 600), 2 focus gaze (900, 800)",
        ("REVIEW_R3 #1 log: the cut-window centres by view in the cost line: '" + two + "'").c_str());
}

// REVIEW_R3 #2: Sharp HUD on never worse than off. (a) The recent fallback active (the HUD alone over the long field's
// capacity) when a helmet comes into view: the helmet kept at once (helmet-first), not left out until the HUD fits.
// (b) The recent fallback, or the HUD-only state it leaves, with the HUD out of view and a helmet that fits: the
// helmet's window at once (before: no window for up to kRecentBack + kHelmetBack frames). Switch off: as before.
void TestHelmetFirstFallback() {
  const Pose p = StillPose();
  const double kD = 3.14159265358979 / 180;
  sy::Field A;
  A.col.ok = true;
  A.col.az0 = -4 * kD, A.col.az1 = 4 * kD, A.col.el0 = -4 * kD, A.col.el1 = 4 * kD;
  A.rec = A.col;
  A.recent = true, A.hudOnly = true;
  sy::NoteHelmet(A, kIhadssFocus, 1);
  sy::Field A0 = A;
  const sy::WinOut wa = sy::DecideWindow(A, p, kFW, kFH, 1024, 2);
  const bool a = wa.any && !wa.overflow && !A.recent && A.helFirst && !A.hudOnly && A.helClip;
  sy::g_helmetFirst = false;
  sy::DecideWindow(A0, p, kFW, kFH, 1024, 2);
  sy::g_helmetFirst = true;
  const bool aOff = A0.recent && A0.hudOnly && !A0.helFirst;
  // (b) the HUD out of view (no collimated field in view), a small helmet; in the fallback and after it.
  const Box smallHel{true, 900, 900, 1000, 1000};
  sy::Field B;
  B.recent = true, B.hudOnly = true;
  sy::NoteHelmet(B, smallHel, 1);
  sy::Field B2 = B;
  B2.recent = false;  // the HUD-only state the fallback leaves (R101's exit)
  sy::Field B0 = B;
  const sy::WinOut wb = sy::DecideWindow(B, p, kFW, kFH, 1024, 2);
  const sy::WinOut wb2 = sy::DecideWindow(B2, p, kFW, kFH, 1024, 2);
  const bool b = wb.any && !wb.overflow && !B.recent && !B.hudOnly && int(wb.x) < smallHel.x0 &&
                 int(wb.x + wb.w) > smallHel.x1 && wb2.any && !wb2.overflow && !B2.hudOnly;
  sy::g_helmetFirst = false;
  const sy::WinOut wb0 = sy::DecideWindow(B0, p, kFW, kFH, 1024, 2);
  sy::g_helmetFirst = true;
  const bool bOff = !wb0.any && B0.recent;
  char what[400];
  sprintf_s(what, "REVIEW_R3 #2 helmet first in the fallback: (a) recent fallback + helmet: the helmet kept at once "
                  "(helFirst %d, recent %d, cut %d) %d, switch off as before %d; (b) the HUD out of view, a helmet that "
                  "fits: its window at once in the fallback and after it %d, switch off no window %d",
            A.helFirst, A.recent, A.helClip, a, aOff, b, bOff);
  Check(a && aOff && b && bOff, what);
}

void TestEdges() {
  // A read-back whose window was cut: symbols at its edges (by design) neither widen the margin nor request a scan;
  // the same hits in an uncut window do (R95).
  uint32_t s[sy::kStatU] = {};
  s[sy::kStEdge] = 40;
  s[sy::kStChanged] = 400;
  sy::StatMeta m;
  m.win = true, m.clip = true, m.frame = 10, m.W = kFW, m.H = kFH;
  sy::Field a;
  a.scanReq = false;
  sy::LearnCount n;
  sy::LearnStats(a, m, s, n);
  const bool cutQuiet = a.extra == 0 && !a.scanReq && n.edges == 0;
  m.clip = false;
  sy::Field b;
  b.scanReq = false;
  sy::LearnCount nb;
  sy::LearnStats(b, m, s, nb);
  const bool uncut = b.extra == 8 && b.scanReq && nb.edges == 1;
  char what[300];
  sprintf_s(what, "#64 edge hits: a cut window's ignored (extra %d, scan request %d) %d; an uncut one's widen the margin "
                  "(extra %d, scan request %d) %d",
            a.extra, a.scanReq, cutQuiet, b.extra, b.scanReq, uncut);
  Check(cutQuiet && uncut, what);
}

void TestSweep() {
  // A head sweep at 60-90 deg/s (run 0245): the helmet's symbols are head-locked, so the scans see the same view
  // pixels every frame; the window (cut or whole) must stay put so every real-frame pair carries the same views.
  sy::Field F, P;
  const Pose p = StillPose();
  int changesF = 0, changesP = 0, absent = 0;
  sy::WinOut lastF, lastP;
  for (uint64_t f = 1; f <= 600; ++f) {
    if (sy::ScanDue(F, f, 3, sy::HelmetExtent(F, f).ok)) sy::NoteHelmet(F, kIhadssFocus, f), F.scanReq = false;
    if (sy::ScanDue(P, f, 1, sy::HelmetExtent(P, f).ok)) sy::NoteHelmet(P, kIhadssPeri, f), P.scanReq = false;
    const sy::WinOut wf = sy::DecideWindow(F, p, kFW, kFH, 1024, f);
    const sy::WinOut wp = sy::DecideWindow(P, p, kPW, kPH, 512, f);
    if (f > 8) {
      absent += !wf.any || wf.overflow || !wp.any || wp.overflow;
      changesF += lastF.x != wf.x || lastF.y != wf.y || lastF.w != wf.w || lastF.h != wf.h;
      changesP += lastP.x != wp.x || lastP.y != wp.y || lastP.w != wp.w || lastP.h != wp.h;
    }
    lastF = wf, lastP = wp;
  }
  char what[300];
  sprintf_s(what, "#64 head sweep, helmet head-locked, 600 frames: focus (cut) and periphery windows present every frame "
                  "(%d missing) and unchanged (%d / %d changes)",
            absent, changesF, changesP);
  Check(absent == 0 && changesF == 0 && changesP == 0, what);
}

// R2 #1: records that draw nothing (an aircraft without an active helmet display): the scans back off to one every
// 64 frames; one that finds symbols starts the normal schedule again.
void TestBackoff() {
  uint32_t empty[sy::kStatU] = {}, found[sy::kStatU] = {};
  found[sy::kStScan2 + 0] = 0xffffffffu - 100, found[sy::kStScan2 + 1] = 0xffffffffu - 100;
  found[sy::kStScan2 + 2] = 140, found[sy::kStScan2 + 3] = 140;
  sy::Field L;
  L.scanReq = false;
  int scans = 0;
  for (uint64_t f = 1; f <= 1280; ++f) {
    if (!sy::ScanDue(L, f, 0, false)) continue;
    ++scans;
    L.lastScan = f;
    sy::StatMeta m;
    m.scan = true, m.frame = f;
    sy::LearnCount n;
    sy::LearnStats(L, m, empty, n);
  }
  const bool slow = scans <= 30 && L.emptyScans == sy::kScanBackoffMax;  // 4 + 8 + 16 + 32, then every 64: ~24
  sy::StatMeta m;
  m.scan = true, m.frame = 1281;
  sy::LearnCount n;
  sy::LearnStats(L, m, found, n);
  const bool reset = L.emptyScans == 0 && sy::HelmetExtent(L, 1281).ok;
  char what[300];
  sprintf_s(what, "#64 R2 #1 scan back-off: nothing drawn, %d scans in 1280 frames (was 320 every 4 frames) %d; a scan "
                  "that finds symbols resets it %d",
            scans, slow, reset);
  Check(slow && reset, what);
}

// The larger cut window under eye tracking: the focus view follows the gaze over symbols that stand still before the eye.
inline void TestWideGaze(uint32_t cap) {
  constexpr int W = 4556, H = 4500;
  constexpr double kPx = 0.5 / W;  // tangent per pixel
  // The view with the gaze (gx, gy) px right of and below the eye's axis, and the Apache's symbols in it.
  auto pose = [&](int gx, int gy) {
    sy::Pose p;
    p.ok = true;
    p.tan[0] = float((gx - W / 2) * kPx), p.tan[1] = float((gx + W / 2) * kPx);
    p.tan[2] = float((H / 2 - gy) * kPx), p.tan[3] = float((-H / 2 - gy) * kPx);
    return p;
  };
  auto symbols = [&](int gx, int gy) { return sy::Box{true, W / 2 - 605 - gx, H / 2 - 645 - gy, W / 2 + 605 - gx, H / 2 + 645 - gy}; };
  auto holds = [&](const sy::WinOut& w, const sy::Box& b) {
    return w.any && !w.overflow && int(w.x) <= b.x0 && int(w.y) <= b.y0 && int(w.x + w.w) >= b.x1 && int(w.y + w.h) >= b.y1;
  };
  // Glances in every direction, each learnt two frames late (the read-back); every third frame a new one.
  constexpr int kLook[6][2] = {{0, 0}, {900, 0}, {-700, 500}, {200, -800}, {-900, -300}, {600, 700}};
  int placed = 0, joined = 0, frames = 0;
  bool side = true, inside = true;
  for (bool on : {true, false}) {
    sy::Field F;
    for (uint64_t f = 0; f < 240; ++f) {
      const auto at = [&](uint64_t n) { return kLook[(n / 3) % 6]; };
      if (f >= 2) {
        const int* g = at(f - 2);
        sy::NoteHelmet(F, symbols(g[0], g[1]), f - 2, pose(g[0], g[1]), W, H);
      }
      const int* g = at(f);
      const float gaze[2] = {float(g[0] * kPx), float(-g[1] * kPx)};
      double dir[3];
      const double* centre = sy::WindowCentreDir(3, pose(g[0], g[1]), gaze, nullptr, dir);  // the gaze: no head direction here
      const sy::WinOut w = sy::SpreadWindow(sy::DecideWindow(F, pose(g[0], g[1]), W, H, cap, f, centre, false, on), W, H, cap);
      if (f < 2) continue;
      (on ? placed : joined) += holds(w, symbols(g[0], g[1]));
      frames += on;
      if (on) side &= w.w == cap && w.h == cap, inside &= w.x + w.w <= uint32_t(W) && w.y + w.h <= uint32_t(H);
    }
  }
  Check(placed == frames && side && inside && joined < frames / 2,
        "the larger window keeps the Apache's symbols whole at every glance (their places joined in view pixels lost them)");
  // The view's FOV one frame late (a glance of 370 px that the frame's pose does not know yet): the whole window's room.
  sy::Field F;
  sy::NoteHelmet(F, symbols(0, 0), 1, pose(0, 0), W, H);
  const sy::WinOut tight = sy::DecideWindow(F, pose(0, 0), W, H, cap, 2, nullptr, false, true);
  Check(holds(sy::SpreadWindow(tight, W, H, cap), symbols(370, 370)) && !holds(tight, symbols(370, 370)),
        "a glance the pose does not know yet stays inside the whole window");
  // At the view's edge, a window already that large, one without symbols, an overflow; a box without a pose.
  const sy::WinOut e = sy::SpreadWindow({true, false, 4000, 0, 556, 300}, W, H, cap), n = sy::SpreadWindow({}, W, H, cap);
  const sy::WinOut o = sy::SpreadWindow({false, true, 0, 0, 3000, 3000}, W, H, cap), s = sy::SpreadWindow({true, false, 10, 20, 900, 900}, 1000, 1000, cap);
  sy::Field G;
  sy::NoteHelmet(G, symbols(0, 0), 1);
  const sy::Box plain = sy::HelmetPlaced(G, 2, pose(300, 0), W, H), known = symbols(0, 0);
  Check(e.x == W - cap && e.y == 0 && e.w == cap && e.h == cap && !n.any && !n.w && o.overflow && o.w == 3000 &&
            s.x == 0 && s.y == 0 && s.w == 1000 && s.h == 1000 && plain.x0 == known.x0 && plain.y1 == known.y1,
        "the larger window stays inside the view; without a pose the box is the one seen");
}
// The larger cut window in a head turn: the gaze stays on the scene and the focus view with it, the symbols go with the
// head. The AH-64D's view as a flight had it (the FOV's left and right tangents, frame by frame, the gaze in its middle).
inline void TestWideTurn(uint32_t cap) {
  constexpr int W = 4556, H = 4500;
  constexpr float kTan[][2] = {
      {-0.6339f, 1.2500f}, {-0.6230f, 1.2700f}, {-0.6017f, 1.3114f}, {-0.5860f, 1.3435f}, {-0.5653f, 1.3879f},
      {-0.5501f, 1.4226f}, {-0.5350f, 1.4583f}, {-0.5152f, 1.5080f}, {-0.5006f, 1.5468f}, {-0.4861f, 1.5870f},
      {-0.4671f, 1.6429f}, {-0.4530f, 1.6869f}, {-0.4280f, 1.7703f}, {-0.5735f, 1.3701f}, {-0.6959f, 1.1453f},
      {-0.8342f, 0.9614f}};
  const double head[3] = {0, 0, -1};
  int kept = 0, atGaze = 0, cut = 0, frames = 0;
  for (const auto& t : kTan) {
    sy::Pose p;
    p.ok = true;
    p.tan[0] = t[0], p.tan[1] = t[1], p.tan[2] = 0.8851f, p.tan[3] = -0.8851f;
    sy::TanBox symbols;  // around the head's direction, as measured in the images
    symbols.ok = true, symbols.x0 = -0.265, symbols.x1 = 0.275, symbols.y0 = -0.26, symbols.y1 = 0.256;
    const sy::Box now = symbols.In(p, W, H);
    // What was learnt was wider than the window: the flight's was cut around the gaze, at 1153 to 3201 px.
    sy::Field F;
    sy::NoteHelmet(F, now, 1, p, W, H);
    sy::NoteHelmet(F, {true, 0, now.y0, 3400, now.y1}, 1, p, W, H);
    const float gaze[2] = {(t[0] + t[1]) / 2, 0};
    for (bool wide : {true, false}) {
      double dir[3];
      sy::Field L = F;
      const double* c = sy::WindowCentreDir(3, p, gaze, head, dir, wide);
      const sy::WinOut w = sy::SpreadWindow(sy::DecideWindow(L, p, W, H, cap, 2, c, false, true), W, H, cap);
      const bool all = w.any && !w.overflow && int(w.x) <= now.x0 && int(w.y) <= now.y0 &&
                       int(w.x + w.w) >= now.x1 && int(w.y + w.h) >= now.y1 && w.w == cap && w.h == cap;
      (wide ? kept : atGaze) += all;
      cut += wide && L.helClip;
    }
    ++frames;
  }
  char what[200];
  sprintf_s(what, "the larger window holds the Apache's symbols through a head turn: %d of %d frames (around the gaze %d)",
            kept, frames, atGaze);
  Check(kept == frames && cut == frames && atGaze < frames / 2, what);
}
inline void TestWhole() {
  Check(!sy::HelmetFlags(nullptr, 10) &&
            !sy::HelmetFlags([](unsigned) { return 27u; }, 10) &&
            sy::HelmetFlags([](unsigned q) { return q == 0x4842000au ? 0x5242001bu : 0u; }, 10) == 27u,
        "helmet handshake: absent or V1 reader stays standard, V2 accepts flags");
  static unsigned asked[4];
  static int askedN;
  askedN = 0;
  const auto reader = [](unsigned q) { asked[askedN++ & 3] = q; return 0x5242001bu; };
  const unsigned after = sy::HelmetPollOnce(reader, 10, true);
  const bool told = askedN == 2 && asked[0] == 0x48420000u && asked[1] == 0x4842000au && after == 27u;
  askedN = 0;
  sy::HelmetPollOnce(reader, 10, false);
  const bool plain = askedN == 1;
  askedN = 0;
  const bool none = !sy::HelmetPollOnce(reader, 0, true) && askedN == 1 && asked[0] == 0x48420000u;
  Check(told && plain && none, "helmet handshake: a mission reset is told before views learnt again, once");
  bool covered = true;
  for (int v = 0; v < 4; ++v) {
    unsigned row = 0;
    for (unsigned i = 0; i < 64; ++i) {
      sy::FrameView sample{};
      sy::SampleStrip(sample, i, v, kFH);
      if (sample.rows) {
        covered &= sample.firstRow == row && i % 4 == unsigned(v) && sample.rows <= 121;
        row += sample.rows;
      }
    }
    covered &= row == kFH;
  }
  Check(covered, "helmet strips cover 1928 rows exactly once per view, staggered");
  sy::Learn l[4]{};
  l[2].bw = l[3].bw = kFW;
  l[2].bh = l[3].bh = kFH;
  const auto base = sy::MakePack(512, 1024);
  const auto off = sy::MakePack(512, 1024, sy::Wanted(0, 8, l, 1024));
  Check(!memcmp(&off, &base, sizeof(base)) && !sy::Wanted(sy::kWhole, 0, l, 1024).eyes,
        "helmet disabled or absent: unchanged pack");
  for (unsigned eyes : {1u,2u,3u}) {
    const auto pk = sy::MakePack(512, 1024, sy::Wanted(sy::kWhole, eyes << 2, l, 1024));
    bool ok = true;
    for (int i = 0; i < 4; ++i) {
      ok &= pk.x[i] + pk.cap[i] <= pk.W && pk.y[i] + pk.cap[i] <= pk.H;
      if (i >= 2) ok &= sy::WholeView(sy::kWhole, eyes << 2, i, l[i], pk.cap[i]) == !!((eyes << 2) & (1u << i));
      for (int j = 0; j < i; ++j)
        ok &= pk.x[i]+pk.cap[i] <= pk.x[j] || pk.x[j]+pk.cap[j] <= pk.x[i] ||
              pk.y[i]+pk.cap[i] <= pk.y[j] || pk.y[j]+pk.cap[j] <= pk.y[i];
    }
    Check(ok, "helmet whole atlas: complete and disjoint");
  }
  // A focus view too wide for a whole window (Pimax's own Quad Views, 4556 x 4500 px): the larger cut window, which holds
  // the AH-64D's symbols there; the standard one cut them (round 20261226-0823).
  sy::Learn big[4]{};
  big[2].bw = big[3].bw = 4556, big[2].bh = big[3].bh = 4500;
  const auto wide = sy::Wanted(sy::kWhole, 2u << 2, big, 1024);
  const auto pk = sy::MakePack(512, 1024, wide);
  Check(wide.side == sy::kWideCut && wide.eyes == 2 && pk.cap[3] == sy::kWideCut && pk.cap[2] == 1024 &&
            !sy::WholeView(sy::kWhole, 2u << 2, 3, big[3], pk.cap[3]), "helmet window of a very wide focus view: 2048 px, not the whole view");
  const uint32_t cap = sy::CutCap(3, big[3], 1024, pk.cap[3]);
  const sy::Box ah{true, 1480, 1560, 2690, 2848};
  Check(cap == sy::kWideCut && sy::ChooseWindow(ah, {}, 4556, 4500, 1024, 1024, 0).overflow &&
            !sy::ChooseWindow({}, ah, 4556, 4500, cap, cap, 0).overflow, "the Apache's symbols fit it, and not the standard one");
  sy::Learn fits[4]{};
  fits[3].bw = 1952, fits[3].bh = 1928;
  Check(sy::CutCap(3, fits[3], 1024, 1952) == 1024 && sy::CutCap(1, big[3], 512, 2048) == 512, "other views keep the standard window");
  TestWideGaze(cap);
  TestWideTurn(cap);
}

inline void Run() {
  TestWhole();
  helfixtest::Run();
  printf("-- #64 helmet symbology with frame generation --\n");
  TestClipWindow();
  TestDecide();
  TestCentre();
  TestGazeCentre();
  TestHelmetFirstFallback();
  TestEdges();
  TestBackoff();
  TestSweep();
}

}  // namespace r64test
