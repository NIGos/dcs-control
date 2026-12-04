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
  // A HUD in view whose union with the helmet overflows while the HUD alone fits: R97's HUD-only fallback, unchanged
  // (no cut window: the HUD is what that window keeps).
  sy::Field H;
  H.col.ok = true;
  H.col.az0 = -4 * 3.14159265358979 / 180, H.col.az1 = 4 * 3.14159265358979 / 180;
  H.col.el0 = -4 * 3.14159265358979 / 180, H.col.el1 = 4 * 3.14159265358979 / 180;
  sy::NoteHelmet(H, kIhadssFocus, 1);
  const sy::WinOut wh = sy::DecideWindow(H, p, kFW, kFH, 1024, 2);
  const bool hudOnly = wh.any && !wh.overflow && H.hudOnly && !H.helClip;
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
            "helClip %d) %d; in the periphery the whole helmet window (%ux%u) %d; a HUD in view: R97's HUD-only "
            "fallback unchanged %d; the helmet gone: no window %d; scans of a cut window %d / 640 frames (normal %d)",
            w.w, w.h, w.overflow, F.helClip, cut, wp.w, wp.h, whole, hudOnly, gone, scans, normal);
  Check(cut && whole && hudOnly && gone && scans == 90 && normal == 10, what);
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

inline void Run() {
  printf("-- #64 helmet symbology with frame generation --\n");
  TestClipWindow();
  TestDecide();
  TestEdges();
  TestSweep();
}

}  // namespace r64test
