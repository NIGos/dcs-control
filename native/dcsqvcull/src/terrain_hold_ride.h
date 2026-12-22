// [TerrainHold] WithSkip=1 (developer ini, default 0, live, measure only): the TerrainHold census beside the empty items lever ([D3D] EmptyItemSkip).
// Of the terrain items the lever leaves to DCS: how many repeat across the views of a frame with the same inputs, in runs a replay could use, what they
// cost, and what is left of the terrain loops as a whole. The census of terrain_hold.h compares every command; it cannot run here (the lever's own check
// uses its frame and its hooks), and it has shown on the same ramp that an item's partner has the same commands in 97 to 100 % of the pairs
// (round 20261215-1757). This one compares the inputs of the item calls: one frame in 16, about 2 minutes, two lines to read.
//
// The hook slot (terrain_slots.h) has one observer, and stays so. While the census is on, that is kRide: it calls the lever's observer and hands it,
// in the place of DCS's item function, one of its own that times DCS's (Tail). So
//   - the lever comes first and decides alone; an item it leaves out never reaches the census, one it makes after the loop (late) does;
//   - the lever's looks, texture requests, check and read-backs are the same code with the same arguments;
//   - frames in which the lever checks a list, records or has none are not counted, and nothing of an item is read in them;
//   - without the census the pointer is the lever's own observer again: the same path as before, not one instruction more.
// No hook of its own, nothing of DCS's written, no function of DCS's called but the item call that DCS makes. Read of an item: what terrain_hold.h
// reads (KeyOf, TellOf). The terrain zone check is not read, hooked, called or timed by itself; it is no part of an item call.
// Worker thread: Tick, Shutdown. Included once from main.cpp (main/features.inc) after empty_item_lever.h, inside its anonymous namespace.
#pragma once

namespace tride {

using thold::kAny;
using thold::kCls;
using thold::kPair;
using thold::kViews;
using tslots::MatFn;
using tslots::TerrFn;

// us; tools/live/readers/readout_thold.py has where they come from. Streaming requests are not charged: what is left is a bound from above.
constexpr double kReplayUs = 0.134, kTakeUs[2] = {0.238, 0.147}, kListUs = 12 + 2.7, kCallUs = 2.0, kLookLeastUs = 0.07;
constexpr double kOwnUs = 0.40, kBackUs = 2.7;
constexpr double kLineMs = 0.30;  // TerrainHold is dropped when `most` is under it (notes/terrain-workers-lifetime.md, "Beside the empty items lever")
constexpr int kGroups = 4;        // G-buffer, cascades, flat shadow, other
enum Part : int { kItemPart, kHeights, kPlace, kParts };  // of the words a call gets beside the key (thold::TellOf 1-5, 6-9, 10-15)

struct Cell {  // [mode][class][view]
  uint64_t items = 0, rep = 0, same = 0, repTicks = 0, taken = 0;
  uint64_t tie = 0, tieTicks = 0;  // partners that could as well be another item: each can have cut a run
  // 0: runs of equal inputs without a gap, 30 items or more, the 12 longest of a call; 1: any partner, up to kMaxSkip left out, every run that pays for its list
  uint64_t in[2] = {}, inTicks[2] = {}, skip[2] = {}, lists[2] = {}, calls[2] = {};
};
struct Acc {  // since the census came in
  uint64_t frames = 0, judged = 0, idle = 0, dropped = 0, away = 0;  // away: the lever was not leaving items out for the whole frame
  uint64_t loop[kGroups] = {}, loopJudged = 0;                       // idle frames by group; judged frames, less the census's own time
  uint64_t given = 0, made = 0;                                      // judged frames: item calls the lever saw, and those it left to DCS
  uint64_t n[kGroups][kCls] = {}, ticks[kGroups][kCls] = {};
  uint64_t self = 0, look[kCls] = {}, lookN[kCls] = {}, part[kCls][kParts] = {};   // self: also the idle frames' share
  Cell c[thold::kModes][kCls][kViews];
  uint64_t cuts[kViews] = {}, back[kViews] = {};  // one walk for the four views: runs of partners a view, and partners that stand before the last one
};

std::atomic<bool> g_on{false}, g_exit{false};
std::atomic<int> g_ask{0};  // 1 asked (worker), 2 g_out is filled (render thread)
Acc g_out;
// Render thread only while g_on
Acc g_acc, g_now;  // g_now: this frame's counts, added when the frame is whole
thold::Frame g_f;
titem::ViewMap g_map;
const void* g_tex[8] = {};
uint32_t g_w[8] = {};
int g_nTex = 0, g_depth = 0;
uint64_t g_frame = ~0ull, g_seq = 0, g_rd = 0, g_spike = ~0ull;  // a time above g_spike holds an interrupt or a switch of threads
bool g_judge = false, g_whole = true;
double g_tscUs = 1;  // worker, before the hooks run
MatFn g_dcs[kCls] = {};
struct Call {
  int group = 0, view = -1;
  uint32_t call = 0;
  uint64_t self = 0;
  bool inItem = false;
};
Call* g_call = nullptr;

inline int GroupOf(int pass) { return pass == rtm::kPGBuffer ? 0 : pass >= rtm::kPC0 && pass <= rtm::kPC3 ? 1 : pass == rtm::kPFlat ? 2 : 3; }
inline bool LeverRuns() { return eiskip::g_phase.load(std::memory_order_relaxed) == eiskip::kLvRun && !eiskip::g_dead.load(std::memory_order_relaxed); }
inline bool Judged(uint64_t seq) { return thold::Mix(seq) % 16 == 0; }  // no step a cascade drawn every 2nd, 4th or 8th frame could keep

// Which parts of the inputs differ between two partners, a bit each.
inline int Differs(const thold::Tell& a, const thold::Tell& b) {
  int d = 0;
  for (int i = 1; i < thold::kTellWords; ++i)
    if (a.w[i] != b.w[i]) d |= 1 << (i < 6 ? kItemPart : i < 10 ? kHeights : kPlace);
  return d;
}
// One walk for the four views: DCS draws the first view, a later one draws at once, in its own order, what an earlier view has put down. Its items without a
// partner stay DCS's, each run of partners ends with DCS's state put back. An item that comes earlier than in the view that put it down costs a search.
void Walk(const thold::Frame& f, Acc& a) {
  int32_t last[kViews] = {-1, -1, -1, -1};
  uint32_t call = 0;
  bool in = false;
  for (const thold::Rec& r : f.rec) {
    if (r.call != call) call = r.call, in = false, last[0] = last[1] = last[2] = last[3] = -1;
    const int32_t at = r.ref[kAny];
    if (at >= 0) {
      a.cuts[r.view] += !in;
      int32_t& l = last[f.rec[static_cast<size_t>(at)].view];
      a.back[r.view] += at < l;
      l = (std::max)(l, at);
    }
    in = at >= 0;
  }
}
void Judge(const thold::Frame& f, Acc& a, double tscUs) {
  Walk(f, a);
  for (int m = 0; m < thold::kModes; ++m) {
    std::vector<uint8_t> same(f.rec.size());
    for (size_t i = 0; i < f.rec.size(); ++i) {
      const thold::Rec& r = f.rec[i];
      Cell& c = a.c[m][r.cls][r.view];
      ++c.items, c.taken += r.added[m];
      if (r.doubt[m] || r.lost[m]) ++c.tie, c.tieTicks += r.ticks;
      if (r.ref[m] < 0) continue;
      const int d = Differs(f.tell[static_cast<size_t>(r.ref[m])], f.tell[i]);
      ++c.rep, c.repTicks += r.ticks, c.same += same[i] = !d;
      if (m == kPair)
        for (int p = 0; p < kParts; ++p) a.part[r.cls][p] += d >> p & 1;
    }
    for (int v = 1; v < kViews; ++v)
      for (int h = 0; h < 2; ++h) {
        std::vector<thold::Run> out[kCls];
        thold::Runs(f, m, v, h ? thold::kMaxSkip : 0, [&](size_t i) { return h || same[i]; }, out, h ? 1 : thold::kMinRun, h ? INT_MAX : thold::kMaxRuns);
        for (int cls = 0; cls < kCls; ++cls) {
          Cell& c = a.c[m][cls][v];
          std::set<uint32_t> calls;
          for (const thold::Run& x : out[cls]) {
            uint64_t t = 0;
            for (size_t i = x.first; i <= x.last; ++i)
              if (f.rec[i].view == v) t += f.rec[i].ticks;
            if (h && static_cast<double>(t) / tscUs <= (x.n + x.skip) * kReplayUs + kListUs) continue;  // DCS keeps it
            ++c.lists[h], c.in[h] += x.n, c.skip[h] += x.skip, c.inTicks[h] += t, calls.insert(f.rec[x.first].call);
          }
          c.calls[h] += calls.size();
        }
      }
  }
}
// The frame that ended.
void Close() {
  ++g_acc.frames;
  if (!g_whole) {
    ++g_acc.away;
    return;
  }
  if (!g_judge) {
    ++g_acc.idle;
    for (int i = 0; i < kGroups; ++i) g_acc.loop[i] += g_now.loop[i];
    return;
  }
  if (g_f.why == thold::kWhole && g_f.next != kViews) g_f.why = thold::kMissing;
  if (g_f.why == thold::kWhole) thold::Twins(g_f);
  if (g_f.why != thold::kWhole) {
    ++g_acc.dropped;
    return;
  }
  ++g_acc.judged;
  Judge(g_f, g_acc, g_tscUs);
  g_acc.loopJudged += g_now.loopJudged, g_acc.given += g_now.given, g_acc.made += g_now.made;
  for (int c = 0; c < kCls; ++c) g_acc.look[c] += g_now.look[c], g_acc.lookN[c] += g_now.lookN[c];
  for (int i = 0; i < kGroups; ++i)
    for (int c = 0; c < kCls; ++c) g_acc.n[i][c] += g_now.n[i][c], g_acc.ticks[i][c] += g_now.ticks[i][c];
}
void Step() {
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc == g_frame) return;
  if (g_frame != ~0ull) {
    g_map.Learn(g_tex, g_w, g_nTex);
    if (g_seq++) Close();  // the first one began before the census
  }
  if (g_ask.load(std::memory_order_acquire) == 1) g_out = g_acc, g_ask.store(2, std::memory_order_release);
  g_frame = fc, g_nTex = 0, g_whole = true, g_now = Acc{};
  g_judge = Judged(g_seq);
  if (g_judge) g_f.Begin(thold::kTime);
}
const void* DepthNow(uint32_t* w) { return thold::DepthOf(eiskip::g_ctx, w); }
const void* (*g_depthNow)(uint32_t*) = &DepthNow;  // the tests put their own in
// The view of a G-buffer call, as terrain_hold.h SeeView. -1: not one of the four, or the frame does not count.
int SeeView() {
  uint32_t w = 0;
  const void* t = g_depthNow(&w);
  if (!t) return -1;
  int i = 0;
  while (i < g_nTex && g_tex[i] != t) ++i;
  const bool first = i == g_nTex;
  if (first && g_nTex < 8) g_tex[g_nTex] = t, g_w[g_nTex] = w, ++g_nTex;
  const int v = g_map.Lookup(t);
  if (v >= kViews || !g_judge) return -1;
  if (v == g_f.next && first) ++g_f.next;
  else if (v != g_f.next - 1 && g_f.why == thold::kWhole) g_f.why = thold::kOrder;
  return g_f.why == thold::kWhole ? v : -1;
}

// In the place of DCS's item function, for the lever: DCS's call, timed, then the item is looked up.
template <int kC>
void __fastcall Tail(void* mat, void* item, void* ctx, void* rend) {
  Call* c = g_call;
  if (!c || c->inItem) return g_dcs[kC](mat, item, ctx, rend);
  c->inItem = true;
  const uint64_t t0 = __rdtsc();
  g_dcs[kC](mat, item, ctx, rend);
  const uint64_t t1 = __rdtsc(), dt = (std::min)(t1 - t0 - (std::min)(t1 - t0, g_rd), g_spike);
  c->inItem = false;
  ++g_now.made, ++g_now.n[c->group][kC], g_now.ticks[c->group][kC] += dt;
  if (c->view >= 0 && g_on.load(std::memory_order_relaxed)) {
    thold::Rec r;
    uint64_t key = 0;
    r.view = static_cast<uint8_t>(c->view), r.cls = kC, r.call = c->call, r.ticks = static_cast<uint32_t>((std::min)(dt, uint64_t{~0u}));
    g_f.tell.emplace_back();
    thold::TellOf(item, ctx, &g_f.tell.back());
    const uint64_t t2 = __rdtsc();
    r.ok = thold::KeyOf(kC, mat, item, &key);
    if (r.ok) thold::Look(g_f, r, key);
    if (const uint64_t l = __rdtsc() - t2; l <= g_spike) g_now.look[kC] += l - (std::min)(l, g_rd), ++g_now.lookN[kC];
    g_f.rec.push_back(r);
  }
  c->self += __rdtsc() - t1;
}
void Item(MatFn next, int cls, void* mat, void* item, void* ctx, void* rend) {
  if (!eiskip::OnRt() || !g_call || g_call->inItem) return eiskip::Item(next, cls, mat, item, ctx, rend);
  g_dcs[cls] = next;  // DCS's function, always the same
  ++g_now.given;
  eiskip::Item(cls ? &Tail<1> : &Tail<0>, cls, mat, item, ctx, rend);
}
void Render(TerrFn next, void* self, int shading, void* ctx, uint32_t flags) {
  if (!g_on.load() || !eiskip::OnRt() || g_depth) return eiskip::Render(next, self, shading, ctx, flags);
  const uint64_t t = __rdtsc();
  Step();
  g_whole = g_whole && LeverRuns();
  const int pass = eiskip::g_passIx.load(std::memory_order_relaxed);
  Call c;
  c.group = GroupOf(pass);
  if (pass == rtm::kPGBuffer && g_on.load()) c.view = SeeView();  // once more: DCS may have begun to close
  if (g_judge && g_whole) c.call = ++g_f.calls, g_call = &c;
  ++g_depth;
  const uint64_t was = eiskip::g_acc.loop;
  g_acc.self += __rdtsc() - t;
  eiskip::Render(next, self, shading, ctx, flags);
  const uint64_t is = eiskip::g_acc.loop, dt = is >= was ? is - was : is;  // the lever's own clock of the loop (its copies are outside); it starts again with each of its lines
  --g_depth, g_call = nullptr;
  g_whole = g_whole && LeverRuns();  // a frame's start inside the call can take a new list or let the old one go
  g_acc.self += c.self;
  if (g_judge) g_now.loopJudged += dt - (std::min)(dt, c.self);
  else g_now.loop[c.group] += dt;
}
const tslots::Observer kRide = {"the terrain hold census beside the empty items lever", &Render, &Item, &eiskip::kObserver};

// ---------------------------------------------------------------------------
// What it is worth: ms a frame, from above
// ---------------------------------------------------------------------------
// One class, the views in `later` from what the views in `from` put in (a bit each). most: the friendly reading (runs with gaps, any partner, cheap taking).
double Net(const Acc& a, int mode, int cls, uint32_t later, uint32_t from, bool most, double tscUs) {
  if (!a.judged || tscUs <= 0) return 0;
  const double look = a.lookN[cls] ? static_cast<double>(a.look[cls]) / tscUs / static_cast<double>(a.lookN[cls]) : 0;
  double us = 0;
  for (int v = 0; v < kViews; ++v) {
    const Cell& c = a.c[mode][cls][v];
    if (later >> v & 1)
      us += static_cast<double>(c.inTicks[most]) / tscUs - static_cast<double>(c.in[most] + c.skip[most]) * kReplayUs - static_cast<double>(c.lists[most]) * kListUs -
            static_cast<double>(c.calls[most]) * kCallUs;
    if (most && later >> v & 1) us += static_cast<double>(c.tieTicks) / tscUs + static_cast<double>(c.tie) * kListUs;  // what each can have cost: itself and one more list
    if (from >> v & 1) us -= static_cast<double>(c.taken) * kTakeUs[most];
    if ((later | from) >> v & 1) us -= static_cast<double>(c.items) * (most ? look : (std::max)(look, kLookLeastUs));
  }
  return us / static_cast<double>(a.judged) / 1000;
}
// The best choice for each class: right eye from left, periphery and focus each if it pays, or the three later views from all before. A lever would leave the rest.
double Best(const Acc& a, int cls, bool most, double tscUs) {
  const double pair = (std::max)(0.0, Net(a, kPair, cls, 2, 1, most, tscUs)) + (std::max)(0.0, Net(a, kPair, cls, 8, 4, most, tscUs));
  return (std::max)(pair, Net(a, kAny, cls, 14, 7, most, tscUs));
}
// The same in ms: the partners' time less their replay, what is put down for later views, and DCS's state behind each run. most: the bench's replay and
// the lookup as measured; least: the own renderer's whole price of an item (0.40 us, lookup and live values in it) and the dear taking.
double OneWalk(const Acc& a, bool most, double tscUs) {
  if (!a.judged || tscUs <= 0) return 0;
  double us = 0;
  for (int k = 0; k < kCls; ++k) {
    const double look = a.lookN[k] ? static_cast<double>(a.look[k]) / tscUs / static_cast<double>(a.lookN[k]) : 0;
    for (int v = 0; v < kViews; ++v) {
      const Cell& c = a.c[kAny][k][v];
      us -= static_cast<double>(c.taken) * kTakeUs[most];
      if (v) us += static_cast<double>(c.repTicks) / tscUs - static_cast<double>(c.rep) * (most ? kReplayUs : kOwnUs) - (most ? static_cast<double>(c.items) * look : 0);
    }
  }
  for (int v = 1; v < kViews; ++v) us -= static_cast<double>(a.cuts[v]) * kBackUs;
  return us / static_cast<double>(a.judged) / 1000;
}
std::vector<std::string> Lines(const Acc& a, double sec, bool last, double tscUs) {
  auto per = [](uint64_t x, uint64_t n) { return n ? static_cast<double>(x) / static_cast<double>(n) : 0.0; };
  auto ms = [&](uint64_t t, uint64_t n) { return per(t, n) / tscUs / 1000; };
  auto pct = [&](uint64_t x, uint64_t n) { return 100 * per(x, n); };
  char b[900];
  std::vector<std::string> out;
  uint64_t loop = 0;
  for (uint64_t x : a.loop) loop += x;
  snprintf(b, sizeof(b),
           "terrain hold beside the skip: left: sec=%.0f last=%d frames=%llu idle=%llu judged=%llu dropped=%llu lever_away=%llu; loop_ms=%.3f (gbuffer %.3f cascades %.3f flat %.3f other %.3f); a judged frame: "
           "left_out=%.0f, DCS makes patch/inst gbuffer %.0f/%.0f %.3f/%.3f ms, cascades %.0f/%.0f %.3f/%.3f ms, flat %.0f/%.0f %.3f/%.3f ms; census_ms=%.3f a frame (loop beside it %.3f)",
           sec, last ? 1 : 0, eiskip::U(a.frames), eiskip::U(a.idle), eiskip::U(a.judged), eiskip::U(a.dropped), eiskip::U(a.away), ms(loop, a.idle), ms(a.loop[0], a.idle), ms(a.loop[1], a.idle), ms(a.loop[2], a.idle),
           ms(a.loop[3], a.idle), per(a.given - (std::min)(a.given, a.made), a.judged), per(a.n[0][0], a.judged), per(a.n[0][1], a.judged), ms(a.ticks[0][0], a.judged), ms(a.ticks[0][1], a.judged),
           per(a.n[1][0], a.judged), per(a.n[1][1], a.judged), ms(a.ticks[1][0], a.judged), ms(a.ticks[1][1], a.judged), per(a.n[2][0], a.judged), per(a.n[2][1], a.judged), ms(a.ticks[2][0], a.judged),
           ms(a.ticks[2][1], a.judged), ms(a.self, a.frames), ms(a.loopJudged, a.judged));
  out.push_back(b);
  std::string s = "terrain hold beside the skip: repeat: items/partner/same inputs/in runs (in all that pay), ms of the partners:";
  auto cell = [&](const char* name, int m, int v) {
    s += std::string(" ") + name;
    for (int k = 0; k < kCls; ++k) {
      const Cell& c = a.c[m][k][v];
      snprintf(b, sizeof(b), " %s %.0f/%.0f/%.0f/%.0f (%.0f) %.3f", thold::kFamNames[k], per(c.items, a.judged), per(c.rep, a.judged), per(c.same, a.judged), per(c.in[0], a.judged), per(c.in[1], a.judged), ms(c.repTicks, a.judged));
      s += b;
    }
    s += ";";
  };
  cell("peripheryR<L", kPair, 1), cell("focusR<L", kPair, 3), cell("focusL<any", kAny, 2), cell("focusR<any", kAny, 3);
  uint64_t reps[kCls] = {};
  for (int k = 0; k < kCls; ++k) reps[k] = a.c[kPair][k][1].rep + a.c[kPair][k][3].rep;
  const double least[2] = {Best(a, 0, false, tscUs), Best(a, 1, false, tscUs)}, most[2] = {Best(a, 0, true, tscUs), Best(a, 1, true, tscUs)};
  snprintf(b, sizeof(b),
           " R<L other inputs %% item/heights/place patch %.0f/%.0f/%.0f inst %.0f/%.0f/%.0f, ties %.1f; worth_ms least=%.3f most=%.3f (patch %.3f..%.3f inst %.3f..%.3f, requests not charged) line=%.2f %s",
           pct(a.part[0][0], reps[0]), pct(a.part[0][1], reps[0]), pct(a.part[0][2], reps[0]), pct(a.part[1][0], reps[1]), pct(a.part[1][1], reps[1]), pct(a.part[1][2], reps[1]), per(a.c[kPair][0][1].tie + a.c[kPair][0][3].tie + a.c[kPair][1][1].tie + a.c[kPair][1][3].tie, a.judged), least[0] + least[1], most[0] + most[1],
           least[0], most[0], least[1], most[1], kLineMs,
           a.judged < 100 || a.dropped * 20 > a.judged ? "NOT ENOUGH FRAMES" : most[0] + most[1] < kLineMs ? "DROP" : "not dropped");
  out.push_back(s + b);
  uint64_t rep[kViews] = {}, ticks = 0, taken = 0;
  for (int k = 0; k < kCls; ++k)
    for (int v = 0; v < kViews; ++v) rep[v] += a.c[kAny][k][v].rep, ticks += a.c[kAny][k][v].repTicks, taken += a.c[kAny][k][v].taken;
  snprintf(b, sizeof(b),
           "terrain hold beside the skip: one walk: put down %.0f; partners/runs/out of order: peripheryR %.0f/%.1f/%.1f focusL %.0f/%.1f/%.1f focusR %.0f/%.1f/%.1f; their items cost %.3f ms; net_ms least=%.3f most=%.3f "
           "(requests and the third class's runs not charged)%s",
           per(taken, a.judged), per(rep[1], a.judged), per(a.cuts[1], a.judged), per(a.back[1], a.judged), per(rep[2], a.judged), per(a.cuts[2], a.judged), per(a.back[2], a.judged), per(rep[3], a.judged),
           per(a.cuts[3], a.judged), per(a.back[3], a.judged), ms(ticks, a.judged), OneWalk(a, false, tscUs), OneWalk(a, true, tscUs), a.judged < 100 || a.dropped * 20 > a.judged ? " NOT ENOUGH FRAMES" : "");
  out.push_back(b);
  return out;
}

// ---------------------------------------------------------------------------
// Worker, once a second, after the lever's tick
// ---------------------------------------------------------------------------
bool g_in = false, g_said = false;
ULONGLONG g_t0 = 0, g_last = 0;
void Reset() {  // no hook is in
  g_acc = g_now = g_out = Acc{}, g_f = thold::Frame{}, g_map = titem::ViewMap{};
  g_nTex = g_depth = 0, g_frame = ~0ull, g_seq = 0, g_judge = false, g_whole = true, g_call = nullptr, g_ask = 0;
}
void Print(const Acc& a, bool last) {
  for (const std::string& l : Lines(a, static_cast<double>(GetTickCount64() - g_t0) / 1000, last, g_tscUs)) Log("%s", l.c_str());
}
// The lever gets the slot back as it had it. False: a call is still inside; asked again at the next tick.
bool Leave(int waitMs) {
  g_on = false;
  tslots::Swap(&kRide, &eiskip::kObserver);  // no: the lever has let the slot go already, and the census with it
  if (!tslots::Drain(waitMs)) return false;
  Print(g_acc, true);
  Reset();
  g_in = g_said = false;
  Log("terrain hold beside the skip: off");
  return true;
}
void Tick(bool on, int logSec, double tscHz) {
  if ((!on && !g_in) || g_exit.load()) return;
  if (g_in && (!on || tslots::g_obs.load() != &kRide)) {
    Leave(200);
    return;
  }
  const ULONGLONG now = GetTickCount64();
  if (!g_in) {
    if (tscHz <= 0) return;
    if (!eiskip::g_lever.load() || !LeverRuns() || tslots::g_obs.load() != &eiskip::kObserver) {
      if (!g_said) Log("terrain hold beside the skip: waits for [D3D] EmptyItemSkip to leave items out");
      g_said = true;
      return;
    }
    Reset();
    thold::g_env = thold::Env{eiskip::g_env.vtMat, eiskip::g_env.vtInst};
    g_rd = ~0ull;
    for (int i = 0; i < 2000; ++i) {
      const uint64_t a = __rdtsc();
      g_rd = (std::min)(g_rd, static_cast<uint64_t>(__rdtsc() - a));
    }
    g_tscUs = tscHz / 1e6, g_spike = static_cast<uint64_t>(tscHz / 1e6 * 50), g_t0 = g_last = now;
    g_on = true;
    if (g_exit.load() || !tslots::Swap(&eiskip::kObserver, &kRide)) {
      g_on = false;
      return;
    }
    g_in = true;
    Log("terrain hold beside the skip: on, measure only, one frame in 16 judged, each line counts from here build=%s", DCSQV_COMMIT);
    return;
  }
  if (g_ask.load(std::memory_order_acquire) == 2) Print(g_out, false), g_ask.store(0, std::memory_order_release);
  if (!g_ask.load() && now - g_last >= static_cast<ULONGLONG>(logSec) * 1000) g_last = now, g_ask.store(1, std::memory_order_release);
}
void Quiesce() { g_exit = true, g_on = false; }  // DCS is closing: only passes on from here
void Shutdown() {  // before the lever's
  if (g_in) Leave(2000);
}

}  // namespace tride
