// Render-thread efficiency round (2026-12-05, artifacts\efficiency-audit-2026-12-05\B_RENDERTHREAD.md): the exact
// levers of [D3D] RtLeanOff (cockpit_ipd.h kLean*), each against the code it replaced (the same code with its bit set).
//  1 kLeanOwnScan: OwnNearCount with its prefetch stages and its early drop of far items gives, on randomized world
//    vectors (switch entries, other classes, null items / keys, the airframe, pages out of range, elements past their
//    page, non-finite and non-rotation transforms, near and far, a wrapped start, a vector cut at the entry bound), the
//    same near models, airframe count, probe list, rigid observations (bytes), one-read counters and resume point.
//  2 kLeanDrawPre: the DLSS mask replay harness (dlss_validate_test.h's scene, the real draw hooks, WARP) over three
//    frames with the bit off and on: DCS's image and depth, the three masks, DCS's state and references after every
//    draw and the replay counters identical; the masks-only path taken for every transparent draw with the bit on only.
// QV_RT_LEAN_ONLY=1: only these. QV_RT_LEAN_PERF=1: also the timings (ownship scan on a scattered heap, warm and with
// the caches flushed; the per-draw D3D11 reads; the transparent pass through the hooks on the hardware device, never
// with DCS running).
#pragma once

namespace rtlean {

namespace ck = ::fixdepth::ckipd;
namespace fd = ::fixdepth;

// ==== 1. the ownship scan ===========================================================================================
struct SRend {
  void* vt;
  uint64_t pad;
  uint8_t* item;
  uint8_t tail[40];
};
struct OwnScene {
  // Placement: each renderable, item and page element at its own place in an arena (scattered = far apart, in a
  // random order: the cache misses of DCS's heap).
  std::vector<uint8_t> arena;
  size_t used = 0;
  std::vector<uint8_t*> vec;
  std::vector<uint8_t> pagesTable;  // the sbPositions page table (0x30 per page)
  alignas(16) uint8_t globals[0x100] = {};
  uint8_t* globalsPtr = globals;
  void* srVt[4] = {};
  void* otherVt[4] = {};
  uint8_t keys[96][8] = {};
  uint8_t mats[4][0x40] = {};
  uint8_t* Alloc(size_t n, size_t align) {
    used = (used + align - 1) & ~(align - 1);
    uint8_t* p = arena.data() + used;
    used += n;
    return p;
  }
};
uint32_t g_rng = 0x2545f491u;
uint32_t Next() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 17, g_rng ^= g_rng << 5;
  return g_rng;
}
double Unit() { return (Next() & 0xffffff) / double(0x1000000); }

// n entries; scatter: arena bytes per object slot (0: packed); pages: sbPositions pages (stride 64, 2048 elements each).
void BuildOwn(OwnScene& s, size_t n, size_t scatterBytes, bool varied) {
  constexpr uint32_t kPages = 8, kPerPage = 2048, kStride = 64;
  const size_t objSlot = scatterBytes ? scatterBytes : 0x140;
  s.arena.assign(n * objSlot * 2 + kPages * kPerPage * kStride + (1u << 20), 0);
  s.used = 0;
  // Pages: their element arrays, then the table.
  s.pagesTable.assign(kPages * 0x30, 0);
  std::vector<float*> pageData(kPages);
  for (uint32_t p = 0; p < kPages; ++p) {
    pageData[p] = reinterpret_cast<float*>(s.Alloc(kPerPage * kStride, 64));
    uint8_t* ps = s.pagesTable.data() + p * 0x30;
    *reinterpret_cast<uint32_t*>(ps + 4) = kStride;
    // page 7's last 64 elements past its used bytes (both reads refuse them)
    *reinterpret_cast<uint32_t*>(ps + 0x14) = (p == 7 ? kPerPage - 64 : kPerPage) * kStride;
    *reinterpret_cast<float**>(ps + 0x18) = pageData[p];
  }
  *reinterpret_cast<uint8_t**>(s.globals + 0x80) = s.pagesTable.data();
  *reinterpret_cast<uint8_t**>(s.globals + 0x88) = s.pagesTable.data() + kPages * 0x30;
  // Objects: a random order of slots in the arena.
  std::vector<size_t> order(n);
  for (size_t i = 0; i < n; ++i) order[i] = i;
  for (size_t i = n; i > 1; --i) std::swap(order[i - 1], order[Next() % i]);
  const size_t objBase = (s.used + 63) & ~size_t(63);
  s.vec.assign(n, nullptr);
  const float special[] = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.0f, 3.0f};
  for (size_t i = 0; i < n; ++i) {
    uint8_t* slot = s.arena.data() + objBase + order[i] * objSlot * 2;
    auto* r = reinterpret_cast<SRend*>(slot);
    uint8_t* item = slot + (scatterBytes ? objSlot : 0x40);  // the item in the second half (another line)
    r->vt = s.srVt;
    r->item = item;
    const uint32_t k = Next() % 96;
    *reinterpret_cast<uint8_t**>(item + 0x10) = s.mats[k % 4];
    *reinterpret_cast<uint8_t**>(item + 0x18) = s.keys[k];
    *reinterpret_cast<uintptr_t*>(item + 0xc0) = 0x1000 + k;
    const uint32_t page = Next() % kPages, elem = Next() % kPerPage;
    *reinterpret_cast<uint32_t*>(item + 0xd0) = page;
    *reinterpret_cast<uint32_t*>(item + 0xd4) = elem;
    float* f = pageData[page] + static_cast<size_t>(elem) * (kStride / 4);
    const double yaw = Unit() * 6.2831853;
    const float sc = (Next() % 7 == 0) ? 2.5f : 1.0f;
    const float rot[9] = {float(std::cos(yaw)) * sc, 0, float(-std::sin(yaw)) * sc, 0, 1, 0, float(std::sin(yaw)), 0, float(std::cos(yaw))};
    for (int j = 0; j < 9; ++j) f[j] = rot[j];
    // Positions: a few within the 12 m radius, some 12..30 m (rigid observations), most far.
    const uint32_t band = Next() % 10;
    const double reach = band < 2 ? 10.0 : band < 4 ? 28.0 : 3000.0;
    for (int j = 0; j < 3; ++j) f[9 + j] = float((Unit() * 2 - 1) * reach / 1.8);
    if (!varied) continue;
    const uint32_t v = Next() % 64;
    if (v == 0) s.vec[i] = nullptr;
    if (v == 1) r->vt = s.otherVt;
    if (v == 2) r->vt = static_cast<void*>(ck::g_helmetVtbl);  // a switch entry
    if (v == 3) r->item = nullptr;
    if (v == 4) *reinterpret_cast<uint8_t**>(item + 0x18) = nullptr;
    if (v == 5) *reinterpret_cast<uint32_t*>(item + 0xd0) = kPages + 3;  // a page index out of the table
    if (v == 6) f[Next() % 12] = special[Next() % 4];
    if (v == 7) *reinterpret_cast<uint32_t*>(item + 0xd4) = kPerPage - 1 - (Next() % 32);  // past page 7's used bytes
    if (v >= 8 && v < 12) *reinterpret_cast<uint8_t**>(item + 0x18) = s.keys[0];  // the airframe
    if (v == 12) {  // exactly at 12 m (the far test's edge)
      f[9] = 12.0f, f[10] = 0.f, f[11] = 0.f;
    }
    if (v == 13) {
      f[9] = std::nextafter(12.0f, 13.0f), f[10] = 0.f, f[11] = 0.f;
    }
    if (v != 0) s.vec[i] = slot;
  }
  if (!varied)
    for (size_t i = 0; i < n; ++i) s.vec[i] = s.arena.data() + objBase + order[i] * objSlot * 2;
}

struct OwnOut {
  uint32_t nearN = 0, own = 0;
  const void* probes[ownattach::kProbes] = {};
  uint64_t one = 0, two = 0, calls = 0, farN = 0;
  size_t from = 0;
  int rootN = 0, otherN = 0;
  std::vector<uint8_t> rootB, otherB;
  bool off = false;
  bool Same(const OwnOut& o) const {
    return nearN == o.nearN && own == o.own && memcmp(probes, o.probes, sizeof(probes)) == 0 && one == o.one &&
           two == o.two && calls == o.calls && from == o.from && rootN == o.rootN && otherN == o.otherN &&
           rootB == o.rootB && otherB == o.otherB && off == o.off;
  }
};
OwnOut ScanOnce(OwnScene& s, bool lean, bool oneRead, size_t from) {
  ck::RigidReset();
  ck::g_ownNearScanFrom = from;
  ck::g_dcsEye[0][0] = ck::g_dcsEye[0][1] = ck::g_dcsEye[0][2] = 0;
  ck::SetOwnOneRead(oneRead);
  ck::SetRtLeanOff(lean ? 0 : ck::kLeanOwnScan);
  const uint64_t one0 = ck::g_ownOneReadItems.load(), two0 = ck::g_ownTwoReadItems.load(), c0 = ck::g_ownScanCalls.load(),
                 f0 = ck::g_ownLeanFar.load();
  ck::OwnNearCountGuarded(s.vec.data(), s.vec.data() + s.vec.size(), s.srVt);
  OwnOut o;
  o.nearN = ck::g_ownNearLast.load(), o.own = ck::g_ownItemsLast.load();
  for (int k = 0; k < ownattach::kProbes; ++k) o.probes[k] = ownattach::g_probeKeys[k].load();
  o.one = ck::g_ownOneReadItems.load() - one0, o.two = ck::g_ownTwoReadItems.load() - two0;
  o.calls = ck::g_ownScanCalls.load() - c0, o.farN = ck::g_ownLeanFar.load() - f0;
  o.from = ck::g_ownNearScanFrom;
  o.rootN = ck::g_ownRootN, o.otherN = ck::g_ownOtherN;
  const auto* rb = reinterpret_cast<const uint8_t*>(ck::g_ownRootObs);
  const auto* ob = reinterpret_cast<const uint8_t*>(ck::g_ownOtherObs);
  o.rootB.assign(rb, rb + sizeof(ownattach::RigidObs) * o.rootN);
  o.otherB.assign(ob, ob + sizeof(ownattach::RigidObs) * o.otherN);
  o.off = ck::g_ownNearOff.load();
  return o;
}
struct OwnStateKeep {
  ck::OwnLock own = ck::g_own;
  bool off = ck::g_ownNearOff.load(), oneRead = ck::g_cfgOwnOneRead.load();
  uint32_t lean = ck::g_leanOff.load();
  uint64_t frame = ck::g_frame;
  decltype(gbrec::g_env.globals) globals = gbrec::g_env.globals;
  double eye[3] = {ck::g_dcsEye[0][0], ck::g_dcsEye[0][1], ck::g_dcsEye[0][2]};
  ~OwnStateKeep() {
    ck::SetOwnOneRead(oneRead);
    ck::SetRtLeanOff(lean);
    ck::g_own = own;
    ck::g_ownNearOff = off;
    ck::RigidReset();
    ck::g_ownNearScanFrom = 0;
    ck::g_frame = frame;
    gbrec::g_env.globals = globals;
    for (int k = 0; k < 3; ++k) ck::g_dcsEye[0][k] = eye[k];
  }
};

void TestOwnScan() {
  OwnStateKeep keep;
  // The scan's 1.5 ms budget lifted: a cut by time differs from run to run (the old arm is the slower one), the
  // entry bound (kOwnNearScanMax) still cuts the 17000-entry vectors.
  const double budget0 = ck::g_ownNearBudgetUs;
  ck::g_ownNearBudgetUs = 1e12;
  int cases = 0, same = 0;
  uint64_t farN = 0, nearN2 = 0, cut = 0;
  const size_t sizes[] = {1, 7, 255, 256, 257, 3000, 6000, 17000};
  for (size_t n : sizes)
    for (int variant = 0; variant < 3; ++variant) {
      auto* s = new OwnScene();
      BuildOwn(*s, n, variant == 2 ? 0x200 : 0, true);
      gbrec::g_env.globals = &s->globalsPtr;
      ck::g_ownNearOff = false;
      ck::g_own = ck::OwnLock{};
      ck::g_own.key = s->keys[0];
      ck::g_frame = 41000 + cases;
      for (const bool oneRead : {true, false})
        for (const size_t from : {size_t(0), n / 3, n > 0 ? n - 1 : 0}) {
          const OwnOut a = ScanOnce(*s, false, oneRead, from), b = ScanOnce(*s, true, oneRead, from);
          ++cases;
          if (a.Same(b)) ++same;
          else
            printf("    ownship scan differs: n %zu variant %d oneRead %d from %zu: near %u/%u own %u/%u one %llu/%llu "
                   "two %llu/%llu from %zu/%zu root %d/%d other %d/%d\n",
                   n, variant, oneRead, from, a.nearN, b.nearN, a.own, b.own, (unsigned long long)a.one,
                   (unsigned long long)b.one, (unsigned long long)a.two, (unsigned long long)b.two, a.from, b.from,
                   a.rootN, b.rootN, a.otherN, b.otherN);
          farN += b.farN, nearN2 += b.nearN, cut += b.from != 0 ? 1 : 0;
        }
      delete s;
    }
  printf("  (rt lean ownship scan: %d of %d cases equal; far items dropped before the norm test %llu, near models %llu, "
         "cut scans %llu)\n",
         same, cases, (unsigned long long)farN, (unsigned long long)nearN2, (unsigned long long)cut);
  Check(same == cases && farN > 1000 && nearN2 > 0 && cut > 0,
        "rt lean kLeanOwnScan: the ownship scan with the prefetch and the early far drop gives the old scan's near "
        "models, airframe count, probe list, rigid observations (bytes), one-read counters and resume point on every "
        "case (special entries, bad pages and transforms, the 12 m edge, wrapped starts, a vector over the entry bound)");
  ck::g_ownNearBudgetUs = budget0;
}

// ==== 2. the masks-only DrawPre path ================================================================================
void TestDrawPre() {
  using namespace dlssval;
  printf("-- rt lean: DrawPre masks-only path through the real draw hooks (WARP) --\n");
  if (!OpenWarp()) {
    QvSkip("rt lean DrawPre: no WARP device\n");
    return;
  }
  if (!drep::Compile() || fd::g_armTable || fd::g_mkPass || fd::g_drawArmed || fd::ForeignTableHooks()) {
    Check(false, "rt lean DrawPre: the repair's shaders compile and no in-pass arm is held when it starts");
    CloseWarp();
    return;
  }
  ID3D11Device* dev = g_rig.dev;
  ID3D11DeviceContext* c = g_rig.c;
  Scene sc;
  if (!sc.Make()) {
    Check(false, "rt lean DrawPre: the scene (WARP)");
    sc.Free();
    CloseWarp();
    return;
  }
  const uint32_t lean0 = ck::g_leanOff.load();
  {
    FdSaved saved;
    fd::g_s.dev = dev, fd::g_s.ctx = c, fd::g_s.hmdOrd = 0;
    fd::g_mkBroken = false, fd::g_mkFailLogs = 0;
    fd::MaskRelease();
    dmask::g_emOn = true, dmask::g_fxOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10, dmask::g_instr = true;
    FakePass tp("TransparentPass"), cp("TransparentCockpitPass");
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kRw), static_cast<float>(kRh), 0.f, 1.f};
    const D3D11_RECT scis{0, 0, kRw, kRh};
    auto frame = [&](uint64_t f, DrawCheck* ck, bool* armed) {
      fd::g_s.frame = f;
      dmask::g_masksOn = true;
      const float clear[4] = {0.05f, 0.1f, 0.15f, 1.f};
      c->ClearRenderTargetView(sc.rtv, clear);
      c->ClearDepthStencilView(sc.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.f, 0);
      c->RSSetViewports(1, &vp);
      c->RSSetScissorRects(1, &scis);
      c->RSSetState(sc.rs);
      Bind(c, sc, sc.opaque);
      c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
      c->OMSetDepthStencilState(sc.dssOpaque, 0);
      c->Draw(6, 0);
      int hold = 0;
      Boundary(tp, true);
      *armed = fd::g_mkPass && fd::g_drawArmed;
      for (const Draw& d : sc.transparent) DrawChecked(c, sc, d, ck, &hold);
      Boundary(tp, false);
      hold = 0;
      Boundary(cp, true);
      for (const Draw& d : sc.cockpit) DrawChecked(c, sc, d, ck, &hold);
      Boundary(cp, false);
      c->OMSetRenderTargets(0, nullptr, nullptr);
    };
    struct Out {
      std::vector<uint16_t> img, em;
      std::vector<uint32_t> depth, pm;
      std::vector<uint8_t> gm;
      uint64_t lm = 0, pmD = 0, pmd = 0, gmD = 0, fast = 0, seen = 0, replays = 0;
      DrawCheck ck;
      bool armed = false;
    };
    auto run = [&](bool lean, uint64_t f0) {
      Out o;
      ck::SetRtLeanOff(lean ? 0 : ck::kLeanDrawPre);
      fd::MaskRelease();
      fd::g_mkBroken = false;
      uint64_t seen0 = 0, rep0 = 0;
      for (const auto& r : dmask::g_rc) seen0 += r.seen.load(), rep0 += r.replays.load();
      const uint64_t a = dmask::g_lmDraws.load(), b = dmask::g_pmDraws.load(), d = dmask::g_pmDepthDraws.load(),
                     g = dmask::g_gmDraws.load(), fa = ck::g_leanDrawPreFast.load();
      for (uint64_t k = 0; k < 3; ++k) frame(f0 + k, &o.ck, &o.armed);
      o.lm = dmask::g_lmDraws.load() - a, o.pmD = dmask::g_pmDraws.load() - b, o.pmd = dmask::g_pmDepthDraws.load() - d;
      o.gmD = dmask::g_gmDraws.load() - g, o.fast = ck::g_leanDrawPreFast.load() - fa;
      for (const auto& r : dmask::g_rc) o.seen += r.seen.load(), o.replays += r.replays.load();
      o.seen -= seen0, o.replays -= rep0;
      o.img = ReadTex<uint16_t>(sc.rt, kRw, kRh, 4);
      o.depth = ReadTex<uint32_t>(sc.dsTex, kRw, kRh, 2);
      if (fd::g_lmMask.tex[0]) o.em = ReadTex<uint16_t>(fd::g_lmMask.tex[0], kRw, kRh, 2);
      if (fd::g_pmMask.tex[0]) o.pm = ReadTex<uint32_t>(fd::g_pmMask.tex[0], kRw, kRh, 1);
      if (fd::g_gmMask.tex[0]) o.gm = ReadTex<uint8_t>(fd::g_gmMask.tex[0], kRw, kRh, 1);
      return o;
    };
    StartReportCapture();
    const Out oldP = run(false, 5100), newP = run(true, 5200);
    const std::string log = StopReportCapture();
    const size_t draws = 3 * (sc.transparent.size() + sc.cockpit.size());
    printf("  rt lean DrawPre old/new: image %d depth %d emitter %d alpha %d glass %d; replays %llu/%llu %llu/%llu "
           "%llu/%llu %llu/%llu; classified %llu/%llu replayed %llu/%llu; masks-only path %llu/%llu of %zu draws; state "
           "%d/%d refs %d/%d\n",
           oldP.img == newP.img, oldP.depth == newP.depth, oldP.em == newP.em, oldP.pm == newP.pm, oldP.gm == newP.gm,
           (unsigned long long)oldP.lm, (unsigned long long)newP.lm, (unsigned long long)oldP.pmD,
           (unsigned long long)newP.pmD, (unsigned long long)oldP.pmd, (unsigned long long)newP.pmd,
           (unsigned long long)oldP.gmD, (unsigned long long)newP.gmD, (unsigned long long)oldP.seen,
           (unsigned long long)newP.seen, (unsigned long long)oldP.replays, (unsigned long long)newP.replays,
           (unsigned long long)oldP.fast, (unsigned long long)newP.fast, draws, oldP.ck.stateSame, newP.ck.stateSame,
           oldP.ck.refsBalanced && oldP.ck.rtvHoldOk, newP.ck.refsBalanced && newP.ck.rtvHoldOk);
    Check(!oldP.em.empty() && !oldP.pm.empty() && !oldP.gm.empty() && oldP.img == newP.img && oldP.depth == newP.depth &&
              oldP.em == newP.em && oldP.pm == newP.pm && oldP.gm == newP.gm,
          "rt lean kLeanDrawPre: DCS's image and depth and the emitter, alpha-effect and glass masks byte-identical with "
          "the masks-only DrawPre path off and on (three frames)");
    Check(oldP.ck.stateSame && newP.ck.stateSame && oldP.ck.refsBalanced && newP.ck.refsBalanced && oldP.ck.rtvHoldOk &&
              newP.ck.rtvHoldOk && oldP.armed && newP.armed,
          "rt lean kLeanDrawPre: after every draw DCS's state is the one it bound and every reference balanced, both arms");
    Check(oldP.lm == newP.lm && oldP.pmD == newP.pmD && oldP.pmd == newP.pmd && oldP.gmD == newP.gmD &&
              oldP.seen == newP.seen && oldP.replays == newP.replays && oldP.fast == 0 && newP.fast == draws &&
              !Has(log, "dlss masks:") && !fd::g_mkBroken,
          "rt lean kLeanDrawPre: the same classifications and replays; the masks-only path takes every transparent "
          "draw with the bit on and none with it off; nothing logged");
  }
  ck::SetRtLeanOff(lean0);
  sc.Free();
  CloseWarp();
}

// ==== 3. timings (QV_RT_LEAN_PERF=1) ================================================================================
double QpcNs() {
  static const double ns = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return 1e9 / static_cast<double>(f.QuadPart);
  }();
  return ns;
}
int64_t Qpc() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}
std::vector<uint8_t> g_flush;
void FlushCaches() {  // 256 MB walked: past the 96 MB L3 of the pilot's CPU
  if (g_flush.empty()) g_flush.assign(256u << 20, 1);
  volatile uint64_t sum = 0;
  for (size_t i = 0; i < g_flush.size(); i += 64) sum += g_flush[i]++;
}

void PerfOwnScan() {
  OwnStateKeep keep;
  printf("-- rt lean timings: the ownship scan (6000 entries, ~4,300 eligible items) --\n");
  auto* s = new OwnScene();
  BuildOwn(*s, 6000, 0x400, false);  // 6000 entries 2 KB apart in a random order (12 MB of heap)
  gbrec::g_env.globals = &s->globalsPtr;
  ck::g_ownNearOff = false;
  ck::g_own = ck::OwnLock{};
  ck::g_own.key = s->keys[0];
  for (const bool cold : {false, true}) {
    std::vector<double> t[2];
    for (int rep = 0; rep < (cold ? 40 : 200); ++rep)
      for (int arm = 0; arm < 2; ++arm) {
        const bool lean = ((rep + arm) & 1) != 0;  // alternating order
        if (cold) FlushCaches();
        ck::g_frame = 50000 + rep;
        const int64_t t0 = Qpc();
        ScanOnce(*s, lean, true, 0);
        t[lean ? 1 : 0].push_back((Qpc() - t0) * QpcNs() / 1000.0);
      }
    const double off = Median(t[0]), on = Median(t[1]);
    printf("  ownship scan %s: old %.1f us, lean %.1f us per scan (%.0f%%)\n", cold ? "caches flushed" : "warm", off, on,
           off > 0 ? 100.0 * (on - off) / off : 0.0);
  }
  delete s;
}

void PerfD3D() {
  using namespace dlssval;
  printf("-- rt lean timings: D3D11 reads and the transparent pass through the hooks (hardware device) --\n");
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_rig.dev, nullptr,
                               &g_rig.c))) {
    printf("  (no hardware device)\n");
    return;
  }
  ID3D11DeviceContext* c = g_rig.c;
  Scene sc;
  if (!sc.Make() || !drep::Compile()) {
    printf("  (scene not made)\n");
    sc.Free();
    CloseWarp();
    return;
  }
  // a. the reads DrawPre's masks-only path skips, and MaskDraw's own, per call (ns), with a draw's state bound.
  Bind(c, sc, sc.transparent[0]);
  constexpr int kN = 200000;
  auto per = [&](const char* what, auto&& fn) {
    std::vector<double> v;
    for (int r = 0; r < 7; ++r) {
      const int64_t t0 = Qpc();
      for (int i = 0; i < kN; ++i) fn();
      v.push_back((Qpc() - t0) * QpcNs() / kN);
    }
    printf("  %-62s %6.1f ns\n", what, Median(v));
  };
  per("OMGetRenderTargets(1) + GetResource + 2 Release", [&] {
    ID3D11RenderTargetView* r = nullptr;
    c->OMGetRenderTargets(1, &r, nullptr);
    ID3D11Resource* res = nullptr;
    if (r) r->GetResource(&res);
    if (res) res->Release();
    if (r) r->Release();
  });
  per("RSGetViewports(1)", [&] {
    D3D11_VIEWPORT vp{};
    UINT n = 1;
    c->RSGetViewports(&n, &vp);
  });
  per("OMGetBlendState + Release (MaskDraw)", [&] {
    ID3D11BlendState* b = nullptr;
    float f[4];
    UINT m;
    c->OMGetBlendState(&b, f, &m);
    if (b) b->Release();
  });
  std::atomic<uint64_t> at{0};
  per("locked add (std::atomic fetch_add)", [&] { at.fetch_add(3, std::memory_order_relaxed); });
  per("__rdtsc", [&] { at.store(__rdtsc(), std::memory_order_relaxed); });
  // b. the transparent pass (11 draws of DCS's shapes) + the cockpit glass through the real hooks: masks off (no
  // hook: DCS's own cost), masks on with the old DrawPre, masks on with the masks-only path.
  {
    FdSaved saved;
    fd::g_s.dev = g_rig.dev, fd::g_s.ctx = c, fd::g_s.hmdOrd = 0;
    fd::g_mkBroken = false;
    fd::MaskRelease();
    dmask::g_emOn = true, dmask::g_fxOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10, dmask::g_instr = false;
    const uint32_t lean0 = ck::g_leanOff.load();
    FakePass tp("TransparentPass"), cp("TransparentCockpitPass");
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kRw), static_cast<float>(kRh), 0.f, 1.f};
    c->RSSetViewports(1, &vp);
    c->RSSetState(sc.rs);
    D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    ID3D11Query* ev = nullptr;
    g_rig.dev->CreateQuery(&qd, &ev);
    uint64_t f = 9000;
    auto passes = [&](int n, bool masks) {  // n frames; returns ns per draw (both passes' draws)
      int64_t spent = 0;
      for (int k = 0; k < n; ++k) {
        fd::g_s.frame = ++f;
        dmask::g_masksOn = masks;
        const int64_t t0 = Qpc();
        Boundary(tp, true);
        for (const Draw& d : sc.transparent) Bind(c, sc, d), Issue(c, d);
        Boundary(tp, false);
        Boundary(cp, true);
        for (const Draw& d : sc.cockpit) Bind(c, sc, d), Issue(c, d);
        Boundary(cp, false);
        spent += Qpc() - t0;
        if ((k & 31) == 31 && ev) {  // the GPU drained outside the timed part
          c->End(ev);
          while (c->GetData(ev, nullptr, 0, 0) == S_FALSE) {
          }
        }
      }
      return spent * QpcNs() / (static_cast<double>(n) * (sc.transparent.size() + sc.cockpit.size()));
    };
    passes(200, true);  // warm: masks made, caches filled
    std::vector<double> t[3];
    for (int r = 0; r < 15; ++r)
      for (int arm = 0; arm < 3; ++arm) {
        const int a = (arm + r) % 3;
        ck::SetRtLeanOff(a == 1 ? ck::kLeanDrawPre : 0);
        t[a].push_back(passes(400, a != 0));
      }
    ck::SetRtLeanOff(lean0);
    const double off = Median(t[0]), old = Median(t[1]), lean = Median(t[2]);
    printf("  transparent + cockpit pass per draw (bind + draw): masks off %.0f ns, masks on old %.0f ns (+%.0f), masks on "
           "lean %.0f ns (+%.0f): hook overhead %.0f%% less\n",
           off, old, old - off, lean, lean - off, old > off ? 100.0 * ((old - off) - (lean - off)) / (old - off) : 0.0);
    if (ev) ev->Release();
  }
  sc.Free();
  CloseWarp();
}

// ==== 3. d3ds::WriteTablePointer's region cache (rt-audit 2026-12-05 lever 2, RtLeanOff bit 16) ====================
// A writable heap-like region: the value lands, the second write asks no VirtualQuery. The page made read-only under
// the remembered region (another writer's VirtualProtect): the write still lands through the protect path, the page is
// read-only again afterwards, and the region is forgotten. A read-only region (a proxy's vtable) is never remembered:
// every write lands, protection restored each time, as with the cache off. The cache off asks VirtualQuery for every
// write (the old code). Random writes with protection flips: the same memory and protections as the old path.
void TestTableWrite() {
  printf("-- rt lean: WriteTablePointer region cache (RtLeanOff 16) --\n");
  const bool on0 = d3ds::g_tableWriteCache.load();
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  const size_t page = si.dwPageSize;
  auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  if (!base) {
    Check(false, "rt lean table write: test pages");
    return;
  }
  auto protOf = [](void* p) {
    MEMORY_BASIC_INFORMATION m{};
    VirtualQuery(p, &m, sizeof(m));
    return m.Protect;
  };
  auto queries = [] { return d3ds::t_tableQueries; };
  void** a = reinterpret_cast<void**>(base + 8);
  void** b = reinterpret_cast<void**>(base + page + 16);  // the same region (one VirtualAlloc, one protection)
  void* const v1 = reinterpret_cast<void*>(uintptr_t{0x1111});
  void* const v2 = reinterpret_cast<void*>(uintptr_t{0x2222});
  bool ok = true;
  // Fresh thread state: the cache entries are per thread (another test may have filled them on this thread).
  d3ds::t_rw[0] = d3ds::t_rw[1] = d3ds::RwRegion();
  d3ds::g_tableWriteCache = true;
  uint64_t q0 = queries();
  d3ds::WriteTablePointer(a, v1);
  const uint64_t qFirst = queries() - q0;
  q0 = queries();
  d3ds::WriteTablePointer(a, v2);
  d3ds::WriteTablePointer(b, v1);
  const uint64_t qCached = queries() - q0;
  ok = ok && *a == v2 && *b == v1 && qFirst == 1 && qCached == 0;
  printf("  writable region: VirtualQuery on the first write %llu, on the next two %llu\n",
         static_cast<unsigned long long>(qFirst), static_cast<unsigned long long>(qCached));
  // Protection changed under the remembered region: read-only page 1.
  DWORD old = 0;
  VirtualProtect(base + page, page, PAGE_READONLY, &old);
  q0 = queries();
  d3ds::WriteTablePointer(b, v2);
  const uint64_t qFault = queries() - q0;
  const DWORD after = protOf(b);
  const bool forgotten = !(reinterpret_cast<uintptr_t>(b) >= d3ds::t_rw[0].base && reinterpret_cast<uintptr_t>(b) < d3ds::t_rw[0].end) &&
                         !(reinterpret_cast<uintptr_t>(b) >= d3ds::t_rw[1].base && reinterpret_cast<uintptr_t>(b) < d3ds::t_rw[1].end);
  ok = ok && *b == v2 && after == PAGE_READONLY && qFault == 1 && forgotten;
  printf("  page made read-only under the cache: value %s, protection after %s, VirtualQuery %llu, region forgotten %d\n",
         *b == v2 ? "written" : "NOT written", after == PAGE_READONLY ? "read-only (restored)" : "CHANGED",
         static_cast<unsigned long long>(qFault), forgotten ? 1 : 0);
  // A read-only region is never remembered: every write asks, lands, and leaves it read-only.
  q0 = queries();
  for (int i = 0; i < 3; ++i) d3ds::WriteTablePointer(b, i & 1 ? v1 : v2);
  const uint64_t qRo = queries() - q0;
  ok = ok && *b == v2 && protOf(b) == PAGE_READONLY && qRo == 3;
  // Page 0 (still writable) keeps working; page 1 writable again is found again.
  VirtualProtect(base + page, page, PAGE_READWRITE, &old);
  d3ds::WriteTablePointer(a, v1);
  d3ds::WriteTablePointer(b, v1);
  ok = ok && *a == v1 && *b == v1;
  // (Write-copy and guard regions are not remembered by construction; not exercised here: a guard page's fault is
  // not an access violation, and the old path wrote into it the same way.)
  // REVIEW_R7 #3: a writable image page (this test's own module data, as a proxy's vtable page made writable for a
  // moment) is never remembered: every write asks VirtualQuery and lands.
  {
    static void* s_imageSlots[4] = {};
    MEMORY_BASIC_INFORMATION im{};
    VirtualQuery(&s_imageSlots[1], &im, sizeof(im));
    const bool isImage = im.Type == MEM_IMAGE && (im.Protect & (PAGE_READWRITE | PAGE_WRITECOPY)) != 0;
    d3ds::t_rw[0] = d3ds::t_rw[1] = d3ds::RwRegion();
    q0 = queries();
    for (int i = 0; i < 3; ++i) d3ds::WriteTablePointer(&s_imageSlots[1], i & 1 ? v1 : v2);
    const uint64_t qImg = queries() - q0;
    const uintptr_t sa = reinterpret_cast<uintptr_t>(&s_imageSlots[1]);
    const bool remembered = (sa >= d3ds::t_rw[0].base && sa < d3ds::t_rw[0].end) || (sa >= d3ds::t_rw[1].base && sa < d3ds::t_rw[1].end);
    printf("  writable image page (type 0x%lx, protect 0x%lx): VirtualQuery %llu of 3 writes, remembered %d\n",
           static_cast<unsigned long>(im.Type), static_cast<unsigned long>(im.Protect), static_cast<unsigned long long>(qImg),
           remembered ? 1 : 0);
    Check(isImage && s_imageSlots[1] == v2 && qImg == 3 && !remembered,
          "rt lean table write: a writable MEM_IMAGE region is never remembered (REVIEW_R7 #3)");
    // the heap region (MEM_PRIVATE) is still remembered after it
    q0 = queries();
    d3ds::WriteTablePointer(a, v2);
    d3ds::WriteTablePointer(a, v1);
    ok = ok && *a == v1 && queries() - q0 == 1;
  }
  // The cache off: VirtualQuery for every write, the same values.
  d3ds::g_tableWriteCache = false;
  q0 = queries();
  d3ds::WriteTablePointer(a, v2);
  d3ds::WriteTablePointer(a, v1);
  const uint64_t qOff = queries() - q0;
  ok = ok && *a == v1 && qOff == 2;
  // Old and new paths over a random sequence of writes, protection flips included: the same memory afterwards.
  {
    uint8_t* mem[2];
    for (auto& m : mem) m = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    uint32_t x = 0x9e3779b9u;
    auto rnd = [&] { return x ^= x << 13, x ^= x >> 17, x ^= x << 5, x; };
    for (int arm = 0; arm < 2 && mem[0] && mem[1]; ++arm) {
      d3ds::g_tableWriteCache = arm == 1;
      d3ds::t_rw[0] = d3ds::t_rw[1] = d3ds::RwRegion();
      x = 0x9e3779b9u;
      for (int i = 0; i < 4000; ++i) {
        const uint32_t r = rnd();
        if (r % 17 == 0) VirtualProtect(mem[arm] + (r >> 8) % 4 * page, page, (r >> 4) & 1 ? PAGE_READONLY : PAGE_READWRITE, &old);
        void** s = reinterpret_cast<void**>(mem[arm] + ((r >> 8) % (4 * page / 8)) * 8);
        d3ds::WriteTablePointer(s, reinterpret_cast<void*>(static_cast<uintptr_t>(rnd())));
      }
    }
    bool same = mem[0] && mem[1];
    for (size_t p = 0; same && p < 4; ++p) {
      const DWORD p0 = protOf(mem[0] + p * page), p1 = protOf(mem[1] + p * page);
      same = p0 == p1;
      VirtualProtect(mem[0] + p * page, page, PAGE_READWRITE, &old);
      VirtualProtect(mem[1] + p * page, page, PAGE_READWRITE, &old);
    }
    same = same && memcmp(mem[0], mem[1], 4 * page) == 0;
    for (auto& m : mem)
      if (m) VirtualFree(m, 0, MEM_RELEASE);
    printf("  random writes with protection flips, old path vs cache: memory and protections %s\n", same ? "identical" : "DIFFER");
    ok = ok && same;
  }
  d3ds::g_tableWriteCache = on0;
  d3ds::t_rw[0] = d3ds::t_rw[1] = d3ds::RwRegion();
  VirtualFree(base, 0, MEM_RELEASE);
  Check(ok, "rt lean table write: a remembered writable region is written without VirtualQuery; a page made read-only "
            "under it is still written through the protect path and left read-only; a read-only region is never "
            "remembered; the cache off asks every time; random writes with protection flips leave "
            "the same memory and protections as the old path");
}

void Run() {
  printf("-- rt lean (render-thread efficiency round): exact levers against the old code --\n");
  TestOwnScan();
  TestDrawPre();
  TestTableWrite();
}
void Perf() {  // QV_RT_LEAN_PERF=1: the ownship scan (CPU only); 2: also the hardware device (a GPU bench: quiet lock)
  const char* e = getenv("QV_RT_LEAN_PERF");
  PerfOwnScan();
  if (e && atoi(e) >= 2) PerfD3D();
}

}  // namespace rtlean
