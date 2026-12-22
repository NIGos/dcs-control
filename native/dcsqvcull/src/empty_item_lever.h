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
//            The images are read back some frames later, without a wait (empty_item_image.h); a call counts as compared only when they were read.
//            A later list is checked beside the one in use, which goes on leaving items out by its own proof, and takes its place when all calls were
//            asked; one that was compared in no call, or whose check ran out of time, goes and the one before stays (one line "check cost" a list).
//   run      every frame, as the measurement's blocks with items left out; every left-out place read back one frame in 8.
//   again    recorded anew when most chains are refused because the camera left the cells (or blocks the proof did not know came) and the camera has
//            stood still for 3 s, at most every 20 s; after a mission event (F10, restart) and after the guard's end, once the scene has stood 20 s.
//            "zoom" refusals stand aside and are named in the log by call (pass, shading), not recorded again.
// Ended for the session (KILLED in the log): a count other than 0 or another bucket read back, a read-back lost, a check difference while DCS's own
// calls beside it are equal (also other slots or a moved late item at a call's end), an unseen class applied behind an item left out (cut) though all that the reading rested on still stands, a read fault, a texture request failure, StreamDedupe
// off, a vtable slot taken by another part.
//            A fault of the judge's thread, or of the engine's worker: contained (exit_guard.h), the lever is off for the session.
// Not ended: a call that differs while DCS's own calls differ too (it streams textures all the time): asked again, 16 times at most, then DCS's for this list; one whose targets or
//            commands cannot be read: the same at once. A cut because DCS unloaded the item in between: that call is DCS's for the session.
// Not ended: a check that ran out of time (45 s, the control 15 s). It compared nothing that differed; its list goes (without one before it nothing
//            is left out), and another one is made after 20 s, then 40, up to 160 s until a check comes through ("check given up" in the log).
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
//            No standing still: a new recording under a new watch only when there is none (start, mission event, the guard's end). Each new list is checked
//            as before (one round, a checked call every 2nd frame instead of every 7th).
//            DCS streams terrain in all the time at speed. Each list along the way takes over what DCS wrote into the blocks since the recordings
//            (empty_item_guard.h Marked), and a block written while a list is in use is judged at once by a thread of its own (JudgeLoop): the places it could
//            fill go back to DCS, no further than up to the reach they are still proven for, and its chain stays usable. When chains are refused for
//            something the recordings do not know (a zoom, another producer's objects, a block nobody knows whole), every chain is recorded once more
//            beside the list in use (More), and the next list along the way is made from those.
//            While recordings are made and between a list and its check the worker looks every 50 ms (Fast), not once a second.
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
  bool split = false;   // [RtMeasure] EmptyItemSkipSplit
  std::string refuse;  // a prerequisite that is missing (worker.inc)
};
constexpr double kStillSec = 3, kAgainSec = 20, kSettleSec = 20, kRecordSec = 40, kBeginSec = 10, kRetrySec = 60;
constexpr int kMovedTicks = 3;
constexpr double kBackoff = 30, kBackoffMost = 300, kFlightBackoff = 10, kFlightBackoffMost = 60;  // after recordings without a list; in flight the next place may do
constexpr double kGaveUpSec = 20, kGaveUpMost = 160;  // after a check that ran out of time
constexpr int kFlightEvery = 4;                       // frames between two calls of a flight's first check: with 30 calls it is through within the 15 s ahead
constexpr double kMoreAfterSec = 1, kMoreSec = 15, kMoreAgainSec = 5, kMoreAgainMost = 60;  // flight: refused so long, recordings beside the list; given up after; the next ones at the earliest (twice as long each time one did not help)
constexpr double kEnoughSec = 8;  // flight: recordings of some chains only are used after so long; what is missing is recorded beside the list
constexpr int kOffPath = 3;       // flight: a list along the way is made anew when the camera has left this tier of its path (250 m: 97-99 % of the items of 25 m on the recordings)
constexpr double kPathEverySec = 3, kPathMost = 8000, kPathRest = 1;  // at most one list along the way a 3 s; the path at most 8 km; slower than 1 m/s: a point
const std::vector<double> kTiers = {25, 50, 100, 250, 500, 1000};    // the radii around the path a place may be proven for
std::unique_ptr<eolive::LeverRec> g_mem;  // flight: the recordings the lists along the way are made from
double g_lastPath = -1e9, g_refusedSince = -1;  // flight: since when chains are refused for something the recordings did not have
bool g_more = false;            // flight: recordings are made beside the list in use
double g_moreT0 = 0, g_moreNext = -1e9, g_moreWait = kMoreAgainSec, g_lastSays = 0;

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
// The judge: a block DCS writes is judged against the list in use before DCS's next chains list it, not at the worker's next look. The lists are freed under
// the same lock (FreeLists), so the one it reads stays.
std::mutex g_judgeMu;
std::atomic<DWORD> g_judgeMuBy{0};  // who holds it: a fault skips the destructors
struct JudgeLock {
  JudgeLock() { g_judgeMu.lock(), g_judgeMuBy = GetCurrentThreadId(); }
  ~JudgeLock() { g_judgeMuBy = 0, g_judgeMu.unlock(); }
};
HANDLE g_judgeThread = nullptr;
std::atomic<bool> g_judgeRun{false};
std::atomic<uint64_t> g_judgeUs{0};
DWORD WINAPI JudgeLoop(void*) {
  const HANDLE ev = eiguard::g_judgeEv.load();
  while (g_judgeRun.load()) {
    WaitForSingleObject(ev, 200);
    for (bool more = true; more && g_judgeRun.load();) {
      LARGE_INTEGER a, b, f;
      QueryPerformanceCounter(&a);
      {
        const JudgeLock lock;
        more = false;
        for (const eilist::List* const l : {eiskip::g_list.load(), eiskip::g_cand.load()}) more = (l && eiguard::Judge(*l, 16)) || more;  // a few at a time: a new list waits for this lock
      }
      QueryPerformanceCounter(&b), QueryPerformanceFrequency(&f);
      g_judgeUs.fetch_add(static_cast<uint64_t>((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart), std::memory_order_relaxed);
    }
  }
  return 0;
}
// On the thread that a fault ends, before its line is logged: nothing is left out from here on, whatever it had judged or not, and its locks are given back.
void Died() {
  eiskip::g_dead = true;
  eiguard::LetGo();
  if (g_judgeMuBy.load() == GetCurrentThreadId()) g_judgeMuBy = 0, g_judgeMu.unlock();
}
DWORD WINAPI JudgeBody(void* p) {
  DWORD r = 1;
  __try {
    r = JudgeLoop(p);  // no return in here: AbnormalTermination() is true for one, and each stop read as a fault (round 20261222-1436)
  } __finally {
    if (AbnormalTermination()) {
      if (!eiskip::g_dead.load()) eiskip::Kill("the thread that judges DCS's new blocks died (the exception is in the log)");
      Died();
    }
  }
  return r;
}
// The engine's worker died (worker.inc OnPayloadThreadFault, on that thread): no list is made, judged or freed any more, and nobody prints the lever's lines.
// Flags, and the locks it held; the hooks stay in and pass on, as when DCS closes.
void WorkerDied() {
  const bool on = g_started && !eiskip::g_dead.load();
  Died();
  g_judgeRun = false;
  eiskip::Quiesce();
  if (on) Log("empty items skip: KILLED: the engine's worker thread died");
}
void JudgeStart() {
  if (g_judgeThread) return;
  if (!eiguard::g_judgeEv.load()) eiguard::g_judgeEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // kept: a hook may still set it
  g_judgeRun = true;
  if (eiguard::g_judgeEv.load()) g_judgeThread = CreateThread(nullptr, 0, qvexit::Thread<JudgeBody>, nullptr, 0, nullptr);
  if (!g_judgeThread) g_judgeRun = false, Log("empty items lever: no judge thread: new blocks are judged by the worker");
}
void JudgeStop() {
  g_judgeRun = false;
  if (!g_judgeThread) return;
  SetEvent(eiguard::g_judgeEv.load());
  WaitForSingleObject(g_judgeThread, INFINITE);
  CloseHandle(g_judgeThread), g_judgeThread = nullptr;
}
void FreeLists() {
  const JudgeLock lock;
  if (eiskip::g_inHook.load() == 0) eiskip::FreeRetired();  // taken out of use at a frame's start: no hook holds them now
}
void EndRecording() {
  eolive::LeverRecord(0), g_rec = g_more = false;
  eiskip::g_leverWantsRec = false, eiskip::g_learn = false;
}
inline double FirstBackoff(const Keys& k) { return k.flight ? kFlightBackoff : kBackoff; }
inline double Now() { return static_cast<double>(GetTickCount64()) / 1000.0; }
bool g_ending = false;  // a call was still inside at the last try: the hooks stay, asked again at the next tick
int g_offWaitMs = 2000;
// False: a render call that leaves items out is still inside. Apply's hook has to stay for it (it owes the call the state of the items left out).
bool Off(const char* why) {
  JudgeStop();
  g_mem.reset();
  if (g_rec || g_more) EndRecording();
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
  g_pos.clear(), g_movedTicks = 0, g_lastPath = -1e9, g_refusedSince = -1, g_moreNext = -1e9, g_moreWait = kMoreAgainSec, g_notBefore = -1e9, g_gaveUpWait = kGaveUpSec;
  return true;
}
// From now on recordings into memory, under a new watch; the list in use goes at the next frame.
void Record(const Keys& k, double now) {
  eiskip::g_dropReq = true;
  g_mem.reset(), g_more = false;
  if (const std::string why = eolive::LeverRecord(1); !why.empty()) {
    Log("empty items lever: no recordings: %s", why.c_str());
    return Later(k, now);
  }
  eiskip::g_leverWantsRec = true, eiskip::g_learn = true, eiskip::g_quiet = false;
  g_lastSays = now;
  g_rec = true, g_recT0 = now, g_lastRec = now, g_recFrame0 = perfgov::g_frames.load();
}
// Every chain of the last frame has a recording, or drew nothing since the watch began.
bool Complete() {
  const int chains = eolive::g_chainsLast;
  if (chains <= 0) return false;
  bool one = false;
  for (int i = 0; i < chains && i < eolive::kCountChains; ++i) {
    auto it = eolive::g_countDone.find(i);
    const bool have = it != eolive::g_countDone.end() && it->second > 0;
    one = one || have;
    if (!have && eolive::g_countNoDraw[i].load() < eolive::kNoDrawSure && eolive::g_noBlocks[i].load() < eolive::kNoBlocksSure) return false;
  }
  return one;
}
// Flight: the recordings beside the list in use are there (or their time is over): the lists along the way are made from them from now on. Their chains were
// drawn with items left out, so the places of the recordings before stay known; what those had of the blocks is DCS's again where it was not written to since.
void MoreDone(double now, const char* how) {
  auto rec = std::make_unique<eolive::LeverRec>(std::move(eolive::g_leverRec));
  const std::string says = eolive::LeverSays();
  const bool all = Complete();
  EndRecording();
  g_moreNext = now + g_moreWait, g_moreWait = (std::min)(g_moreWait * 2, kMoreAgainMost);
  if (!g_mem || rec->ch.empty() || !all) return Log("empty items lever: recordings beside the list ended without a use (%s) after %.1f s: %s", how, now - g_moreT0, says.c_str());
  rec->watch = g_mem->watch;
  rec->places = std::move(g_mem->places);
  for (const auto& c : g_mem->ch)
    for (const eitems::Draw& d : c->draws)
      if (d.off % 32 == 0) rec->places.emplace(d.off / 4, d.bucket);
  {  // every block written to under this watch is news; one of which DCS's writes did not tell all is as these recordings have it, if not written to since
    const size_t mark = eolive::g_moreMark.load();
    std::unordered_map<uint32_t, eiguard::New> all, since;
    eiguard::Marked(0, all), eiguard::Marked(mark, since);
    for (const auto& e : all) {
      const eiguard::New& x = e.second;
      const bool whole = x.entry && (!x.blk.count || (x.w && x.w->size() >= (std::min)(x.blk.count, 128u) * 8ull));
      const bool theirs = !whole && !since.count(e.first);
      rec->news[e.first] = eitems::NewBlock{x.blk, x.w, x.entry, x.entryW && !theirs, x.instW && !theirs, x.ver};
    }
    rec->newsAt = mark;  // Along takes the writes behind that once more, with the later ones
  }
  g_mem = std::move(rec);
  g_lastPath = -1e9;  // the next list at once
  Log("empty items lever: recorded once more beside the list in %.1f s: %s", now - g_moreT0, says.c_str());
}
void Track(double now);
bool Along(const Keys& k, double now);
void Prove(const Keys& k, double now) {
  eiskip::g_leverWantsRec = false, eiskip::g_learn = false;
  const std::string says = eolive::LeverSays();
  eolive::LeverRec rec = std::move(eolive::g_leverRec);
  const uint32_t watch = eolive::g_countWatch;
  EndRecording();  // the watch stands; only the recordings end
  Log("empty items lever: recorded in %.1f s: %s", now - g_recT0, says.c_str());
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
// Flight: is a list for the way ahead due? The one in use has a path from a camera of then; it is made again when the camera has left 250 m of it (kOffPath), has
// gone half of it, or the origin moved, at most every kPathEverySec.
bool PathDue(const eilist::List* inUse, double now) {
  if (!g_mem || now - g_lastPath < kPathEverySec) return false;
  if (!inUse || inUse->cams.empty()) return true;
  eoracle::Cam c;
  if (!eiguard::CamNow(c)) return false;
  const eilist::Cam& a = inUse->cams[0];  // all cameras of a list along a path share it
  eilist::CamKey here;
  memcpy(here.lodZero, c.lodZero, 12), memcpy(here.origin, c.origin, 12);
  if (!(eilist::CamDist(here, a) <= kTiers[kOffPath])) return true;  // also another origin than the list allows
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
  {  // what DCS wrote into the blocks since the last list
    std::unordered_map<uint32_t, eiguard::New> marked;
    g_mem->newsAt = eiguard::Marked(g_mem->newsAt, marked);
    for (auto& e : marked) g_mem->news[e.first] = eitems::NewBlock{e.second.blk, e.second.w, e.second.entry, e.second.entryW, e.second.instW, e.second.ver};
  }
  p.news = &g_mem->news, p.places = &g_mem->places;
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
  l->lower = true, l->tiers.assign(kTiers.begin(), kTiers.end()), l->markAt = g_mem->newsAt;
  if (!l->newFits) l->newFits = std::make_shared<const std::vector<uint32_t>>();
  g_backoff = kFlightBackoff, g_notYet.clear();
  uint32_t per[16] = {};
  for (const auto& e : l->bucketReach)
    for (size_t i = 0; i < kTiers.size(); ++i) per[i] += e.second == static_cast<float>(kTiers[i]);
  l->id = ++g_ids;
  Log("empty items lever: list %llu along the way made in %.0f ms: speed=%.0f m/s path=%.0f m proven=%u by reach 25/50/100/250/500/1000 m: %u/%u/%u/%u/%u/%u", static_cast<unsigned long long>(l->id), ms, speed, len,
      l->proven, per[0], per[1], per[2], per[3], per[4], per[5]);
  Log("empty items lever: list %llu blocks=%zu written_since=%zu not_whole=%zu cams=%zu recordings=%zu judge_ms=%.1f", static_cast<unsigned long long>(l->id), m.blocks, m.newIn, m.newOut, l->cams.size(), m.used, g_judgeUs.exchange(0) / 1000.0);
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
// The steps between a list and its check, and between the check and the run. False: the lever has ended.
bool Phases(const Keys& k) {
  using namespace eiskip;
  const int ph = g_phase.load();
  if (ph != kLvWait && !thold::HeldOwn()) return Kill("a vtable slot was taken by another part: DCS's Apply or draws"), false;
  if (tslots::Installed() && !tslots::Held()) return Kill("a vtable slot was taken by another part: the terrain item calls"), false;
  if (ph == kWaitCheck) {  // a list was taken: the check's hooks in, then the check
    const std::string why = g_checkHooks();
    if (!why.empty()) return Kill(("the check could not be hooked: " + why).c_str()), false;
    g_hooks = true, g_checkRounds = g_checkedOnce ? 1 : kRounds;
    g_checkEvery = k.flight ? (g_checkedOnce ? 2 : kFlightEvery) : kCheckEvery;  // flight: lists come every few seconds
    Go(kWaitCheck, g_checkedOnce ? kCheck2 : kCheck);
  } else if (ph == kLvToRun) {  // the check is through: the draws' hooks go out, Apply's stays (late items, cut)
    if (g_checkFull.load()) g_checkedOnce = true;  // the four rounds compared something each; else the next list has them all again
    if (!g_gaveUp.load()) g_gaveUpWait = kGaveUpSec;  // else the list before runs on, and the one checked was given up
    thold::Unhook(1);
    Sleep(20);
    Go(kLvToRun, kLvRun);
  } else if (ph == kLvWait && g_hooks && g_inHook.load() == 0) {
    thold::Unhook(), g_hooks = false;
  }
  return true;
}
// The recordings: are they there, or can they not be made? Only while g_rec.
void Recording(const Keys& k, double now) {
  if (k.flight) Track(now);  // the first list is for the way ahead: the speed is known when the recordings are
  if (!eolive::LeverBegun()) {
    if (now - g_recT0 > kBeginSec) {
      Log("empty items lever: no recordings: no frame began the write watch in %.0f s", kBeginSec);
      EndRecording(), g_nextRecAt = now + g_backoff;
    }
    return;
  }
  if (!eiguard::Broken().empty()) {
    Log("empty items lever: recordings ended: the guard ended: %s; %s", eiguard::Broken().c_str(), eolive::LeverSays().c_str());
    EndRecording(), g_nextRecAt = now + kSettleSec;
    return;
  }
  const bool some = !eolive::g_leverRec.ch.empty();
  if ((Complete() && perfgov::g_frames.load() > g_recFrame0 + 60) || (some && now - g_recT0 > (k.flight ? kEnoughSec : kRecordSec))) return Prove(k, now);
  if (now - g_recT0 > kRecordSec) {
    Log("empty items lever: no recording in %.0f s (failed %llu, no layout %llu): %s", kRecordSec, static_cast<unsigned long long>(eolive::g_leverRec.failed), static_cast<unsigned long long>(eolive::g_leverRec.noLayout),
        eolive::LeverSays().c_str());
    EndRecording(), Later(k, now);
  } else if (now - g_lastSays >= k.logSec) {
    g_lastSays = now;
    Log("empty items lever: recording since %.0f s: %s", now - g_recT0, eolive::LeverSays().c_str());
  }
}
// Flight: recordings beside the list in use (More).
void MoreTick(double now) {
  if (!eiguard::Broken().empty()) return EndRecording();  // Tick says it, and takes the list
  if (eolive::LeverBegun() && Complete()) return MoreDone(now, "complete");
  if (now - g_moreT0 > kMoreSec) MoreDone(now, "their time is over");
}
// Flight: are chains refused for something the recordings do not know? The height map's chain draws nothing, so no recording has its camera: about one
// chain a frame stands aside for "zoom" for good. More than that for a second: every chain once more.
void MoreAsked(double now) {
  using namespace eiskip;
  const uint64_t frames = c_runFrames.exchange(0), zoom = c_chainsZoom.exchange(0), block = c_chainsBlock.exchange(0), other = c_chainsOther.exchange(0);
  c_chainsAll.exchange(0), c_chainsMoved.exchange(0), c_chainsOk.exchange(0);
  if (!frames) return;
  const bool refused = 2 * (zoom + block + other) > 3 * frames;
  if (!refused) {
    if (g_refusedSince < 0 && now > g_moreNext) g_moreWait = kMoreAgainSec;  // the last ones helped
    g_refusedSince = -1;
    return;
  }
  if (g_refusedSince < 0) g_refusedSince = now;
  if (!g_mem || g_more || now - g_refusedSince < kMoreAfterSec || now < g_moreNext) return;
  const double f = static_cast<double>(frames);
  Log("empty items lever: %s: recorded again beside the list (chains refused a frame: zoom %.2f, block %.2f, producer %.2f)",
      block >= zoom && block >= other ? "most chains list blocks the recordings did not have" : "chains are refused for what the recordings did not have", zoom / f, block / f, other / f);
  g_refusedSince = -1, g_more = true, g_moreT0 = now;
  eolive::LeverMore(g_mem->watch);
  g_leverWantsRec = true, g_quiet = false;
}
// The worker's loop, every 50 ms (main/worker.inc), between the ticks: only what waits for nothing but the worker.
void Fast(double tscHz);
Keys g_keys;  // of the last tick
void Tick(const Keys& k, double tscHz) {
  const double now = Now();
  g_keys = k;
  if (g_ending && !Off(nullptr)) return;
  if (!k.on || !k.refuse.empty()) {
    if (g_started || g_rec) Off(k.on ? k.refuse.c_str() : nullptr);
    if (k.on && k.refuse != g_saidRefuse) Log("empty items lever: not started: %s", k.refuse.c_str());
    g_saidRefuse = k.on ? k.refuse : "";
    return;
  }
  g_saidRefuse.clear();
  eiskip::g_leverLogSec = k.logSec, eiskip::g_splitKey = k.split;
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
    if (k.flight) JudgeStart();
    g_started = true, g_nextRecAt = now + 5, g_backoff = FirstBackoff(k);
    Log("empty items lever: on, move=%.0f m flight=%d ahead=%.0f s view=%d build=%s", k.move, k.flight ? 1 : 0, static_cast<double>(k.ahead), k.view ? 1 : 0, DCSQV_COMMIT);  // flight=: the readout of a flight test (specs/emptyskip_flight_20261221.json)
  }
  eiskip::g_viewWanted = k.view;
  eiskip::Print();
  FreeLists();
  k.flight ? JudgeStart() : JudgeStop();
  using namespace eiskip;
  if (tslots::Gone() || thold::GoneOwn()) {  // not a defect: out, and in again when a mission has loaded the terrain (flight of 2026-12-22: it stayed off)
    Off("DCS unloaded the terrain (the mission was left); in again with the next one");
    g_retryAt = now + kRetrySec;
    return;
  }
  const int ph = g_phase.load();
  if (!Phases(k)) return;
  if (g_gaveUp.exchange(false)) {
    g_notBefore = now + g_gaveUpWait, g_nextRecAt = (std::max)(g_nextRecAt, g_notBefore);
    Log("empty items lever: the check of a list ran out of time (no difference was seen): the next list in %.0f s at the earliest", g_gaveUpWait);
    g_gaveUpWait = (std::min)(g_gaveUpWait * 2, kGaveUpMost);
  }
  const bool mission = g_leverMission.exchange(false);
  if (mission) {
    g_mem.reset();
    if (g_rec || g_more) EndRecording();
    g_nextRecAt = now + kSettleSec, g_pos.clear(), g_movedTicks = 0;
    Log("empty items lever: a mission event: the list goes, recordings again in %.0f s", kSettleSec);
  }
  const bool frames = perfgov::g_frames.load() != g_lastFrames && eolive::g_chainsLast > 0;
  g_lastFrames = perfgov::g_frames.load();
  if (g_rec) return Recording(k, now);
  const eilist::List* inUse = g_list.load();
  if (inUse && !g_judgeThread) eiguard::Judge(*inUse);
  if (const eilist::List* const c = g_cand.load(); c && !g_judgeThread) eiguard::Judge(*c);
  const bool listed = inUse || g_next.load();
  if ((listed || g_mem) && !eiguard::Broken().empty()) {  // what the proof read may have changed unseen: the list goes, the scene is recorded again
    g_mem.reset();
    if (g_more) EndRecording();
    Log("empty items lever: the list goes: the guard ended: %s", eiguard::Broken().c_str());
    g_dropReq = true, g_nextRecAt = now + kSettleSec;
    return;
  }
  if (!frames || mission) return;
  const bool wantView = k.view && !g_madeView && inUse && ph == kLvRun && !g_next.load();  // switched on later: the list has no view part yet
  if (k.flight) {
    Track(now);
    if (wantView && g_mem) return static_cast<void>(Along(k, now));
    if (g_more) return MoreTick(now);  // no other list meanwhile: a check would draw each call twice into them
    if (inUse && ph == kLvRun && !g_next.load()) MoreAsked(now);
    if (g_more) return;
    if (now < g_notBefore) return;
    if (g_mem && (ph == kLvRun || ph == kLvWait) && !g_next.load() && PathDue(inUse, now)) return static_cast<void>(Along(k, now));
    if (!listed && !g_mem && now >= g_nextRecAt) Record(k, now);
    return;
  }
  if (wantView && now - g_lastRec >= kAgainSec) return Record(k, now);
  if ((!listed && now >= g_nextRecAt) || (inUse && ph == kLvRun && Moved(k, now))) Record(k, now);
}
void Fast(double tscHz) {
  if (!g_started || g_ending || eiskip::g_dead.load() || eiskip::g_leverMission.load()) return;
  const int ph = eiskip::g_phase.load();
  if (ph == eiskip::kWaitCheck || ph == eiskip::kLvToRun) {
    if (!Phases(g_keys)) return;
  }
  if (!g_rec && !g_more) return;
  eolive::WorkerRun(tscHz);
  const double now = Now();
  if (g_rec) Recording(g_keys, now);
  else MoreTick(now);
}
void Shutdown() {
  for (int i = 0; i < 3 && !Off(nullptr); ++i) Sleep(100);
}

}  // namespace eilever
