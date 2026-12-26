// [D3D] EmptyItemSkip's check without a wait for the GPU (empty_item_image.h, empty_item_skip.h Check/Settle/Promote): what is read back late, lost or let go is never
// an answer, a fault seen only in the image is still the end, and the list before goes on being used while a new one is checked. Part of QV_EMPTYSKIP_ONLY.
#pragma once

namespace eiskiptest {
namespace late {
int g_make = 0, g_callAt = 0;  // the making of the call that runs, and the call of the frame
std::function<void()> g_each;  // before each making
// The context's own Map, whoever calls it: maps of textures, and those of them that may wait.
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
MapFn g_mapWas = nullptr;
int g_maps = 0, g_waiting = 0;
HRESULT STDMETHODCALLTYPE SeeMap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP how, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) {
  D3D11_RESOURCE_DIMENSION d{};
  r->GetType(&d);
  if (d == D3D11_RESOURCE_DIMENSION_TEXTURE2D) ++g_maps, g_waiting += !(flags & D3D11_MAP_FLAG_DO_NOT_WAIT);
  return g_mapWas(c, r, sub, how, flags, m);
}
void Watch(bool on) {
  void** slot = *reinterpret_cast<void***>(rig::g.ctx) + 14;
  DWORD old = 0;
  if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return;
  if (on && *slot != reinterpret_cast<void*>(&SeeMap)) g_mapWas = reinterpret_cast<MapFn>(*slot), *slot = reinterpret_cast<void*>(&SeeMap);
  if (!on && *slot == reinterpret_cast<void*>(&SeeMap)) *slot = reinterpret_cast<void*>(g_mapWas);
  VirtualProtect(slot, 8, old, &old);
}
int g_startPass = -1;  // the pass the calls are in: from the start, a call is known by it
void Start(uint64_t id) {
  LvBuild();
  g_passIx = g_startPass;
  UpObjs({3, 49}), LearnTypes();
  g_perCall = kN / 2;
  g_next = NewList(id);
  LvFrame(), Unchecked();
  g_phase = kCheck, g_started = false, g_each = {};
  tslots::g_terrOrig = [](void* a, int b, void* c, uint32_t d) {
    ++g_make;
    if (g_each) g_each();
    DcsTerr(a, b, c, d);
  };
}
uint64_t Frame() {  // two calls; what the frame itself left out
  const uint64_t was = g_acc.skipped + g_acc.late;
  const float zero[4] = {};
  rig::g.ctx->ClearRenderTargetView(rig::g.rtv[0], zero);
  NextFrame();
  for (g_callAt = 0; g_callAt < 2; ++g_callAt) g_make = -1, Chain(), Terr();
  const uint64_t now = g_acc.skipped + g_acc.late;
  return now >= was ? now - was : now;  // the window began anew
}
bool InCheck() { return (g_phase.load() == kCheck || g_phase.load() == kCheck2) && !g_dead.load(); }
bool RunCheck(int most = 1500) {
  for (int n = 0; n < most && InCheck(); ++n) Frame();
  return g_phase.load() == kLvToRun && !g_dead.load();
}
void Use() { g_phase = kLvRun, g_each = {}; }
int Lines(const char* part) {
  return static_cast<int>(std::count_if(g_lines.begin(), g_lines.end(), [&](const std::string& s) { return s.find(part) != std::string::npos; }));
}
void Say(bool good, const char* what) {
  Check(good, what);
  if (good) return;
  printf("   phase %d round %d dead %d\n", g_phase.load(), g_checkRound, g_dead.load() ? 1 : 0);
  for (size_t i = g_lines.size() > 12 ? g_lines.size() - 12 : 0; i < g_lines.size(); ++i) printf("   %s\n", g_lines[i].c_str());
}
// A list through its check and in use, and another one that has come: its check begins.
uint64_t Second(uint64_t id) {
  Start(id);
  RunCheck(), Use(), Frame();
  const uint64_t whole = Frame();
  g_lines.clear();
  g_next = NewList(id + 1);
  g_checkRounds = 1;
  Frame();
  g_phase = kCheck2, g_started = false;
  return whole;
}
// What a flight sees, with nothing of the check's inside: also what the engine before did not hold.
void Seen() {
  Watch(true);
  Start(200);
  g_maps = g_waiting = 0;
  const bool through = RunCheck();
  Watch(false);
  Say(through && Say1("made=8 ") && g_maps > 0 && !g_waiting, "empty items check: the lever's check maps no image that the render thread would wait for");
  if (g_waiting) printf("   %d of %d maps of textures may wait\n", g_waiting, g_maps);
  const uint64_t whole = Second(202);
  uint64_t least = ~0ull;
  int n = 0;
  for (; n < 1500 && InCheck(); ++n) least = (std::min)(least, Frame());
  Say(whole >= 18 && n > 3 && least >= whole / 2 - 1 && least != ~0ull && g_phase.load() == kLvToRun, "empty items check: while a new list is checked, items are left out with the one before");
  if (least < whole / 2 - 1) printf("   at least %llu of %llu in %d frames\n", eiskip::U(least), eiskip::U(whole), n);
  Second(204);
  g_inst[1] = true;
  RunCheck();
  g_inst[1] = false;
  Say(g_dead.load() && Say1("KILLED: the check: another image") && !Say1("another command"), "empty items check: a fault that only the image shows ends the lever at a later list too");
  tslots::g_terrOrig = &DcsTerr;
  LvEnd();
}
// @new: from here on the parts themselves
enum How { kReal, kStill, kFails };
How g_how = kReal;
HRESULT MapAs(ID3D11DeviceContext* c, ID3D11Resource* r, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) {
  return g_how == kStill ? DXGI_ERROR_WAS_STILL_DRAWING : g_how == kFails ? E_FAIL : eiimg::MapNow(c, r, flags, m);
}
bool AnyCompared() {
  return std::any_of(g_site, g_site + g_nSites, [](const Site& s) { return s.compared || s.next || s.comparedView || s.nextView; });
}
void NeverCounted() {
  eiimg::g_map = &MapAs;
  // late or failed, from the start (then no format is known to be copied) or after the control
  for (const How how : {kStill, kFails})
    for (const bool control : {false, true}) {
      Start(210);
      g_how = control ? how : kReal;
      for (int n = 0; n < 400 && InCheck() && g_checkRound < 0 && !control; ++n) Frame();
      g_how = how;
      bool counted = false;
      int frames = 0;
      for (; frames < 1500 && InCheck(); ++frames) Frame(), counted = counted || g_checkMade || AnyCompared();
      const bool good = g_phase.load() == kLvToRun && !g_dead.load() && !counted && !g_checkFull.load() && Lines("its images were not read back") == 2 && Say1("made=0 ") && (how == kFails || frames >= eiimg::kLost);
      g_how = kReal;
      Use(), Frame();
      Say(good && !Frame() && !g_dead.load(), how == kStill ? (control ? "empty items check: images that never come count as nothing, the control's too, and nothing is left out" : "empty items check: ... those of the calls with items left out as well")
                                                        : (control ? "empty items check: a map that fails counts as nothing" : "empty items check: ... after a good control as well"));
    }
  // late, but it comes: only then
  {
    Start(211);
    for (int n = 0; n < 400 && InCheck() && g_checkRound < 0; ++n) Frame();
    g_how = kStill;
    for (int n = 0; n < 100; ++n) Frame();
    const bool none = !g_checkMade && !AnyCompared() && !g_waits.empty() && InCheck() && g_waits.size() <= kWaitsMost;
    g_how = kReal;
    Say(none && RunCheck() && Say1("made=8 ") && Say1("calls_not_used=0"), "empty items check: images a hundred frames late count when they are there, not before");
  }
  // let go while on their way: the mission, the end of the time, the lever's end, a stop
  for (int way = 0; way < 4; ++way) {
    Start(212);
    for (int n = 0; n < 400 && InCheck() && g_checkRound < 0; ++n) Frame();
    g_how = kStill;
    for (int n = 0; n < 40; ++n) Frame();
    const bool waits = !g_waits.empty() && !eiimg::g_jobs.empty();
    if (way == 0) g_dropReq = true;
    if (way == 1) g_clockStands = false, g_checkT0 = __rdtsc() - static_cast<uint64_t>(46 * g_tscUs * 1e6);
    if (way == 2) eiskip::Kill("test");
    if (way == 3) g_phase = kOff, ResetState();
    g_how = kReal;
    uint64_t left = 0;
    for (int n = 0; n < 20; ++n) left += Frame();
    bool good = waits && !g_checkMade && !AnyCompared() && !left;
    if (way != 2) good = good && g_waits.empty() && eiimg::g_jobs.empty() && eiimg::g_strips.empty();
    if (way == 1) good = good && Say1("check cost list=212 given up") && !g_list.load();
    static const char* const what[] = {"empty items check: images on their way when the list goes are of no list after it", "empty items check: ... nor when the check runs out of time",
                                       "empty items check: ... nor when the lever has ended", "empty items check: ... nor after a stop"};
    Say(good, what[way]);
  }
  eiimg::g_map = &eiimg::MapNow;
}
void Dot(uint8_t v) {  // a pixel that no item draws and no command shows, in the image as the making finds it
  const D3D11_BOX b{50, 60, 0, 51, 61, 1};
  const uint8_t px[4] = {v, v, v, v};
  ID3D11Resource* r = nullptr;
  rig::g.rtv[0]->GetResource(&r);
  rig::g.ctx->UpdateSubresource(r, 0, &b, px, 4, 0), r->Release();
}
void Doubt() {
  // an image that differs once: made five times at its next turn, and then not used
  Start(220);
  bool done = false;
  bool inDoubt = false, usedInDoubt = false;
  g_each = [&] {
    if (g_checkRound != 1 || g_callAt) return;
    const bool now = !done && g_make == 1;
    if (now) done = true, Dot(200);
  };
  while (InCheck()) {
    Frame();
    for (int i = 0; i < g_nSites; ++i)
      if (g_site[i].doubt) inDoubt = true, usedInDoubt = usedInDoubt || g_site[i].compared;
  }
  bool good = g_phase.load() == kLvToRun && !g_dead.load() && inDoubt && !usedInDoubt && Lines("its image alone differs") == 1 && Lines("its image differed, and then not again") == 1 && Say1("calls_not_used=1");
  Use(), Frame();
  const uint64_t rest = Frame();
  Say(good && rest && rest < 18, "empty items check: an image that differs once and not again ends nothing, and nothing is left out in that call with this list");
  // DCS's own two differ as well
  Start(221);
  int n = 0;
  g_each = [&] {
    if (g_checkRound < 0 || g_callAt) return;
    Dot(static_cast<uint8_t>(++n));
  };
  RunCheck();
  good = g_phase.load() == kLvToRun && !g_dead.load() && (Say1("DCS's own two calls differ") || Say1("its image alone differs")) && Say1("calls_not_used=1");
  Say(good, "empty items check: ... one that DCS itself changes is no verdict, and that call is not used");
}
// What a list compared stays compared: the next one makes no control again and only the rounds that are missing; and a list the camera has left ends its check at once.
void Behind() {
  g_startPass = rtm::kPGBuffer;  // a pass that is judged, as in flight: a refused call is asked ten times in a round
  eiimg::g_map = &MapAs, g_how = kReal;
  const auto away = [](float x) {
    eilist::CamKey k = Key();
    k.lodZero[0] += x;
    SetCam(k);
  };
  const auto along = [](const eilist::List* l) {  // as Along makes them
    for (eilist::Cam& c : const_cast<eilist::List*>(l)->cams) c.slack = eilist::kOriginSlack;
    return l;
  };
  // nothing in use: the control and two rounds, then the camera is 5 km off
  Start(250), along(g_list.load());
  g_roundsGood = g_heldNone = 0;
  for (int n = 0; n < 1500 && InCheck() && g_checkRound < 2; ++n) Frame();
  const int good0 = g_roundsGood.load();
  const bool control = g_nSites && std::all_of(g_site, g_site + g_nSites, [](const Site& s) { return s.control; });
  const int every = g_checkEvery.load();
  const auto flight = [&](bool on) { g_checkEvery = on ? kCheckEvery : every; };  // the lever's pace: at the tests' the ten times are over before the 30 frames are
  flight(true);
  away(5000);
  int off = 0;
  for (; off < 300 && InCheck(); ++off) Frame();
  bool good = control && good0 == 2 && off >= kLeftFrames && off <= kLeftFrames + 5 && g_phase.load() == kLvWait && !g_list.load() && !g_gaveUp.load() && !g_dead.load() && g_sideDone.exchange(0) == 3 && g_heldNone.load() == 1 &&
              Say1("check ended: the camera has left the way of list 250") && Say1("check cost list=250 left behind");
  if (!good) printf("   %d rounds, control %d, %d frames\n", good0, control, off);
  Say(good, "empty items check: a list whose way the camera has left ends its check within 30 frames, and no pause follows");
  // the next one, here again
  flight(false);
  away(0), g_lines.clear();
  g_checkRounds = (std::max)(1, kRounds - g_roundsGood.load());  // as Phases
  g_next = along(NewList(251));
  Frame();
  g_phase = kCheck, g_started = false;
  uint64_t made = ~0ull;
  for (int n = 0; n < 1500 && InCheck(); ++n) {
    Frame();
    if (g_checkRound >= 0 && made == ~0ull) made = g_cost.made;
  }
  good = made == 0 && g_phase.load() == kLvToRun && Say1("check done phase=1 calls=2 rounds=2") && g_checkFull.load() && g_heldNone.load() == 0 && g_roundsGood.load() == 4;
  if (!good) printf("   control made %llu, %d rounds good\n", eiskip::U(made), g_roundsGood.load());
  Use(), Frame();
  Say(good && Frame() && !g_dead.load(), "empty items check: ... the next list makes no control again and the two rounds that are missing, and is used");
  // beside one in use: that one stays
  const uint64_t whole = Second(252);
  along(g_list.load()), along(g_cand.load());
  const_cast<eilist::List*>(g_list.load())->cams[0].path[0] = 6000;  // its way leads there
  for (int n = 0; n < 3; ++n) Frame();
  flight(true);
  away(5000);
  for (off = 0; off < 300 && InCheck(); ++off) Frame();
  good = off <= kLeftFrames + 5 && g_phase.load() == kLvToRun && g_list.load() && g_list.load()->id == 252 && !g_cand.load() && g_sideDone.exchange(0) == 3;
  Use(), Frame();
  Say(good && Frame() == whole && !g_dead.load(), "empty items check: ... and one in use whose way leads on stays in use");
  // a few frames elsewhere are no leaving
  flight(false);
  Second(254), along(g_cand.load()), along(g_list.load());
  flight(true);
  away(5000);
  for (int n = 0; n < kLeftFrames - 5; ++n) Frame();
  away(0), flight(false);
  const bool goes = RunCheck() && g_list.load()->id == 255;
  Say(goes, "empty items check: ... a camera that is back within 30 frames has left nothing");
  g_heldNone = 0, g_sideDone = 0, g_startPass = g_passIx = -1;
}
void Beside() {
  eiimg::g_map = &MapAs, g_how = kReal;
  // the new one takes over when it is through, not before
  uint64_t whole = Second(230);
  bool old = true;
  for (int n = 0; n < 1500 && InCheck(); ++n) {
    old = old && g_list.load()->id == 230 && g_adopted.load() == 230 && g_cand.load() && g_cand.load()->id == 231;
    Frame();
  }
  bool good = old && g_phase.load() == kLvToRun && g_list.load()->id == 231 && g_adopted.load() == 231 && !g_cand.load() && Say1("check cost list=231 through beside_a_list=1");
  Use(), Frame();
  Say(good && Frame() == whole && !g_dead.load(), "empty items check: the new list takes over once all its calls are through, and leaves out as much");
  // its check runs out of time: the one before stays
  whole = Second(232);
  g_how = kStill;
  for (int n = 0; n < 20; ++n) Frame();
  g_clockStands = false, g_checkT0 = __rdtsc() - static_cast<uint64_t>(46 * g_tscUs * 1e6);
  Frame();
  good = g_phase.load() == kLvToRun && g_list.load() && g_list.load()->id == 232 && !g_cand.load() && g_waits.empty() && Say1("check cost list=233 given up beside_a_list=1") && g_gaveUp.exchange(false);
  g_how = kReal, Use(), Frame();
  Say(good && Frame() == whole && !g_dead.load(), "empty items check: a new list whose check runs out of time goes, the one before stays in use");
  // it was compared nowhere
  whole = Second(234);
  g_how = kFails;
  RunCheck();
  good = g_list.load() && g_list.load()->id == 234 && !g_cand.load() && g_sideDone.exchange(0) == 2 && Say1("list 235 was compared in no call: list 234 stays");
  g_how = kReal, Use(), Frame();
  Say(good && Frame() == whole && !g_dead.load(), "empty items check: a new list that was compared in no call does not take over");
  // a chain the new one does not hold for says nothing of the one before, and the other way round
  whole = Second(236);
  const_cast<eilist::List*>(g_cand.load())->cams.clear();
  uint64_t least = ~0ull;
  for (int n = 0; n < 40; ++n) least = (std::min)(least, Frame());
  Say(least == whole && !g_checkMade && std::none_of(g_site, g_site + g_nSites, [](const Site& s) { return s.next; }), "empty items check: a chain only the list before holds for is used with that, and compares nothing for the new one");
  whole = Second(238);
  const_cast<eilist::List*>(g_list.load())->cams.clear();
  uint64_t most = 0;
  bool through = false;
  for (int n = 0; n < 1500 && InCheck(); ++n) {
    const uint64_t left = Frame();
    if (InCheck()) most = (std::max)(most, left);  // it takes over at the start of the last one
  }
  through = g_phase.load() == kLvToRun && g_list.load()->id == 239;
  Use(), Frame();
  Say(through && !most && Frame() == whole, "empty items check: ... and one only the new list holds for leaves nothing out before that is through");
  eiimg::g_map = &eiimg::MapNow;
}
// A call that cost n shares of a frame is followed by n frames without one.
void Pace() {
  static double shares;
  uint64_t last = 0, least = ~0ull, most = 0;
  g_each = [&] {
    if (g_make != 1) return;  // the second making: a checked call
    if (last && g_callAt) least = (std::min)(least, g_frame - last), most = (std::max)(most, g_frame - last);  // the second call of a round: nothing else is waited for
    last = g_frame;
    const uint64_t t = __rdtsc();
    while (static_cast<double>(__rdtsc() - t) < shares * kPaceMs * g_tscUs * 1000) {}
  };
  const std::function<void()> each = g_each;
  shares = 5, Start(240), g_paceMs = kPaceMs, g_each = each;
  Say(RunCheck() && least >= 5 && least != ~0ull && !Say1("frames_over_half_ms=0 "), "empty items check: a dear call is followed by as many frames without another one as it cost shares of a frame, and the log counts it");
  // ... up to a bound: the thread was away
  shares = 200, last = 0, least = ~0ull, most = 0;
  Start(241), g_paceMs = kPaceMs, g_each = each;
  Say(RunCheck() && least >= kPaceMost && most <= kPaceMost + kWaitsMost * eiimg::kAhead + 4, "empty items check: ... but not more than 16: one the thread was taken away in does not hold the check up");
  if (most > kPaceMost + kWaitsMost * eiimg::kAhead + 4) printf("   %llu to %llu frames\n", eiskip::U(least), eiskip::U(most));
}
// The short look at a chain's blocks says what the walk over them says.
void Good() {
  uint32_t r = 7;
  const auto next = [&] { return r = r * 1664525u + 1013904223u, r >> 8; };
  int wrong = 0, yes = 0;
  for (int n = 0; n < 20000; ++n) {
    std::vector<uint32_t> set(1 + next() % 4), bad(next() % 5), fits(next() % 5), ids(next() % 12);
    for (uint32_t& w : set) w = ~0u ^ (1u << next() % 32);
    for (uint32_t& w : bad) w = 1u << next() % 32;
    for (uint32_t& w : fits) w = next() << 8 ^ next();
    const uint32_t most = 32 * (1 + next() % 5);
    for (uint32_t& b : ids) b = next() % 50 ? next() % most : next() << 8;
    const auto bit = [](const std::vector<uint32_t>& v, uint32_t b) { return b >> 5 < v.size() && v[b >> 5] >> (b & 31) & 1; };
    const bool is = std::all_of(ids.begin(), ids.end(), [&](uint32_t b) { return bit(fits, b) || (bit(set, b) && b >> 5 < bad.size() && !bit(bad, b)); });
    yes += is, wrong += is != eilist::AllGood(set, bad, fits, ids.data(), ids.size());
  }
  Check(!wrong && yes > 1000 && yes < 19000, "empty items list: the short look at a chain's blocks says what a look at each says");
  if (wrong) printf("   %d wrong, %d yes\n", wrong, yes);
}
// The images themselves: each strip is read, the bound holds, and a format whose copies do not show a difference counts for nothing.
void Images() {
  using namespace eiimg;
  eiimg::Clear();
  ID3D11DeviceContext* const c = rig::g.ctx;
  uint64_t f = 1000;
  const auto run = [&](Job* j) {
    for (int n = 0; n < 200 && !j->done; ++n) Present(), Pump(c, ++f, kStripBytes);
    return j->done;
  };
  const auto pair = [&](DXGI_FORMAT fmt, UINT w, UINT h, ptrdiff_t at, uint8_t to) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * Texel(fmt), 0);
    const D3D11_SUBRESOURCE_DATA d{px.data(), w * Texel(fmt), 0};
    Tex* const a = Take(rig::g.dev, DescOf(w, h, fmt, false), true, &d);
    if (at >= 0) px[static_cast<size_t>(at)] = to;
    Tex* const b = Take(rig::g.dev, DescOf(w, h, fmt, false), true, &d);
    return Submit({Pair{a, b, 0, 0}}, {a, b}, f);
  };
  bool good = true;
  const UINT w = 1024, h = 2050;  // 8 MB and two rows: five strips
  const ptrdiff_t size = static_cast<ptrdiff_t>(w) * h * 4;
  for (const ptrdiff_t at : {static_cast<ptrdiff_t>(-1), static_cast<ptrdiff_t>(0), static_cast<ptrdiff_t>(kStripBytes), static_cast<ptrdiff_t>(kStripBytes) - 1, size - 1}) {
    Job* const j = pair(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, at, 1);
    const bool one = run(j) && !j->Blind() && j->rows[0] == (at < 0 ? 0u : 1u) && j->bytes == static_cast<uint64_t>(size);
    good = good && one;
    Drop(j);
  }
  Check(good && g_probe[DXGI_FORMAT_R8G8B8A8_UNORM] == kGood, "empty items images: every row is compared, the first and the last of each strip too");
  // the formats of DCS's targets
  int bad = 0;
  for (const DXGI_FORMAT x : {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                              DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R16G16_FLOAT}) {
    Job* const j = pair(x, 64, 64, static_cast<ptrdiff_t>(64) * 64 * Texel(x) - Texel(x), 1);
    if (!run(j) || j->Blind() || j->rows[0] != 1) ++bad, printf("   format %d: done %d blind %d rows %llu\n", x, j->done, j->Blind(), eiskip::U(j->rows[0]));
    Drop(j);
  }
  Check(!bad, "empty items images: a difference in the last texel is found in each format");
  {
    Job* const j = pair(DXGI_FORMAT_R32G8X24_TYPELESS, 64, 64, 5, 1);
    Check(run(j) && !j->Blind() && !j->rows[0], "empty items images: the unused bits beside a stencil are no difference");
    Drop(j);
  }
  // a copy that D3D drops without a word leaves both staging textures as they were, equal: the probe finds no difference, and the format counts for nothing
  static std::vector<uint8_t> zero;
  zero.assign(1 << 20, 0);
  eiimg::Clear();
  g_map = [](ID3D11DeviceContext* x, ID3D11Resource* r, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) -> HRESULT {
    const HRESULT hr = MapNow(x, r, flags, m);
    if (SUCCEEDED(hr)) m->pData = zero.data();
    return hr;
  };
  Job* j = pair(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 0, 1);
  Check(run(j) && j->Blind() && g_probe[DXGI_FORMAT_R8G8B8A8_UNORM] == kBad, "empty items images: a format whose copies show no difference is never found equal");
  Drop(j);
  g_map = &MapNow;
  eiimg::Clear();
  // the bound
  j = pair(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, -1, 0);
  std::vector<Tex*> have;
  for (int n = 0; n < 40; ++n) {
    g_madeNow = 0;
    if (Tex* const t = Take(rig::g.dev, DescOf(4096, 2048, DXGI_FORMAT_R8G8B8A8_UNORM, false), false)) have.push_back(t);
  }
  g_madeNow = 0;
  const bool bound = eiimg::g_held <= kPoolMost && have.size() == 11;
  for (Tex* t : have) Give(t);
  Tex* const other = Take(rig::g.dev, DescOf(2048, 2048, DXGI_FORMAT_R16G16B16A16_FLOAT, false), false);  // a free one makes room
  const bool room = other && eiimg::g_held <= kPoolMost;
  g_madeNow = kMakeMost;
  const bool share = !Take(rig::g.dev, DescOf(128, 128, DXGI_FORMAT_R8G8B8A8_UNORM, false), false);
  Check(bound && room && share, "empty items images: the textures held stay below the bound, and only so many are made in a frame");
  if (!bound || !room || !share) printf("   %zu held, %llu bytes\n", have.size(), eiskip::U(eiimg::g_held));
  eiimg::Clear();
  Check(!eiimg::g_held && g_pool.empty() && g_jobs.empty() && g_strips.empty(), "empty items images: nothing is held once it is out");
}
// The engine key, a suite's OFF block and a live change take StreamDedupe out before the worker takes the lever out.
void FilterOut() {
  const auto filter = [](bool on) { g_hookFlags.texDedupe = on, texbind::g_attached = on; };
  LvBuild();
  g_learn = true, LvFrame(), g_learn = false;  // the types at the places
  g_next = NewList(270);
  LvFrame(), Checked();
  g_phase = kLvRun;
  const uint64_t run = LvFrame();
  filter(false);
  bool dcs = true;
  size_t calls = 0;
  for (int n = 0; n < 5; ++n) g_noFilterAt = 0, dcs = !LvFrame() && g_calls.size() == kN && dcs, calls = g_calls.size();  // 0: however slow the PC is
  filter(true);
  const uint64_t back = LvFrame();
  printf("     (left out %llu before, %llu after; DCS made all calls %d (%zu of %zu), dead %d, killed %d)\n", run, back, dcs, calls, static_cast<size_t>(kN), g_dead.load(), Say1("KILLED"));
  Check(run && dcs && !g_dead.load() && !Say1("KILLED") && back == run, "empty items lever: while StreamDedupe is out DCS makes every call, and with it back items are left out again");
  // a check on its way goes on, and compares nothing meanwhile
  Start(271);
  for (int n = 0; n < 1500 && InCheck() && g_checkRound < 1; ++n) Frame();
  filter(false);
  const uint64_t made = g_cost.made;
  for (int n = 0; n < 40; ++n) g_noFilterAt = 0, Frame();
  const bool held = g_cost.made == made && InCheck();
  filter(true);
  const bool through = RunCheck();
  Use(), Frame();
  Check(held && through && Frame() && !g_dead.load(), "empty items lever: ... a check waits for it and then comes to its end");
  // it does not come back
  filter(false);
  Frame();
  g_noFilterAt = __rdtsc() - static_cast<uint64_t>((kNoFilterSec + 1) * g_tscUs * 1e6);
  Frame();
  Check(g_dead.load() && Say1("StreamDedupe is off"), "empty items lever: ... and for good without it, it ends for the session");
  filter(true);
}
}  // namespace late
void Late() {
  late::Seen();
  late::NeverCounted(), late::Doubt(), late::Behind(), late::Beside(), late::Pace(), late::Good(), late::FilterOut(), late::Images();
  late::g_each = {}, tslots::g_terrOrig = &DcsTerr;
  LvEnd();
}
}  // namespace eiskiptest
