// Rigid-follow store matching (ownattach::RigidTracker): every store kind of a loadout joins while the airframe moves,
// nothing joins while it is parked, a wingman in close formation and a hovering helicopter inside the radius never
// join, an animated flap is never the reference, a released store and a reused slot leave, a mission change clears.
namespace rigidtest {
using ownattach::RigidObs;
using ownattach::RigidTracker;
using ownattach::RigidXf;
struct Tracker {  // on the heap: twelve of them are more than a thread's stack
  std::unique_ptr<RigidTracker> p = std::make_unique<RigidTracker>();
  RigidTracker& operator*() const { return *p; }
};
struct Body {  // a pose: yaw about +y, then a translation
  double yaw = 0, t[3] = {};
};
RigidXf Place(const Body& b, const double off[3], double extraYaw = 0) {
  RigidXf x;
  const double y = b.yaw + extraYaw, c = std::cos(y), s = std::sin(y);
  const double ax[3][3] = {{c, 0, -s}, {0, 1, 0}, {s, 0, c}};
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k) x.r[i][k] = ax[i][k];
  const double cb = std::cos(b.yaw), sb = std::sin(b.yaw);
  const double bx[3][3] = {{cb, 0, -sb}, {0, 1, 0}, {sb, 0, cb}};
  for (int k = 0; k < 3; ++k) x.p[k] = b.t[k] + off[0] * bx[0][k] + off[1] * bx[1][k] + off[2] * bx[2][k];
  return x;
}
static int s_k1, s_k2, s_k3, s_k4, s_k5, s_k6, s_k7, s_air, s_wing, s_helo, s_far;
struct Scene {
  bool flapFirst = false, released = false, reused = false, wingPartial = false;
  bool hideWing = false;    // the head turned away: the AIM-9, the AIM-120 and the rack out of view 0
  bool fallAll = false;     // the released AIM-9 falls with both its items
  bool refsMove = false;    // every airframe item moves against the others (no rigid reference pair)
  bool rackMoved = false;   // the rack's key comes back 0.5 m from its place (a freed instance reused by another model)
  int releaseAt = 1 << 30, reuseAt = 1 << 30;
  int lodAt = 1 << 30;     // from this frame the AIM-9 shows other items (a LOD change: ids 13 and 14)
  bool reuseNear = false;  // from reuseAt the tank's key is another model inside the radius (ids 75, 76, not rigid)
  std::vector<RigidObs> root, other;
  void Build(int k, const Body& b) {
    root.clear();
    other.clear();
    const double fus[3] = {0, 0, 0}, nose[3] = {-7, 0, 0}, tail[3] = {6, 0, 0}, wl[3] = {0, 0, -4.5}, wr[3] = {0, 0, 4.5},
                 flap[3] = {2, 0, 3.5};
    auto add = [&](std::vector<RigidObs>& v, const void* key, uint64_t id, const double off[3], double extra = 0) {
      v.push_back(RigidObs{key, id, Place(b, off, extra)});
    };
    if (flapFirst) add(root, &s_air, 99, flap, 0.03 * k);  // an animated control surface listed first
    const double wob = refsMove ? 0.05 * (k % 2 ? 1 : -1) : 0.0;
    add(root, &s_air, 1, fus, wob);
    add(root, &s_air, 2, nose, -wob);
    add(root, &s_air, 3, tail, 2 * wob);
    add(root, &s_air, 4, wl, -2 * wob);
    add(root, &s_air, 5, wr, 3 * wob);
    if (!flapFirst) add(root, &s_air, 99, flap, 0.03 * k);
    // The stores: wingtip AIM-9, pylon AIM-120, a rack and its two bombs, a targeting pod, a fuel tank.
    const double aim9[3] = {0.5, 0, 4.9}, aim9b[3] = {-1.0, 0, 4.9}, amr[3] = {0, -0.5, 3.5}, amrb[3] = {-1.5, -0.5, 3.5},
                 rack[3] = {0, -0.6, 2.5}, bombA[3] = {0, -0.9, 2.3}, bombB[3] = {0, -0.9, 2.7}, pod[3] = {-1, -0.7, 0.3},
                 tank[3] = {0, -0.8, 1.5}, tankb[3] = {1.5, -0.8, 1.5};
    double fall[3] = {aim9[0], aim9[1] - (k >= releaseAt ? 0.3 * (k - releaseAt + 1) : 0.0), aim9[2]};
    double fallB[3] = {aim9b[0], aim9b[1] - (k >= releaseAt ? 0.3 * (k - releaseAt + 1) : 0.0), aim9b[2]};
    const double rackElsewhere[3] = {0.5, -0.6, 2.5};
    if (!hideWing) {
      const bool lod = k >= lodAt;
      add(other, &s_k1, lod ? 13 : 11, released ? fall : aim9);
      add(other, &s_k1, lod ? 14 : 12, released && fallAll ? fallB : aim9b);
      add(other, &s_k2, 21, amr);
      add(other, &s_k2, 22, amrb);
      add(other, &s_k3, 31, rackMoved ? rackElsewhere : rack);
    }
    add(other, &s_k4, 41, bombA);
    add(other, &s_k5, 51, bombB);
    add(other, &s_k6, 61, pod);
    const double faraway[3] = {300, 50, 300};
    if (reuseNear && k >= reuseAt) {  // another model under the tank's key, 6 cm of jitter a frame, inside the radius
      const double j = 0.06 * (k % 2 ? 1 : -1);
      const double o1[3] = {tank[0] + j, tank[1], tank[2]}, o2[3] = {tankb[0], tankb[1] - j, tankb[2]};
      add(other, &s_k7, 75, o1);
      add(other, &s_k7, 76, o2);
    } else {
      add(other, &s_k7, 71, reused && k >= reuseAt ? faraway : tank);
      add(other, &s_k7, 72, reused && k >= reuseAt ? faraway : tankb);
    }
    // A wingman in close formation (perfectly rigid, 12 m to the right: its far items beyond the radius) and a
    // helicopter hovering inside the radius with 5 cm of jitter per frame.
    const double w1[3] = {0, 0, 9}, w2[3] = {0, 0, 16}, w3[3] = {-7, 0, 12.5};
    add(other, &s_wing, 81, w1);
    if (!wingPartial || k % 25 == 0) {  // partly out of view: its far items seen in one frame of 25 only
      add(other, &s_wing, 82, w2);
      add(other, &s_wing, 83, w3);
    }
    const double h[3] = {3 + 0.05 * ((k * 7) % 3 - 1), -2 + 0.05 * ((k * 5) % 3 - 1), -3};
    add(other, &s_helo, 91, h);
  }
};
// moving: 1.33 m a frame (60 m/s at 45 fps); speed: another speed in m/s at 45 fps (a carrier deck: 9 m/s).
bool Run1(RigidTracker& tr, Scene& sc, int from, int to, bool moving, double speed = 60.0) {
  Body b;
  const double perFrame = speed / 45.0;
  for (int k = from; k < to; ++k) {
    if (moving) b.yaw = 0.004 * k, b.t[0] = perFrame * k, b.t[2] = perFrame * 0.025 * k;
    sc.Build(k, b);
    tr.Frame(static_cast<uint64_t>(k), sc.root.data(), static_cast<int>(sc.root.size()), sc.other.data(),
             static_cast<int>(sc.other.size()), 1.0 / 45);
  }
  return true;
}
bool AllStores(const RigidTracker& tr, bool want) {
  for (const void* k : {&s_k1, &s_k2, &s_k3, &s_k4, &s_k5, &s_k6, &s_k7})
    if (tr.IsJoined(k) != want) return false;
  return true;
}
void CheckAt(bool ok, const char* format, ...) {  // Check with numbers in its text
  char text[600];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  Check(ok, text);
}
// An AH-64D as the live flight of 2026-12-26 showed it: the first item of the airframe is a sensor turret, the stores sit
// on pylons that move a little. One store unless told otherwise; a deck prop beside it.
struct Heli {
  double fps = 45, yaw = 0, p[3] = {0, 100, 0}, turret = 0, pylon = 0, fall = 0;
  bool turretSeen = true, storesSeen = true, propFixed = false, offPlace = false, originMoved = false;
  int stores = 1;
  uint64_t frame = 1;
  Body prop;  // propFixed: the prop stands on the world here; else it is carried by whatever carries the aircraft
  RigidTracker tr;

  static void Turn(RigidXf& x, double yaw) {  // about the item's own origin
    const double c = std::cos(yaw), s = std::sin(yaw);
    for (auto& row : x.r) {
      const double a = row[0], b = row[2];
      row[0] = a * c + b * s, row[2] = b * c - a * s;
    }
  }
  static RigidXf Pitched(RigidXf x, double a) {  // the item's x and y axes about its z axis
    const double c = std::cos(a), s = std::sin(a);
    for (int k = 0; k < 3; ++k) {
      const double u = x.r[0][k], v = x.r[1][k];
      x.r[0][k] = c * u + s * v, x.r[1][k] = c * v - s * u;
    }
    return x;
  }
  static const void* Store(int i) {
    static int keys[200];
    return &keys[i];
  }
  void Step() {
    Body b;
    b.yaw = yaw;
    for (int k = 0; k < 3; ++k) b.t[k] = p[k];
    static int prop1;
    std::vector<RigidObs> root, other;
    const double nose[3] = {4.5, 0, 0}, fus[3] = {0, 0, 0}, tail[3] = {-8, 1, 0}, wing[3] = {0, 0, 2.5};
    if (turretSeen) root.push_back({&s_air, 1, Place(b, nose, turret)});
    root.push_back({&s_air, 2, Place(b, fus)});
    root.push_back({&s_air, 3, Place(b, tail)});
    root.push_back({&s_air, 4, Place(b, wing)});
    for (int i = 0; storesSeen && i < stores; ++i) {
      const double off[3] = {0.5 + (offPlace ? 0.4 : 0), -0.5 + 0.08 * (i % 5) - fall, (i % 2 ? 1.8 : -1.8) + 0.08 * (i / 10)};
      other.push_back({Store(i), 100, Pitched(Place(b, off), pylon)});
    }
    const double beside[3] = {1, -1.5, 3};
    other.push_back({&prop1, 7, propFixed ? Place(prop, fus) : Place(b, beside)});
    propKey = &prop1;
    tr.Frame(frame++, root.data(), static_cast<int>(root.size()), other.data(), static_cast<int>(other.size()), 1 / fps,
             originMoved);
    originMoved = false;
  }
  // seconds at forward speed (m/s), turning (rad/s), climbing (m/s)
  void Fly(double seconds, double speed, double turn = 0, double climb = 0) {
    for (int i = 0, n = static_cast<int>(std::lround(seconds * fps)); i < n; ++i) {
      yaw += turn / fps;
      p[0] += speed * std::cos(yaw) / fps, p[2] -= speed * std::sin(yaw) / fps, p[1] += climb / fps;
      Step();
    }
  }
  int Joined() const {
    int n = 0;
    for (int i = 0; i < stores; ++i) n += tr.IsJoined(Store(i));
    return n;
  }
  const void* propKey = nullptr;
  bool PropOut() const { return !tr.IsJoined(propKey); }
};

// Live 2026-12-26: 221 of 337 returns of a store were not recognised, and in a hover it then stayed out.
void TestRecall(double fps) {
  struct Case {
    const char* name;
    double away, turret, pylon;
    bool turretSeen;
  };
  bool ok = true;
  for (const Case& c : {Case{"same pose", 20, 0, 0, true}, Case{"another reference", 20, 0, 0, false},
                        Case{"turned reference", 20, 0.6, 0, true}, Case{"pylon 2 degrees off", 20, 0, 0.035, true},
                        Case{"ten minutes away", 600, 0, 0, true}}) {
    Heli h;
    h.fps = fps;
    h.propFixed = true;
    h.Fly(3, 60);
    const bool before = h.Joined() == 1;
    h.storesSeen = false;
    h.Fly(c.away, 8, 0.02);
    const bool out = h.Joined() == 0 && h.tr.Remembers(Heli::Store(0));
    h.turret = c.turret, h.pylon = c.pylon, h.turretSeen = c.turretSeen, h.storesSeen = true;
    h.Fly(1 / fps, 8);
    const bool back = h.Joined() == 1 && h.tr.recalled == 1;
    if (!before || !out || !back) printf("     (recall at %.0f fps, %s: %d %d %d)\n", fps, c.name, before, out, back);
    ok = ok && before && out && back;
  }
  CheckAt(ok, "cockpit ipd ownship rigid-follow: a store back in view at 8 m/s joins in that frame, also with another "
            "reference in view, a reference that turned, a pylon 2 degrees off or after ten minutes (%.0f fps)", fps);
}
void TestRecallLimits(double fps) {
  auto away = [fps] {
    auto h = std::make_unique<Heli>();
    h->fps = fps;
    h->propFixed = true;
    h->Fly(3, 60);
    h->storesSeen = false;
    h->Fly(5, 8);
    h->storesSeen = true;
    return h;
  };
  auto glance = away();  // elsewhere for a few looks, then at its place
  glance->offPlace = true;
  glance->Fly(5 / fps, 8);
  const bool notYet = glance->Joined() == 0;
  glance->offPlace = false;
  glance->Fly(1 / fps, 8);
  const bool kept = notYet && glance->Joined() == 1;
  auto reused = away();  // the freed instance is another model 0.4 m away: never a recall, and forgotten in the end
  reused->offPlace = true;
  reused->Fly((RigidTracker::kPlaceLooks + 5) / fps, 8);
  const bool out = reused->Joined() == 0 && reused->tr.recalled == 0 && !reused->tr.Remembers(Heli::Store(0));
  auto loose = away();  // recalled at its place, then it moves against the airframe
  loose->Fly(1 / fps, 8);
  const bool in = loose->Joined() == 1;
  int frames = 0;
  for (; loose->Joined() && frames < 60; ++frames) {
    loose->fall = 0.5 * 9.81 * std::pow((frames + 1) / fps, 2);
    loose->Fly(1 / fps, 8);
  }
  const bool left = in && loose->fall < 0.3;
  CheckAt(kept && out && left, "cockpit ipd ownship rigid-follow: some looks elsewhere do not destroy a store's place; a "
        "freed instance reused 0.4 m away is no recall; a store released after a recall leaves within 0.3 m of its "
        "fall (%.0f fps, %d frames, %.2f m)", fps, frames, loose->fall);
}
// Slow flight: what a deck cannot do joins the stores, and only the stores.
void TestSlowFlight(double fps) {
  auto start = [fps](bool ground) {
    auto h = std::make_unique<Heli>();
    h->fps = fps;
    h->propFixed = ground;
    return h;
  };
  auto still = start(true);
  still->Fly(60, 5);
  const bool straight = still->Joined() == 0;  // no proof yet: it could stand on a ship
  auto pedal = start(true);
  pedal->Fly(5, 1);
  pedal->Fly(5, 1, 0.3);
  const bool turned = pedal->Joined() == 1 && pedal->PropOut() && pedal->tr.aloft == 1;
  auto unseen = start(true);  // looked at before and after the turn only
  unseen->Fly(1, 0);
  unseen->storesSeen = false;
  unseen->Fly(6, 1, 0.3);
  unseen->storesSeen = true;
  unseen->Fly(2 / fps, 1);
  const bool looked = unseen->Joined() == 1;
  auto climb = start(true);
  climb->Fly(30, 0, 0, 2);
  const bool climbed = climb->Joined() == 1 && climb->PropOut();
  CheckAt(straight && turned && looked && climbed,
        "cockpit ipd ownship rigid-follow: below 20 m/s stores that never joined join after a pedal turn (also when "
        "looked at only before and after it) or a 40 m climb, what stands on the ground does not; straight slow flight "
        "alone is no proof (%.0f fps)", fps);
}
void TestDeck(double fps) {
  Heli h;  // everything here is carried by the ship: the store and the prop alike
  h.fps = fps;
  h.Fly(300, 15, 0.026);  // full circles at 15 m/s and 1.5 degrees a second
  h.Fly(60, 2, 0.026 * 2 / 15);
  for (int i = 0; i < 56 * fps; ++i) {  // heave of 8 m either way, to its top
    h.p[1] = 100 + 8 * std::sin(i / fps * 0.7);
    h.Fly(1 / fps, 12);
  }
  h.Fly(12, 12, 0, 1);  // a lift
  h.storesSeen = false;
  h.Fly(300, 15, 0.026);  // not looked at while the ship turns
  h.storesSeen = true;
  h.Fly(2, 15);
  h.yaw += 3;  // the network puts the ship on another heading
  h.Fly(5, 0);
  for (int i = 0; i < 2; ++i) {  // DCS moves its origin
    h.p[1] += 25, h.originMoved = true;
    h.Fly(5, 5);
  }
  for (int i = 0; i < 40; ++i) {  // ... and again and again, not noticed
    h.p[i % 3] += i % 2 ? 64 : -64;
    h.Fly(1, 12);
  }
  const bool deck = h.Joined() == 0 && h.PropOut() && h.tr.joins == 0;
  // The ski jump: up 7 m on the deck to 40 m/s; the prop stays behind.
  h.propFixed = true;
  h.prop.yaw = h.yaw;
  std::copy(h.p, h.p + 3, h.prop.t);
  for (double v = 0; v < 40; v += 18 / fps) h.Fly(1 / fps, v, 0, v > 25 ? 4 : 0);
  h.Fly(1, 60, 0, 5);
  const bool off = h.Joined() == 1 && h.PropOut();
  CheckAt(deck && off, "cockpit ipd ownship rigid-follow: nothing joins on a deck that sails, circles, heaves, lifts the "
        "aircraft, is put on another heading or gets another origin; after the ski jump the store joins, the deck's prop "
        "does not (%.0f fps)", fps);
}
void TestManyStores(double fps) {
  Heli h;
  h.fps = fps;
  h.propFixed = true;
  h.stores = 80;
  h.Fly(3, 60);
  const int joined = h.Joined();
  h.storesSeen = false;
  h.Fly(5, 8);
  h.storesSeen = true;
  h.Fly(1 / fps, 8);
  CheckAt(joined == 80 && h.Joined() == 80, "cockpit ipd ownship rigid-follow: 80 stores (four rocket pods) join and are "
        "all recognised when back in view (%.0f fps: %d, %d)", fps, joined, h.Joined());
}
// Only one wing's side of the airframe in view for a long look: its store stays in the group, the other one is back at once.
void TestOneSide(double fps) {
  const Tracker own;
  RigidTracker& tr = *own;
  static int left, right;
  Body b;
  uint64_t frame = 1;
  bool kept = true;
  const auto fly = [&](double seconds, double speed, bool rightSeen) {
    for (int i = 0, n = static_cast<int>(std::lround(seconds * fps)); i < n; ++i) {
      b.t[0] += speed / fps;
      std::vector<RigidObs> root, other;
      for (int k = 0; k < 6; ++k) {  // three items on each side, the right ones first
        const double side = k < 3 ? 1 : -1, off[3] = {3.0 * (k % 3) - 3, 0, side * (1 + 1.5 * (k % 3))};
        if (rightSeen || side < 0) root.push_back({&s_air, static_cast<uint64_t>(k + 1), Place(b, off)});
      }
      const double l[3] = {0, -0.5, -3}, r[3] = {0, -0.5, 3};
      other.push_back({&left, 100, Place(b, l)});
      if (rightSeen) other.push_back({&right, 100, Place(b, r)});
      tr.Frame(frame++, root.data(), static_cast<int>(root.size()), other.data(), static_cast<int>(other.size()), 1 / fps);
      if (!rightSeen) kept = kept && tr.IsJoined(&left);
    }
  };
  fly(3, 60, true);
  const bool both = tr.IsJoined(&left) && tr.IsJoined(&right);
  fly(20, 5, false);
  const bool out = !tr.IsJoined(&right);
  fly(1 / fps, 5, true);
  CheckAt(both && kept && out && tr.IsJoined(&right), "cockpit ipd ownship rigid-follow: 20 s with one side of the aircraft in "
        "view at 5 m/s keep that side's store, and the other side's joins in the frame it is back (%.0f fps: %d %d %d)",
        fps, both, kept, out);
}
// An airframe part scaled to nothing measures no turn: what stands beside a parked aircraft stays out.
void TestFlatPart() {
  bool out = true;
  for (int flat = 0; flat < 4; ++flat)
    for (int axes = 1; axes < 8; ++axes) {
      const Tracker own;
      static int truck;
      const Body b;
      std::vector<RigidObs> root;
      for (int k = 0; k < 4; ++k) {
        const double off[3] = {3.0 * k, 0, k % 2 ? 1.0 : -1.0};
        root.push_back({&s_air, static_cast<uint64_t>(k + 1), Place(b, off)});
      }
      for (int a = 0; a < 3; ++a)
        if (axes >> a & 1)
          for (double& v : root[flat].xf.r[a]) v = 0;
      const double beside[3] = {2, 0, 3};
      const RigidObs other{&truck, 7, Place(b, beside)};
      for (uint64_t k = 1; k < 200; ++k) (*own).Frame(k, root.data(), 4, &other, 1, 1 / 45.0);
      out = out && !(*own).IsJoined(&truck);
    }
  Check(out, "cockpit ipd ownship rigid-follow: a part of the airframe scaled to nothing brings no model in while parked");
}
// A full table: a remembered store that is back keeps its slot against models seen for the first time in that frame.
void TestFullTable() {
  const Tracker own;
  RigidTracker& tr = *own;
  static int fresh[3];
  std::vector<RigidObs> root, all;
  Body b;
  const auto step = [&](uint64_t k, const std::vector<RigidObs>& seen) {
    tr.Frame(k, root.data(), static_cast<int>(root.size()), seen.data(), static_cast<int>(seen.size()), 1 / 45.0);
  };
  const auto place = [&] {
    root.clear();
    all.clear();
    for (int k = 0; k < 4; ++k) {
      const double off[3] = {3.0 * k - 4, 0, k % 2 ? 1.0 : -1.0};
      root.push_back({&s_air, static_cast<uint64_t>(k + 1), Place(b, off)});
    }
    for (int i = 0; i < RigidTracker::kKeys; ++i) {
      const double off[3] = {0.02 * i, -1, 1};
      all.push_back({Heli::Store(i), 100, Place(b, off)});
    }
  };
  uint64_t k = 1;
  for (; k < 60; ++k) b.t[0] += 60 / 45.0, place(), step(k, all);
  const bool joined = tr.IsJoined(Heli::Store(0));
  for (; k < 200; ++k) step(k, {});
  const double beside[3] = {2, 0, 3};
  std::vector<RigidObs> seen;
  for (int& key : fresh) seen.push_back({&key, 7, Place(b, beside)});
  seen.push_back(all[0]);  // the longest away, after the new ones
  step(k, seen);
  Check(joined && tr.IsJoined(Heli::Store(0)), "cockpit ipd ownship rigid-follow: with a full table a store that is back "
        "keeps its slot against models new in that frame");
}
void TestRates() {
  TestFlatPart();
  TestFullTable();
  for (const double fps : {30.0, 45.0, 90.0}) {
    TestRecall(fps);
    TestRecallLimits(fps);
    TestSlowFlight(fps);
    TestDeck(fps);
    TestManyStores(fps);
    TestOneSide(fps);
  }
}
void Test() {
  TestRates();
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    Run1(tr, sc, 0, 60, false);  // parked: everything near is rigid, nothing is evidence
    const bool parked = AllStores(tr, false);
    Run1(tr, sc, 60, 70, true);  // moving, 10 frames: not yet
    const bool early = AllStores(tr, false);
    Run1(tr, sc, 70, 100, true);
    const bool joined = AllStores(tr, true) && !tr.IsJoined(&s_wing) && !tr.IsJoined(&s_helo) && !tr.IsJoined(&s_air);
    const void* keys[RigidTracker::kKeys];
    const int nj = tr.Joined(keys, RigidTracker::kKeys);
    Run1(tr, sc, 100, 160, false);  // parked again: the joined stores stay joined
    const bool stays = AllStores(tr, true);
    printf("     (rigid follow: parked %d early %d joined %d (%d keys, radius %.1f m) stays parked %d)\n", parked, early,
           joined, nj, tr.Radius(), stays);
    Check(parked && early && joined && nj == 7 && stays,
          "cockpit ipd ownship rigid-follow: a wingtip AIM-9, a pylon AIM-120, a rack and its two bombs, a pod and a "
          "tank join after 20 moving frames (none while parked, all kept when parking again); the airframe, a wingman "
          "in close formation (far items beyond the radius) and a jittering helicopter inside it never join");
  }
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.wingPartial = true;
    Run1(tr, sc, 1, 24, true);  // its far wing out of view since the start: it can join...
    const bool joinedFirst = tr.IsJoined(&s_wing);
    Run1(tr, sc, 24, 120, true);  // ...and leaves for good the first time the far wing is seen (frame 25)
    Check(joinedFirst && !tr.IsJoined(&s_wing) && AllStores(tr, true),
          "cockpit ipd ownship rigid-follow: a perfectly rigid wingman whose far wing is out of view can join, and "
          "leaves for good the first frame its far wing is seen (an item ever beyond the radius excludes the model)");
  }
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.flapFirst = true;
    Run1(tr, sc, 0, 40, true);
    Check(AllStores(tr, true), "cockpit ipd ownship rigid-follow: an animated flap listed first is never the reference");
  }
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.released = true;
    sc.releaseAt = 40;
    Run1(tr, sc, 0, 40, true);
    const bool before = tr.IsJoined(&s_k1);
    Run1(tr, sc, 40, 44, true);
    const bool gone = !tr.IsJoined(&s_k1) && tr.IsJoined(&s_k2);
    Run1(tr, sc, 44, 90, true);
    const bool stayedOut = !tr.IsJoined(&s_k1);
    Check(before && gone && stayedOut && tr.leaves >= 1,
          "cockpit ipd ownship rigid-follow: a released store leaves the group within 3 frames and stays out; the other "
          "stores stay");
  }
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.reused = true;
    sc.reuseAt = 40;
    Run1(tr, sc, 0, 40, true);
    const bool before = tr.IsJoined(&s_k7);
    Run1(tr, sc, 40, 44, true);
    const bool gone = !tr.IsJoined(&s_k7);
    // Unseen keys are forgotten (a freed instance): its entry goes after kForgetFrames.
    Scene empty;
    Body b;
    std::vector<RigidObs> rootOnly;
    for (int k = 44; k < 44 + RigidTracker::kForgetFrames + 2; ++k) {
      b.yaw = 0.004 * k, b.t[0] = 120.0 * k / 90;
      empty.Build(k, b);
      tr.Frame(static_cast<uint64_t>(k), empty.root.data(), static_cast<int>(empty.root.size()), nullptr, 0);
    }
    const void* keys[RigidTracker::kKeys];
    const bool forgotten = tr.Joined(keys, RigidTracker::kKeys) == 0;
    Check(before && gone && forgotten,
          "cockpit ipd ownship rigid-follow: a reused slot (the key turns up 300 m away) leaves at once; keys unseen "
          "for kForgetFrames are forgotten");
  }
  {
    // Review 2026-11-29 (4): a LOD change swaps the AIM-9's items (its tracked item never seen again): it stays joined,
    // and a jettison after that leaves the group within a few frames (before: only the radius was checked).
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.lodAt = 40;
    sc.released = sc.fallAll = true;
    sc.releaseAt = 70;
    Run1(tr, sc, 0, 40, true);
    const bool before = tr.IsJoined(&s_k1);
    Run1(tr, sc, 40, 70, true);
    const bool afterLod = tr.IsJoined(&s_k1) && tr.itemRepicks >= 1;
    Run1(tr, sc, 70, 76, true);
    const bool gone = !tr.IsJoined(&s_k1) && tr.IsJoined(&s_k2);
    Check(before && afterLod && gone,
          "cockpit ipd ownship rigid-follow: after a LOD change a store keeps its place in the group (it tracks an "
          "item it shows now) and a jettison then leaves within 6 frames (review 2026-11-29, item 4)");
  }
  {
    // A freed key reused by another model with other materials, inside the radius and not rigid: it leaves.
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    sc.reuseNear = true;
    sc.reuseAt = 40;
    Run1(tr, sc, 0, 40, true);
    const bool before = tr.IsJoined(&s_k7);
    Run1(tr, sc, 40, 40 + RigidTracker::kItemRepickFrames + 6, true);
    const bool gone = !tr.IsJoined(&s_k7);
    Run1(tr, sc, 40 + RigidTracker::kItemRepickFrames + 6, 120, true);
    Check(before && gone && !tr.IsJoined(&s_k7) && tr.IsJoined(&s_k6),
          "cockpit ipd ownship rigid-follow: a reused key showing other materials inside the radius does not stay "
          "joined (review 2026-11-29, item 4)");
  }
  {
    // Live 2026-11-28: the stores of the wing the head turned away from were forgotten and took 20 frames to join again.
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    Run1(tr, sc, 0, 40, true);
    const bool joined = AllStores(tr, true);
    sc.hideWing = true;
    Run1(tr, sc, 40, 40 + RigidTracker::kForgetFrames + 2, true);
    const bool forgotten = !tr.IsJoined(&s_k1) && !tr.IsJoined(&s_k2) && !tr.IsJoined(&s_k3) && tr.Remembers(&s_k1) &&
                           tr.IsJoined(&s_k7) && tr.forgotten == 3;
    sc.hideWing = false;
    sc.rackMoved = true;
    const int back = 40 + RigidTracker::kForgetFrames + 2;
    Run1(tr, sc, back, back + 1, true);
    const bool recalled = tr.IsJoined(&s_k1) && tr.IsJoined(&s_k2) && tr.RecalledAt(&s_k1, back) && tr.recalled == 2 &&
                          !tr.Remembers(&s_k1) && tr.Remembers(&s_k3);
    const bool movedNot = !tr.IsJoined(&s_k3);  // at another place: no recall, it starts over
    Run1(tr, sc, back + 1, back + 1 + RigidTracker::kJoinFrames + 1, true);
    const bool movedLater = tr.IsJoined(&s_k3) && tr.recalled == 2;  // rigid again at its new place: the usual 20 frames
    printf("     (rigid follow recall: joined %d forgotten %d recalled %d moved not %d moved later %d)\n", joined, forgotten, recalled,
           movedNot, movedLater);
    Check(joined && forgotten && recalled && movedNot && movedLater,
          "cockpit ipd ownship rigid-follow: stores out of view longer than kForgetFrames leave and are remembered; "
          "back in view at their place they join in that same frame; a key back at another place joins after the "
          "usual 20 frames");
  }
  {
    // Review L5: a joined key reused by another model inside the radius (the rack's key 0.5 m away) leaves in that
    // frame; a released store with all its items falling leaves within kLeaveMisses frames.
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    Run1(tr, sc, 0, 40, true);
    sc.rackMoved = true;
    Run1(tr, sc, 40, 41, true);
    const bool reusedOut = !tr.IsJoined(&s_k3) && tr.jumps == 1 && tr.IsJoined(&s_k2);
    const Tracker own2;
    RigidTracker& t2 = *own2;
    Scene s2;
    s2.released = s2.fallAll = true;
    s2.releaseAt = 40;
    Run1(t2, s2, 0, 40, true);
    const bool before = t2.IsJoined(&s_k1);
    Run1(t2, s2, 40, 40 + RigidTracker::kLeaveMisses, true);
    const bool fellOut = before && !t2.IsJoined(&s_k1) && t2.IsJoined(&s_k2);
    Check(reusedOut && fellOut, "cockpit ipd ownship rigid-follow: a key reused by another model inside the radius "
                                "leaves in the frame its pose jumps; a store falling with all its items leaves within "
                                "kLeaveMisses frames (review L5)");
  }
  {
    // Review L3: an aircraft parked on a moving carrier (9 m/s): its deck props are as rigid as its stores, so nothing
    // joins below kJoinSpeed; the same scene at 60 m/s joins.
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    Run1(tr, sc, 0, 200, true, 9.0);
    const bool deck = AllStores(tr, false) && tr.joins == 0;
    Run1(tr, sc, 200, 230, true, 60.0);
    const bool flying = AllStores(tr, true);
    // Review L2: no rigid reference pair (every airframe item moving against the others): unseen keys are still
    // forgotten, and the references are picked again after kRepickFrames.
    sc.refsMove = true;
    sc.hideWing = true;
    Run1(tr, sc, 230, 230 + RigidTracker::kForgetFrames + RigidTracker::kRepickFrames + 4, true);
    const bool forgotWithoutRef = !tr.IsJoined(&s_k1) && tr.Remembers(&s_k1) && tr.repicks >= 1;
    printf("     (rigid follow: deck %d flying %d forgot without a reference %d, repicks %llu, skipped %llu)\n", deck,
           flying, forgotWithoutRef, static_cast<unsigned long long>(tr.repicks),
           static_cast<unsigned long long>(tr.skipped));
    Check(deck && flying && forgotWithoutRef,
          "cockpit ipd ownship rigid-follow: nothing joins on a carrier deck moving at 9 m/s (below kJoinSpeed), the "
          "stores join once flying; without a rigid reference pair unseen keys are still forgotten and the references "
          "are picked again (review L2, L3)");
  }
  {
    const Tracker own;
    RigidTracker& tr = *own;
    Scene sc;
    Run1(tr, sc, 0, 40, true);
    tr.Reset();  // a mission or slot event
    const bool cleared = AllStores(tr, false) && tr.Radius() == 0;
    // Capacity: 200 other models a frame never grow the table past kKeys.
    std::vector<RigidObs> many(200);
    static int manyKeys[200];
    Scene base;
    Body b;
    base.Build(0, b);
    for (int i = 0; i < 200; ++i) many[i] = RigidObs{&manyKeys[i], 1, base.root[0].xf};
    for (int k = 0; k < 5; ++k) tr.Frame(static_cast<uint64_t>(k), base.root.data(), static_cast<int>(base.root.size()),
                                         many.data(), 200);
    const void* keys[RigidTracker::kKeys + 8];
    const bool bounded = tr.Tracked() == RigidTracker::kKeys && tr.Joined(keys, RigidTracker::kKeys + 8) == 0;
    // ForRoot merges the published keys of this root (none of another root's).
    static int root, store1, store2, otherRoot;
    const void* pub[] = {&store1, &store2};
    ownattach::PublishRigid(&root, pub, 2);
    const auto g = ownattach::ForRoot(&root);
    const auto g2 = ownattach::ForRoot(&otherRoot);
    ownattach::PublishRigid(nullptr, nullptr, 0);
    const bool merged = g.Contains(&store1) && g.Contains(&store2) && g.count == 2 && g2.count == 0 &&
                        ownattach::ForRoot(&root).count == 0;
    Check(cleared && bounded && merged,
          "cockpit ipd ownship rigid-follow: a mission change clears every store; 200 models a frame stay within "
          "kKeys; the group of the root holds its published rigid keys only");
  }
}
}  // namespace rigidtest
