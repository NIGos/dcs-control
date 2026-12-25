// The parts of [D3D] EmptyItemSkip together, on empty_item_vert_test.h's stand-ins: EmptyItemSkipView, EmptyItemSkipVert, EmptyItemSkipCascade and EmptyItemSkipLean
// in one list, frames of a view and of a cascade in turn, the keys going on and off. The odd items of both classes are proven, each even one has one ball
// somewhere around the camera, and DCS draws it when the chain's own planes keep that ball. Part of QV_EMPTYSKIP_ONLY; alone: QV_EIJOINT_ONLY=1.
#pragma once

namespace eiskiptest {
namespace vert {
Ball g_vBall[kV];
void BallOf(const Ball& b, double c[3]) {
  const eilist::CamKey at = Key();
  c[0] = at.lodZero[0] + casc::kFar * std::cos(b.az), c[1] = at.lodZero[1], c[2] = at.lodZero[2] + casc::kFar * std::sin(b.az);
}
struct Of {  // a place that is not proven
  uint32_t place, bucket;
  const Ball* ball;
  int cell;
};
std::vector<Of> Open2() {
  std::vector<Of> o;
  for (int l = 0; l < 2; ++l) {
    for (int i = 0; i < kAll; i += 2) o.push_back({Place(i, l), static_cast<uint32_t>(1000 + i * 2 + l), &g_ball[i], i * 7});
    for (int i = 0; i < kV; i += 2) o.push_back({kVertAt + Rec(i, l) * 8, kType + Rec(i, l), &g_vBall[i], 90 + i * 7});
  }
  return o;
}
eilist::List* JointList(uint64_t id) {
  eilist::List* l = ListV(id);
  l->move = 250;
  for (float& r : l->reach) r = r > 0 ? 250.0f : 0.0f;
  eilist::Cam c = l->cams[0];
  c.k = casc::CKey(), l->cams.push_back(c);
  const std::vector<Of> open = Open2();
  const size_t places = kVertAt / 8 + kV * 2;
  const auto cam = [](eoracle::Cam& p, const eilist::CamKey& k) {
    p = eoracle::Cam{};
    memcpy(p.lodZero, k.lodZero, 12), memcpy(p.origin, k.origin, 12);
    p.factor = k.factor, p.ortho = k.ortho, p.orthoDist = k.orthoDist, p.rtLights = k.rtLights;
  };
  eiview::View& v = l->view;
  cam(v.p0, Key()), v.cams = {v.p0}, v.layouts = {1}, v.sunLen = 0.05;
  v.harmless.assign(4, ~0u), v.harmless[48 >> 5] &= ~(1u << (48 & 31)), v.index.assign(places, 0);
  eicell::Cells& e = l->cells;
  const eilist::CamKey k = casc::CKey();
  cam(e.p0, k), e.p0.rtLights = 0, e.cams = {e.p0}, e.layouts = {1}, e.sunLen = 0.05;
  e.useful.assign(100, 0), e.useful[48] = e.useful[49] = 1, e.index.assign(places, 0);
  auto want = std::make_shared<std::vector<int32_t>>(1000 + kN * 2, -1);
  std::vector<uint32_t> bk;
  for (const Of& o : open) (*want)[o.bucket] = static_cast<int32_t>(bk.size()), bk.push_back(o.bucket);
  const auto m = std::make_unique<eicell::Marks>();
  m->Begin(want, bk.size(), 100);
  for (const Of& o : open) {
    double p[3];
    BallOf(*o.ball, p);
    m->cell = o.cell;
    eicell::Box& b = m->box[m->cell];
    for (int a = 0; a < 3; ++a) b.lo[a] = b.hi[a] = p[a] - k.lodZero[a];
    b.r = o.ball->r + 0.1;
    for (m->tier = 0; m->tier < eicell::kTiers; ++m->tier) m->Mark(static_cast<int>(o.bucket));
    eiview::Mask mask;
    const double d[3] = {p[0] - k.lodZero[0], p[1] - k.lodZero[1], p[2] - k.lodZero[2]};
    eiview::Add(d, eiview::kLen * (o.ball->r + eiview::kMove) + eiview::kSigma + 0.1, mask);
    v.places.push_back({o.place, o.bucket}), v.mask.push_back(mask), v.index[o.place / 8] = static_cast<uint32_t>(v.places.size());
  }
  eicell::Fill(e, *m, bk);
  for (const Of& o : open) e.index[o.place / 8] = static_cast<uint32_t>((*e.want)[o.bucket]) + 1, ++e.places;
  return l;
}
// What the planes DCS uploaded keep, for both classes; then DCS's arguments.
void Drawn() {
  float pl[6][4];
  memcpy(pl, &g_cb11[448], 96);
  const auto in = [&](const Ball& b) {
    double c[3];
    BallOf(b, c);
    bool k = true;
    for (int p = 0; p < 6; ++p) k = k && pl[p][0] * c[0] + pl[p][1] * c[1] + pl[p][2] * c[2] + pl[p][3] >= -b.r;
    return k;
  };
  for (int i = 0; i < kN; ++i) g_inst[i] = !(i & 1) && in(g_ball[i]);
  for (int i = 0; i < kV; ++i) g_vInst[i] = !(i & 1) && in(g_vBall[i]);
  Args(), Words();
}
void Joint() {
  std::mt19937 g(29);
  std::uniform_real_distribution<double> u(0, 1);
  const auto balls = [&] {
    for (Ball& b : g_ball) b = Ball{u(g) * 2 * eiview::kPi, 5 + 100 * u(g)};
    for (Ball& b : g_vBall) b = Ball{u(g) * 2 * eiview::kPi, 5 + 100 * u(g)};
  };
  const D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER, {{0, 64}}};
  const bool own = !g_argsU;
  if (own) Check(SUCCEEDED(rig::g.dev->CreateUnorderedAccessView(g_argsBuf, &ud, &g_argsU)), "empty items together: a view to fill the arguments through");
  if (!g_argsU) return;
  const bool timer = timercache::g_on.exchange(true);
  const auto start = [&] {
    balls();
    Set();
    g_viewWanted = g_cascWanted = true, g_lean = false;
    delete g_list.exchange(JointList(70));
    g_typeAt = g_typeLearn;
    FrameV(), CheckedV();
    for (int i = 0; i < g_nSites; ++i) g_site[i].comparedView = true;
    g_phase = kLvRun;
    g_mid = [] { Others(), Fill(g_argsU), Filled(g_vBuf); };
    UpObjs({3, 3}), Others();
  };
  const auto look = [&](bool box) {
    const Ball& b = u(g) < 0.5 ? g_vBall[static_cast<int>(u(g) * kV) & ~1] : g_ball[static_cast<int>(u(g) * kAll) & ~1];
    const double half = 200 * (1 << static_cast<int>(u(g) * 4));
    if (box) casc::Cam(b.az + (u(g) < 0.5 ? 0 : (half + b.r) / casc::kFar * (0.98 + 0.04 * u(g))), half);  // half of them with that ball at a side of the box
    else ViewCam(b.az + (u(g) < 0.5 ? 0 : 0.6 + b.r / casc::kFar * (0.98 + 0.04 * u(g))));
    Drawn();
  };
  // left[class][view, cascade]: even items left out, which only that part can
  uint64_t wrong = 0, differ = 0, off = 0, frames = 0, held = 0, left[2][2] = {};
  for (int lists = 0; lists < 8 && !g_dead.load(); ++lists) {
    start();
    for (int f = 0; f < 250 && !g_dead.load(); ++f, ++frames) {
      if (u(g) < 0.1) g_vertIn = u(g) < 0.7;
      if (u(g) < 0.1) g_cascWanted = u(g) < 0.7;
      if (u(g) < 0.1) g_viewWanted = u(g) < 0.7;
      const bool box = u(g) < 0.5;
      look(box);
      std::vector<int> calls[2], vert[2];
      for (int lean = 0; lean < 2; ++lean) {
        g_lean = lean != 0, timercache::g_refreshes.fetch_add(1);
        FrameV();
        calls[lean] = g_calls, vert[lean] = g_vCalls;
        for (int i = 0; i < kAll; ++i) wrong += g_inst[i] && !Called(i), held += g_inst[i];
        for (int i = 0; i < kV; ++i) wrong += g_vInst[i] && !CalledV(i), held += g_vInst[i];
      }
      differ += calls[0] != calls[1] || vert[0] != vert[1];
      for (int i = 0; i < kAll; i += 2) {
        const bool out = !Called(i);
        left[0][box] += out, off += out && !(box ? g_cascWanted : g_viewWanted).load();
      }
      for (int i = 0; i < kV; i += 2) {
        const bool out = !CalledV(i);
        left[1][box] += out, off += out && (!g_vertIn.load() || !(box ? g_cascWanted : g_viewWanted).load());
      }
    }
  }
  const bool many = left[0][0] > 300 && left[0][1] > 300 && left[1][0] > 300 && left[1][1] > 300 && held > 2000;
  if (wrong || differ || off || !many || g_dead.load())
    printf("   frames %llu wrong %llu differ %llu off %llu held %llu left %llu/%llu third %llu/%llu dead %d (%s, %s, %s)\n", LL(frames), LL(wrong), LL(differ), LL(off), LL(held), LL(left[0][0]), LL(left[0][1]), LL(left[1][0]),
           LL(left[1][1]), g_dead.load(), g_whyNot, g_viewNot, g_cascNot), Dump();
  Check(!wrong && !g_dead.load() && frames == 2000, "empty items together: third class, view part, cascade part and cheaper look in one list, keys going on and off: every item with something to draw is drawn");
  Check(many && !off, "empty items together: ... each part leaves out items of both classes, and none while its key is off");
  Check(!differ, "empty items together: ... and the cheaper look decides the same in every frame");
  // the read-back with all of them on: every place left out is 0, and one that is not ends the lever
  start();
  g_lean = true;
  const uint64_t read = c_places.load();
  for (int f = 0; f < 200 && !g_dead.load(); ++f) {
    look(f & 1), timercache::g_refreshes.fetch_add(1), FrameV();
    if (f == 100) gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
  }
  Check(!g_dead.load() && c_places.load() > read && !c_lost.load(), "empty items together: the counts read back agree");
  if (g_dead.load() || c_places.load() <= read) printf("   read %llu lost %llu dead %d\n", LL(c_places.load() - read), LL(c_lost.load()), g_dead.load()), Dump();
  start();
  g_lean = true;
  for (int i = 0; i < kAll; i += 2) g_ball[i].az = g_vBall[2].az + eiview::kPi;  // only the third class has something in this box
  delete g_list.exchange(JointList(71));
  for (auto& c : const_cast<eilist::List*>(g_list.load())->cells.c[1]) c += 1e6f;
  for (int f = 0; f < 200 && !g_dead.load(); ++f) casc::Cam(g_vBall[2].az, 1000), Drawn(), timercache::g_refreshes.fetch_add(1), FrameV(), gpttest::WaitGpuIdle(rig::g.dev, rig::g.ctx);
  Check(g_dead.load() && Say1("a count other than 0"), "empty items together: a third-class item left out by a cascade box that is wrong ends the lever for the session");
  if (!g_dead.load()) Dump();
  g_mid = {}, g_dead = false;
  g_viewWanted = g_cascWanted = false, g_lean = false;
  timercache::g_on = timer;
  if (own) g_argsU->Release(), g_argsU = nullptr;
}
}  // namespace vert
}  // namespace eiskiptest
