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
// Not there yet (one line, looked for every 5 s): DCS has not loaded its terrain.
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
//            The same when a new list's own chains are refused for it (its check says so), whatever the one in use is refused for. What DCS wrote goes from the
//            guard into the recordings' memory at each list (TakeNews), and what the new recordings do not have of the ones before goes on (KeepOld): notes §13.
//            While recordings are made and between a list and its check the worker looks every 50 ms (Fast), not once a second.
//            What a list compared before its end stays compared: a call that passed the control is not asked for it again, and the first four rounds may be those of
//            several lists. A list whose way the camera has left ends its check at once (LeftBehind). Notes §17.
//            In a lasting turn (eiway::Turning, about 45 degrees of bank for 10 s) the lever rests (TurnRest): every hook is out, as with the key at 0, and the camera
//            is the one the culling hook decodes in any case (left_cam.h). Straight again for 4 s it starts anew. Without Quad Views the quiet below. Notes §18.
//            Quiet too when three lists one after another held for no call (HoldsNowhere), also before a first check was through.
//            Quiet (Pays, Rest): when over 3 lists or a minute the items left out are worth less than the watch and the checks, there is no list, no recording and
//            no check, and the guard follows the camera only; back when height, place, speed or turn are others, or later. One line each ("quiet:", "back after").
// [D3D] EmptyItemSkipView=1 (default 0, live; notes/empty-items-view.md): each list also says from which directions its other places could be filled, and
//            the render thread leaves out those the frustum of the chain that has just run does not reach (empty_item_view.h). A head turn needs no new
//            list. The four perspective chains only, within 100 m of the list's camera; what does not hold turns off this part alone.
// Worker thread. Included once from main.cpp (main/features.inc) after empty_item_skip.h, inside its anonymous namespace.
#pragma once
#include "left_cam.h"

namespace eilever {

struct Keys {
  bool on = false;
  bool flight = false;  // [D3D] EmptyItemSkipFlight
  float ahead = 15;     // [D3D] EmptyItemSkipAhead: seconds of the way ahead a list is proven for
  bool view = false;    // [D3D] EmptyItemSkipView
  bool casc = false, cascSplit = false;  // [D3D] EmptyItemSkipCascade, [RtMeasure] EmptyItemSkipCascadeSplit
  float move = 250;
  int logSec = 10;
  bool split = false;   // [RtMeasure] EmptyItemSkipSplit
  bool lean = false, leanSplit = false;  // [D3D] EmptyItemSkipLean, [RtMeasure] EmptyItemSkipLeanSplit
  bool vert = false, vertSplit = false;  // [D3D] EmptyItemSkipVert, [RtMeasure] EmptyItemSkipVertSplit
  std::string refuse;  // a prerequisite that is missing (worker.inc)
};
constexpr double kStillSec = 3, kAgainSec = 20, kSettleSec = 20, kRecordSec = 40, kBeginSec = 10, kRetrySec = 60;
constexpr int kMovedTicks = 3;
constexpr double kBackoff = 30, kBackoffMost = 300, kFlightBackoff = 10, kFlightBackoffMost = 60;  // after recordings without a list; in flight the next place may do
constexpr double kThereSec = 5;       // DCS's terrain is not loaded yet: looked for again so soon
constexpr double kCheckAhead = 2.5;   // flight: the way ahead is at least so many times the last check, which has to be through at half of it
constexpr double kCheckAheadPlus = 2, kAheadMost = 60;
constexpr size_t kKeepOld = 8;        // flight: chains of earlier recordings kept beside the new ones, for a zoom those do not have
// Flight, the account (Pays): over so many lists and seconds, or so many seconds without them, what is left out has to be worth more than the watch and the checks.
constexpr double kItemUs = 0.4;       // DCS's price of an item left out: 0.38 to 0.43 us measured beside the watch (split lines, round 20261222-1436)
constexpr double kPaySec = 20, kPayLong = 60, kQuietSec = 30, kQuietMost = 240, kQuietLong = 4;  // quiet at least so long, twice as long each time; without a change of scene 4 times that
constexpr int kPayLists = 3;
constexpr double kSceneUp = 500, kSceneFar = 20000, kSceneSpeed = 60, kSceneTurn = 2;  // another scene: m of height, m of ground, m/s, deg/s
constexpr double kDeg = 57.29577951308232;
constexpr double kGaveUpSec = 20, kGaveUpMost = 160;  // after a check that ran out of time
constexpr int kFlightEvery = 4;                       // frames between two calls of a flight's first check: with 30 calls it is through within the 15 s ahead
constexpr double kMoreAfterSec = 1, kMoreSec = 15, kMoreAgainSec = 5, kMoreAgainMost = 60;  // flight: refused so long, recordings beside the list; given up after; the next ones at the earliest (twice as long each time one did not help)
constexpr double kEnoughSec = 8;  // flight: recordings of some chains only are used after so long; what is missing is recorded beside the list
constexpr int kOffPath = 3;       // flight: a list along the way is made anew when the camera has left this tier of its path (250 m: 97-99 % of the items of 25 m on the recordings)
constexpr double kPathEverySec = 3, kPathMost = 8000, kPathRest = 1;  // at most one list along the way a 3 s; the path at most 8 km; slower than 1 m/s: a point
// Flight, the view part (empty_item_view.h): its masks hold within 100 m of one place. Slow, that place is put ahead, so that the camera is among them from the list's
// first moment, through the check and at least kViewLasts s more; too fast for that (at 90 frames a second about 20 m/s): none.
constexpr double kViewAhead = 90, kViewLasts = 5, kFirstCheckSec = 14, kNextTickSec = 1.5;
constexpr double kPathShrink = 4, kPathSpare = 250;  // a list whose path is so many times the way of now, and so many m more: slower since, another one
const std::vector<double> kTiers = {25, 50, 100, 250, 500, 1000};    // the radii around the path a place may be proven for
std::unique_ptr<eolive::LeverRec> g_mem;  // flight: the recordings the lists along the way are made from
double g_lastPath = -1e9, g_refusedSince = -1;  // flight: since when chains are refused for something the recordings did not have
bool g_more = false;            // flight: recordings are made beside the list in use
bool g_newMem = false;          // flight: no list was made from g_mem yet: the next one is due whether or not the camera moves
bool g_sideBad = false;         // flight: the last new list's own chains were refused for what the recordings do not have
double g_sideZoom = 0, g_sideBlock = 0, g_sideOther = 0;  // ... a frame, by reason
struct Scene {
  bool ok = false;
  double p[3] = {}, speed = 0, turn = 0;
};
struct Account {
  double t0 = -1, left = 0, watch = 0, check = 0;
  uint64_t frames = 0, lists = 0;
} g_pay;
bool g_resting = false;  // flight: quiet: no list, no recording, no check; the guard follows the camera only
double g_restT0 = 0, g_restWait = kQuietSec;
Scene g_restScene;
eiway::Turning g_turning;       // flight: a lasting turn?
eiway::Cruise g_cruise;         // flight: too fast for a gain? It rests as in a turn
bool g_turnOut = false;         // ... at rest for it, with every hook out (AtRest); g_restTurn: quiet for it, where nothing else tells the camera
bool g_restTurn = false;
double g_turnT0 = 0, g_turnTook = 0, g_turnWait = kQuietSec;  // since when; what the start after it goes on with
int g_turnRounds = 0;
bool g_turnFrom = false;        // the next start is the one after a turn
double g_moreT0 = 0, g_moreNext = -1e9, g_moreWait = kMoreAgainSec, g_lastSays = 0;

bool g_started = false, g_rec = false, g_hooks = false, g_checkedOnce = false;
std::string g_saidRefuse;
bool g_saidWait = false;
double g_retryAt = 0, g_nextRecAt = 0, g_recT0 = 0, g_lastRec = -1e9, g_backoff = kBackoff;
std::string g_notYet;  // flight: why the next list waits, said once
double g_notBefore = -1e9, g_gaveUpWait = kGaveUpSec;  // no list before: a check ran out of time
uint64_t g_ids = 0, g_lastFrames = 0, g_recFrame0 = 0;
int g_movedTicks = 0;
bool g_madeView = false, g_madeCasc = false;  // the last list was made with the view part, the cascade part asked for
bool g_viewSlow = false;  // flight: ... and slow enough for one (ViewAt)
void SayView(const Keys& k, const eitems::Made& m, uint64_t id) {
  if (k.view) Log("empty items lever: list %llu view part: %s%s places=%zu", static_cast<unsigned long long>(id), m.view.On() ? "on" : "none: ", m.view.On() ? "" : m.noView.empty() ? "no place" : m.noView.c_str(), m.view.places.size());
  if (k.casc) Log("empty items lever: list %llu cascade part: %s%s places=%zu buckets=%zu boxes=%zu cams=%zu", static_cast<unsigned long long>(id), m.cells.On() ? "on" : "none: ", m.cells.On() ? "" : m.noCells.empty() ? "no place" : m.noCells.c_str(), m.cells.places, m.cells.buckets.size(), m.cells.cell.size(), m.cells.cams.size());
}
// [D3D] EmptyItemSkipVert: the records of the third class DCS's table has now, as places of a new list; none when a recorded place stands where they would.
std::map<uint32_t, uint32_t> VertFor(const eolive::LeverRec& rec) {
  auto v = eiskip::VertPlaces();
  bool room = rec.places.empty() || rec.places.rbegin()->first < eiskip::kVertAt;
  for (const auto& c : rec.ch)
    for (const eitems::Draw& d : c->draws) room = room && d.off / 4 < eiskip::kVertAt;
  if (!room) v.clear();
  return v;
}
void VertIn(eilist::List& l, const std::map<uint32_t, uint32_t>& v) {
  if (v.empty()) return;
  l.vertFrom = eiskip::kVertAt;
  size_t n = 0;
  for (const auto& e : v) n += l.Proven(e.first);
  Log("empty items lever: list %llu third class: records=%zu proven=%zu", static_cast<unsigned long long>(l.id), v.size(), n);
}
// The hook of the third class in or out, by the key. Out only between DCS's render calls: one that saw the class owes it to its end.
std::string g_vertSaid;
double g_vertNext = 0;
bool VertSlot(bool want, double now, int waitMs = 2000) {
  using namespace eiskip;
  if (g_vertIn.load() && !vslot::Held()) VertStop("its slot was taken by another part"), want = false;
  want = want && !g_vertOff.load();
  if (want == (vslot::g_skip.load() != nullptr)) return true;
  if (want) {
    if (now < g_vertNext) return true;
    static vslot::Slots slots;
    const std::string why = vslot::Set(vslot::g_skip, &VertItem, &slots);
    if (why.empty()) g_vertForget = true, g_vertIn = true;
    else g_vertNext = now + kRetrySec;
    if (why != g_vertSaid || why.empty()) Log("empty items lever: third class: %s%s", why.empty() ? "on" : "not installed: ", why.c_str());
    return g_vertSaid = why, true;
  }
  g_vertIn = false;
  for (int i = 0; g_inHook.load(); ++i) {
    if (i >= waitMs) return false;  // asked again
    Sleep(1);
  }
  if (!vslot::Clear(vslot::g_skip, waitMs)) return false;
  Log("empty items lever: third class: off");
  return true;
}
void SayLeft(const eitems::Made& m, uint64_t id) {  // the recordings the list stands without
  if (!m.left.empty()) Log("empty items lever: list %llu stands on %zu recordings, without %s", static_cast<unsigned long long>(id), m.used, m.left.substr(0, 1200).c_str());
}
using eiway::Pos;
using eiway::Way;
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
  g_newMem = g_sideBad = g_resting = g_restTurn = false, g_pay = Account{}, g_restWait = kQuietSec;
  if (g_rec || g_more) EndRecording();
  eiskip::g_leverWantsRec = false, eiskip::g_learn = false;
  if (g_started) {
    if (!eiskip::Stop(g_ending ? g_offWaitMs / 10 : g_offWaitMs)) {
      if (!g_ending) Log("empty items lever: going off, a render call is still inside: its hooks stay until it is out");
      g_ending = true;
      return false;
    }
    VertSlot(false, 0);
    thold::Unhook();
    eiguard::Uninstall(200);
    Log("empty items lever: off%s%s", why ? ": " : "", why ? why : "");
  }
  g_started = g_hooks = g_checkedOnce = g_ending = false;
  if (!g_turnOut) g_turning.rests = false, g_turning.since = -1, g_cruise = {};
  g_pos.clear(), g_movedTicks = 0, g_lastPath = -1e9, g_refusedSince = -1, g_moreNext = -1e9, g_moreWait = kMoreAgainSec, g_notBefore = -1e9, g_gaveUpWait = kGaveUpSec;
  return true;
}
// From now on recordings into memory, under a new watch; the list in use goes at the next frame.
void Record(const Keys& k, double now) {
  eiskip::g_dropReq = true, eiskip::g_vertForget = true;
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
// Flight: what DCS wrote into the blocks since the last look goes from the guard into the recordings' own memory, and from the guard's room when no list has
// still to judge it. Without that the guard was full after 24,576 blocks, and every later one unknown (round 20261222-1504).
void TakeNews() {
  std::unordered_map<uint32_t, eiguard::New> marked;
  uint64_t seq = g_mem->newsSeq;
  g_mem->newsAt = eiguard::Marked(g_mem->newsAt, marked, &seq), g_mem->newsSeq = seq;
  for (auto& e : marked) {
    const eiguard::New& x = e.second;
    eitems::NewBlock& n = g_mem->news[e.first];
    const uint64_t was = eitems::kNewFetch | n.instVer, is = eitems::kNewFetch | x.instVer;
    if (n.instW && was != is) g_mem->s.pool.erase(was), g_mem->s.built[0].erase(was), g_mem->s.built[1].erase(was);
    if (x.instW && x.w) g_mem->s.pool[is] = *x.w;
    n = eitems::NewBlock{x.blk, nullptr, x.entry, x.entryW, x.instW, x.ver, x.instVer};
  }
  if (eiskip::g_next.load()) return;  // it has not said yet from where on it judges
  const JudgeLock lock;               // the lists stay
  const eilist::List *const l = eiskip::g_list.load(), *const c = eiskip::g_cand.load();
  eiguard::Release(g_mem->newsAt, g_mem->newsSeq, l ? l->id : ~0ull, c ? c->id : ~0ull);
}
// What a recording read of blocks DCS has written to since is of no use any more (the list maker takes the new content): it goes, once every recording has been
// asked for its own proof, which reads it.
void DropOld() {
  auto& s = g_mem->s;
  for (const auto& c : g_mem->ch)
    if (!c->sane && c->unfit.empty()) return;
  const auto gone = [&](uint32_t b) {
    const auto it = g_mem->news.find(b);
    return it != g_mem->news.end() && it->second.instW;
  };
  std::unordered_set<uint64_t> dead;
  for (const auto& c : g_mem->ch)
    c->near3.erase(std::remove_if(c->near3.begin(), c->near3.end(), [&](const auto& e) { return gone(e.first) && (dead.insert(e.second), true); }), c->near3.end());
  for (auto it = g_mem->carry.begin(); it != g_mem->carry.end();) it = gone(it->first) ? (dead.insert(it->second.fetch), g_mem->carry.erase(it)) : std::next(it);
  if (dead.empty()) return;
  for (const auto& c : g_mem->ch)
    for (const auto& e : c->near3) dead.erase(e.second);
  for (const auto& e : g_mem->carry) dead.erase(e.second.fetch);
  for (const uint64_t f : dead) s.pool.erase(f), s.built[0].erase(f), s.built[1].erase(f);
}
// Flight: what only the recordings before these had goes on with them. All were made under one watch, which ends at a write into the tables, so
//   - a chain with a zoom none of the new ones has keeps its camera and its other producers (high up the near cascades have no blocks and are not recorded; coming
//     down they were refused for "zoom"). Its own proof was asked already; its blocks are everyone's.
//   - a block none of the new ones has (the farthest are cut off at kNearLever) is as it was read, if its instances were not written to since.
std::string KeepOld(eolive::LeverRec& rec) {  // what it kept, for the log
  auto& was = *g_mem;
  const std::string t8 = rec.ch[0]->meta.at("t8");
  std::unordered_set<uint32_t> have, two;
  for (const auto& c : rec.ch)
    for (const auto& e : c->near3) have.insert(e.first);
  const auto carry = [&](uint32_t b, uint64_t fetch, const eoracle::Block& blk) {
    if (have.count(b)) return;
    if (const auto n = was.news.find(b); n != was.news.end() && n->second.instW) return;
    const auto p = was.s.pool.find(fetch);
    if (p == was.s.pool.end()) return;
    const auto [at, fresh] = rec.carry.emplace(b, eitems::UBlock{b, fetch, blk});
    if (!fresh && at->second.fetch != fetch) {  // two readings with no write between them: the same, or nothing is known
      const auto q = was.s.pool.find(at->second.fetch);
      if (q == was.s.pool.end() || q->second != p->second) two.insert(b);
    }
  };
  for (const auto& e : was.carry) carry(e.first, e.second.fetch, e.second.blk);
  for (const auto& c : was.ch) {
    eoracle::Tables t;
    const eoracle::Block* b8 = nullptr;
    size_t n8 = 0;
    if (!was.s.TabsOf(*c, t, b8, n8)) continue;
    for (const auto& e : c->near3)
      if (e.first < n8) carry(e.first, e.second, b8[e.first]);
  }
  for (uint32_t b : two) rec.carry.erase(b);
  const size_t fresh = rec.ch.size();
  const auto same = [](const eitems::Chain& a, const eitems::Chain& b) {
    return a.layout == b.layout && a.cam.ortho == b.cam.ortho && !memcmp(&a.cam.orthoDist, &b.cam.orthoDist, 4) && !memcmp(&a.cam.factor, &b.cam.factor, 4) &&
           (a.cam.ortho || (a.cam.rtLights != 0) == (b.cam.rtLights != 0));
  };
  for (auto& c : was.ch) {
    if (rec.ch.size() >= fresh + kKeepOld) break;
    if (!c->sane || std::any_of(rec.ch.begin(), rec.ch.end(), [&](const auto& x) { return same(*x, *c); })) continue;
    bool tables = true;
    for (const char* k : {"t3", "t4", "sub", "watch"}) tables = tables && c->meta.at(k) == rec.ch[0]->meta.at(k);
    if (!tables) continue;
    for (const eitems::Draw& d : c->draws)
      if (d.off % 32 == 0) was.places.emplace(d.off / 4, d.bucket);
    c->meta["t8"] = t8;  // the entries of now: those of blocks written to since are DCS's news
    c->near3.clear(), c->draws.clear(), c->items.clear(), c->recs.clear();
    rec.ch.push_back(std::move(c));
  }
  was.ch.erase(std::remove(was.ch.begin(), was.ch.end(), nullptr), was.ch.end());
  for (const auto& e : rec.carry)
    if (!rec.s.pool.count(e.second.fetch)) rec.s.pool[e.second.fetch] = std::move(was.s.pool[e.second.fetch]);
  const std::string says = "zooms=" + std::to_string(rec.ch.size() - fresh) + " blocks=" + std::to_string(rec.carry.size());
  // The new readings stand in here too: one of these chains may turn out as one nothing can be proven from, and MakeList leaves out its blocks with it.
  for (size_t i = 0; i < fresh; ++i) {
    eoracle::Tables t;
    const eoracle::Block* b8 = nullptr;
    size_t n8 = 0;
    if (!rec.s.TabsOf(*rec.ch[i], t, b8, n8)) continue;
    for (const auto& e : rec.ch[i]->near3)
      if (e.first < n8) rec.carry.emplace(e.first, eitems::UBlock{e.first, e.second, b8[e.first]});
  }
  return says;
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
  TakeNews();
  const std::string kept = KeepOld(*rec);
  rec->watch = g_mem->watch;
  rec->places = std::move(g_mem->places);
  for (const auto& c : g_mem->ch)
    for (const eitems::Draw& d : c->draws)
      if (d.off % 32 == 0) rec->places.emplace(d.off / 4, d.bucket);
  {  // every block written to under this watch is news; one of which DCS's writes did not tell all is as these recordings have it, if not written to since
    const size_t mark = eolive::g_moreMark.load();
    std::unordered_map<uint32_t, eiguard::New> since;
    eiguard::Marked(mark, since);
    for (const auto& e : g_mem->news) {
      const eitems::NewBlock& x = e.second;
      const auto w = x.instW ? g_mem->s.pool.find(eitems::kNewFetch | x.instVer) : g_mem->s.pool.end();
      const bool have = w != g_mem->s.pool.end();
      const bool whole = x.entry && (!x.blk.count || (have && w->second.size() >= (std::min)(x.blk.count, 128u) * 8ull));
      const bool theirs = !whole && !since.count(e.first);
      eitems::NewBlock& n = rec->news[e.first] = x;
      n.entryW = x.entryW && !theirs, n.instW = x.instW && !theirs;
      if (have && n.instW) rec->s.pool[w->first] = std::move(w->second);
    }
    rec->newsAt = g_mem->newsAt, rec->newsSeq = g_mem->newsSeq;
  }
  g_mem = std::move(rec);
  g_lastPath = -1e9, g_newMem = true, g_sideBad = false;  // the next list at once
  Log("empty items lever: recorded once more beside the list in %.1f s: %s; kept of those before: %s", now - g_moreT0, says.c_str(), kept.c_str());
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
    g_mem = std::make_unique<eolive::LeverRec>(std::move(rec)), g_newMem = true, g_sideBad = false;
    Track(now);
    Along(k, now);
    return;
  }
  const auto t0 = std::chrono::steady_clock::now();
  eitems::Made m;
  const auto vert = VertFor(rec);
  std::string why = rec.ch.empty() ? "no recording" : eitems::MakeList(rec.s, rec.ch, m, k.move, nullptr, k.view, &vert, k.casc);
  g_madeView = k.view, g_madeCasc = k.casc;
  auto l = std::make_unique<eilist::List>();
  if (why.empty())
    if (const char* bad = eitems::ListOf(m, *l)) why = bad;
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
  VertIn(*l, vert);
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
  if (!inUse || inUse->cams.empty() || g_newMem) return true;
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
// Flight: where the camera goes from here, by its places of the last seconds (empty_item_way.h). False: not known yet.
bool WayNow(const Keys& k, Way& w) {
  const double ahead = (std::max)(static_cast<double>(k.ahead), (std::min)(kAheadMost, kCheckAhead * eiskip::g_checkTook.load() + kCheckAheadPlus));  // at 30 frames a second a check takes 9 s
  return eiway::WayAhead(g_pos, ahead, kPathMost, kPathRest, w);
}
// Seconds until a list made now is in use: its check, and the tick that starts it.
double CheckLead() { return (g_checkedOnce ? eiskip::g_checkTook.load() : (std::max)(kFirstCheckSec, eiskip::g_checkTook.load())) + kNextTickSec; }
// The place of the view part for a camera of this speed: metres ahead; below 0: it is too fast.
double ViewAt(double speed, double len) {
  if (!(speed * (CheckLead() + kViewLasts) <= kViewAhead + eiview::kMove)) return -1;
  return (std::min)(kViewAhead, 0.5 * len);
}
// Flight: does a slower camera ask for another list than the one in use, which stays for its path (PathDue)? Its path is far longer than the way of now, so
// it proves less than it could (landed, the camera never comes to its half); or now there can be a view part; or the camera is about to leave the one there is.
bool SlowDue(const Keys& k, const eilist::List* inUse, double now) {
  Way w;
  if (!g_mem || !inUse || inUse->cams.empty() || now - g_lastPath < kPathEverySec || !WayNow(k, w)) return false;
  const float* const p = inUse->cams[0].path;
  if (std::sqrt(static_cast<double>(p[0]) * p[0] + static_cast<double>(p[1]) * p[1] + static_cast<double>(p[2]) * p[2]) > kPathShrink * w.len + kPathSpare) return true;
  if (!k.view || !g_madeView || ViewAt(w.speed, w.len) < 0) return false;
  if (!g_viewSlow) return ViewAt(1.25 * w.speed, w.len) >= 0;  // not to and fro at the line
  eoracle::Cam c;
  if (!inUse->view.On() || !eiguard::CamNow(c)) return false;
  double d2 = 0;
  for (int i = 0; i < 3; ++i) {
    const double q = static_cast<double>(c.lodZero[i]) + (static_cast<double>(c.origin[i]) - inUse->view.p0.origin[i]) - inUse->view.p0.lodZero[i] + (w.len > 0 ? w.v[i] * CheckLead() : 0);
    d2 += q * q;
  }
  return d2 > eiview::kMove * eiview::kMove;
}
// Flight: a list for the way ahead (WayNow) from the recordings in memory. False: none was made.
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
  Way w;
  if (!WayNow(k, w)) return soon("the camera's speed is not known");
  eitems::Path p;
  memcpy(p.origin, c.origin, 12), memcpy(p.lodZero, c.lodZero, 12);
  memcpy(p.seg, w.seg, sizeof p.seg), p.viewAt = ViewAt(w.speed, w.len);
  p.tiers = kTiers;
  const uint32_t watch = g_mem->watch;
  TakeNews();
  p.news = &g_mem->news, p.places = &g_mem->places, p.carry = &g_mem->carry, p.explain = !g_mem->said;
  const auto t0 = std::chrono::steady_clock::now();
  eitems::Made m;
  const auto vert = VertFor(*g_mem);
  std::string why = eitems::MakeList(g_mem->s, g_mem->ch, m, k.move, &p, k.view, &vert, k.casc);
  g_madeView = k.view, g_madeCasc = k.casc, g_viewSlow = p.viewAt >= 0, g_newMem = false;
  if (why.empty()) DropOld();
  auto l = std::make_unique<eilist::List>();
  if (why.empty())
    if (const char* bad = eitems::ListOf(m, *l)) why = bad;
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
  Log("empty items lever: list %llu along the way made in %.0f ms: speed=%.0f m/s path=%.0f m proven=%u by reach 25/50/100/250/500/1000 m: %u/%u/%u/%u/%u/%u turn=%.1f deg/s", static_cast<unsigned long long>(l->id), ms, w.speed, w.len,
      l->proven, per[0], per[1], per[2], per[3], per[4], per[5], w.turn * kDeg);
  Log("empty items lever: list %llu blocks=%zu written_since=%zu not_whole=%zu cams=%zu recordings=%zu judge_ms=%.1f", static_cast<unsigned long long>(l->id), m.blocks, m.newIn, m.newOut, l->cams.size(), m.used, g_judgeUs.exchange(0) / 1000.0);
  if (!std::exchange(g_mem->said, true)) {
    SayLeft(m, l->id);
    const auto& y = m.why;
    size_t words = 0;
    for (const auto& e : g_mem->s.pool) words += e.second.size();
    Log("empty items lever: list %llu places=%u of the recorded draws %u, without an instance %u, of those proven %u, not proven for blocks=%u cpu_objects=%u ground=%u children=%u another_chain=%u; held_mb=%zu",
        static_cast<unsigned long long>(l->id), l->places, y.drawn, y.empty, y.proven, y.blocks, y.objects, y.ground, y.children, y.other, words >> 18);
  }
  SayView(k, m, l->id);
  VertIn(*l, vert);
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
    g_hooks = true, g_checkRounds = g_checkedOnce ? 1 : (std::max)(1, kRounds - g_roundsGood.load());  // what lists before compared counts: at 30 frames a second four rounds outlast a way
    g_checkEvery = k.flight ? (g_checkedOnce ? 2 : kFlightEvery) : kCheckEvery;  // flight: lists come every few seconds
    Go(kWaitCheck, g_checkedOnce ? kCheck2 : kCheck);
  } else if (ph == kLvToRun) {  // the check is through: the draws' hooks go out, Apply's stays (late items, cut)
    if (g_checkFull.load()) g_checkedOnce = true;  // four rounds compared something; else the next list has those that are missing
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
  // The new list says it sooner, and it alone when the one in use is refused for its place already: round 20261222-1504 flew ten minutes with a list from far
  // behind, while 173 new ones were refused for blocks and zoom and nobody looked at that.
  if (const int done = g_sideDone.exchange(0)) {
    const uint64_t n = c_sideFrames.exchange(0);
    const double f = static_cast<double>((std::max)(n, uint64_t{1}));
    g_sideZoom = c_sideZoom.exchange(0) / f, g_sideBlock = c_sideBlock.exchange(0) / f, g_sideOther = c_sideOther.exchange(0) / f;
    const double all = g_sideZoom + g_sideBlock + g_sideOther;
    g_sideBad = done == 2 ? all > 0 : done == 1 && all > 1.5;  // 3: the camera left its way, which no recording helps
  }
  if (!frames) return;
  const bool refused = 2 * (zoom + block + other) > 3 * frames || g_sideBad;
  if (!refused) {
    if (g_refusedSince < 0 && now > g_moreNext) g_moreWait = kMoreAgainSec;  // the last ones helped
    g_refusedSince = -1;
    return;
  }
  if (g_refusedSince < 0) g_refusedSince = now;
  if (!g_mem || g_more || (!g_sideBad && now - g_refusedSince < kMoreAfterSec) || now < g_moreNext) return;
  const double f = static_cast<double>(frames);
  if (g_sideBad) Log("empty items lever: the new list's own chains are refused (a frame of its check: zoom %.2f, block %.2f, producer %.2f)", g_sideZoom, g_sideBlock, g_sideOther);
  Log("empty items lever: %s: recorded again beside the list (chains refused a frame: zoom %.2f, block %.2f, producer %.2f)",
      block >= zoom && block >= other ? "most chains list blocks the recordings did not have" : "chains are refused for what the recordings did not have", zoom / f, block / f, other / f);
  g_refusedSince = -1, g_more = true, g_moreT0 = now, g_sideBad = false;
  eolive::LeverMore(g_mem->watch);
  g_leverWantsRec = true, g_quiet = false;
}
// Flight, the account: is what is left out worth the watch and the checks? The first check of a session, and the one after a rest, are not in it. ask: said for the time
// there was, however short.
bool Pays(const Keys& k, double now, bool ask = false) {
  using namespace eiskip;
  const double us = g_tscUs > 0 ? g_tscUs : 1;
  const uint64_t frames = c_payFrames.exchange(0);
  double left = static_cast<double>(c_payLeft.exchange(0));
  const double watch = static_cast<double>(c_payWatch.exchange(0)) / us, check = static_cast<double>(c_payCheck.exchange(0)) / us;
  const uint64_t lists = c_payLists.exchange(0);
  if (g_pay.t0 < 0) return g_pay = Account{}, g_pay.t0 = now, true;
  if (k.split) left *= 2;  // every other stretch of frames is DCS's, for the comparison
  g_pay.frames += frames, g_pay.left += left, g_pay.watch += watch, g_pay.check += check, g_pay.lists += lists;
  const double sec = now - g_pay.t0;
  if (!(ask ? g_pay.frames : frames) || !(ask || (sec >= kPaySec && (g_pay.lists >= kPayLists || sec >= kPayLong)))) return true;
  const Account a = std::exchange(g_pay, Account{});
  g_pay.t0 = now;
  if (a.left * kItemUs > a.watch + a.check) return g_restWait = kQuietSec, true;
  const double f = static_cast<double>(a.frames);
  Log("empty items lever: quiet: %.0f items left out a frame are worth %.3f ms, the watch costs %.3f and the checks %.3f (%llu frames, %llu lists in %.0f s): asked again in %.0f s if the scene is another, in %.0f s at the latest", a.left / f,
      a.left * kItemUs / f / 1000, a.watch / f / 1000, a.check / f / 1000, static_cast<unsigned long long>(a.frames), static_cast<unsigned long long>(a.lists), sec, g_restWait, g_restWait * kQuietLong);
  return false;
}
// Flight: did several lists one after another hold for no call? Each cost its check, and the watch goes on for nothing: quiet too, before a first check was ever through
// (rounds 20261223-1815 and -1827: 0.25 ms a frame to the end). Not while the one in use pays.
bool HoldsNowhere(const Keys& k, const eilist::List* inUse, double now) {
  const int n = eiskip::g_heldNone.load();
  if (n < kPayLists || (inUse && Pays(k, now, true))) return false;
  Log("empty items lever: quiet: %d lists one after another held for no call: asked again in %.0f s if the scene is another, in %.0f s at the latest", n, g_restWait, g_restWait * kQuietLong);
  return true;
}
Scene SceneNow() {
  Scene s;
  if (g_pos.size() < 2) return s;
  const Pos &a = g_pos.front(), &b = g_pos.back();
  if (!(b.t - a.t >= 0.5)) return s;
  double d = 0;
  for (int i = 0; i < 3; ++i) s.p[i] = b.p[i], d += (b.p[i] - a.p[i]) * (b.p[i] - a.p[i]);
  s.speed = std::sqrt(d) / (b.t - a.t), s.ok = std::isfinite(s.speed);
  Way w;
  if (s.ok && eiway::WayAhead(g_pos, 15, kPathMost, kPathRest, w)) s.turn = w.turn;
  return s;
}
void Rest(double now) {
  eiskip::g_dropReq = true;
  g_mem.reset();
  if (g_more) EndRecording();
  eiskip::g_heldNone = 0;
  g_newMem = g_sideBad = false, g_refusedSince = -1;
  eolive::LeverRest();
  g_resting = true, g_restT0 = now, g_restScene = SceneNow();
}
// Resting: is it time to try again? "" or why.
std::string Woken(double now) {
  const double sec = now - g_restT0;
  if (sec < g_restWait) return "";
  char b[96] = "";
  if (const Scene s = SceneNow(); s.ok && g_restScene.ok) {
    const double up = s.p[1] - g_restScene.p[1], far_ = std::hypot(s.p[0] - g_restScene.p[0], s.p[2] - g_restScene.p[2]), fast = s.speed - g_restScene.speed;
    if (std::abs(up) > kSceneUp) snprintf(b, sizeof b, "another height (%+.0f m)", up);
    else if (far_ > kSceneFar) snprintf(b, sizeof b, "another place (%.0f km)", far_ / 1000);
    else if (std::abs(fast) > kSceneSpeed) snprintf(b, sizeof b, "another speed (%+.0f m/s)", fast);
    else if (const double turn = (s.turn - g_restScene.turn) * kDeg; std::abs(turn) > kSceneTurn) snprintf(b, sizeof b, "another turn (%+.0f deg/s)", turn);
  }
  return *b ? b : sec >= g_restWait * kQuietLong ? "it was long ago" : "";
}
void Wake(double now, const char* why) {
  Log("empty items lever: back after %.0f s: %s", now - g_restT0, why);
  g_resting = false;
  if (std::exchange(g_restTurn, false)) return void(g_pay = Account{});  // it was not for want of items
  g_restWait = (std::min)(g_restWait * 2, kQuietMost), g_pay = Account{};
}
// Flight, in a lasting turn: is it at rest with every hook out? Then the worker takes the oracle's out too (main/worker.inc): all is as with the key at 0.
bool AtRest() { return g_turnOut; }
// What a list needs in a turn is not worth its price (round 20261224-1237: +0.04 ms a frame with a list in use, +0.51 while one is checked, which is half of the time).
void TurnRest(double now, double across) {
  double p[3];
  const bool seen = leftcam::Get(p, 1000);
  const char* const how = seen ? "every hook out, DCS's own calls" : "no list, no recordings, no check";
  if (g_cruise.rests) Log("empty items lever: quiet: fast flight (%.0f m/s), no gain there: %s until it is slower", eiway::SpeedNow(g_pos), how);
  else Log("empty items lever: quiet: in a lasting turn (%.1f deg/s, %.0f m/s2): %s until it flies straight again", eiway::TurnOf(g_pos) * kDeg, across, how);
  if (!seen) {  // no Quad Views: the guard's own camera is the only one
    const bool was = g_resting;
    if (!was) Rest(now);
    g_restTurn = true, g_turnT0 = now;
    return;
  }
  // Kept: the rounds already compared, so that the first check after it has one round and not four; the calls' own control is made again with the hooks.
  g_turnRounds = eiskip::g_roundsGood.load(), g_turnTook = eiskip::g_checkTook.load(), g_turnWait = g_restWait;
  g_turnOut = true, g_turnT0 = now;
  Off(g_cruise.rests ? "at rest in fast flight" : "at rest in a turn");  // false: a call is still inside; Tick asks again
  g_pos.clear();  // from here the places are another camera's
}
// At rest in a turn. The places come from the culling hook; none for a while: whatever it was, the lever's own start finds out.
void TurnTick(const Keys& k, double now) {
  double p[3];
  const char* why = nullptr;
  if (!k.flight) why = "the flight mode is off";
  else if (leftcam::Get(p, 3000)) {
    if (g_pos.empty() || now > g_pos.back().t) g_pos.push_back(Pos{now, {p[0], p[1], p[2]}});
    while (now - g_pos.front().t > kStillSec + 1.5) g_pos.erase(g_pos.begin());
    const bool turns = g_turning.Step(now, eiway::Across(g_pos)), fast = g_cruise.Step(now, eiway::SpeedNow(g_pos));
    if (!turns && !fast) why = "straight again, or slower";
  } else if (now - g_turnT0 > 3) why = "no camera is seen";
  if (!why) return;
  Log("empty items lever: back after %.0f s: %s", now - g_turnT0, why);
  g_turnOut = false, g_pos.clear(), g_turning.rests = false, g_turning.since = -1, g_cruise = {}, g_turnFrom = true, g_retryAt = 0;
}
// The worker's loop, every 50 ms (main/worker.inc), between the ticks: only what waits for nothing but the worker.
void Fast(double tscHz);
Keys g_keys;  // of the last tick
void Tick(const Keys& k, double tscHz) {
  const double now = Now();
  g_keys = k;
  if (g_ending && !Off(nullptr)) return;
  leftcam::g_want = k.on && k.flight && k.refuse.empty();
  if (!k.on || !k.refuse.empty()) {
    if (std::exchange(g_turnOut, false)) Log("empty items lever: off"), g_pos.clear();
    g_turnFrom = false, g_turning = {}, g_cruise = {};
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
  if (g_turnOut) return TurnTick(k, now);
  if (!g_started) {
    if (now < g_retryAt) return;
    const std::string why = eiskip::StartLever(tscHz);
    if (!why.empty()) {
      eiskip::Stop(2000);
      const bool wait = why == eiskip::kNotThere;  // no mission yet: nothing is wrong
      g_retryAt = now + (wait ? kThereSec : kRetrySec);
      if (!wait) Log("empty items lever: not started: %s", why.c_str());
      else if (!std::exchange(g_saidWait, true)) Log("empty items lever: not there yet: %s; looked for again every %.0f s", why.c_str(), kThereSec);
      return;
    }
    if (k.flight) JudgeStart();
    g_saidWait = false;
    g_started = true, g_nextRecAt = now + 5, g_backoff = FirstBackoff(k);
    if (std::exchange(g_turnFrom, false)) g_nextRecAt = now, eiskip::g_roundsGood = g_turnRounds, eiskip::g_checkTook = g_turnTook, g_restWait = g_turnWait;
    Log("empty items lever: on, move=%.0f m flight=%d ahead=%.0f s view=%d cascade=%d build=%s", k.move, k.flight ? 1 : 0, static_cast<double>(k.ahead), k.view ? 1 : 0, k.casc ? 1 : 0, DCSQV_COMMIT);  // flight=: the readout of a flight test (specs/emptyskip_flight_20261221.json)
  }
  eiskip::g_cascWanted = k.casc, eiskip::g_cascSplit = k.cascSplit;
  eiskip::g_viewWanted = k.view, eiskip::g_vertSplit = k.vertSplit, eiskip::g_lean = k.lean, eilist::g_lean = k.lean, eiskip::g_leanSplit = k.leanSplit;
  eiskip::Print();
  FreeLists();
  k.flight ? JudgeStart() : JudgeStop();
  using namespace eiskip;
  if (tslots::Gone() || thold::GoneOwn()) {  // not a defect: out, and in again when a mission has loaded the terrain (flight of 2026-12-22: it stayed off)
    Off("DCS unloaded the terrain (the mission was left); in again with the next one");
    g_retryAt = now + kThereSec;
    return;
  }
  VertSlot(k.vert, now);
  const int ph = g_phase.load();
  if (!Phases(k)) return;
  if (g_gaveUp.exchange(false)) {
    g_notBefore = now + g_gaveUpWait, g_nextRecAt = (std::max)(g_nextRecAt, g_notBefore);
    Log("empty items lever: the check of a list ran out of time (no difference was seen): the next list in %.0f s at the earliest", g_gaveUpWait);
    g_gaveUpWait = (std::min)(g_gaveUpWait * 2, kGaveUpMost);
  }
  const bool mission = g_leverMission.exchange(false);
  if (mission) {
    if (g_resting) Wake(now, "a mission event");
    g_turning = {}, g_cruise = {};
    g_mem.reset(), g_newMem = g_sideBad = false, g_pay = Account{}, g_restWait = kQuietSec;
    if (g_rec || g_more) EndRecording();
    g_nextRecAt = now + kSettleSec, g_pos.clear(), g_movedTicks = 0;
    Log("empty items lever: a mission event: the list goes, recordings again in %.0f s", kSettleSec);
  }
  const bool frames = perfgov::g_frames.load() != g_lastFrames && eolive::g_chainsLast > 0;
  g_lastFrames = perfgov::g_frames.load();
  if (k.flight && frames && !mission) {
    Track(now);
    const double across = eiway::Across(g_pos);
    const bool turns = g_turning.Step(now, across), fast = g_cruise.Step(now, eiway::SpeedNow(g_pos));
    if ((turns || fast) && !g_restTurn) return TurnRest(now, across);
  }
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
  const bool wantView = ((k.view && !g_madeView) || (k.casc && !g_madeCasc)) && inUse && ph == kLvRun && !g_next.load();  // switched on later: the list has no view or cascade part yet
  if (g_resting && !k.flight) Wake(now, "the flight mode is off");
  if (k.flight) {
    Track(now);
    if (g_resting) {
      const std::string why = !g_restTurn ? Woken(now) : g_turning.rests || g_cruise.rests ? "" : "straight again, or slower";
      if (why.empty()) return;
      Wake(now, why.c_str());
      return Record(k, now);
    }
    if (inUse && ph == kLvRun && g_checkedOnce && !Pays(k, now)) return Rest(now);
    if ((ph == kLvRun || ph == kLvWait) && HoldsNowhere(k, inUse, now)) return Rest(now);
    if (g_mem && eiguard::g_kept.load() > eiguard::kNewMax / 4) TakeNews();
    if (wantView && g_mem) return static_cast<void>(Along(k, now));
    if (g_more) return MoreTick(now);  // no other list meanwhile: a check would draw each call twice into them
    if (inUse && ph == kLvRun && !g_next.load()) MoreAsked(now);
    if (g_more) return;
    if (now < g_notBefore) return;
    if (g_mem && (ph == kLvRun || ph == kLvWait) && !g_next.load() && (PathDue(inUse, now) || SlowDue(k, inUse, now))) return static_cast<void>(Along(k, now));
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
