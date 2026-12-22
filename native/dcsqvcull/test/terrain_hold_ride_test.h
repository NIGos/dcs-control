// [TerrainHold] WithSkip (terrain_hold_ride.h): the census beside [D3D] EmptyItemSkip, on the lever's own test bench (empty_item_skip_test.h). The lever
// does the same with it as without, its check still finds what it must, and the census counts the items the lever leaves to DCS and no others.
#pragma once

namespace eiskiptest {

int g_rideView = 0, g_rideTex[4];
const void* RideDepth(uint32_t* w) { return *w = g_rideView < 2 ? 476u : 1176u, &g_rideTex[g_rideView]; }
void RideIn() {
  tride::Reset();
  thold::g_env = thold::Env{eiskip::g_env.vtMat, eiskip::g_env.vtInst};
  tride::g_depthNow = &RideDepth, tride::g_exit = false, tride::g_rd = 0, tride::g_spike = ~0ull, tride::g_tscUs = 1000, tride::g_on = true;
  tslots::g_obs = &tride::kRide;
}
void RideOut() {
  tride::g_on = false;
  tslots::g_obs = &eiskip::kObserver;
  tride::Reset();
  tride::g_depthNow = &tride::DepthNow;
}
struct Did {  // what the lever did, and what DCS was asked for
  std::vector<int> calls;
  std::vector<void*> asked;
  uint64_t skipped = 0, late = 0, items = 0, why[kRefuses] = {}, cut = 0;
  std::vector<uint8_t> px;
  bool operator==(const Did& o) const {
    return calls == o.calls && asked == o.asked && skipped == o.skipped && late == o.late && items == o.items && !memcmp(why, o.why, sizeof(why)) && cut == o.cut && px == o.px;
  }
};
void Views() {  // one frame: a chain, then the four views
  NextFrame(), Chain();
  for (g_rideView = 0; g_rideView < 4; ++g_rideView) Terr();
  g_rideView = 0;
}
void Types() {  // as learnt while the lever recorded
  for (int i = 0; i < kN; ++i)
    for (int l = 0; l < 2; ++l) g_typeAt[Place(i, l) / eilist::List::kStep] = static_cast<uint32_t>(i * 2 + l) + 1;
}
void RunLever() {
  LvBuild();
  g_perCall = kN;
  delete g_list.exchange(NewList(5));
  Types();
  g_passIx = rtm::kPGBuffer;
  Unchecked();
  for (int i = 0; i < 4; ++i) {
    Site* const s = SiteOf(rtm::kPGBuffer, 20, 1);
    s->control = s->compared = true;
  }
  g_phase = kLvRun;
}
Did Frames(int n) {
  g_acc = Acc{}, g_calls.clear(), g_asked.clear();
  const float zero[4] = {};
  rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
  for (int i = 0; i < n; ++i) Views();
  Did d;
  d.calls = g_calls, d.asked = g_asked, d.skipped = g_acc.skipped, d.late = g_acc.late, d.items = g_acc.items, d.cut = g_acc.cut, d.px = rig::Read(0);
  memcpy(d.why, g_acc.why, sizeof(d.why));
  return d;
}
// Four views of n items of a class, one call each; `tell` changes a word of an item's inputs, `drop` leaves an item out of a view.
thold::Frame Made(int n, int cls, uint32_t ticks, const std::function<void(int view, int i, thold::Tell&)>& tell = {}, const std::function<bool(int view, int i)>& drop = {}) {
  thold::Frame f;
  f.Begin(thold::kTime);
  f.next = 4;
  for (int v = 0; v < 4; ++v)
    for (int i = 0; i < n; ++i) {
      if (drop && drop(v, i)) continue;
      thold::Rec r;
      r.view = static_cast<uint8_t>(v), r.cls = static_cast<uint8_t>(cls), r.call = static_cast<uint32_t>(v) + 1, r.ticks = ticks, r.ok = true;
      f.tell.emplace_back();
      if (tell) tell(v, i, f.tell.back());
      thold::Look(f, r, thold::Mix(1000 + static_cast<uint64_t>(i)));  // mixed, as KeyOf makes them
      f.rec.push_back(r);
    }
  return f;
}
void Ride() {
  const auto env = thold::g_env;
  RunLever();
  Frames(3);
  const Did without = Frames(96);
  RideIn();
  Frames(3);
  const Did with = Frames(96);
  const tride::Acc a = tride::g_acc;
  Check(without.skipped > 0 && without.late == 96 * 4 && with == without && !g_dead.load(), "terrain hold ride: with the census the lever leaves out the same items, asks for the same textures, and the image is the same");
  const uint64_t perView = kN / 2 + 1;  // the late one is DCS's in the end
  Check(a.judged >= 2 && a.idle > a.judged * 8 && !a.dropped && !a.away && a.given == a.judged * 4 * kN && a.made == a.judged * 4 * perView && a.n[0][1] == a.made && !a.n[0][0] && !a.n[1][1],
        "terrain hold ride: it counts the items the lever leaves to DCS, the late one with them, and none of those left out");
  bool rows = true;
  for (int v = 0; v < 4; ++v) {
    const tride::Cell &p = a.c[thold::kPair][1][v], &y = a.c[thold::kAny][1][v];
    rows = rows && p.items == a.judged * perView && p.rep == (v & 1 ? p.items : 0) && y.rep == (v ? y.items : 0) && p.same + (v & 1 ? a.judged : 0) >= p.rep && p.taken == (v & 1 ? 0 : p.items) && y.taken == (v ? 0 : y.items);
  }
  Check(rows && a.lookN[1] == a.made && !a.lookN[0] && a.self && a.loop[0] && !a.loop[1] && a.loopJudged, "terrain hold ride: partners by pair of views, the loop's time and the census's own apart");
  // the plain way: between the lever's frames nothing of the census is left once it is out
  RideOut();
  Check(Frames(96) == without && !tride::g_acc.frames, "terrain hold ride: out again, the lever goes on as before");

  // frames in which the lever records, has no list or checks one do not count, and no item is read in them
  RunLever();
  RideIn();
  Frames(2);
  g_phase = kLvWait, g_learn = true;
  Frames(1);
  tride::g_acc = tride::Acc{};  // the frame before the change is closed
  Frames(64);
  g_learn = false;
  Check(tride::g_acc.away >= 62 && !tride::g_acc.judged && !tride::g_acc.idle && !tride::g_acc.given && !tride::g_acc.lookN[1] && !g_dead.load(), "terrain hold ride: frames without a list in use do not count");
  RideOut();

  // the lever's check with the census in: DCS's call made twice, equal; a planted difference still ends the lever
  g_passIx = -1;
  g_lever = g_leverRt = true;
  // the lever's images are read back some frames on; the item calls of the frame that made the call twice
  static const auto on = [](bool (*done)()) {
    size_t calls = 0;
    for (int n = 0; n < 200 && !done(); ++n) {
      const float zero[4] = {};
      rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
      g_calls.clear(), NextFrame(), Chain(), Terr();
      calls = (std::max)(calls, g_calls.size());
    }
    return calls;
  };
  CheckOnce([] { RideIn(), Types(); });
  const size_t twice = (std::max)(g_calls.size(), on([] { return g_checkMade == 1 || g_dead.load(); }));
  Check(!g_dead.load() && g_checkMade == 1 && g_checkLeft == kN / 2 - 1 && twice == kN / 2 + 1 + kN && Say1("diff=0 order=0 blind=0") && Say1("rows_other=0") && !tride::g_now.given && !tride::g_acc.judged,
        "terrain hold ride: the lever's check runs as without it, and the census keeps out of it");
  RideOut();
  CheckOnce([] { RideIn(), Types(), g_inst[7] = true; });
  on([] { return g_dead.load(); });
  Check(g_dead.load() && Say1("another image"), "terrain hold ride: a planted difference still ends the lever at its check");
  RideOut();
  RunLever();
  RideIn();
  Frames(2);
  g_tail = [] { Unseen(9); };
  Frames(1);
  Check(g_dead.load() && Say1("(cut)"), "terrain hold ride: an unseen class behind an item left out still ends the lever");
  g_tail = {};
  const uint64_t judged = tride::g_acc.judged + tride::g_acc.idle;
  Frames(40);
  Check(tride::g_acc.judged + tride::g_acc.idle == judged, "terrain hold ride: and nothing is counted after the lever's end");
  RideOut();

  // the slot: only around the lever's observer, and out with it
  static const tslots::Observer other = {"other", &tride::Render, &tride::Item};
  tslots::g_obs = &other;
  const bool not1 = !tslots::Swap(&eiskip::kObserver, &tride::kRide) && tslots::g_obs.load() == &other;
  tslots::g_obs = &tride::kRide;
  const bool refused = tslots::SetObserver(&other) == std::string("the terrain item slots are watched by ") + tride::kRide.name;
  tslots::RemoveObserver(&other, 10);
  const bool stays = tslots::g_obs.load() == &tride::kRide;
  tslots::RemoveObserver(&eiskip::kObserver, 10);
  Check(not1 && refused && stays && !tslots::g_obs.load(), "terrain hold ride: it stands in for the lever's observer alone, others are refused, and it leaves with the lever");

  // the worker: in only while the lever leaves items out, out when the key or the lever goes
  RunLever();
  g_phase = kLvWait, tslots::g_obs = &eiskip::kObserver;
  tride::Tick(true, 10, 1e9);
  const bool waits = !tride::g_in && tslots::g_obs.load() == &eiskip::kObserver;
  g_phase = kLvRun;
  tride::Tick(true, 10, 1e9);
  const bool in = tride::g_in && tride::g_on.load() && tslots::g_obs.load() == &tride::kRide;
  tride::Tick(false, 10, 1e9);
  const bool out = !tride::g_in && !tride::g_on.load() && tslots::g_obs.load() == &eiskip::kObserver;
  tride::Tick(true, 10, 1e9);
  tslots::g_obs = nullptr;  // the lever let the slot go
  tride::Tick(true, 10, 1e9);
  const bool gone = !tride::g_in && !tslots::g_obs.load();
  tslots::g_obs = &eiskip::kObserver;
  tride::Tick(true, 10, 1e9);
  tride::Quiesce();
  tride::Tick(false, 10, 1e9);
  Check(waits && in && out && gone && !tride::g_on.load() && tride::g_in, "terrain hold ride: in only beside a running lever, out with the key or the lever; once DCS closes it only passes on");
  tride::g_in = tride::g_said = false, tride::g_exit = false;
  RideOut();
  LvEnd();

  // what repeats, and what it is worth
  constexpr double kUs = 1000;  // ticks a us
  tride::Acc w;
  thold::Frame f = Made(1000, 0, 1000);
  w.judged = 1, tride::Judge(f, w, kUs);
  const tride::Cell& c = w.c[thold::kPair][0][1];
  // view 1 from view 0: 1,000 items at 1 us; one list, one call; taking the 1,000 of view 0; 2,000 looked up at 0.07 at least
  const double least = (1000 - 134 - 14.7 - 2 - 238 - 140) / 1000, most = (1000 - 134 - 14.7 - 2 - 147) / 1000;
  Check(c.rep == 1000 && c.same == 1000 && c.in[0] == 1000 && c.lists[0] == 1 && c.calls[0] == 1 && std::fabs(tride::Net(w, thold::kPair, 0, 2, 1, false, kUs) - least) < 1e-9 && std::fabs(tride::Net(w, thold::kPair, 0, 2, 1, true, kUs) - most) < 1e-9,
        "terrain hold ride: the price of a frame, term by term");
  const auto good = tride::Lines(w, 1, true, kUs);
  Check(good.size() == 3 && good[1].find("NOT ENOUGH FRAMES") != std::string::npos, "terrain hold ride: too few frames give no answer");
  // other inputs in every 20th item: no run without a gap is long enough, the friendly reading takes them all
  thold::Frame g = Made(1000, 0, 1000, [](int v, int i, thold::Tell& t) { if (v & 1 && i % 20 == 0) t.w[7] = 5; });
  tride::Acc x;
  tride::Judge(g, x, kUs);
  const tride::Cell& d = x.c[thold::kPair][0][1];
  Check(d.rep == 1000 && d.same == 950 && !d.in[0] && d.in[1] == 1000 && x.part[0][tride::kHeights] == 100 && !x.part[0][tride::kPlace] && !x.part[0][tride::kItemPart], "terrain hold ride: other inputs are told by their part and cut the runs");
  // short lists of cheap items: everything repeats and no list pays for itself. The left eye has 9 items more behind every 35: one too many for a gap
  thold::Frame s = Made(1056, 1, 300, {}, [](int v, int i) { return (v & 1) && i % 44 >= 35; });
  tride::Acc y;
  for (int i = 0; i < 100; ++i) ++y.judged, tride::Judge(s, y, kUs);
  const auto bad = tride::Lines(y, 1, true, kUs);
  Check(y.c[thold::kPair][1][1].lists[0] == 100 * 12 && !y.c[thold::kPair][1][1].lists[1] && tride::Best(y, 1, true, kUs) < tride::kLineMs && bad[1].find("line=0.30 DROP") != std::string::npos,
        "terrain hold ride: many short lists of cheap items: DROP");
  // `most` is a bound from above: lists of dear items count also beside twelve longer ones of cheap items, which are left to DCS
  thold::Frame h = Made(80 * 24, 0, 100, {}, [](int v, int i) { return (v & 1) && i % 80 >= (i / 80 < 12 ? 62 : 25); });
  for (size_t i = 0, k = 0; i < h.rec.size(); ++i)
    if (h.rec[i].view == 1) h.rec[i].ticks = k++ < 12 * 62 ? 100 : 2000;
  tride::Acc u;
  u.judged = 1, tride::Judge(h, u, kUs);
  const tride::Cell& e = u.c[thold::kPair][0][1];
  Check(e.lists[0] == 12 && e.in[0] == 12 * 62 && e.lists[1] == 12 && e.in[1] == 12 * 25 && e.inTicks[1] == 12 * 25 * 2000, "terrain hold ride: the friendly reading takes every list that pays, the short ones too, and no other");
  // a partner that could as well be another is given back what it can have cost
  tride::Acc t = w;
  t.c[thold::kPair][0][1].tie = 2, t.c[thold::kPair][0][1].tieTicks = 2000;
  Check(std::fabs(tride::Net(t, thold::kPair, 0, 2, 1, true, kUs) - most - (2 + 2 * 14.7) / 1000) < 1e-9 && std::fabs(tride::Net(t, thold::kPair, 0, 2, 1, false, kUs) - least) < 1e-9, "terrain hold ride: doubtful partners are given back in the friendly reading only");
  tride::Acc z;
  for (int i = 0; i < 100; ++i) ++z.judged, tride::Judge(f, z, kUs);
  Check(tride::Lines(z, 1, true, kUs)[1].find("line=0.30 not dropped") != std::string::npos, "terrain hold ride: long lists of dear items are not dropped");
  z.dropped = 6;
  Check(tride::Lines(z, 1, true, kUs)[1].find("NOT ENOUGH FRAMES") != std::string::npos, "terrain hold ride: more than one frame in 20 dropped gives no answer");
  // one walk for the four views: every tenth item is missing in the first view, two change places in the third
  thold::Frame o = Made(1000, 0, 1000, {}, [](int v, int i) { return !v && i % 10 == 9; });
  tride::Acc p1;
  p1.judged = 1, tride::Judge(o, p1, kUs);
  const double bench = (900 + 2000 - 2900 * 0.134 - 1000 * 0.147 - 102 * 2.7) / 1000, dear = (2900 - 2900 * 0.40 - 1000 * 0.238 - 102 * 2.7) / 1000;
  Check(p1.cuts[1] == 100 && p1.cuts[2] == 1 && p1.cuts[3] == 1 && !p1.back[1] && !p1.back[2] && !p1.back[3] && std::fabs(tride::OneWalk(p1, true, kUs) - bench) < 1e-9 && std::fabs(tride::OneWalk(p1, false, kUs) - dear) < 1e-9,
        "terrain hold ride: one walk: runs, order and price, term by term");
  std::swap(o.rec[1900 + 10], o.rec[1900 + 11]);
  tride::Acc p2;
  p2.judged = 1, tride::Judge(o, p2, kUs);
  Check(p2.back[2] == 1 && !p2.back[1] && !p2.back[3], "terrain hold ride: one walk: an item out of order is seen");
  for (const std::string& l : tride::Lines(a, 1, true, kUs)) printf("     %s\n", l.c_str());
  thold::g_env = env, g_passIx = -1;
}

}  // namespace eiskiptest
