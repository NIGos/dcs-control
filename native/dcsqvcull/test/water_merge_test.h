// F9 water sample merge (water_merge.h): containment math (jitter cases included), DCS's merge rule replica and the
// hook's decisions on a fake TerrainParseContext, the version guard (fake images and the installed Visualizer.dll),
// W1's per-view record for mode 2, the logic-wait read on a fake sync object, and the log line formats.
// QV_WMERGE_ONLY=1: only these.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace wmtest {

using namespace wmerge;
constexpr double kDeg = 3.14159265358979323846 / 180.0;

// A DCS plane block: n[3], d per 0x28, count at +0x1a8. Planes of a perspective frustum at apex a looking along +z:
// near, far, left, right, down, up (inward normals), half angles in degrees.
struct Fr {
  V3 a;
  double nearM = 0.1, farM = 280000, l = 45, r = 45, d = 40, u = 40;
};
void WriteBlock(uint8_t* block, const Fr& f) {
  memset(block, 0, kPlaneBlockSize);
  auto put = [&](int i, double nx, double ny, double nz) {
    double* p = reinterpret_cast<double*>(block + i * kPlaneStride);
    p[0] = nx, p[1] = ny, p[2] = nz, p[3] = -(nx * f.a.x + ny * f.a.y + nz * f.a.z);
  };
  put(0, 0, 0, 1);
  reinterpret_cast<double*>(block)[3] -= f.nearM;
  put(1, 0, 0, -1);
  reinterpret_cast<double*>(block + kPlaneStride)[3] += f.farM;
  put(2, std::cos(f.l * kDeg), 0, std::sin(f.l * kDeg));
  put(3, -std::cos(f.r * kDeg), 0, std::sin(f.r * kDeg));
  put(4, 0, std::cos(f.d * kDeg), std::sin(f.d * kDeg));
  put(5, 0, -std::cos(f.u * kDeg), std::sin(f.u * kDeg));
  *reinterpret_cast<int32_t*>(block + kPlaneCount) = 6;
}
// Contain on two blocks, moved to the main frustum's near face (as FitBlocks does).
Fit FitOf(const Fr& outer, const Fr& inner, double side[4] = nullptr) {
  std::vector<uint8_t> bo(kPlaneBlockSize), bi(kPlaneBlockSize);
  WriteBlock(bo.data(), outer), WriteBlock(bi.data(), inner);
  Pl po[kMaxPl], pi[kMaxPl];
  bool ok = false;
  const V3 o = LocalOrigin(po, ReadPlanes(bo.data(), po), &ok);
  const int no = ReadPlanes(bo.data(), po, o), ni = ReadPlanes(bi.data(), pi, o);
  if (side) SideClearances(po, no, pi, ni, V3{}, V3{0, 0, 1}, V3{0, 1, 0}, side);
  return ok ? Contain(po, no, pi, ni) : Fit();
}

void Geometry() {
  const V3 apex{312345.5, 2150.25, -401234.75};  // world-sized coordinates: the local origin keeps the rounding small
  Fr m{apex}, w{apex};
  w.farM = 50000;
  {  // the same sides bit for bit: the shared planes need no margin
    std::vector<uint8_t> b(kPlaneBlockSize);
    WriteBlock(b.data(), m);
    Pl p[kMaxPl];
    V3 v[kMaxVerts];
    const int n = ReadPlanes(b.data(), p);
    bool ok = false;
    const V3 o = LocalOrigin(p, n, &ok);
    Check(n == 6 && PolyVerts(p, n, v, kMaxVerts) == 8 && ok && std::fabs(o.x - apex.x) < 1e-6 &&
              std::fabs(o.y - apex.y) < 1e-6 && std::fabs(o.z - (apex.z + 0.1)) < 1e-6,
          "water merge: a frustum block decodes to 8 vertices; the local origin is its near face's centre");
    const Fit f = FitOf(m, w);
    Check(f.verts == 8 && f.inside && f.clrM > 200000, "water merge: same sides, nearer far plane: inside (shared planes exempt)");
  }
  {  // narrower by 0.01 degree on every side
    Fr n = w;
    n.l -= 0.01, n.r -= 0.01, n.d -= 0.01, n.u -= 0.01;
    double s[4] = {};
    const Fit f = FitOf(m, n, s);
    Check(f.inside && f.clrDeg > 0.004 && f.clrDeg < 0.0101 && f.clrM > 0,
          "water merge: water 0.01 deg narrower on every side: inside, clearance in (0.004, 0.0101] deg");
    Check(std::fabs(s[0] - s[1]) < 1e-6 && std::fabs(s[2] - s[3]) < 1e-6 && s[0] > 0.004 && s[2] > 0.004,
          "water merge: symmetric narrowing: equal clearances left / right and down / up");
  }
  {  // wider by 0.01 degree on one side: outside
    Fr n = w;
    n.l += 0.01;
    const Fit f = FitOf(m, n);
    Check(f.verts && !f.inside && f.clrDeg < 0, "water merge: water 0.01 deg wider on one side: outside (negative clearance)");
  }
  {  // narrower by 1e-9 rad (below the margin): refused
    Fr n = w;
    const double e = 1e-9 / kDeg;
    n.l -= e, n.r -= e, n.d -= e, n.u -= e;
    const Fit f = FitOf(m, n);
    Check(f.verts && !f.inside && f.clrM > 0, "water merge: inside by less than the margin (1e-9 rad): not merged");
  }
  {  // jitter: the water frustum shifted by j inside a 0.01 deg narrowing
    Fr n = w;
    n.l -= 0.01, n.r -= 0.01, n.d -= 0.01, n.u -= 0.01;
    Fr j1 = n;
    j1.l += 0.004, j1.r -= 0.004;
    double s[4] = {};
    const Fit f1 = FitOf(m, j1, s);
    Check(f1.inside && s[0] - s[1] > 0.006 && s[0] - s[1] < 0.0081 && std::fabs(s[2] - s[3]) < 1e-6,
          "water merge: a 0.004 deg horizontal shift (jitter) inside the narrowing: inside, the shift shows as the "
          "left / right clearance difference");
    Fr j2 = n;
    j2.l += 0.02, j2.r -= 0.02;
    const Fit f2 = FitOf(m, j2, s);
    Check(f2.verts && !f2.inside && s[1] < 0, "water merge: a 0.02 deg shift (beyond the narrowing): outside");
    Fr j3 = n;
    j3.u += 0.004, j3.d -= 0.004;
    const Fit f3 = FitOf(m, j3, s);
    Check(f3.inside && std::fabs(s[0] - s[1]) < 1e-6 && std::fabs(s[2] - s[3]) > 0.006,
          "water merge: a vertical shift shows in the down / up pair only");
  }
  {  // not a usable block: no verdict
    std::vector<uint8_t> b(kPlaneBlockSize);
    WriteBlock(b.data(), m);
    *reinterpret_cast<int32_t*>(b.data() + kPlaneCount) = 3;
    Pl p[kMaxPl];
    const double nan = std::nan("");
    std::vector<uint8_t> c(b);
    *reinterpret_cast<int32_t*>(c.data() + kPlaneCount) = 6;
    memcpy(c.data() + 2 * kPlaneStride, &nan, 8);
    Check(ReadPlanes(b.data(), p) == 0 && ReadPlanes(c.data(), p) == 0 && !Contain(p, 0, p, 0).verts,
          "water merge: a block with too few planes or a NaN does not decode (no verdict, nothing merged)");
  }
}

// ---- a fake TerrainParseContext and DCS's sample add -------------------------------------------------------------
struct Rig {
  std::vector<uint8_t> store = std::vector<uint8_t>(64 * kSampleStride);
  uint8_t ctx[0x20] = {};
  uint8_t camM[0x700] = {}, camW[0x700] = {};
  uint8_t ciM[kCollectionInfoStride] = {}, ciW1[kCollectionInfoStride] = {}, ciW2[kCollectionInfoStride] = {};
  uint8_t volM[0x400] = {}, volW[0x400] = {};
  uint8_t prM[0x40] = {}, prW[0x40] = {};
  uint8_t p5[3] = {0, 1, 0};
  void Reset() {
    uint8_t* b = store.data();
    memcpy(ctx + kCtxBegin, &b, 8);
    memcpy(ctx + kCtxEnd, &b, 8);
  }
  Rig(const Fr& main, const Fr& water) {
    Reset();
    for (uint8_t* cam : {camM, camW}) {
      double* wm = reinterpret_cast<double*>(cam + kCamWorld);
      for (int i = 0; i < 16; ++i) wm[i] = (i % 5 == 0) ? 1.0 : 0.25 * i;
      float* pos = reinterpret_cast<float*>(cam + kCamPos);
      pos[0] = 1000.5f, pos[1] = 20.25f, pos[2] = -3000.75f;
      *reinterpret_cast<int32_t*>(cam + kCamKind) = 1;
    }
    for (size_t b : kCamBlocks) WriteBlock(camM + b, main), WriteBlock(camW + b, water);
    WriteBlock(volM, main), WriteBlock(volW, water);
    *reinterpret_cast<double*>(volM + kVolDistanceMax) = main.farM;
    *reinterpret_cast<double*>(volW + kVolDistanceMax) = water.farM;
    *reinterpret_cast<uint16_t*>(ciM) = 0, *reinterpret_cast<uint16_t*>(ciW1) = 0x1e, *reinterpret_cast<uint16_t*>(ciW2) = 0x20;
    uint8_t* vm = volM;
    uint8_t* vw = volW;
    memcpy(ciM + kCiVol, &vm, 8), memcpy(ciW1 + kCiVol, &vw, 8), memcpy(ciW2 + kCiVol, &vw, 8);
    for (uint8_t* p : {prM, prW}) *reinterpret_cast<double*>(p + kPrDist) = 1.5, *reinterpret_cast<int32_t*>(p + kPrOpt) = 2;
  }
};
// DCS's sample add as 2.9.32 runs it with a collection: its merge rule, else an appended sample.
int __fastcall FakeAdd(uint8_t* ctx, uint8_t* cam, uint64_t flags, uint8_t* params, const uint8_t* p5, uint8_t* ci) {
  const Call c{ctx, cam, flags, params, p5, ci};
  const int64_t i = DcsMergeIndex(c);
  if (i >= 0) return ApplyMerge(c, i);
  uint8_t* e = *reinterpret_cast<uint8_t**>(ctx + kCtxEnd);
  memset(e, 0, kSampleStride);
  memcpy(e + kSmCam, &cam, 8), memcpy(e + kSmCi, &ci, 8), memcpy(e + kSmP5, p5, 3), memcpy(e + kSmFlags, &flags, 8);
  e[kSmP4b0] = params[kPrB0];
  memcpy(e + kSmDist, params + kPrDist, 8);
  memcpy(e + kSmI0, params + kPrI0, 8);
  memcpy(e + kSmOpt, params + kPrOpt, 4);
  memcpy(e + kSmSem, params + kPrSem, 8);
  e[kSmP4b30] = params[kPrB30];
  uint8_t* ne = e + kSampleStride;
  memcpy(ctx + kCtxEnd, &ne, 8);
  return static_cast<int>(SampleCount(ctx) - 1);
}
struct Run3 {
  size_t samples;
  int rW1, rW2;
  uint64_t flags0;
};
// One parse: the main collection, then the view's two water collections (sharing their volume, as DCS builds them).
Run3 Parse(Rig& r, int mode) {
  g_mode = mode;
  r.Reset();
  const int a = Hook(r.ctx, r.camM, 0x1, r.prM, r.p5, r.ciM);
  const int b = Hook(r.ctx, r.camW, 0x80, r.prW, r.p5, r.ciW1);
  const int c = Hook(r.ctx, r.camW, 0x8000, r.prW, r.p5, r.ciW2);
  (void)a;
  return {SampleCount(r.ctx), b, c, At<uint64_t>(Sample(r.ctx, 0), kSmFlags)};
}

void Decisions() {
  void* const tramp0 = g_detour.tramp;
  const int mode0 = g_mode.load();
  g_detour.tramp = reinterpret_cast<void*>(&FakeAdd);
  const V3 at{1000.5, 20.25, -3000.75};
  Fr m{at}, w{at};
  w.farM = 50000, w.l -= 0.01, w.r -= 0.01, w.d -= 0.01, w.u -= 0.01;
  {
    Rig r(m, w);
    const Run3 off = Parse(r, 0);
    Check(off.samples == 2 && off.rW1 == 1 && off.rW2 == 1, "water merge: mode 0: DCS's own samples (main + water, the "
                                                            "second water collection merged by DCS into the first)");
    const uint64_t p0 = g_cParses.load(), m0 = g_cMerged.load(), s0 = g_cSaved.load(), k0 = g_cWhy[kMerge].load();
    const Run3 on = Parse(r, 1);
    Check(on.samples == 1 && on.rW1 == 0 && on.rW2 == 0 && on.flags0 == (0x1 | 0x80 | 0x8000) &&
              g_cParses.load() == p0 + 1 && g_cMerged.load() == m0 + 2 && g_cSaved.load() == s0 + 1 &&
              g_cWhy[kMerge].load() == k0 + 2,
          "water merge: mode 1, contained: one sample, both water collections merged into the main one with their flags "
          "ORed in (as DCS's own merge), one sample saved");
    const uint64_t d0 = g_cWhy[kDcsMerges].load();
    const Run3 obs = Parse(r, 3);
    Check(obs.samples == 2 && obs.rW1 == 1 && obs.rW2 == 1 && obs.flags0 == 0x1 && g_cWhy[kMerge].load() == k0 + 3 &&
              g_cWhy[kDcsMerges].load() == d0 + 1,
          "water merge: mode 3 (observe): decided and counted, DCS's samples unchanged");
    Call c{r.ctx, r.camW, 0x80, r.prW, r.p5, r.ciW1};
    r.Reset();
    FakeAdd(r.ctx, r.camM, 1, r.prM, r.p5, r.ciM);
    Decision d = Decide(c, 1, false, false);
    Check(d.why == kMerge && d.index == 0 && d.inside && d.fit[0].inside && d.fit[1].inside && d.fit[2].inside,
          "water merge: Decide: contained in all three camera blocks");
    *reinterpret_cast<double*>(r.prW + kPrDist) = 1.25;
    d = Decide(c, 1, false, false);
    Check(d.why == kDiffer && (d.differ & kDfDist), "water merge: another distance factor: kept (differ, bit 1)");
    *reinterpret_cast<double*>(r.prW + kPrDist) = 1.5;
    r.p5[2] = 1;  // the sample was added with {0,1,0}: the new call's third byte differs
    d = Decide(c, 1, false, false);
    Check(d.why == kDiffer && (d.differ & kDfP5), "water merge: another 5th argument: kept (differ)");
    r.p5[2] = 0;
    reinterpret_cast<double*>(r.camW + kCamWorld)[3] += 1e-12;
    d = Decide(c, 1, false, false);
    Check(d.why == kNoMain, "water merge: a world matrix not bit for bit the main one's: no main sample, kept");
    reinterpret_cast<double*>(r.camW + kCamWorld)[3] -= 1e-12;
    Check(Decide(c, 2, true, true).why == kMerge && Decide(c, 2, false, true).why == kNotDry &&
              Decide(c, 2, true, false).why == kNoView,
          "water merge: mode 2: merged only for a view W1 left out (not dry: kept; no view: kept)");
    uint8_t* vm = r.volM;
    memcpy(r.ciW1 + kCiVol, &vm, 8);  // the water collection on the main volume: DCS merges it itself
    Check(Decide(c, 1, false, false).why == kDcsMerges, "water merge: DCS's own rule merges: left to DCS");
    Check(Decide(Call{r.ctx, r.camM, 1, r.prM, r.p5, r.ciM}, 1, false, false).why == kNotWater,
          "water merge: a non-water collection is never touched");
  }
  {  // a water frustum wider than the main one: outside, DCS as is
    Fr wide = w;
    wide.r += 0.02;
    Rig r(m, wide);
    const uint64_t o0 = g_cWhy[kOutside].load();
    const Run3 x = Parse(r, 1);
    Check(x.samples == 2 && x.flags0 == 0x1 && g_cWhy[kOutside].load() == o0 + 1,
          "water merge: mode 1, the water frustum not inside: DCS's samples (counted outside)");
  }
  {  // the camera-space block differs (only one of the three blocks wider): outside
    Rig r(m, w);
    Fr wide = w;
    wide.u += 0.02;
    WriteBlock(r.camW + kCamBlocks[2], wide);
    const Run3 x = Parse(r, 1);
    Check(x.samples == 2, "water merge: one of the three camera blocks not contained: kept");
  }
  g_mode = mode0;
  g_detour.tramp = tramp0;
  // DCS's semantic list rule.
  {
    auto str = [](std::vector<uint8_t>& s, const char* t) {
      s.assign(32, 0);
      memcpy(s.data(), t, strlen(t));
      const uint64_t n = strlen(t), cap = 15;
      memcpy(s.data() + 0x10, &n, 8), memcpy(s.data() + 0x18, &cap, 8);
    };
    std::vector<uint8_t> a1, a2, b1, b2;
    str(a1, "water"), str(a2, "sea"), str(b1, "sea"), str(b2, "water");
    std::vector<uint8_t> la(64), lb(64);
    memcpy(la.data(), a1.data(), 32), memcpy(la.data() + 32, a2.data(), 32);
    memcpy(lb.data(), b1.data(), 32), memcpy(lb.data() + 32, b2.data(), 32);
    uint8_t va[24] = {}, vb[24] = {};
    uint8_t *pa = la.data(), *pae = la.data() + 64, *pb = lb.data(), *pbe = lb.data() + 64;
    memcpy(va, &pa, 8), memcpy(va + 8, &pae, 8), memcpy(vb, &pb, 8), memcpy(vb + 8, &pbe, 8);
    const bool same = SemanticsEqual(va, vb) && SemanticsEqual(nullptr, vb) && SemanticsEqual(va, nullptr);
    uint8_t* pbs = lb.data() + 32;
    memcpy(vb + 8, &pbs, 8);
    const bool fewer = !SemanticsEqual(va, vb);
    Check(same && fewer, "water merge: DCS's semantic list rule (order-free, a missing list matches, counts must agree)");
  }
}

// ---- the version guard ---------------------------------------------------------------------------------------------
void Guard() {
  std::vector<uint8_t> img(0x3000);
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(img.data());
  dos->e_magic = IMAGE_DOS_SIGNATURE, dos->e_lfanew = 0x80;
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(img.data() + 0x80);
  nt->Signature = IMAGE_NT_SIGNATURE;
  nt->FileHeader.TimeDateStamp = kVisStamp;
  nt->OptionalHeader.SizeOfImage = kVisImage;
  for (size_t i = 0x1000; i < img.size(); ++i) img[i] = static_cast<uint8_t>(i * 7);
  CodeRange r[1] = {{"test range", 0x1000, 0x200, qvfnv::Fnv64(img.data() + 0x1000, 0x200)}};
  const std::string ok = CheckImage(img.data(), img.size(), r, 1);
  img[0x1100] ^= 1;
  const std::string code = CheckImage(img.data(), img.size(), r, 1);
  img[0x1100] ^= 1;
  nt->FileHeader.TimeDateStamp = kVisStamp + 1;
  const std::string stamp = CheckImage(img.data(), img.size(), r, 1);
  nt->FileHeader.TimeDateStamp = kVisStamp;
  r[0].rva = 0x2f00;
  const std::string past = CheckImage(img.data(), img.size(), r, 1);
  Check(ok.empty() && code.find("differs") != std::string::npos && stamp.find("PE stamp") != std::string::npos &&
            past.find("outside") != std::string::npos && CheckImage(nullptr, 0, r, 1) == "not loaded",
        "water merge: the build check accepts the analysed bytes only (stamp, image size, code hash; a reason otherwise)");
  uint8_t pro[kPrologueLen];
  memcpy(pro, kPrologue, kPrologueLen);
  const bool stock = PrologueOk(pro);
  const uint8_t ours[6] = {0xFF, 0x25, 0, 0, 0, 0};
  memcpy(pro, ours, 6);
  const bool detour = PrologueOk(pro);
  pro[0] = 0xE9;
  Check(stock && detour && !PrologueOk(pro) && dlssv::PrologueLen(kPrologue) == kPrologueLen,
        "water merge: the sample add's prologue: stock or our detour accepted, a foreign jump refused; 21 bytes relocatable");
  bool inside = true;
  for (const CodeRange& c : kCode) inside &= c.rva + c.len <= kVisImage;
  for (const CodeRange& c : kSyncCode) inside &= c.rva + c.len <= kVisImage;
  Check(inside && kSyncPtrRva + 8 <= kVisImage && kCode[0].rva == kMergeRva + kPrologueLen,
        "water merge: every checked range lies inside the image; the body hash starts after the patched prologue");
  // The installed DCS: offline nothing is loaded in this process, Install refuses quietly (tried again by the worker).
  Check(!GetModuleHandleW(L"Visualizer.dll") ? !wmerge::Install() && !g_installed.load() && !g_refused.load() : true,
        "water merge: without Visualizer.dll loaded nothing installs and nothing is refused");
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("water merge build check");
    return;
  }
  HMODULE vis = dcsinstall::LoadBinary(L"Visualizer.dll");
  const auto* base = reinterpret_cast<const uint8_t*>(vis);
  const auto* vnt = base ? reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew) : nullptr;
  if (!vnt || vnt->FileHeader.TimeDateStamp != kVisStamp) {
    const std::string why = base ? CheckImage(base, vnt->OptionalHeader.SizeOfImage, kCode, 2) : "not loaded";
    printf("     (water merge build check: installed Visualizer.dll is not 2.9.32.30490: %s)\n", why.c_str());
    Check(!why.empty(), "water merge: another Visualizer.dll build is refused with a reason");
  } else {
    const std::string a = CheckImage(base, kVisImage, kCode, sizeof(kCode) / sizeof(kCode[0]));
    const std::string b = CheckImage(base, kVisImage, kSyncCode, sizeof(kSyncCode) / sizeof(kSyncCode[0]));
    if (!a.empty() || !b.empty()) printf("     (water merge build check: %s / %s)\n", a.c_str(), b.c_str());
    Check(a.empty() && b.empty() && PrologueOk(base + kMergeRva),
          "water merge: the installed Visualizer.dll (2.9.32.30490) matches every analysed range byte for byte");
  }
  if (vis) FreeLibrary(vis);
}

// ---- W1's per-view record (mode 2) -------------------------------------------------------------------------------
void W1Record() {
  const uint64_t d0 = w1::g_cMergedDrawn[1].load();
  w1::NoteOut(1, true);
  const bool out = w1::g_leftOut[1].load() && w1::g_leftOutQpc[1].load() != 0;
  w1::g_mergedDry[1] = 1;
  w1::NoteOut(1, false);
  const bool drawn = !w1::g_leftOut[1].load() && w1::g_cMergedDrawn[1].load() == d0 + 1 && w1::g_mergedDry[1].load() == 0;
  w1::g_mergedDry[1] = 1;
  w1::NoteOut(1, true);
  const bool stillOut = w1::g_cMergedDrawn[1].load() == d0 + 1;
  const int m0 = w1::g_mode.load();
  w1::g_mode = 3;
  const bool dry = DryView(1) && !DryView(0) && !DryView(-1) && !DryView(4);
  w1::g_mode = 0;
  const bool notMode3 = !DryView(1);
  w1::g_mode = m0;
  w1::NoteOut(1, false);
  Check(out && drawn && stillOut && dry && notMode3,
        "water merge: W1's last decision per view (left out / drawn), a merged view W1 then draws counted, "
        "DryView only in W1 mode 3 and only for a fresh left-out view");
}

// ---- logic wait ------------------------------------------------------------------------------------------------------
void LogicWait() {
  std::vector<uint8_t> sync(0x500);
  uint8_t* obj = sync.data();
  uint8_t* const* slot = &obj;
  auto set = [&](uint32_t calls, uint32_t waits, float last, double mean) {
    memcpy(sync.data() + lwait::kCalls, &calls, 4), memcpy(sync.data() + lwait::kWaits, &waits, 4);
    memcpy(sync.data() + lwait::kLast, &last, 4), memcpy(sync.data() + lwait::kMeanD, &mean, 8);
  };
  const int st0 = lwait::g_state.load();
  set(100, 40, 0.f, 0.002);
  lwait::Install(slot);
  const uint64_t n0 = lwait::g_n.load();
  set(101, 41, 0.004f, (0.002 * 40 + 0.004) / 41);
  lwait::OnFrame();
  lwait::OnFrame();  // the same DCS frame: no second sample
  set(102, 41, 0.f, (0.002 * 40 + 0.004) / 41);
  lwait::OnFrame();
  const bool sampled = lwait::g_n.load() == n0 + 2 && std::fabs(lwait::g_ring[n0 % lwait::kRing] - 4.0f) < 1e-4f &&
                       lwait::g_ring[(n0 + 1) % lwait::kRing] == 0.f;
  const lwait::Raw a = lwait::g_prev, b = lwait::ReadRaw(slot);
  const lwait::Window wdw = lwait::Compute({4.0f, 0.0f}, a, b);
  const std::string line = lwait::Line(wdw);
  Check(sampled && wdw.frames == 2 && wdw.waited == 1 && std::fabs(wdw.max - 4.0) < 1e-4 && wdw.dcs && wdw.calls == 2 &&
            wdw.waits == 1 && std::fabs(wdw.totalMs - 4.0) < 1e-6 && std::fabs(wdw.perFrameMs - 2.0) < 1e-6,
        "logic wait: one sample per DCS frame (its call counter), the window exact from DCS's counters");
  Check(line.rfind("logic wait: frames=2 waited=1 (50%) ms mean/p50/p95/max=2.000/", 0) == 0 &&
            line.find(" dcs calls=2 waits=1 total_ms=4.0 per_frame_ms=2.000 mean_all_ms=") != std::string::npos,
        "logic wait: the line format");
  obj = nullptr;
  const lwait::Raw none = lwait::ReadRaw(slot);
  Check(!none.ok && lwait::Line(lwait::Compute({1.f}, none, none)).find("(DCS counters not read)") != std::string::npos,
        "logic wait: no sync object (DCS without the logic / render sync): nothing read, said so");
  lwait::g_state = st0 == 1 ? 0 : st0;
}

// ---- line formats -----------------------------------------------------------------------------------------------
void Lines() {
  Snap a, b;
  a.qpc = 100, b.qpc = 200;
  b.parses = 5, b.water = 20, b.merged = 8, b.saved = 4;
  b.why[kMerge] = 8, b.why[kDcsMerges] = 10, b.why[kOutside] = 2, b.drawn[2] = 1;
  const std::string s = WindowLine(1, a, b, 10.0, 0.0123456);
  Check(s.rfind("water merge: mode=1 qpc=100..200 sec=10.0 parses=5 water=20 dcs_merged=10 engaged=10 merge_ok=8 merged=8 "
                "samples_saved=4 per_parse=0.80 kept: no_main=0 differ=0 outside=2 decode=0 not_dry=0 no_view=0 fault=0 "
                "clr_deg_min=0.012346 merged_drawn=0/0/1/0",
                0) == 0,
        "water merge: the window line format");
  Check(!strcmp(WhyName(kMerge), "merge") && !strcmp(WhyName(kFault), "fault") && !strcmp(WhyName(99), "?"),
        "water merge: reason names");
  // The instrument's three lines from a collect call (fake CollectionInfos, four HMD views on one camera).
  const V3 at{10, 20, 30};
  Fr m{at}, w{at};
  w.farM = 50000, w.l -= 0.01, w.r -= 0.01, w.d -= 0.01, w.u -= 0.01;
  Rig r(m, w);
  std::vector<uint8_t> infos(3 * kCollectionInfoStride);
  memcpy(infos.data(), r.ciM, kCollectionInfoStride);
  memcpy(infos.data() + kCollectionInfoStride, r.ciW1, kCollectionInfoStride);
  memcpy(infos.data() + 2 * kCollectionInfoStride, r.ciW2, kCollectionInfoStride);
  std::vector<ViewInfo> views(4);
  const Frustum fm = DecodeFrustum(r.volM);
  for (int i = 0; i < 4; ++i) views[i] = ViewInfo{0, fm, i < 2 ? 1 : 2, i < 2 ? i + 2 : -1};
  const int every0 = g_logEvery.load();
  g_logEvery = 1;
  StartReportCapture();
  OnCollect(3, infos.data(), views);
  const std::string log = StopReportCapture();
  g_logEvery = every0;
  const bool lines = log.find("water frustum: f=") != std::string::npos && log.find(" v=3 main=0 water=1 sh=0x1e share=1 inside=1 clr_deg=0.0") != std::string::npos &&
                     log.find(" near_eq=1 far=280000.0/50000.0 ") != std::string::npos &&
                     log.find("water planes: f=") != std::string::npos && log.find(" which=water n=6 p0=0,0,1,") != std::string::npos &&
                     log.find("water proj: f=") != std::string::npos && log.find(" vpw=") != std::string::npos;
  if (!lines) printf("     (captured: %.600s)\n", log.c_str());
  Check(fm.valid && lines, "water merge: the instrument's lines per HMD view (frustum verdict, planes at %.17g, projections)");
}

void Run() {
  Geometry();
  Decisions();
  Guard();
  W1Record();
  LogicWait();
  Lines();
}

}  // namespace wmtest
