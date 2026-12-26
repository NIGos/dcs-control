// A crew member's VR menu (AH-64D George, Mi-24P Petrovich) is a HELMET indicator DCS draws after the tone map, in both
// eyes; the AH-64D's IHADSS is one before the tone map, in the right eye: both kinds in one view of one frame. Included
// inside namespace r95pipe, before the run. (What frame generation does with each view's symbols: OFXR's
// xrfg_layer_bare_views and hud_bare_views.inc.)
#pragma once

void CrewMenuTest(Pipe& p, int64_t& dt) {
  namespace sy = cmask::sym;
  char what[700];
  auto run = [&](int n) { while (n-- > 0) Frame(p, dt++); };
  auto left = [](int why) { return sy::g_lateLeft[why].load(); };
  // The image with every symbol against the same one without: which views were published, and what of it is wrong.
  struct Seen {
    unsigned views = 0;
    int drawn[4] = {}, wrong = 0;
  };
  auto look = [&] {
    Seen s;
    p.readback = true;
    const int64_t d = dt;
    const FrameOut A = Frame(p, dt++);
    const SymRec rec = ReadSym(p);
    const int sl = rec.ok ? csy::find_slot(rec.h, d) : -1;
    Atl a;
    const bool read = sl >= 0 && ReadAtlas(p, rec.h, sl, a);
    const bool hud = p.hudOn;
    p.helmetOn = p.menuOn = false;
    if (!cmask::g_symHelmetOnly.load()) p.hudOn = false;
    const FrameOut B = Frame(p, dt++);
    p.helmetOn = p.menuOn = true, p.hudOn = hud;
    p.readback = false;
    if (!read) return s.wrong = -1, s;
    for (int v = 0; v < 4; ++v) {
      const bool there = csy::view_present(rec.h, sl, v);
      const cmask::sym::Box menu = p.crewMenu ? MenuBox(v) : cmask::sym::Box{};
      // (a view not published: an empty window, so whatever the symbols changed there is outside it)
      const ViewCheck c = CheckLateView(there ? rec.h.slot[sl].view[v] : csy::EmissionView{}, a, A, B, v, false, &menu);
      s.views |= unsigned(there) << v;
      s.drawn[v] = c.symTex + c.outside;
      s.wrong += c.idBad + c.zeroBad + c.clsBad + c.outside;
    }
    return s;
  };
  auto start = [&](bool helmetOnly, int menu) {
    cmask::ConfigureSymbology(true, true, false, helmetOnly);
    p.crewMenu = menu;
    sy::NoteMissionEvent();
    run(14);
  };
  p.hudOn = p.mfdOn = p.helmetOn = p.hasHelmet = p.menuOn = true;
  p.lateHelmet = p.preDlss = p.lateScene = false;
  p.yaw = 0, g_helDx = 0;
  for (const bool helmetOnly : {true, false}) {
    const char* mode = helmetOnly ? "helmet symbols only" : "Sharp HUD on";
    const unsigned alone = helmetOnly ? 0xa : 0xf;
    start(helmetOnly, 0);
    const uint64_t runs = sy::g_lateRuns.load();
    const Seen before = look();
    const bool none = sy::g_lateRuns.load() == runs;
    // The menu opens in flight: taken as soon as a scan of each view has seen it (at most 64 frames apart).
    const uint64_t fresh = left(sy::kLeftNew);
    const uint64_t of0[4] = {sy::g_lateOf[0], sy::g_lateOf[1], sy::g_lateOf[2], sy::g_lateOf[3]};
    p.crewMenu = 1;
    run(70);
    const Seen open = look();
    bool each = true;
    for (int v = 0; v < 4; ++v) each = each && sy::g_lateOf[v].load() > of0[v];
    // Sharp HUD switched in flight, there and back, with the menu open.
    cmask::ConfigureSymbology(true, true, false, !helmetOnly);
    run(70);
    const Seen other = look();
    cmask::ConfigureSymbology(true, true, false, helmetOnly);
    run(70);
    const Seen again = look();
    p.crewMenu = 0;
    const Seen closed = look();
    sprintf_s(what,
              "crew menu, %s: the IHADSS alone in views 0x%x (%d wrong); with a menu 0x%x (%d wrong; %d / %d / %d / %d texels), "
              "Sharp HUD switched 0x%x (%d wrong) and back 0x%x (%d wrong); closed 0x%x (%d wrong); left in the image until "
              "its place was known %llu",
              mode, before.views, before.wrong, open.views, open.wrong, open.drawn[0], open.drawn[1], open.drawn[2],
              open.drawn[3], other.views, other.wrong, again.views, again.wrong, closed.views, closed.wrong,
              static_cast<unsigned long long>(left(sy::kLeftNew) - fresh));
    Check(none && before.views == alone && !before.wrong && open.views == 0xf && !open.wrong && each && open.drawn[0] > 100 &&
              open.drawn[2] > 400 && open.drawn[3] > open.drawn[2] && other.views == 0xf && !other.wrong &&
              again.views == 0xf && !again.wrong && closed.views == alone && !closed.wrong &&
              (!helmetOnly || left(sy::kLeftNew) > fresh),
          what);
    // The menu high in the view, the focus elsewhere: the left focus view shows nothing of it and is given nothing.
    start(helmetOnly, 2);
    run(70);
    const Seen beside = look();
    sprintf_s(what, "crew menu beside the focus views, %s: views 0x%x (%d wrong), the left eye's wide %d texels, its focus %d", mode,
              beside.views, beside.wrong, beside.drawn[0], beside.drawn[2]);
    Check(beside.views == (helmetOnly ? 0xbu : 0xfu) && !beside.wrong && beside.drawn[0] > 100 &&
              (helmetOnly ? beside.drawn[2] == 0 : true),
          what);
  }
  // What stays in the image is counted by its reason, and the log says it.
  const uint64_t memory = left(sy::kLeftMemory), target = sy::g_lateBad.load();
  sy::g_lateMemTest = 0;
  start(true, 1);
  run(70);
  const uint64_t refused = left(sy::kLeftMemory) - memory;
  sy::g_lateMemTest = ~0u;
  start(true, 1);
  p.lateCut = 4;
  run(3);
  p.lateCut = 0;
  uint64_t all = sy::g_lateBad.load();
  for (const auto& n : sy::g_lateLeft) all += n.load();
  const std::string text = sy::LateText();
  char expected[96];
  sprintf_s(expected, "left in the image %llu (", static_cast<unsigned long long>(all));
  printf("     (%s)\n", text.c_str());
  Check(refused > 0 && sy::g_lateBad.load() > target && text.find(expected) != std::string::npos,
        "crew menu: no memory and another target: left in the image, counted by reason in the log line");
  p.crewMenu = 0;
  cmask::ConfigureSymbology(true, true, false, false);
  sy::NoteMissionEvent();
  run(12);
}
