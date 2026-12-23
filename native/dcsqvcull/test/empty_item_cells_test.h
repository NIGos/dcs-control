// [D3D] EmptyItemSkipCascade, the pure parts (src/empty_item_cells.h, empty_item_proof.h MakeCells): inside namespace eotest::eolt of empty_oracle_test.h. The kernel's own answers are asked
// in its Run (CellsOk), the engine's in empty_item_cascade_test.h.
#pragma once

// A cascade's box: `half` wide and high, from `near1` metres on this side of `mid` to `far1` behind it along f, planes n.p + d >= 0.
void CascBox(float pl[6][4], const double f[3], const double mid[3], double half, double near1, double far1) {
  const double l = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), F[3] = {f[0] / l, f[1] / l, f[2] / l};
  const double h0[3] = {std::fabs(F[1]) > 0.9 ? 1.0 : 0.0, std::fabs(F[1]) > 0.9 ? 0.0 : 1.0, 0};
  double R[3] = {F[1] * h0[2] - F[2] * h0[1], F[2] * h0[0] - F[0] * h0[2], F[0] * h0[1] - F[1] * h0[0]};
  const double rl = std::sqrt(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
  for (double& x : R) x /= rl;
  const double Up[3] = {R[1] * F[2] - R[2] * F[1], R[2] * F[0] - R[0] * F[2], R[0] * F[1] - R[1] * F[0]};
  const double* const n[6] = {F, F, R, R, Up, Up};
  const double off[6] = {near1, far1, half, half, half, half};
  for (int i = 0; i < 6; ++i) {
    const double s = i & 1 ? -1 : 1;
    double d = off[i];
    for (int k = 0; k < 3; ++k) pl[i][k] = static_cast<float>(s * n[i][k]), d -= s * n[i][k] * mid[k];
    pl[i][3] = static_cast<float>(d);
  }
}
// Objects of one level each, type = bucket, in blocks of 128, against the kernel's test of a ball and six planes in its own floats.
void CellBoxes() {
  using namespace eoracle;
  std::mt19937 g(77);
  uint64_t kept = 0, wrong = 0, dropped = 0, hidden = 0, edge = 0, off = 0, planted[2] = {};
  for (int n = 0; n < 300; ++n) {
    constexpr int kObjs = 256;
    std::vector<Obj> ob(kObjs);
    std::vector<Lod> ls(kObjs);
    std::vector<uint32_t> bk(kObjs);
    auto want = std::make_shared<std::vector<int32_t>>(kObjs);
    for (int i = 0; i < kObjs; ++i) {
      ob[i] = Obj{}, ls[i] = Lod{};
      ob[i].lodCount = 1, ob[i].lodStart = i, ob[i].lightIndex = -1, ob[i].lodsMaxFar = 1e7f, ob[i].bs[3] = i % 9 ? U(g, 0.5f, 20) : U(g, 20, 400), ob[i].maxY = U(g, 0, 40);
      ls[i].iFragment = i, ls[i].d[2] = ls[i].d[3] = 1e7f, ls[i].mask = 0xffff, ls[i].last = 1, bk[i] = i, (*want)[i] = i;
    }
    Tables t;
    t.obj = ob.data(), t.nObj = ob.size(), t.lod = ls.data(), t.nLod = ls.size();
    Cam now;
    now.ortho = 2, now.factor = 1, now.sun[0] = U(g, -1, 1), now.sun[1] = U(g, -1, -0.1f), now.sun[2] = U(g, -1, 1);
    for (int k = 0; k < 3; ++k) now.origin[k] = std::floor(U(g, -5000, 5000)) * 64, now.lodZero[k] = U(g, -300, 300);
    const double sun = eiview::SunLen(now.sun);
    Block blk[2] = {};
    std::vector<uint32_t> inst(kObjs * 8, 0);
    std::vector<std::array<float, 4>> ball(kObjs);
    const float spread = n % 3 ? 3000.0f : 300.0f;
    for (int b = 0; b < 2; ++b) {
      blk[b].count = 128;
      for (int k = 0; k < 3; ++k) blk[b].pos[k] = now.origin[k] + now.lodZero[k] + (k == 1 ? 0 : U(g, -2000, 2000));
    }
    for (int i = 0; i < kObjs; ++i) {
      const Block& B = blk[i / 128];
      uint32_t* const w = &inst[static_cast<size_t>(i) * 8];
      for (int k = 0; k < 3; ++k) {
        const float x = U(g, -spread, spread) * (k == 1 ? 0.1f : 1.0f);
        memcpy(&w[k], &x, 4), ball[i][k] = B.pos[k] - now.origin[k] + x;
      }
      w[3] = static_cast<uint32_t>(i);
      ball[i][3] = (std::max)(ob[i].bs[3], static_cast<float>(ob[i].maxY * sun));
    }
    const float half = U(g, 30, 1200);
    const auto& at = ball[I(g, 0, kObjs - 1)];  // every other scene: this one is within all sides but one, and just reaches into that, or just does not
    double mid[3] = {now.lodZero[0] + U(g, -1500, 1500), now.lodZero[1], now.lodZero[2] + U(g, -1500, 1500)};
    for (int k = 0; n % 2 && k < 3; ++k) mid[k] = at[k] + U(g, -0.3f, 0.3f) * half;
    const double f[3] = {now.sun[0], now.sun[1], now.sun[2]};
    CascBox(now.planes, f, mid, half, U(g, 200, 5000), U(g, 200, 3000));
    if (n % 2) {
      const int i = I(g, 0, 5);
      const double x = static_cast<double>(now.planes[i][0]) * at[0] + static_cast<double>(now.planes[i][1]) * at[1] + static_cast<double>(now.planes[i][2]) * at[2];
      now.planes[i][3] = static_cast<float>(-x - at[3] + (I(g, 0, 3) ? 0.02 : -0.02));
    }
    // the proof from another camera and another origin, along a path
    eicell::Cells c;
    c.p0 = now, c.slack = 20000, c.sunLen = sun * 1.1 + 0.05;
    for (int k = 0; k < 3; ++k) {
      const float o = std::floor(U(g, -100, 100)) * 64;
      c.p0.origin[k] += o, c.way.seg[k] = n % 4 ? U(g, -2000, 2000) : 0, c.p0.lodZero[k] += U(g, -100, 100) - o - static_cast<float>(0.5 * c.way.seg[k]);
    }
    if (n % 4 == 2) {  // a way that turns: the camera is somewhere on a later piece, the ones before lead there from anywhere
      double end[3] = {c.p0.lodZero[0] + c.way.seg[0], c.p0.lodZero[1] + c.way.seg[1], c.p0.lodZero[2] + c.way.seg[2]};
      c.way.bend.n = 2;
      for (int k = 0; k < 3; ++k) {
        const float back = U(g, -3000, 3000), on = U(g, -2000, 2000);
        const double was = c.p0.lodZero[k];
        c.p0.lodZero[k] += back;  // the old piece is now the second one
        c.way.bend.at[0][k] = static_cast<float>(end[k] - c.p0.lodZero[k]), c.way.bend.at[1][k] = c.way.bend.at[0][k] + on;
        c.way.seg[k] = was - c.p0.lodZero[k];
      }
    }
    c.useful.assign(kObjs, 1);
    const auto m = std::make_unique<eicell::Marks>();
    m->Begin(want, kObjs, kObjs);
    for (int b = 0; b < 2; ++b) eicell::AddBlock(t, c.p0, c.way, 1, c.sunLen, c.slack, c.useful, blk[b], &inst[static_cast<size_t>(b) * 1024], *m);
    eicell::Fill(c, *m, bk);
    int tier = 0;
    if (eicell::Holds(c, now, &tier)) {
      ++off;
      continue;
    }
    eicell::Set see, none;
    eicell::Seen(c, now, see);
    eicell::Cells noR = c, noW = c;  // two faults: no radius in the boxes, no width
    for (float& r : noR.r) r = 0;
    for (auto& h : noW.h) std::fill(h.begin(), h.end(), 0.0f);
    eicell::Set a, b;
    eicell::Seen(noR, now, a), eicell::Seen(noW, now, b);
    for (int i = 0; i < kObjs; ++i) {
      bool in = true;
      float least = 1e30f;
      for (int p = 0; p < 6; ++p) {
        const float x = now.planes[p][0] * ball[i][0] + now.planes[p][1] * ball[i][1] + now.planes[p][2] * ball[i][2] + now.planes[p][3];
        in = in && !(x < -ball[i][3]), least = (std::min)(least, x + ball[i][3]);
      }
      const bool hid = eicell::Hides(c, tier, static_cast<size_t>(i), see);
      in ? ++kept : ++dropped;
      wrong += in && hid, hidden += !in && hid, edge += in && least < 0.1f;
      planted[0] += in && eicell::Hides(noR, tier, static_cast<size_t>(i), a), planted[1] += in && eicell::Hides(noW, tier, static_cast<size_t>(i), b);
    }
  }
  printf("  empty items cascade: %llu balls kept by the kernel's test (%llu at an edge), %llu wrongly hidden; %llu dropped, %llu of them hidden; faults: no radius %llu, no width %llu; %llu scenes not asked\n", (unsigned long long)kept, (unsigned long long)edge,
         (unsigned long long)wrong, (unsigned long long)dropped, (unsigned long long)hidden, (unsigned long long)planted[0], (unsigned long long)planted[1], (unsigned long long)off);
  Check(!wrong && kept > 2000 && edge > 50 && hidden * 3 > dropped && planted[0] && planted[1] && !off,
        "empty items cascade: no ball the kernel's test keeps is hidden, at a box's edge, from another origin and along a path either; most it drops are; boxes without their radius or width are seen to be wrong");
  // planes that are none, or not of length 1, or without numbers: nothing is hidden by them; and a place without a number is in no box
  {
    eicell::Cells c;
    auto want = std::make_shared<std::vector<int32_t>>(1, 0);
    const auto m = std::make_unique<eicell::Marks>();
    m->Begin(want, 1, 1);
    m->cell = 5, m->box[5].lo[0] = m->box[5].hi[0] = 1000, m->box[5].lo[1] = m->box[5].hi[1] = m->box[5].lo[2] = m->box[5].hi[2] = 0, m->box[5].r = 1;
    for (m->tier = 0; m->tier < eicell::kTiers; ++m->tier) m->Mark(0);
    eicell::Fill(c, *m, {0});
    Cam cam;
    cam.ortho = 2;
    const double f[3] = {0, -1, 0}, mid[3] = {};
    const auto hid = [&](const std::function<void(Cam&)>& set) {
      CascBox(cam.planes, f, mid, 100, 100, 100);
      set(cam);
      eicell::Set see;
      eicell::Seen(c, cam, see);
      return eicell::Hides(c, 0, 0, see);
    };
    const bool good = hid([](Cam&) {}), none = hid([](Cam& x) { memset(x.planes, 0, sizeof(x.planes)); }), nan = hid([](Cam& x) { for (auto& p : x.planes) p[3] = NAN; }),
               longer = hid([](Cam& x) { for (auto& p : x.planes) for (float& v : p) v *= 1.1f; }), org = hid([](Cam& x) { x.origin[0] = NAN; });
    Check(good && !none && !nan && !longer && !org, "empty items cascade: planes without numbers, of another length or none hide nothing");
  }
  // a caster between the sun and what is seen: DCS's box reaches back to it, so it stays; the picture's own slice would have dropped it
  {
    eicell::Cells c;
    auto want = std::make_shared<std::vector<int32_t>>(1, 0);
    const auto m = std::make_unique<eicell::Marks>();
    m->Begin(want, 1, 1);
    m->cell = 9;
    eicell::Box& b = m->box[9];
    b.lo[0] = b.hi[0] = 600, b.lo[1] = b.hi[1] = 600, b.lo[2] = b.hi[2] = 0, b.r = 10;
    for (m->tier = 0; m->tier < eicell::kTiers; ++m->tier) m->Mark(0);
    eicell::Fill(c, *m, {0});
    Cam cam;
    cam.ortho = 2;
    const double f[3] = {-1, -1, 0}, mid[3] = {};  // the sun stands in the direction (1, 1, 0)
    eicell::Set see;
    CascBox(cam.planes, f, mid, 100, 5000, 200), eicell::Seen(c, cam, see);
    const bool dcs = eicell::Hides(c, 0, 0, see);
    CascBox(cam.planes, f, mid, 100, 100, 200), eicell::Seen(c, cam, see);
    Check(!dcs && eicell::Hides(c, 0, 0, see), "empty items cascade: an object between the sun and the picture stays, by the near side of the box DCS uploaded; without that it would be hidden");
  }
}
// The cascade part of a made list, as ViewList has the view's: five types, one in the east, one in the west with a child, ground details, another in the east.
void CellList() {
  using namespace eoracle;
  Obj ob[5] = {};
  Lod ls[5] = {};
  for (int i = 0; i < 5; ++i) {
    ob[i].lodCount = 1, ob[i].lodStart = i, ob[i].lightIndex = i == 4 ? 0 : -1, ob[i].lodsMaxFar = 1e6f, ob[i].bs[3] = 10, ob[i].maxY = 5;  // type 4 is a light: which the parser passes over depends on a word DCS leaves as it is
    ls[i].iFragment = 10 + i, ls[i].d[2] = ls[i].d[3] = 1e6f, ls[i].mask = 0xffff, ls[i].last = 1;
  }
  SubObj sub[1] = {};
  ob[1].subCount = 1, ob[1].subMaxDist = 1e6f, sub[0].subobject = 3, sub[0].farDist = 1e6f;
  const Block blk[2] = {Block{{}, 0, 3}, Block{{}, 0, 1}};
  eitems::Session s;
  auto tab = [&](const char* n, const void* p, size_t b) { s.tab[n].assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + b); };
  tab("3", ob, sizeof(ob)), tab("4", ls, sizeof(ls)), tab("8", blk, sizeof(blk)), tab("s", sub, sizeof(sub));
  const auto inst = [](std::vector<uint32_t>& w, float x, uint32_t type) {
    const size_t at = w.size();
    w.resize(at + 8, 0), memcpy(&w[at], &x, 4), w[at + 3] = type;
  };
  inst(s.pool[1], 5000, 0), inst(s.pool[1], -5000, 1), inst(s.pool[1], 5000, 4);
  const double down[3] = {0.1, -1, 0}, east[3] = {5000, 0, 0}, west[3] = {-5000, 0, 0};
  const auto chains = [&] {
    std::vector<std::unique_ptr<eitems::Chain>> ch;
    for (int k = 0; k < 2; ++k) {  // a cascade in the east, one in the west
      auto c = std::make_unique<eitems::Chain>();
      c->name = "c", c->chain = k, c->layout = 1, c->cam.factor = 1, c->cam.sun[1] = 1, c->cam.ortho = 2, c->cam.orthoDist = static_cast<float>(100 * k), c->cam.rtLights = 0;
      CascBox(c->cam.planes, down, k ? west : east, 500, 3000, 1000);
      c->meta = {{"t3", "3"}, {"t4", "4"}, {"t8", "8"}, {"sub", "s"}, {"foreign", "0"}, {"watch", "7"}};
      for (uint32_t b = 10; b < 15; ++b) {
        const uint32_t n = b == 12 || (b == 10 || b == 14) == !k;
        c->draws.push_back({0, n, b, (b - 10) * 32});
        if (n) c->recs[b] = n;
      }
      eitems::Aux a;
      a.x = 1, a.stride = 32, a.cb0.assign(64, 0), a.list.assign(32, 0), a.cb0[48] = 1, a.list[24] = 2;
      c->aux.push_back(a);
      c->near3.push_back({0, 1});
      ch.push_back(std::move(c));
    }
    return ch;
  };
  auto ch = chains();
  eitems::Made m, off;
  const std::map<uint32_t, uint32_t> third = {{1024, 10}, {1032, 12}};  // records of the third class with two of the buckets
  const std::string why = eitems::MakeList(s, ch, m, 250, nullptr, false, &third, true);
  eilist::List l;
  const bool made = why.empty() && !eitems::ListOf(m, l) && eitems::MakeList(s, ch, off, 250).empty() && !off.cells.On();
  if (!made || !m.noCells.empty()) printf("   %s | %s\n", why.c_str(), m.noCells.c_str());
  const auto hid = [&](const eilist::List& li, uint32_t place, const Cam& cam) {
    int tier = 0;
    if (!li.cells.At(place) || eicell::Holds(li.cells, cam, &tier)) return false;
    eicell::Set see;
    eicell::Seen(li.cells, cam, see);
    return eicell::Hides(li.cells, tier, li.cells.At(place) - 1, see);
  };
  const Cam e = ch[0]->cam, w = ch[1]->cam;
  Check(made && !l.proven && l.cells.places == 5 && l.cells.cams.size() == 1 && !l.cells.At(16) && !hid(l, 0, e) && hid(l, 0, w) && hid(l, 8, e) && !hid(l, 8, w) && hid(l, 24, e) && !hid(l, 24, w),
        "empty items cascade: a list's places are hidden in the cascade that does not reach them, a child with its parent, the ground details' never");
  Check(made && !hid(l, 32, e) && hid(l, 32, w) && !l.cells.At(1032) && !hid(l, 1024, e) && hid(l, 1024, w), "empty items cascade: ... a light is taken for there whatever the word for the lights says, and a record of the third class goes with its bucket");
  Check(made && !l.cells.Harmless(0) && !l.cells.Harmless(1) && l.cells.Harmless(2) && !l.cells.Harmless(3) && !l.cells.Harmless(5), "empty items cascade: ... with its own list of the types another producer may bring");
  {  // objects of the frame's later chains, uploaded and not dispatched while this one draws (flight 20261223-0633)
    auto more = chains();
    eitems::Made a, b, u;
    a.places = b.places = u.places = m.places, a.move = b.move = u.move = m.move;
    more[0]->open = {0};
    eitems::MakeCells(s, more, a);
    more[0]->open = {INT32_MIN};
    eitems::MakeCells(s, more, u);
    more[0]->open.clear();
    auto v = std::make_unique<eitems::Chain>();  // a view's: only its objects count here
    v->name = "v", v->chain = 5, v->cam.ortho = 0;
    eitems::Aux o;
    o.x = 1, o.stride = 52, o.cb0.assign(16, 0), o.list.assign(52, 0), o.cb0[8] = 1, o.list[36] = 1;
    v->aux.push_back(o);
    more.push_back(std::move(v));
    eitems::MakeCells(s, more, b);
    Check(a.cells.On() && !a.cells.At(0) && a.cells.Harmless(0) && a.cells.At(8) && !u.cells.On() && b.cells.On() && b.cells.At(0) && !b.cells.At(8) && !b.cells.At(24) && b.cells.Harmless(1),
          "empty items cascade: what the objects of any chain of the frame could fill, with its children, is none of the part: they stand there while the cascades draw");
  }
  ch[0]->draws[1].count = 1, ch[0]->recs[11] = 1;
  eitems::Made bad;
  const bool still = eitems::MakeList(s, ch, bad, 250, nullptr, false, nullptr, true).empty();
  Check(still && !bad.cells.On() && bad.noCells.find("not empty") != std::string::npos, "empty items cascade: a recording that contradicts the boxes leaves the list without them");
  // the way ahead: also a long one
  ch = chains();
  eitems::Path path;
  path.tiers = {25, 250}, path.seg[2] = 3000;
  eitems::Made fast;
  const bool pf = eitems::MakeList(s, ch, fast, 250, &path, false, nullptr, true).empty();
  eilist::List fl;
  Cam on = w;
  on.lodZero[2] = 2900, on.origin[0] = 640, on.lodZero[0] = -640;
  for (auto& p : on.planes) p[3] += p[0] * 640;  // the same box from the other origin
  Check(pf && !eitems::ListOf(fast, fl) && fl.cells.On() && hid(fl, 0, on) && !hid(fl, 8, on), "empty items cascade: along the way ahead, at its far end and from an origin DCS has moved, as at its start");
  // a chain's camera
  int tier = -1;
  Cam c = e;
  const auto tierAt = [&](float x) { return c = e, c.lodZero[0] = x, eicell::Holds(l.cells, c, &tier) ? 9 : tier; };
  const bool tiers = tierAt(0) == 0 && tierAt(26) == 1 && tierAt(101) == 2 && tierAt(249) == 2 && tierAt(251) == 9 && tierAt(NAN) == 9;
  c = e, c.sun[0] = 1;
  const bool sun = eicell::Holds(l.cells, c, &tier) != nullptr;
  c = e, c.ortho = 0;
  const bool view = eicell::Holds(l.cells, c, &tier) != nullptr;
  c = e, c.origin[2] = 1;
  Check(tiers && sun && view && eicell::Holds(l.cells, c, &tier), "empty items cascade: the boxes hold within 250 m of their path, not for a longer shadow, a view or another origin");
  // a block that comes later
  const auto put = [&](float x, uint32_t type, size_t words = 8) {
    std::vector<uint32_t> i;
    inst(i, x, type);
    return eilist::FitsCells(l, blk[1], i.data(), words);
  };
  const bool same = put(5000, 0) && put(-5000, 1) && put(-5000, 2) && hid(l, 0, w) && hid(l, 8, e) && hid(l, 24, e);  // where they are already
  const bool cut = !put(5000, 0, 4) && hid(l, 0, w);
  const bool moved = put(-5000, 0) && !hid(l, 0, w) && !hid(l, 1024, w) && hid(l, 8, e) && hid(l, 24, e) && hid(l, 32, w);
  const bool child = put(5000, 1) && !hid(l, 8, e) && !hid(l, 24, e) && hid(l, 32, w);
  Check(same && cut && moved && child, "empty items cascade: a block DCS writes later takes back only the places it could fill from elsewhere, a parent its child's too; one not read whole does not fit");
}
