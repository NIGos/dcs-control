// [D3D] EmptyItemSkipCascade in the engine (empty_item_skip.h CascStarts, Hidden, the split): empty_item_skip_test.h's stand-ins with cascades instead of views. The even items are not proven,
// each has one ball (g_ball), DCS draws those the cascade's own planes keep. Alone: QV_EICASC_ONLY=1.
#pragma once

namespace eiskiptest {
namespace casc {
constexpr double kFar = 3000;
eilist::CamKey CKey() {
  eilist::CamKey k = Key();
  k.ortho = 2, k.orthoDist = 700;
  return k;
}
void BallAt(int i, double c[3]) {
  const eilist::CamKey at = Key();
  c[0] = at.lodZero[0] + kFar * std::cos(g_ball[i].az), c[1] = at.lodZero[1], c[2] = at.lodZero[2] + kFar * std::sin(g_ball[i].az);
}
void Cam(double az, double half, const eilist::CamKey& k = CKey()) {  // a cascade whose box lies in the direction az
  SetCam(k);
  const eilist::CamKey at = Key();
  const double mid[3] = {at.lodZero[0] + kFar * std::cos(az), at.lodZero[1], at.lodZero[2] + kFar * std::sin(az)}, f[3] = {0.2, -1, 0.1};
  float pl[6][4];
  eotest::eolt::CascBox(pl, f, mid, half, 4000, 2000);
  memcpy(&g_cb11[448], pl, 96);
  for (int i = 0; i < kN; i += 2) {
    double c[3];
    BallAt(i, c);
    g_inst[i] = true;
    for (int p = 0; p < 6; ++p) g_inst[i] = g_inst[i] && pl[p][0] * c[0] + pl[p][1] * c[1] + pl[p][2] * c[2] + pl[p][3] >= -g_ball[i].r;
  }
}
const eilist::List* ListWith(uint64_t id) {
  auto* l = const_cast<eilist::List*>(NewList(id));
  l->move = 250;
  for (float& r : l->reach) r = r > 0 ? 250.0f : 0.0f;
  eilist::Cam c = l->cams[0];
  c.k = CKey();
  l->cams.push_back(c);
  eicell::Cells& v = l->cells;
  const eilist::CamKey k = CKey();
  memcpy(v.p0.lodZero, k.lodZero, 12), memcpy(v.p0.origin, k.origin, 12);
  v.p0.factor = k.factor, v.p0.ortho = k.ortho, v.p0.orthoDist = k.orthoDist, v.p0.rtLights = 0;
  v.cams = {v.p0}, v.layouts = {1}, v.sunLen = 0.05;
  v.useful.assign(100, 0), v.useful[48] = v.useful[49] = 1;
  auto want = std::make_shared<std::vector<int32_t>>(1000 + kN * 2, -1);
  std::vector<uint32_t> bk;
  for (int i = 0; i < kN; i += 2)
    for (int lod = 0; lod < 2; ++lod) (*want)[static_cast<size_t>(1000 + i * 2 + lod)] = static_cast<int32_t>(bk.size()), bk.push_back(static_cast<uint32_t>(1000 + i * 2 + lod));
  const auto m = std::make_unique<eicell::Marks>();
  m->Begin(want, bk.size(), 100);
  for (int i = 0; i < kN; i += 2) {
    double p[3];
    BallAt(i, p);
    m->cell = i * 7;
    eicell::Box& b = m->box[m->cell];
    for (int a = 0; a < 3; ++a) b.lo[a] = b.hi[a] = p[a] - k.lodZero[a];
    b.r = g_ball[i].r + 0.1;
    for (m->tier = 0; m->tier < eicell::kTiers; ++m->tier)
      for (int lod = 0; lod < 2; ++lod) m->Mark(1000 + i * 2 + lod);
  }
  eicell::Fill(v, *m, bk);
  v.index.assign(kN * 2, 0);
  for (int i = 0; i < kN; i += 2)
    for (int lod = 0; lod < 2; ++lod) v.index[Place(i, lod) / 8] = static_cast<uint32_t>((*v.want)[static_cast<size_t>(1000 + i * 2 + lod)]) + 1, ++v.places;
  return l;
}
void AllChecked() {
  Checked();
  for (int i = 0; i < g_nSites; ++i) g_site[i].comparedView = true;
}
void Run() {
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  if (!g_argsU) Check(SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_argsBuf, &ud, &g_argsU)), "empty items cascade: a view to fill the arguments through");
  if (!g_argsU) return;
  for (int i = 0; i < kN; i += 2) g_ball[i] = Ball{i % 4 ? eiview::kPi : 0.0, 30};
  const auto start = [&] {
    LvBuild();
    g_cascWanted = true;
    g_learn = true, LvFrame(), g_learn = false;
    g_next = ListWith(50);
    LvFrame();
    AllChecked();
    g_phase = kLvRun;
    g_mid = [] { Others(), Fill(g_argsU); };
    UpObjs({3, 3}), Others();
  };
  const auto look = [&](double az, const eilist::CamKey& k = CKey()) {
    Cam(az, 1000, k), Args();
    return LvFrame();
  };
  start();
  const uint64_t east = look(0);
  bool right = true;
  for (int i = 0; i < kN; ++i) right = right && Called(i) == (i % 4 == 0 || i == kN - 1);
  const uint64_t shown = g_acc.casc, west = look(eiview::kPi);
  for (int i = 0; i < kN; ++i) right = right && Called(i) == (i % 4 == 2 || i == kN - 1);
  if (east != 30 || shown != 10 || west != 30 || g_acc.view) printf("   %llu %llu %llu view %llu (%s, %s)\n", eiskip::U(east), eiskip::U(shown), eiskip::U(west), eiskip::U(g_acc.view), g_whyNot, g_cascNot);
  Check(east == 30 && shown == 10 && west == 30 && right && !g_acc.view && !g_dead.load(), "empty items cascade: an item outside the cascade's box is left out, in the next cascade at once the others");
  const auto only = [&](const std::function<void()>& set, const std::function<void()>& back) {
    set();
    Cam(0, 1000), Args();
    const uint64_t n = LvFrame();
    back();
    const uint64_t again = look(0);
    if (n != kN / 2 || again != 30 || g_dead.load()) printf("   %llu then %llu, dead %d, %s, %s\n", eiskip::U(n), eiskip::U(again), g_dead.load() ? 1 : 0, g_whyNot, g_cascNot);
    return n == kN / 2 && again == 30 && !g_dead.load();
  };
  const auto mid = [&](std::function<void()> f) { return only([&] { g_mid = f; }, [] { g_mid = [] { Others(), Fill(g_argsU); }, UpObjs({3, 3}), Others(); }); };
  Check(only([] { g_cascWanted = false; }, [] { g_cascWanted = true; }), "empty items cascade: switched off, only the distance's items are left out");
  Check(mid([] { Others(); }), "empty items cascade: ... and while the draws' arguments were not seen filled since the chain began");
  Check(mid([] { Fill(g_argsU), Others(); }), "empty items cascade: ... or they were filled before the chain's last producer");
  Check(mid([] { UpObjs({3, 48}), Others(), Fill(g_argsU); }), "empty items cascade: ... or another producer brings a type that could fill a hidden place");
  UpObjs({3, 3}), Others();
  Check(mid([] { Others(), UpObjs({3, 48}), Fill(g_argsU); }), "empty items cascade: ... also one whose dispatch was not seen");
  UpObjs({3, 3}), Others();
  Check(only([] { for (int i = 0; i < g_nSites; ++i) g_site[i].comparedView = false; }, [] { AllChecked(); }), "empty items cascade: ... or in a call whose check had not used the boxes");
  {
    eilist::CamKey k = CKey();
    k.lodZero[0] += 240;
    const uint64_t in = look(0, k);
    k.lodZero[0] += 20;
    const uint64_t out = look(0, k);
    Cam(0, 1000), Args();
    const float sun[3] = {1, 1, 0};
    memcpy(&g_cb10[704], sun, 12);
    const uint64_t low = LvFrame(), home = look(0);
    if (in != 30 || out || low != kN / 2 || home != 30) printf("   %llu %llu %llu %llu (%s, %s)\n", eiskip::U(in), eiskip::U(out), eiskip::U(low), eiskip::U(home), g_whyNot, g_cascNot);
    Check(in == 30 && !out && low == kN / 2 && home == 30, "empty items cascade: within 250 m of the list's camera, and not under a lower sun");
  }
  // a block written to: the places it could fill from elsewhere go back, the others stay
  {
    const uint64_t before = look(eiview::kPi);
    const uint32_t type = 49;
    eoracle::Block b{{}, 0, 1};
    b.pos[0] = 96;
    float w[8] = {};
    memcpy(&w[3], &type, 4);
    Up(bBlk, 7 * 20, &b, 20), Up(bInst, 7 * 4096, w, 32);  // type 49 fills item 0's bucket; it stands around the camera
    const uint64_t raw = look(eiview::kPi);
    eiguard::Judge(*g_list.load());
    const uint64_t judged = look(eiview::kPi);
    const bool zero = Called(0);
    if (before != 30 || raw || judged != 29 || !zero) printf("   %llu %llu %llu %d (%s, %s)\n", eiskip::U(before), eiskip::U(raw), eiskip::U(judged), zero, g_whyNot, g_cascNot);
    Check(before == 30 && !raw && judged == 29 && zero && !g_dead.load(), "empty items cascade: a rewritten block takes back the one place it could fill, the rest of the cascade part stays");
  }
  // the split: 32 frames with the cascade part, 32 without, the distance's items left out in both
  {
    start();
    g_cascSplit = true, g_split = Split{};
    Cam(0, 1000), Args();
    uint64_t wrong = 0;
    LvFrame();
    for (int f = 1; f < 4 * 32; ++f) wrong += LvFrame() != (f / 32 % 2 ? kN / 2 : 30u);
    LvFrame();
    const Split s = g_split;
    Check(!wrong && s.kind == 3 && s.frames[0] == 60 && s.frames[1] == 60 && s.left[1] == 60 * 29 && s.left[0] == 60 * (kN / 2 - 1) && !g_dead.load(), "empty items cascade: split: 32 frames with it, 32 without (one item a frame is made late, after the loop)");
    if (wrong || s.frames[0] != 60) printf("   wrong=%llu kind=%d frames=%llu/%llu left=%llu/%llu\n", eiskip::U(wrong), s.kind, eiskip::U(s.frames[1]), eiskip::U(s.frames[0]), eiskip::U(s.left[1]), eiskip::U(s.left[0]));
    SayRun();
    Check(Say1("cascade split frames=60/60") && Say1("boxes_ms=") && Say1("cascade frames="), "empty items cascade: its lines");
    g_cascSplit = false;
  }
  // four cascades a frame, balls of all sizes at every edge; every place left out is read back
  {
    std::mt19937 g(11);
    std::uniform_real_distribution<double> u(0, 1);
    for (int i = 0; i < kN; i += 2) g_ball[i] = Ball{u(g) * 2 * eiview::kPi, i % 8 ? 5 + 100 * u(g) : 1000};
    start();
    g_perCall = 10;
    uint64_t left = 0, held = 0, wrong = 0;
    for (int f = 0; f < 400 && !g_dead.load(); ++f) {
      NextFrame();
      for (int v = 0; v < 4; ++v) {
        const Ball& b = g_ball[(f * 2 + v * 10) % kN];
        const double half = 200 * (1 << v);
        Cam(b.az + (f % 2 ? 0 : (half + b.r) / kFar * (0.98 + 0.04 * u(g))), half), Args();  // half of them with that ball at a side of the box
        g_calls.clear();
        const uint64_t was = g_acc.casc;
        Chain(), Terr();
        for (int i = v * 10; i < v * 10 + 10; i += 2) wrong += g_inst[i] && !Called(i), held += g_inst[i];
        left += g_acc.casc - was;
      }
    }
    NextFrame(), Chain();
    for (int i = 0; i < 200 && c_read.load() == 0; ++i) gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx), NextFrame(), Chain();
    if (wrong || left <= 1500 || held <= 500 || g_dead.load() || !c_read.load()) printf("   left %llu held %llu wrong %llu read %llu dead %d (%s)\n", eiskip::U(left), eiskip::U(held), eiskip::U(wrong), eiskip::U(c_read.load()), g_dead.load() ? 1 : 0, g_cascNot);
    Check(!wrong && left > 1500 && held > 500 && !g_dead.load() && c_read.load(), "empty items cascade: four cascades a frame: every item with something in its box is drawn, and the counts read back agree");
    // the read-back sees boxes that are wrong
    auto* l = const_cast<eilist::List*>(g_list.load());
    for (auto& c : l->cells.c[1]) c += 1e6f;
    for (int f = 0; f < 200 && !g_dead.load(); ++f) {
      NextFrame();
      Cam(g_ball[0].az, 1000), Args(), Chain(), Terr();
      gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
    }
    Check(g_dead.load() && Say1("a count other than 0"), "empty items cascade: boxes that are wrong end the lever for the session");
  }
  g_perCall = kN, g_mid = {};
  LvEnd();
  g_cascWanted = g_cascSplit = false;
  g_argsU->Release(), g_argsU = nullptr;
}
}  // namespace casc
void Cascade() { casc::Run(); }
}  // namespace eiskiptest
