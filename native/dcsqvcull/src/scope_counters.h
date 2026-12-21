// [Diag] TerrainItemsScope=1 (default 0, measure only; notes/scope-counters.md): what a renderer of our own for DCS's terrain items could
// leave out, put in another order or do in one piece. Read at the moment TerrainItems=1 goes in; alone it does nothing.
// No hook of its own: terrain_items.h calls it from its item hook, and its read-back brings the instance counts. DCS draws every item
// itself with its own arguments; from the context only what is bound is read, and nothing is set.
//
// With it on two frames in 64 are read (frame 0 and 3 of each 64) instead of one in TerrainItemsEmptyEvery:
//   empty    an instancer item is empty when every indirect draw it made had 0 instances. Pairs: of the items empty in frame 0, how many
//            had instances again in frame 3, which is as old as a read-back is when it can be used. Long: from frame 3 to the next 0.
//   trees    the distant trees, by what is bound at their draws (vb_spread.h Identify)
//   order    cascades and flat shadows: may the draws of this kind change places among themselves? From the states at each indirect draw;
//            of a patch only the state its last draw left is seen
// and in one frame in 4 the item clock's time (its own, taken before anything here runs) is put under what the last read said of the item:
// empty, filled, a tree, with the trees' own draw hook in or out.
// An item is told apart by its address and its column: the G-buffer view (depth texture), the cascade (pass name), the flat shadows. A view not
// known is not counted. After a mission event, other view textures or a jump of the frame number all that was read is forgotten. An address
// freed and used again between two reads is not noticed: it can only add refills or put one item's time in the wrong class.
// A draw whose count could not be copied (no room, no argument buffer, a GPU predicate) takes its item out of that frame.
// Render thread only; the worker gets a copy (terrain_items.h). Included from terrain_items.h, inside main.cpp's anonymous namespace.
#pragma once

namespace scopec {

constexpr uint64_t kPeriod = 64, kPair = 3, kTimeEvery = 4, kTimePhase = 2, kStale = 2 * kPeriod;
constexpr int kCols = 11, kOther = 10;  // 0..3 G-buffer views, 4 another one, 5..8 cascades, 9 flat, 10 the rest (not judged)
const char* const kColNames[kCols] = {"gb0", "gb1", "gb2", "gb3", "gbx", "c0", "c1", "c2", "c3", "flat", "other"};
constexpr int kGroups = 3;  // G-buffer, cascades, flat
const char* const kGroupNames[kGroups] = {"gbuffer", "cascades", "flat"};
constexpr size_t kMaxItems = 1u << 18;
constexpr size_t kMaxFrame = 1 << 14;  // items of one read frame, as many as terrain_items.h has room for draws
constexpr int kMaxCombos = 64;

std::atomic<bool> g_on{false};
inline bool On() { return g_on.load(std::memory_order_relaxed); }
inline bool Sampled(uint64_t f) { return f % kPeriod == 0 || f % kPeriod == kPair; }
inline bool Timed(uint64_t f) { return f % kTimeEvery == kTimePhase; }  // never a read frame
inline int GroupOfCol(int c) { return c <= 4 ? 0 : c <= 8 ? 1 : c == 9 ? 2 : -1; }
int g_cascade = -1;  // of the pass that runs; -1: none, or a name not known
inline int ColOf(int group, int view) {
  if (group == 0) return view < 4 ? view : kOther;
  if (group == 1 && g_cascade >= 0) return 5 + g_cascade;
  return group == 2 ? 9 : kOther;
}
inline int CascadeOf(const char* n) {
  const char* p = strstr(n, "CascadeShadowPass");
  return p && p[17] >= '0' && p[17] <= '3' && !p[18] ? p[17] - '0' : -1;
}

// ---------------------------------------------------------------------------
// May the draws of a pass change places? Only among draws of one and the same kind: a draw that keeps the nearest and one that keeps the
// farthest, or one that only tests and one that writes, do not go together.
// ---------------------------------------------------------------------------
enum Kind : int { kNothing, kNear, kFar, kMin, kMax, kTies, kFixed, kKinds };  // kTies: free but for two at the very same depth
const char* const kKindNames[kKinds] = {"nothing", "near", "far", "min", "max", "ties", "fixed"};
// targets: the colour targets bound. uav: an unordered view is bound at the output.
inline Kind JudgeKind(const D3D11_DEPTH_STENCIL_DESC& d, const D3D11_BLEND_DESC& b, uint32_t targets, bool depth, bool uav) {
  if (uav) return kFixed;
  if (depth && d.StencilEnable && d.StencilWriteMask) {
    for (const auto* f : {&d.FrontFace, &d.BackFace})
      if (f->StencilFailOp != D3D11_STENCIL_OP_KEEP || f->StencilDepthFailOp != D3D11_STENCIL_OP_KEEP || f->StencilPassOp != D3D11_STENCIL_OP_KEEP) return kFixed;
  }
  bool colour = false, blended = false, mn = true, mx = true;
  for (int i = 0; i < 8; ++i) {
    const D3D11_RENDER_TARGET_BLEND_DESC& t = b.RenderTarget[b.IndependentBlendEnable ? i : 0];
    if (!(targets >> i & 1) || !t.RenderTargetWriteMask) continue;
    colour = true, blended |= t.BlendEnable != 0;
    mn = mn && t.BlendEnable && t.BlendOp == D3D11_BLEND_OP_MIN && t.BlendOpAlpha == D3D11_BLEND_OP_MIN;
    mx = mx && t.BlendEnable && t.BlendOp == D3D11_BLEND_OP_MAX && t.BlendOpAlpha == D3D11_BLEND_OP_MAX;
  }
  const bool test = depth && d.DepthEnable, write = test && d.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL;
  if (test && d.DepthFunc == D3D11_COMPARISON_NEVER) return kNothing;
  const bool nearest = d.DepthFunc == D3D11_COMPARISON_LESS || d.DepthFunc == D3D11_COMPARISON_LESS_EQUAL;
  const bool farthest = d.DepthFunc == D3D11_COMPARISON_GREATER || d.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
  if (!colour) return !write ? kNothing : nearest ? kNear : farthest ? kFar : kFixed;
  if (!test) return mn ? kMin : mx ? kMax : kFixed;
  return write && (nearest || farthest) && !blended ? kTies : kFixed;  // a test without a write hangs on who writes that depth, and when
}

// ---------------------------------------------------------------------------
// What is counted
// ---------------------------------------------------------------------------
struct Sum {
  uint64_t n = 0, ticks = 0;
  void Add(uint64_t t) { ++n, ticks += t; }
};
struct Col {
  uint64_t read = 0, empty = 0;                      // items of the read frames
  uint64_t pairN = 0, pairEmpty = 0, pairFull = 0;   // seen in both frames of a pair; of them empty in the first; of those filled in the second
  uint64_t longN = 0, longEmpty = 0, longFull = 0;   // the same over the rest of the period
  Sum asEmpty, asFull, unknown;                      // timed frames, by what the last read said
  Sum tree[2], rest[2];                              // timed frames: trees, other instancers; [1] the trees' own draw hook is set out
  uint64_t draws[kKinds] = {}, patches[kKinds] = {}; // cascades and flat shadows, read frames: indirect draws; patches by their last state
};
struct Combo {
  const void *vs = nullptr, *ps = nullptr, *blend = nullptr, *ds = nullptr;
  uint32_t targets = 0;
  bool depth = false, uav = false;
  int group = 0, cls = 0;
  uint32_t func = 0, write = 0, stencil = 0, blendOn = 0;  // in words for the log
  Kind kind = kFixed;
  uint64_t n = 0;
};
struct Acc {
  uint64_t timed[2] = {};                                   // timed frames, by the trees' hook
  uint64_t read = 0, lost = 0, cut = 0, noDraw = 0, twice = 0, cleared = 0, late = 0, combosFull = 0, blank = 0, breaks = 0, over = 0;
  Col c[kCols];
  Combo combo[kMaxCombos];
  int nCombo = 0;
};
struct Draw {  // one item of a read frame
  uint64_t key = 0;
  uint32_t at = 0, n = 0;  // its instance counts
  uint8_t col = 0;
  bool tree = false, bad = false;
};
struct Was {
  uint64_t f = ~0ull, prev = ~0ull, done = ~0ull, bad = ~0ull;  // the last read frame it was in, the one before, the last one judged, one with a count missing
  bool empty = false, prevEmpty = false, tree = false;
};

Acc g_acc, g_taken;
std::unordered_map<uint64_t, Was> g_was;
std::vector<Draw> g_cur;  // the open read frame
std::atomic<bool> g_treesOut{false}, g_mission{false};
bool g_outNow = false;    // of the frame that runs
uint64_t g_learns = 0;    // of the view map
UINT g_uavs = D3D11_PS_CS_UAV_REGISTER_COUNT;
struct {                  // the item that is drawn now, in a read frame
  bool bad = false;
  uint32_t draws = 0, trees = 0;
} g_item;

inline uint64_t KeyOf(const void* item, int col) { return reinterpret_cast<uintptr_t>(item) ^ static_cast<uint64_t>(col) << 56; }

// A read frame's counts have come, in the order of the frames.
void Read(uint64_t frame, const std::vector<Draw>& items, const uint32_t* counts, Acc& a) {
  ++a.read;
  if (g_was.size() + items.size() > kMaxItems) g_was.clear(), ++a.cleared;
  for (const Draw& d : items) {
    if (d.bad) {
      ++a.cut, g_was[d.key].bad = frame;
      continue;
    }
    if (!d.n) {
      ++a.noDraw;
      continue;
    }
    bool empty = true;
    for (uint32_t i = 0; i < d.n; ++i) empty = empty && !counts[d.at + i];
    Was& w = g_was[d.key];
    if (w.f != ~0ull && w.f > frame) {
      ++a.late;
      continue;
    }
    if (w.f == frame) w.empty = w.empty && empty, w.tree = w.tree && d.tree, ++a.twice;  // drawn twice in this view: empty, or a tree, only if both were
    else w.prev = w.f, w.prevEmpty = w.empty, w.f = frame, w.empty = empty, w.tree = d.tree;
  }
  for (const Draw& d : items) {
    auto it = d.n ? g_was.find(d.key) : g_was.end();
    if (it == g_was.end() || it->second.f != frame || it->second.done == frame) continue;
    Was& w = it->second;
    if (w.bad == frame) {  // one of its draws is not known, so nothing is
      w.f = w.prev = ~0ull;
      continue;
    }
    w.done = frame;
    Col& c = a.c[d.col];
    ++c.read, c.empty += w.empty;
    if (w.prev == ~0ull) continue;
    const uint64_t gap = frame - w.prev;
    if (gap == kPair) ++c.pairN, c.pairEmpty += w.prevEmpty, c.pairFull += w.prevEmpty && !w.empty;
    else if (gap == kPeriod - kPair) ++c.longN, c.longEmpty += w.prevEmpty, c.longFull += w.prevEmpty && !w.empty;
  }
}
// A timed frame: DCS's own time for this instancer item.
void Price(uint64_t frame, const void* item, int col, uint64_t ticks, Acc& a) {
  Col& c = a.c[col];
  auto it = g_was.find(KeyOf(item, col));
  if (it == g_was.end() || it->second.f == ~0ull || frame - it->second.f > kStale) return c.unknown.Add(ticks);
  (it->second.empty ? c.asEmpty : c.asFull).Add(ticks);
  (it->second.tree ? c.tree : c.rest)[g_outNow].Add(ticks);
}
// Between two frames, before anything of the one that ended is used. True: a mission event, other view textures or a jump of the frame number,
// so what was read before does not belong to what comes; the frames still on their way are dropped too.
bool Boundary(uint64_t frame, uint64_t before, uint64_t learns, bool* mission) {
  *mission = g_mission.exchange(false);
  if (!*mission && learns == g_learns && frame == before + 1) return false;
  g_learns = learns;
  g_was.clear(), g_cur.clear();
  ++g_acc.breaks;
  return true;
}
void NewFrame(uint64_t frame) {
  g_outNow = g_treesOut.load(std::memory_order_relaxed);
  if (Timed(frame)) ++g_acc.timed[g_outNow];
  g_cur.clear();
}
void NoteMission() {
  if (On()) g_mission = true;
}
// Pass begins and ends (diag_kit.h, render thread), while TerrainItems is on. A pass inside a cascade belongs to it.
void OnPass(const void* pass, bool begin, int depth) {
  static int8_t in[dpass::kMaxDepth] = {};
  if (!On() || depth < 0 || depth >= dpass::kMaxDepth) return;
  const int out = depth > 0 ? in[depth - 1] : -1;
  if (!begin) return void(g_cascade = out);
  char name[40];
  dpass::InlineNameRaw(pass, name, sizeof(name));
  const int c = CascadeOf(name);
  in[depth] = static_cast<int8_t>(c >= 0 ? c : out), g_cascade = in[depth];
}

// ---------------------------------------------------------------------------
// What is bound at DCS's draws (read frames). Every reference taken is given back at once; what is kept is an identity.
// ---------------------------------------------------------------------------
bool Predicated(ID3D11DeviceContext* c) {
  ID3D11Predicate* p = nullptr;
  BOOL v = FALSE;
  c->GetPredication(&p, &v);
  if (p) p->Release();
  return p != nullptr;
}
bool IsTree(ID3D11DeviceContext* c) {
  vbsp::DrawIa ia;
  ID3D11Buffer *ib = nullptr, *vb = nullptr;
  D3D11_BUFFER_DESC d{};
  c->IAGetIndexBuffer(&ib, &ia.ibFmt, &ia.ibOff);
  if (ib) ib->GetDesc(&d), ib->Release(), ia.ib = true, ia.ibBytes = d.ByteWidth;
  if (!ib || d.ByteWidth != vbsp::kIndexBytes) return false;
  c->IAGetVertexBuffers(0, 1, &vb, &ia.vbStride, &ia.vbOff);
  if (vb) vb->GetDesc(&d), vb->Release(), ia.vb = true, ia.vbBytes = d.ByteWidth;
  c->IAGetPrimitiveTopology(&ia.topo);
  return vbsp::Identify(ia) == vbsp::kMatch;
}
void NoteOrder(ID3D11DeviceContext* c, int col, int cls, Acc& a) {
  const int group = GroupOfCol(col);
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11BlendState* bs = nullptr;
  ID3D11DepthStencilState* ds = nullptr;
  ID3D11RenderTargetView* rt[8] = {};
  ID3D11DepthStencilView* dv = nullptr;
  ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT] = {};
  FLOAT factor[4];
  UINT mask = 0, ref = 0;
  Combo k;
  c->VSGetShader(&vs, nullptr, nullptr), c->PSGetShader(&ps, nullptr, nullptr);
  c->OMGetBlendState(&bs, factor, &mask), c->OMGetDepthStencilState(&ds, &ref);
  c->OMGetRenderTargets(8, rt, &dv);
  c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, g_uavs, u);
  k.vs = vs, k.ps = ps, k.blend = bs, k.ds = ds, k.depth = dv != nullptr, k.group = group, k.cls = cls;
  for (int i = 0; i < 8; ++i)
    if (rt[i]) k.targets |= 1u << i, rt[i]->Release();
  for (auto* x : u)
    if (x) k.uav = true, x->Release();
  int i = 0;
  for (; i < a.nCombo; ++i) {
    const Combo& o = a.combo[i];
    if (o.group == group && o.cls == cls && o.vs == k.vs && o.ps == k.ps && o.blend == k.blend && o.ds == k.ds && o.targets == k.targets && o.depth == k.depth && o.uav == k.uav) break;
  }
  if (i == a.nCombo) {
    D3D11_DEPTH_STENCIL_DESC dd = CD3D11_DEPTH_STENCIL_DESC(CD3D11_DEFAULT());
    D3D11_BLEND_DESC bd = CD3D11_BLEND_DESC(CD3D11_DEFAULT());
    if (ds) ds->GetDesc(&dd);
    if (bs) bs->GetDesc(&bd);
    k.kind = JudgeKind(dd, bd, k.targets, k.depth, k.uav);
    k.func = dd.DepthEnable ? dd.DepthFunc : 0, k.write = dd.DepthEnable && dd.DepthWriteMask, k.stencil = dd.StencilEnable != 0;
    for (int t = 0; t < 8; ++t)
      if ((k.targets >> t & 1) && bd.RenderTarget[bd.IndependentBlendEnable ? t : 0].BlendEnable) k.blendOn |= 1u << t;
    if (a.nCombo < kMaxCombos) a.combo[a.nCombo++] = k;
    else ++a.combosFull;
  }
  ++(cls ? a.c[col].draws : a.c[col].patches)[i < a.nCombo ? a.combo[i].kind : k.kind];
  if (i < a.nCombo) ++a.combo[i].n;
  if (vs) vs->Release();
  if (ps) ps->Release();
  if (bs) bs->Release();
  if (ds) ds->Release();
  if (dv) dv->Release();
}
// After one indirect draw of DCS's, in a read frame. copied: its instance count is on its way.
void Drawn(ID3D11DeviceContext* c, int col, bool copied, bool room = true) {
  if (col == kOther) return;
  g_acc.over += !room;
  g_item.bad |= !copied || Predicated(c);  // a predicate can drop the copy as well
  ++g_item.draws, g_item.trees += IsTree(c);
  if (GroupOfCol(col) > 0) NoteOrder(c, col, 1, g_acc);
}
// After DCS's draw of one item, in a read frame. Its instance counts begin at `at`.
void Seen(ID3D11DeviceContext* c, const void* item, int cls, int col, uint32_t at) {
  if (c && col != kOther && cls == 1 && g_cur.size() >= kMaxFrame) ++g_acc.over;
  else if (c && col != kOther && cls == 1) g_cur.push_back({KeyOf(item, col), at, g_item.draws, static_cast<uint8_t>(col), g_item.draws && g_item.trees == g_item.draws, g_item.bad});
  else if (c && col != kOther && GroupOfCol(col) > 0) NoteOrder(c, col, 0, g_acc);
  g_item = {};
}

void Reset(bool on) {  // before the hooks go in, or after they left
  g_acc = Acc{}, g_taken = Acc{};
  g_was = {}, g_cur = {}, g_item = {};
  g_mission = false, g_learns = 0;
  if (on) g_was.reserve(1u << 15), g_cur.reserve(1u << 13);
  g_on = on;
}

// ---------------------------------------------------------------------------
// Lines (readout_keysmoke.py reads them) and the self check of one window
// ---------------------------------------------------------------------------
std::string SelfCheck(const Acc& a) {
  if (a.read < 8) return "fewer than 8 frames read";
  if ((a.lost + a.blank) * 10 > a.read + a.lost + a.blank) return "more than 1 in 10 read frames lost or without an indirect draw";
  uint64_t read[kGroups] = {}, states[kGroups] = {}, pairs = 0, pairEmpty = 0, known = 0, unknown = 0, empty = 0, emptyTimed = 0, all = 0, trees = 0, views = 0;
  for (int i = 0; i < kOther; ++i) {
    const Col& c = a.c[i];
    read[GroupOfCol(i)] += c.read, pairs += c.pairN, pairEmpty += c.pairEmpty, empty += c.empty, all += c.read, emptyTimed += c.asEmpty.n;
    known += c.asEmpty.n + c.asFull.n, unknown += c.unknown.n, trees += c.tree[0].n + c.tree[1].n;
    uint64_t seen = 0;
    for (uint64_t n : c.draws) seen += n;
    states[GroupOfCol(i)] += seen;
    if (c.empty >= 20 && !c.asEmpty.n) return std::string("empty items never timed in ") + kColNames[i];
    if (i > 4 && c.read && !seen) return std::string("no state read in ") + kColNames[i];
    views += i < 4 && c.read;
  }
  for (int g = 0; g < kGroups; ++g)
    if (!read[g]) return std::string("no instancer item read in ") + kGroupNames[g];
  if (views < 4) return "fewer than four G-buffer views told apart";
  if (pairs < 500) return "fewer than 500 items seen in both frames of a pair";
  if (empty == all) return "every item empty";
  if (pairEmpty < 100) return "fewer than 100 empty items seen again in their pair";
  if (emptyTimed < 100) return "fewer than 100 empty items timed";
  if (known < 4 * unknown) return "more than 1 in 5 timed items never read";
  if (!trees) return "no distant tree";
  if (a.cut * 100 > all) return "more than 1 in 100 items with a count missing";
  if (a.twice * 20 > all) return "more than 1 in 20 items drawn twice in a view: their price is not known";
  if (a.over || a.cleared || a.combosFull || a.late) return "items or shaders did not fit, or a read came late";
  for (int g = 1; g < kGroups; ++g)
    if (!states[g]) return std::string("no state read in ") + kGroupNames[g];
  return "";
}
std::vector<std::string> Lines(const Acc& a, double sec, double tscHz, double floorTicks, bool (*hash)(void*, std::array<uint8_t, 16>*)) {
  std::vector<std::string> out;
  char b[500];
  auto ull = [](uint64_t x) { return static_cast<unsigned long long>(x); };
  auto per = [](uint64_t n, uint64_t f) { return f ? static_cast<double>(n) / static_cast<double>(f) : 0.0; };
  auto us = [&](const Sum& s) { return s.n && tscHz > 0 ? (std::max)(0.0, static_cast<double>(s.ticks) / static_cast<double>(s.n) - floorTicks) * 1e6 / tscHz : 0.0; };
  const uint64_t timed = a.timed[0] + a.timed[1];
  snprintf(b, sizeof(b), "terrain scope: sec=%.1f read=%llu lost=%llu timed=%llu cut=%llu nodraw=%llu twice=%llu cleared=%llu late=%llu blank=%llu breaks=%llu over=%llu", sec, ull(a.read), ull(a.lost),
           ull(timed), ull(a.cut), ull(a.noDraw), ull(a.twice), ull(a.cleared), ull(a.late), ull(a.blank), ull(a.breaks), ull(a.over));
  out.push_back(b);
  double emptyMs = 0;
  uint64_t pe = 0, pf = 0;
  for (int i = 0; i < kOther; ++i) {
    const Col& c = a.c[i];
    if (i == 4) continue;  // a view not known: nothing is counted there
    const double ms = per(c.empty, a.read) * us(c.asEmpty) / 1000;
    emptyMs += ms, pe += c.pairEmpty, pf += c.pairFull;
    snprintf(b, sizeof(b),
             "terrain scope empty: col=%s items_f=%.1f empty_f=%.1f pair_n=%llu pair_empty=%llu refilled=%llu long_n=%llu long_empty=%llu long_refilled=%llu "
             "empty_us=%.3f filled_us=%.3f unknown=%llu empty_ms=%.4f",
             kColNames[i], per(c.read, a.read), per(c.empty, a.read), ull(c.pairN), ull(c.pairEmpty), ull(c.pairFull), ull(c.longN), ull(c.longEmpty), ull(c.longFull),
             us(c.asEmpty), us(c.asFull), ull(c.unknown.n), ms);
    out.push_back(b);
  }
  snprintf(b, sizeof(b), "terrain scope empty total: empty_ms=%.4f pair_empty=%llu refilled=%llu", emptyMs, ull(pe), ull(pf));
  out.push_back(b);
  for (int o = 0; o < 2; ++o)
    for (int g = 0; g < kGroups && a.timed[o]; ++g) {
      Sum t, r;
      for (int i = 0; i < kOther; ++i)
        if (GroupOfCol(i) == g) t.n += a.c[i].tree[o].n, t.ticks += a.c[i].tree[o].ticks, r.n += a.c[i].rest[o].n, r.ticks += a.c[i].rest[o].ticks;
      snprintf(b, sizeof(b), "terrain scope trees: hook=%s group=%s frames=%llu trees_f=%.1f trees_us=%.3f trees_ms=%.4f others_f=%.1f others_us=%.3f others_ms=%.4f", o ? "out" : "in",
               kGroupNames[g], ull(a.timed[o]), per(t.n, a.timed[o]), us(t), per(t.n, a.timed[o]) * us(t) / 1000, per(r.n, a.timed[o]), us(r), per(r.n, a.timed[o]) * us(r) / 1000);
      out.push_back(b);
    }
  auto list = [](const uint64_t* v) {
    std::string s;
    for (int i = 0; i < kKinds; ++i) s += (i ? "/" : "") + std::to_string(v[i]);
    return s;
  };
  for (int i = 5; i < kOther; ++i) {  // nothing/near/far/min/max/ties/fixed
    snprintf(b, sizeof(b), "terrain scope order: col=%s draws=%s patches=%s", kColNames[i], list(a.c[i].draws).c_str(), list(a.c[i].patches).c_str());
    out.push_back(b);
  }
  std::vector<const Combo*> v;
  for (int i = 0; i < a.nCombo; ++i) v.push_back(&a.combo[i]);
  std::sort(v.begin(), v.end(), [](const Combo* x, const Combo* y) { return x->kind != y->kind ? x->kind > y->kind : x->n > y->n; });  // what keeps its order first, and all of it
  for (size_t i = 0; i < v.size() && (i < 16 || v[i]->kind >= kTies); ++i) {
    const Combo& k = *v[i];
    auto name = [&](const void* p) {
      std::array<uint8_t, 16> h{};
      char s[24];
      if (p && hash && hash(const_cast<void*>(p), &h)) snprintf(s, sizeof(s), "%02x%02x%02x%02x", h[0], h[1], h[2], h[3]);
      else snprintf(s, sizeof(s), "%p", p);
      return std::string(s);
    };
    snprintf(b, sizeof(b), "terrain scope shader: group=%s cls=%s kind=%s n=%llu vs=%s ps=%s func=%u write=%u stencil=%u targets=0x%x blend=0x%x uav=%d", kGroupNames[k.group],
             k.cls ? "inst" : "patch", kKindNames[k.kind], ull(k.n), name(k.vs).c_str(), name(k.ps).c_str(), k.func, k.write, k.stencil, k.targets, k.blendOn, k.uav ? 1 : 0);
    out.push_back(b);
  }
  const std::string bad = SelfCheck(a);
  out.push_back("terrain scope self: instrument=" + (bad.empty() ? std::string("OK") : "FAIL (" + bad + ")"));
  return out;
}

}  // namespace scopec
