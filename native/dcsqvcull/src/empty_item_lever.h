// [D3D] EmptyItemSkip=1 (default 0, live; notes/empty-items.md, "The lever"): DCS's terrain item calls whose draws a proof shows empty are left out,
// with the same image. The measurement [RtMeasure] EmptyItemsSkip (empty_item_skip.h) saved 0.9-1.2 ms of render thread a frame parked (round
// 20261221-1400, 0 differences); it needed a list recorded in the same start and the oracle's developer keys. The lever makes its own list:
//
//   record   the oracle's captures (empty_live.h, its hooks in, its lines silent) of every culling chain of a frame, one chain a frame, into memory
//            (empty_count.h LeverJob: the same bytes EmptyItemsCount writes into files), under a new write watch (empty_item_guard.h Begin). Meanwhile
//            the render thread notes the type DCS's table has at each place of the items it sees (a place not seen so is never left out).
//   prove    on this thread, by the code the offline tool uses (empty_item_proof.h MakeList), for [D3D] EmptyItemSkipMove metres around each recorded
//            camera (default 250: 2,100 of the 2,435 items a frame of 25 m on the recordings of round 20261216-2201, 0 wrong draws).
//   check    the render thread takes the list at a frame's start; the first list of a session is checked as the measurement checks (DCS's call made twice,
//            then 4 rounds with items left out, equal to the bit); every later list once more in one round. A call never compared leaves nothing out.
//   run      every frame, as the measurement's blocks with items left out; every left-out place read back one frame in 8.
//   again    recorded anew when most chains are refused because the camera left the cells (or blocks the proof did not know came) and the camera has
//            stood still for 3 s, at most every 20 s; after a mission event (F10, restart) and after the guard's end, once the scene has stood 20 s.
//            "zoom" refusals stand aside and are named in the log by call (pass, shading), not recorded again.
// Ended for the session (KILLED in the log): a count other than 0 or another bucket read back, a read-back lost, a check difference (also other slots
// or a moved late item at a call's end), an unseen class applied behind an item left out (cut), a read fault, a texture request failure, StreamDedupe
// off, a vtable slot taken by another part.
// Not ended: a check that ran out of time (45 s, the control 15 s). It compared nothing that differed; its list goes, nothing is left out, and another
//            one is made after 20 s, then 40, up to 160 s until a check comes through ("check given up" in the log).
// Recordings nothing can be proven from are left out of a list one by one and named with the reason (empty_item_proof.h MakeList); their chains are DCS's
// wherever the guard sees what the proof could not read.
// Not started (one line, asked again every 60 s): a measurement key of the empty items on, StreamDedupe off, ShaderFast or ChainFast off (the oracle
// sees the chains through ShaderFast's Dispatch entry), [Model] PeripheralLodScale on (it writes the level tables the guard watches), TerrainHold,
// another observer of the terrain item slots (the terrain census, the own terrain renderer: they are refused while this holds the slots).
// [TerrainHold] WithSkip (terrain_hold_ride.h) is no other observer: it stands around this one's and counts the items left to DCS.
// [D3D] EmptyItemSkipFlight=1 (default 0, live; notes/empty-items-flight.md): the lever for an aircraft that moves. The recordings stay in memory; every
//            few seconds the list is made again from them for the way ahead (a path from the camera of now along its speed for EmptyItemSkipAhead seconds),
//            each place with the largest radius around that path (25 m to 1 km) up to which the proof holds, and a chain's place is left out only up to it.
//            The first list after a recording is made so at once (the camera is followed while it is recorded), not around the recorded cameras: at 250 m/s
//            those lie kilometres behind (flight of 2026-12-22: every chain refused for "origin"). The first check asks every 4th frame.
//            No standing still: a new recording only when there is none (start, mission event, the guard's end). Each new list is checked as before (one
//            round, a checked call every 2nd frame instead of every 7th).
// [D3D] EmptyItemSkipView=1 (default 0, live; notes/empty-items-view.md): each list also says from which directions its other places could be filled, and
//            the render thread leaves out those the frustum of the chain that has just run does not reach (empty_item_view.h). A head turn needs no new
//            list. The four perspective chains only, within 100 m of the list's camera; what does not hold turns off this part alone.
// Worker thread. Included once from main.cpp (main/features.inc) after empty_item_skip.h, inside its anonymous namespace.
#pragma once

namespace eilever {

struct Keys {
  bool on = false;
  bool flight = false;  // [D3D] EmptyItemSkipFlight
  float ahead = 15;     // [D3D] EmptyItemSkipAhead: seconds of the way ahead a list is proven for
  bool view = false;    // [D3D] EmptyItemSkipView
  float move = 250;
  int logSec = 10;
  std::string refuse;  // a prerequisite that is missing (worker.inc)
};
constexpr double kStillSec = 3, kAgainSec = 20, kSettleSec = 20, kRecordSec = 40, kBeginSec = 10, kRetrySec = 60;
constexpr int kMovedTicks = 3;
constexpr double kBackoff = 30, kBackoffMost = 300, kFlightBackoff = 10, kFlightBackoffMost = 60;  // after recordings without a list; in flight the next place may do
constexpr double kGaveUpSec = 20, kGaveUpMost = 160;  // after a check that ran out of time
constexpr int kFlightEvery = 4;                       // frames between two calls of a flight's first check: with 30 calls it is through within the 15 s ahead
constexpr double kPathEverySec = 3, kPathMost = 8000, kPathRest = 1;  // at most one list along the way a 3 s; the path at most 8 km; slower than 1 m/s: a point
const std::vector<double> kTiers = {25, 50, 100, 250, 500, 1000};    // the radii around the path a place may be proven for
std::unique_ptr<eolive::LeverRec> g_mem;  // flight: the recordings the lists along the way are made from
double g_lastPath = -1e9, g_blockSince = -1;  // flight: since when most chains are refused for blocks the recordings did not have

bool g_started = false, g_rec = false, g_hooks = false, g_checkedOnce = false;
std::string g_saidRefuse;
double g_retryAt = 0, g_nextRecAt = 0, g_recT0 = 0, g_lastRec = -1e9, g_backoff = kBackoff;
std::string g_notYet;  // flight: why the next list waits, said once
double g_notBefore = -1e9, g_gaveUpWait = kGaveUpSec;  // no list before: a check ran out of time
uint64_t g_ids = 0, g_lastFrames = 0, g_recFrame0 = 0;
int g_movedTicks = 0;
bool g_madeView = false;  // the last list was made with the view part asked for
void SayView(const Keys& k, const eitems::Made& m, uint64_t id) {
  if (k.view) Log("empty items lever: list %llu view part: %s%s places=%zu", static_cast<unsigned long long>(id), m.view.On() ? "on" : "none: ", m.view.On() ? "" : m.noView.empty() ? "no place" : m.noView.c_str(), m.view.places.size());
}
void SayLeft(const eitems::Made& m, uint64_t id) {  // the recordings the list stands without
  if (!m.left.empty()) Log("empty items lever: list %llu stands on %zu recordings, without %s", static_cast<unsigned long long>(id), m.used, m.left.substr(0, 1200).c_str());
}
struct Pos {
  double t, p[3];
};
std::vector<Pos> g_pos;  // the camera at the last ticks

// The next try at recordings; each one without a list waits longer.
void Later(const Keys& k, double now) {
  g_nextRecAt = now + (k.flight ? (std::min)(g_backoff, kFlightBackoffMost) : g_backoff);
  g_backoff = (std::min)(g_backoff * 2, k.flight ? kFlightBackoffMost : kBackoffMost);
}
inline double FirstBackoff(const Keys& k) { return k.flight ? kFlightBackoff : kBackoff; }
inline double Now() { return static_cast<double>(GetTickCount64()) / 1000.0; }
bool g_ending = false;  // a call was still inside at the last try: the hooks stay, asked again at the next tick
int g_offWaitMs = 2000;
// False: a render call that leaves items out is still inside. Apply's hook has to stay for it (it owes the call the state of the items left out).
bool Off(const char* why) {
  g_mem.reset();
  if (g_rec) eolive::LeverRecord(0), g_rec = false;
  eiskip::g_leverWantsRec = false, eiskip::g_learn = false;
  if (g_started) {
    if (!eiskip::Stop(g_ending ? g_offWaitMs / 10 : g_offWaitMs)) {
      if (!g_ending) Log("empty items lever: going off, a render call is still inside: its hooks stay until it is out");
      g_ending = true;
      return false;
    }
    thold::Unhook();
    eiguard::Uninstall(200);
    Log("empty items lever: off%s%s", why ? ": " : "", why ? why : "");
  }
  g_started = g_hooks = g_checkedOnce = g_ending = false;
  g_pos.clear(), g_movedTicks = 0, g_lastPath = -1e9, g_blockSince = -1, g_notBefore = -1e9, g_gaveUpWait = kGaveUpSec;
  return true;
}
// From now on recordings into memory, under a new watch; the list in use goes at the next frame.
void Record(const Keys& k, double now) {
  eiskip::g_dropReq = true;
  g_mem.reset();
  if (const std::string why = eolive::LeverRecord(1); !why.empty()) {
    Log("empty items lever: no recordings: %s", why.c_str());
    return Later(k, now);
  }
  eiskip::g_leverWantsRec = true, eiskip::g_learn = true;
  g_rec = true, g_recT0 = now, g_lastRec = now, g_recFrame0 = perfgov::g_frames.load();
}
// Every chain of the last frame has a recording, or drew nothing since the watch began.
bool Complete() {
  const int chains = eolive::g_chainsLast;
  if (chains <= 0) return false;
  for (int i = 0; i < chains && i < eolive::kCountChains; ++i) {
    auto it = eolive::g_countDone.find(i);
    if ((it == eolive::g_countDone.end() || it->second < 1) && !eolive::g_countNoDraw[i].load()) return false;
  }
  return true;
}
void Track(double now);
bool Along(const Keys& k, double now);
void Prove(const Keys& k, double now) {
  eiskip::g_leverWantsRec = false, eiskip::g_learn = false;
  eolive::LeverRec rec = std::move(eolive::g_leverRec);
  const uint32_t watch = eolive::g_countWatch;
  eolive::LeverRecord(0);  // the watch stands; only the recordings end
  g_rec = false;
  rec.watch = watch;
  if (k.flight && !rec.ch.empty()) {  // the way ahead from here; the recorded cameras are behind
    g_mem = std::make_unique<eolive::LeverRec>(std::move(rec));
    Track(now);
    Along(k, now);
    return;
  }
  const auto t0 = std::chrono::steady_clock::now();
  eitems::Made m;
  std::string why = rec.ch.empty() ? "no recording" : eitems::MakeList(rec.s, rec.ch, m, k.move, nullptr, k.view);
  g_madeView = k.view;
  auto l = std::make_unique<eilist::List>();
  if (why.empty())
    if (const char* w = eitems::ListOf(m, *l)) why = w;
  if (why.empty() && (l->gen != watch || eiguard::g_gen.load() != watch)) why = "another watch began meanwhile";
  if (why.empty() && !eiguard::Broken().empty()) why = "the guard ended: " + eiguard::Broken();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!why.empty()) {
    Log("empty items lever: no list from %zu recordings (failed %llu, no layout %llu): %s", rec.ch.size(), static_cast<unsigned long long>(rec.failed),
        static_cast<unsigned long long>(rec.noLayout), why.c_str());
    return Later(k, now);
  }
  l->id = ++g_ids;
  std::string chains;
  for (const auto& c : rec.ch) chains += (chains.empty() ? "" : ",") + std::to_string(c->chain);
  Log("empty items lever: list %llu made in %.0f ms: places=%u proven=%u cams=%zu move=%.0f recordings=%zu (chains %s) failed=%llu", static_cast<unsigned long long>(l->id), ms, l->places,
      l->proven, l->cams.size(), l->move, rec.ch.size(), chains.c_str(), static_cast<unsigned long long>(rec.failed));
  SayLeft(m, l->id);
  SayView(k, m, l->id);
  delete eiskip::g_next.exchange(l.release());
  g_backoff = kBackoff;
}
// The camera's place in the world (origin + lodZeroPos) at the last ticks.
void Track(double now) {
  eoracle::Cam c;
  if (eiguard::CamNow(c)) {
    Pos p{now, {}};
    for (int i = 0; i < 3; ++i) p.p[i] = static_cast<double>(c.origin[i]) + c.lodZero[i];
    if (g_pos.empty() || now > g_pos.back().t) g_pos.push_back(p);
  }
  while (!g_pos.empty() && now - g_pos.front().t > kStillSec + 1.5) g_pos.erase(g_pos.begin());
}
// Flight: is a list for the way ahead due? The one in use has a path from a camera of then; it is made again when the camera has left 50 m of it, has
// gone half of it, or the origin moved, at most every kPathEverySec.
bool PathDue(const eilist::List* inUse, double now) {
  if (!g_mem || now - g_lastPath < kPathEverySec) return false;
  if (!inUse || inUse->cams.empty()) return true;
  eoracle::Cam c;
  if (!eiguard::CamNow(c)) return false;
  const eilist::Cam& a = inUse->cams[0];  // all cameras of a list along a path share it
  eilist::CamKey here;
  memcpy(here.lodZero, c.lodZero, 12), memcpy(here.origin, c.origin, 12);
  if (!(eilist::CamDist(here, a) <= kTiers[1])) return true;  // also another origin than the list allows
  double dd = 0, pd = 0;
  for (int i = 0; i < 3; ++i)
    dd += static_cast<double>(a.path[i]) * a.path[i], pd += (static_cast<double>(c.lodZero[i]) + (static_cast<double>(c.origin[i]) - a.k.origin[i]) - a.k.lodZero[i]) * a.path[i];
  return dd > 0 && pd > 0.5 * dd;
}
// Flight: a list for the way ahead from the recordings in memory. The speed from the camera's places of the last seconds. False: none was made.
bool Along(const Keys& k, double now) {
  g_lastPath = now;
  eoracle::Cam c;
  const auto soon = [&](const char* why) {  // asked again at the next tick
    g_lastPath = now - kPathEverySec;
    if (g_notYet != why) Log("empty items lever: no list along the way yet: %s", why);
    g_notYet = why;
    return false;
  };
  if (!g_mem) return false;
  if (!eiguard::CamNow(c)) return soon("no camera");
  if (g_pos.size() < 2) return soon("the camera's speed is not known");
  const Pos& b = g_pos.back();
  size_t i0 = 0;  // the speed of the last 1.5 s: a turn shows sooner
  while (i0 + 1 < g_pos.size() && b.t - g_pos[i0 + 1].t >= 1.5) ++i0;
  const Pos& a = g_pos[i0];
  const double dt = b.t - a.t;
  if (!(dt >= 0.5)) return soon("the camera's speed is not known");
  eitems::Path p;
  memcpy(p.origin, c.origin, 12), memcpy(p.lodZero, c.lodZero, 12);
  double len = 0;
  for (int i = 0; i < 3; ++i) p.seg[i] = (b.p[i] - a.p[i]) / dt * static_cast<double>(k.ahead), len += p.seg[i] * p.seg[i];
  len = std::sqrt(len);
  const double speed = len / (std::max)(static_cast<double>(k.ahead), 1e-3);
  if (!std::isfinite(len) || speed < kPathRest) p.seg[0] = p.seg[1] = p.seg[2] = 0, len = 0;
  else if (len > kPathMost)
    for (double& x : p.seg) x *= kPathMost / len;
  p.tiers = kTiers;
  const uint32_t watch = g_mem->watch;
  const auto t0 = std::chrono::steady_clock::now();
  eitems::Made m;
  std::string why = eitems::MakeList(g_mem->s, g_mem->ch, m, k.move, &p, k.view);
  g_madeView = k.view;
  auto l = std::make_unique<eilist::List>();
  if (why.empty())
    if (const char* w = eitems::ListOf(m, *l)) why = w;
  if (why.empty() && (l->gen != watch || eiguard::g_gen.load() != watch)) why = "another watch began meanwhile";
  if (why.empty() && !eiguard::Broken().empty()) why = "the guard ended: " + eiguard::Broken();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!why.empty()) {
    Log("empty items lever: no list along the way: %s", why.substr(0, 1500).c_str());
    if (!eiskip::g_list.load() && !eiskip::g_next.load()) g_mem.reset(), Later(k, now);  // the same recordings would say the same: new ones, from another place
    return false;
  }
  g_backoff = kFlightBackoff, g_notYet.clear();
  uint32_t per[16] = {};
  for (const auto& e : l->bucketReach)
    for (size_t i = 0; i < kTiers.size(); ++i) per[i] += e.second == static_cast<float>(kTiers[i]);
  l->id = ++g_ids;
  Log("empty items lever: list %llu along the way made in %.0f ms: speed=%.0f m/s path=%.0f m proven=%u by reach 25/50/100/250/500/1000 m: %u/%u/%u/%u/%u/%u", static_cast<unsigned long long>(l->id), ms, speed, len,
      l->proven, per[0], per[1], per[2], per[3], per[4], per[5]);
  if (!std::exchange(g_mem->said, true)) SayLeft(m, l->id);
  SayView(k, m, l->id);
  delete eiskip::g_next.exchange(l.release());
  return true;
}
// Has the camera left the list's cells while it stands still now? Then a new list holds.
bool Moved(const Keys& k, double now) {
  const uint64_t all = eiskip::c_chainsAll.exchange(0), moved = eiskip::c_chainsMoved.exchange(0);
  eiskip::c_chainsOk.exchange(0);
  g_movedTicks = all && moved * 2 > all ? g_movedTicks + 1 : 0;
  eoracle::Cam c;
  if (eiguard::CamNow(c)) {
    Pos p{now, {}};
    for (int i = 0; i < 3; ++i) p.p[i] = static_cast<double>(c.origin[i]) + c.lodZero[i];
    g_pos.push_back(p);
  }
  while (!g_pos.empty() && now - g_pos.front().t > kStillSec + 1.5) g_pos.erase(g_pos.begin());
  if (g_movedTicks < kMovedTicks || g_pos.size() < 3 || now - g_pos.front().t < kStillSec || now - g_lastRec < kAgainSec) return false;
  double most = 0;
  for (const Pos& p : g_pos) {
    double d = 0;
    for (int i = 0; i < 3; ++i) d += (p.p[i] - g_pos.back().p[i]) * (p.p[i] - g_pos.back().p[i]);
    most = (std::max)(most, std::sqrt(d));
  }
  return most < k.move / 4;  // the next cells hold for a while
}
void Tick(const Keys& k, double tscHz) {
  const double now = Now();
  if (g_ending && !Off(nullptr)) return;
  if (!k.on || !k.refuse.empty()) {
    if (g_started || g_rec) Off(k.on ? k.refuse.c_str() : nullptr);
    if (k.on && k.refuse != g_saidRefuse) Log("empty items lever: not started: %s", k.refuse.c_str());
    g_saidRefuse = k.on ? k.refuse : "";
    return;
  }
  g_saidRefuse.clear();
  eiskip::g_leverLogSec = k.logSec;
  if (eiskip::g_dead.load()) {
    eiskip::Print();
    if (g_started) Off("ended for this session (the line KILLED says why)");
    return;
  }
  if (!g_started) {
    if (now < g_retryAt) return;
    const std::string why = eiskip::StartLever(tscHz);
    if (!why.empty()) {
      eiskip::Stop(2000);
      g_retryAt = now + kRetrySec;
      Log("empty items lever: not started: %s", why.c_str());
      return;
    }
    g_started = true, g_nextRecAt = now + 5, g_backoff = FirstBackoff(k);
    Log("empty items lever: on, move=%.0f m flight=%d ahead=%.0f s view=%d build=%s", k.move, k.flight ? 1 : 0, static_cast<double>(k.ahead), k.view ? 1 : 0, DCSQV_COMMIT);  // flight=: the readout of a flight test (specs/emptyskip_flight_20261221.json)
  }
  eiskip::g_viewWanted = k.view;
  eiskip::Print();
  if (eiskip::g_inHook.load() == 0) eiskip::FreeRetired();  // taken out of use at a frame's start: no hook holds them now
  using namespace eiskip;
  if (tslots::Gone() || thold::GoneOwn()) {  // not a defect: out, and in again when a mission has loaded the terrain (flight of 2026-12-22: it stayed off)
    Off("DCS unloaded the terrain (the mission was left); in again with the next one");
    g_retryAt = now + kRetrySec;
    return;
  }
  const int ph = g_phase.load();
  if (ph != kLvWait && !thold::HeldOwn()) return Kill("a vtable slot was taken by another part: DCS's Apply or draws");
  if (tslots::Installed() && !tslots::Held()) return Kill("a vtable slot was taken by another part: the terrain item calls");
  if (ph == kWaitCheck) {  // a list was taken: the check's hooks in, then the check
    const std::string why = g_checkHooks();
    if (!why.empty()) return Kill(("the check could not be hooked: " + why).c_str());
    g_hooks = true, g_checkRounds = g_checkedOnce ? 1 : kRounds;
    g_checkEvery = k.flight ? (g_checkedOnce ? 2 : kFlightEvery) : kCheckEvery;  // flight: lists come every few seconds
    Go(kWaitCheck, g_checkedOnce ? kCheck2 : kCheck);
  } else if (ph == kLvToRun) {  // the check is through: the draws' hooks go out, Apply's stays (late items, cut)
    if (g_checkFull.load()) g_checkedOnce = true;  // the four rounds compared something each; else the next list has them all again
    g_gaveUpWait = kGaveUpSec;
    thold::Unhook(1);
    Sleep(20);
    Go(kLvToRun, kLvRun);
  } else if (ph == kLvWait && g_hooks && g_inHook.load() == 0) {
    thold::Unhook(), g_hooks = false;
  }
  if (g_gaveUp.exchange(false)) {
    g_notBefore = now + g_gaveUpWait, g_nextRecAt = (std::max)(g_nextRecAt, g_notBefore);
    Log("empty items lever: the check of a list ran out of time (no difference was seen): the next list in %.0f s at the earliest", g_gaveUpWait);
    g_gaveUpWait = (std::min)(g_gaveUpWait * 2, kGaveUpMost);
  }
  const bool mission = g_leverMission.exchange(false);
  if (mission) {
    g_mem.reset();
    if (g_rec) eolive::LeverRecord(0), g_rec = false, g_leverWantsRec = false, g_learn = false;
    g_nextRecAt = now + kSettleSec, g_pos.clear(), g_movedTicks = 0;
    Log("empty items lever: a mission event: the list goes, recordings again in %.0f s", kSettleSec);
  }
  const bool frames = perfgov::g_frames.load() != g_lastFrames && eolive::g_chainsLast > 0;
  g_lastFrames = perfgov::g_frames.load();
  if (g_rec) {
    if (k.flight) Track(now);  // the first list is for the way ahead: the speed is known when the recordings are
    if (!eolive::LeverBegun()) {
      if (now - g_recT0 > kBeginSec) eolive::LeverRecord(0), g_rec = false, g_leverWantsRec = false, g_learn = false, g_nextRecAt = now + g_backoff;
      return;
    }
    if (!eiguard::Broken().empty()) {
      Log("empty items lever: recordings ended: the guard ended: %s", eiguard::Broken().c_str());
      eolive::LeverRecord(0), g_rec = false, g_leverWantsRec = false, g_learn = false, g_nextRecAt = now + kSettleSec;
      return;
    }
    if ((Complete() && perfgov::g_frames.load() > g_recFrame0 + 60) || (now - g_recT0 > kRecordSec && !eolive::g_leverRec.ch.empty())) Prove(k, now);
    else if (now - g_recT0 > kRecordSec) {
      Log("empty items lever: no recording in %.0f s (failed %llu, no layout %llu)", kRecordSec, static_cast<unsigned long long>(eolive::g_leverRec.failed), static_cast<unsigned long long>(eolive::g_leverRec.noLayout));
      eolive::LeverRecord(0), g_rec = false, g_leverWantsRec = false, g_learn = false, Later(k, now);
    }
    return;
  }
  const eilist::List* inUse = g_list.load();
  if (inUse) eiguard::Judge(*inUse);
  const bool listed = inUse || g_next.load();
  if ((listed || g_mem) && !eiguard::Broken().empty()) {  // what the proof read may have changed unseen: the list goes, the scene is recorded again
    g_mem.reset();
    Log("empty items lever: the list goes: the guard ended: %s", eiguard::Broken().c_str());
    g_dropReq = true, g_nextRecAt = now + kSettleSec;
    return;
  }
  if (!frames || mission) return;
  const bool wantView = k.view && !g_madeView && inUse && ph == kLvRun && !g_next.load();  // switched on later: the list has no view part yet
  if (k.flight) {
    Track(now);
    if (wantView && g_mem) return static_cast<void>(Along(k, now));
    // blocks the recordings did not have (or that DCS rewrote and the guard could not judge): most chains refused for 5 s, recorded again
    const uint64_t all = eiskip::c_chainsAll.exchange(0), blk = eiskip::c_chainsBlock.exchange(0);
    eiskip::c_chainsMoved.exchange(0), eiskip::c_chainsOk.exchange(0);
    g_blockSince = all && blk * 2 > all ? (g_blockSince < 0 ? now : g_blockSince) : (all ? -1 : g_blockSince);
    if (inUse && ph == kLvRun && g_blockSince >= 0 && now - g_blockSince >= 5 && now - g_lastRec >= kAgainSec) {
      Log("empty items lever: most chains list blocks the recordings did not have: recorded again");
      g_blockSince = -1;
      return Record(k, now);
    }
    if (now < g_notBefore) return;
    if (g_mem && (ph == kLvRun || ph == kLvWait) && !g_next.load() && PathDue(inUse, now)) return static_cast<void>(Along(k, now));
    if (!listed && !g_mem && now >= g_nextRecAt) Record(k, now);
    return;
  }
  if (wantView && now - g_lastRec >= kAgainSec) return Record(k, now);
  if ((!listed && now >= g_nextRecAt) || (inUse && ph == kLvRun && Moved(k, now))) Record(k, now);
}
void Shutdown() {
  for (int i = 0; i < 3 && !Off(nullptr); ++i) Sleep(100);
}

}  // namespace eilever
