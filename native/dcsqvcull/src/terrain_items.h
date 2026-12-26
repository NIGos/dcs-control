// B1 / G4 (Fable audit 2026-12-07 REPORT.md B1): the terrain item loop's CPU cost per item and per view, measure only.
// [Diag] TerrainItems=1 (default 0: nothing installed), TerrainItemsSec (summary period, default 10 s),
// TerrainItemsEmptyEvery (default 8: every Nth frame counts which Instancer2 items drew nothing; 0 off).
//
// What is timed [V edterrainGraphics41 2.9.32 / 2.9.33; found by content since update-robust S7c]: TerrainRenderable
// slot 6 = render(shadingModel, context, flags) runs one view's items; per item it calls the material's vt[8]:
// MetaMaterial (terrain patches: binders, FX Apply, draw) or MetaMaterial_Instancer2 (GPU-driven trees / buildings:
// setupParams, then up to two indirect draws through DX11Renderer vt[37]). Each item call is bracketed with __rdtsc
// (exclusive of nothing: the item's whole work), each render call too (the view's loop, items plus the loop's own
// work). The three vtables by RTTI name, the slot functions by their masked hashes, DX11Renderer vt[37] by its masked
// hash and its switch table (resolve/manifest_gen.h kLeverTerrainItems / kLeverTerrainItemsIndirect), any build; the
// slots written through the resolver's grants (slot_resolve.h). The first three belong to terrain_slots.h; this is its
// observer. All are render-stage functions (the parse with the terrain zone check runs earlier, in the terrain update):
// kWrite, so forbid.h and the generator's zone_guard refuse them should one ever lie in or call into the zone check.
// Grouping: the pass the render thread is in (diag_kit.h dpass: G-buffer, cascades, flat shadows, other) and, in the
// G-buffer, the view: DCS's own per-view depth target bound at the render call (each HMD view has its own persistent
// depth texture, bound only inside its passes [M memory note dcs-depth-targets]). Review 3: the view is that texture's
// identity, not its ordinal among the targets seen this frame (a skipped view shifted every later one and could move a
// periphery view into the focus pair, flipping the FocusTwin verdict). ViewMap learns texture -> HMD view from a frame
// with exactly four G-buffer depth textures in the QV shape (two periphery widths, then two larger focus widths, or, from a
// run of such frames, two smaller ones; the eyes equal, or, with a lens offset or a field of view set per eye, in the same
// ratio in both pairs, GitHub #78: 1826 / 1700 and 1960 / 1824; DCS renders periphery L, periphery R, focus L, focus R) and
// keeps it while later frames skip, add (MFD sensor views in F1) or reorder views; a texture it does not know is view 4
// "other" (not counted as focus). A new clean four-target frame with other textures (a resize, a new mission) relearns.
// Empty items: on every TerrainItemsEmptyEvery-th frame each indirect draw an Instancer2 item issues gets its
// InstanceCount (4 bytes at args offset + 4) copied into a buffer of ours (CopySubresourceRegion on DCS's immediate
// context, no binding changed), read back later without waiting; an item whose indirect draws all had 0 instances is
// empty. Those frames are counted for items but left out of every timing (the copies cost render-thread time).
// Nothing of the terrain recorder or the empty oracle is used or changed; the zone check and the decoder-adjacent
// functions are neither hooked nor read.
//
// Decision thresholds (REPORT.md B1), printed with the summary:
//   G-buffer item mean >= 1.6 us  -> a G-buffer terrain recorder can pay (up to ~1.5 ms); below: NO-GO;
//   focus views (2 + 3) loop >= 3.0 ms per frame, NET -> FocusTwin reopens; below: stays closed.
// The timer floor (two back-to-back __rdtsc, their mean, measured at install) is printed; per-item means are given raw and with the
// floor taken off. Review 3: the focus loop contains this instrument's own per-item work (two __rdtsc, the thread check,
// the histogram), so the verdict uses the loop net of it: items timed in views 2 + 3 per frame x the per-item overhead
// measured at install (ItemOverheadTicks: the item path around an empty call, against the empty call alone). The
// hook's extra call level is not in that figure (a few ns per item). Both the raw and the net loop are printed.
//
// Included once from main.cpp (main/features.inc, after diag_kit.h) inside its anonymous namespace.
#pragma once

#include "scope_counters.h"  // [Diag] TerrainItemsScope: empty items that fill again, distant trees, draw order

namespace titem {

constexpr int kTerrSlot = 6, kMatSlot = 8, kIndSlot = 37;  // the manifest's ETG_terrRender, ETG_*Render, DX_rendererIndirect

constexpr int kGroups = 4;  // gbuffer, cascades, flat, other
constexpr int kViews = 5;   // G-buffer HMD view 0..3 by depth texture identity, 4 = other; other groups use 0
constexpr int kCls = 2;     // 0 patch (MetaMaterial), 1 Instancer2
constexpr int kBins = 32;   // per-item histogram, 0.25 us per bin, the last one open
const char* const kGroupNames[kGroups] = {"gbuffer", "cascades", "flat", "other"};
const char* const kClsNames[kCls] = {"patch", "inst"};
const char* const kViewNames[kViews] = {"periph-L", "periph-R", "focus-L", "focus-R", "other"};

// Why no lever acts by view, for the levers' status lines.
constexpr char kNoViews[] = "the views are not told apart (not all four seen yet, no Quad Views, or its focus as wide as its periphery)";

// Texture -> HMD view (pure; offline tested). See the header.
struct ViewMap {
  static constexpr int kNarrowFrames = 30;
  const void* tex[4] = {};
  uint32_t w[4] = {};
  bool learnt = false;
  int agreed = 0;  // frames that showed the learnt order again, none its pairs exchanged between them: kNarrowFrames make it final
  uint64_t learns = 0;
  // the textures of a frame that proves nothing alone, the frames that showed them in this order, and g_quadFrame at the
  // last of them
  const void* next[4] = {};
  int nextSeen = 0;
  uint64_t nextQuad = 0;
  // Periphery L, R, focus L, R: each eye's focus wider than its periphery (1) or narrower (-1: Pimax Play's Performance, a
  // small focus of one's own), the two eyes' widths equal or in the same ratio in both pairs (each width rounded: up to
  // 2 px off). 0: not the four views.
  static int Shape(const uint32_t* wd) {
    const auto wider = [](uint32_t focus, uint32_t periphery) { return focus > periphery ? 1 : focus < periphery ? -1 : 0; };
    const int s = wider(wd[2], wd[0]);
    if (!s || wider(wd[3], wd[1]) != s) return 0;
    const int64_t a = static_cast<int64_t>(wd[1]) * wd[2], b = static_cast<int64_t>(wd[0]) * wd[3];
    return std::llabs(a - b) <= 2 * (static_cast<int64_t>(wd[0]) + wd[1] + wd[2] + wd[3]) ? s : 0;
  }
  // The learnt pairs the other way round: a frame cut between its views, not another layout.
  bool Exchanged(const void* const* t, const uint32_t* wd) const {
    for (int i = 0; i < 4; ++i)
      if (!learnt || t[i] != tex[i ^ 2] || wd[i] != w[i ^ 2]) return false;
    return true;
  }
  // A frame's G-buffer depth textures (distinct, first-bind order) and their widths: learnt when it has the QV shape. The
  // narrow one could also be a wide frame cut between its views, or stereo with two sensor pages behind the eyes: learnt
  // from kNarrowFrames of them running in the same order, each with a new frame of Quad Views culled. The same puts right
  // an order that a cut frame taught, while it is not final.
  bool Learn(const void* const* t, const uint32_t* wd, int n) {
    const int shape = n == 4 ? Shape(wd) : 0;
    if (!shape) return false;
    for (int i = 0; i < 4; ++i)
      if (!t[i]) return false;
    bool same = learnt;
    for (int i = 0; i < 4; ++i) same = same && tex[i] == t[i];
    if (same) {
      nextSeen = 0, agreed += agreed < kNarrowFrames;
      return true;
    }
    const bool exchanged = Exchanged(t, wd);
    if (exchanged && agreed == kNarrowFrames) return false;
    if (shape < 0 || exchanged) {
      if (exchanged) agreed = 0;
      const uint64_t quad = g_quadFrame.load(std::memory_order_relaxed);
      if (!std::equal(t, t + 4, next)) std::copy(t, t + 4, next), nextSeen = 0;
      else if (quad != nextQuad) ++nextSeen;
      nextQuad = quad;
      if (nextSeen < kNarrowFrames) return false;
    }
    for (int i = 0; i < 4; ++i) tex[i] = t[i], w[i] = wd[i];
    nextSeen = 0;
    learnt = true, agreed = 0;
    ++learns;
    return true;
  }
  int Lookup(const void* t) const {
    if (!learnt || !t) return 4;
    for (int i = 0; i < 4; ++i)
      if (tex[i] == t) return i;
    return 4;
  }
};

inline int GroupOf(int bucket) {
  switch (bucket) {
    case dpass::kGBuffer: return 0;
    case dpass::kCascade: return 1;
    case dpass::kFlat: return 2;
    default: return 3;
  }
}

struct Cell {
  uint64_t items = 0;       // all frames
  uint64_t timedItems = 0;  // timed frames only
  uint64_t ticks = 0;
  uint64_t hist[kBins] = {};
  // empty counting (sampled frames)
  uint64_t drawnItems = 0, emptyItems = 0, draws = 0, emptyDraws = 0;
};
struct ViewCell {
  uint64_t calls = 0, timedCalls = 0, ticks = 0;
};
struct Acc {
  uint64_t frames = 0, timedFrames = 0, sampledFrames = 0, readFrames = 0, lostFrames = 0, overflow = 0;
  Cell c[kGroups][kViews][kCls];
  ViewCell v[kGroups][kViews];
};

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
using tslots::MatFn;
using tslots::TerrFn;
using DrawFn = uint64_t(__fastcall*)(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f,
                                     uint64_t g);
DrawFn g_indOrig = nullptr;
void** g_indSlot = nullptr;

std::atomic<bool> g_on{false};
std::atomic<int> g_inHook{0};
std::atomic<int> g_emptyEvery{8};
double g_tscHzLocal = 0;
double g_floorTicks = 0;
double g_itemOvhTicks = 0;  // the instrument's own work per timed item (ItemOverheadTicks, at install)

ID3D11Device* g_dev = nullptr;          // AddRef'd while installed
ID3D11DeviceContext* g_ctx = nullptr;
std::atomic<bool> g_bufReady{false};
bool g_createOnRt = false;

// Render thread
Acc g_acc;
uint64_t g_frame = ~0ull;
bool g_sampled = false;
int g_depth = 0;  // nesting of render calls
int g_group = 3, g_view = 0;
bool g_inItem = false;
int g_itemCls = 0;
uint32_t g_itemSerial = 0;
ViewMap g_map;
const void* g_ftex[8] = {};  // this frame's G-buffer depth textures (identity only, no reference held)
uint32_t g_fw[8] = {};
int g_nf = 0;
// Worker handshake: the render thread hands its accumulator over at a frame boundary.
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Acc g_taken;

// Readback of InstanceCount per indirect draw (sampled frames)
constexpr uint32_t kMaxDraws = 16384;
constexpr int kStaging = 3;
ID3D11Buffer* g_gather = nullptr;
ID3D11Buffer* g_staging[kStaging] = {};
std::vector<uint32_t> g_meta[kStaging];  // group << 28 | view << 24 | cls << 23 | item (23 bits)
bool g_stPending[kStaging] = {};
std::vector<scopec::Draw> g_stItems[kStaging];  // TerrainItemsScope: the items of that frame
uint64_t g_stFrame[kStaging] = {};  // ... and its number; ~0: forgotten, its copy is not used
uint64_t g_stSerial = 0;    // frames copied so far
std::vector<uint32_t> g_curMeta;  // the open sampled frame's draws

inline uint32_t PackMeta(int g, int v, int c, uint32_t item) {
  return (static_cast<uint32_t>(g) << 28) | (static_cast<uint32_t>(v) << 24) | (static_cast<uint32_t>(c) << 23) |
         (item & 0x7fffff);
}

// Counts of one read frame (pure; offline tested): draws of one item are contiguous.
inline void CountEmpty(const uint32_t* meta, const uint32_t* inst, size_t n, Acc& a) {
  size_t i = 0;
  while (i < n) {
    const uint32_t m = meta[i];
    const int g = (m >> 28) & 7, v = (m >> 24) & 15, c = (m >> 23) & 1;
    const uint32_t item = m & 0x7fffff;
    bool any = false;
    size_t j = i;
    for (; j < n && meta[j] == m; ++j) {
      any |= inst[j] != 0;
      if (g < kGroups && v < kViews) {
        ++a.c[g][v][c].draws;
        if (!inst[j]) ++a.c[g][v][c].emptyDraws;
      }
    }
    (void)item;
    if (g < kGroups && v < kViews) {
      ++a.c[g][v][c].drawnItems;
      if (!any) ++a.c[g][v][c].emptyItems;
    }
    i = j;
  }
}

bool MakeBuffers() {
  if (g_bufReady.load()) return true;
  if (!g_dev) return false;
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = kMaxDraws * 4;
  d.Usage = D3D11_USAGE_DEFAULT;
  if (!g_gather && FAILED(g_dev->CreateBuffer(&d, nullptr, &g_gather))) return g_gather = nullptr, false;
  d.Usage = D3D11_USAGE_STAGING;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  for (auto*& s : g_staging)
    if (!s && FAILED(g_dev->CreateBuffer(&d, nullptr, &s))) return s = nullptr, false;
  g_bufReady = true;
  return true;
}
void ReleaseBuffers() {
  if (g_gather) g_gather->Release(), g_gather = nullptr;
  for (auto*& s : g_staging)
    if (s) s->Release(), s = nullptr;
  for (int i = 0; i < kStaging; ++i) g_stPending[i] = false, g_meta[i].clear(), g_stItems[i].clear();
  g_curMeta.clear();
  g_bufReady = false;
}

// Render thread: finished copies are read (never waiting).
void PollStaging() {
  for (int k = 0; k < kStaging; ++k) {
    const int i = scopec::On() ? static_cast<int>((g_stSerial + k) % kStaging) : k;  // TerrainItemsScope: the oldest first, it compares one with the next
    if (!g_stPending[i]) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (g_ctx->Map(g_staging[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) {
      if (scopec::On()) break;
      continue;
    }
    CountEmpty(g_meta[i].data(), static_cast<const uint32_t*>(m.pData), g_meta[i].size(), g_acc);
    if (scopec::On() && g_stFrame[i] != ~0ull) scopec::Read(g_stFrame[i], g_stItems[i], static_cast<const uint32_t*>(m.pData), scopec::g_acc);
    g_ctx->Unmap(g_staging[i], 0);
    g_stPending[i] = false;
    ++g_acc.readFrames;
  }
}

void NewFrame(uint64_t fc) {
  g_map.Learn(g_ftex, g_fw, g_nf);  // the frame that ended: a clean four-view frame (re)learns the map
  const bool scope = scopec::On();
  bool mission = false;
  const bool forget = scope && scopec::Boundary(fc, g_frame, g_map.learns, &mission);  // the frame that ended too
  if (forget) {
    for (uint64_t& f : g_stFrame) f = ~0ull;
    if (mission) g_map.learnt = false;
  }
  // The sampled frame that ends here goes to a staging buffer.
  if (scope && g_sampled && g_curMeta.empty()) ++scopec::g_acc.blank;
  if (scope && g_sampled && !g_curMeta.empty() && scopec::Predicated(g_ctx)) ++scopec::g_acc.lost, g_curMeta.clear();  // the copy could be dropped
  if (g_sampled && !g_curMeta.empty() && g_bufReady.load(std::memory_order_relaxed)) {
    const int s = static_cast<int>(g_stSerial % kStaging);
    if (scope && g_stPending[s]) PollStaging();
    if (g_stPending[s]) {
      ++g_acc.lostFrames;  // not read back in time: dropped
      if (scope) ++scopec::g_acc.lost;
      g_stPending[s] = false;
    }
    g_ctx->CopyResource(g_staging[s], g_gather);
    g_meta[s].swap(g_curMeta);
    if (scope) g_stItems[s].swap(scopec::g_cur), g_stFrame[s] = forget ? ~0ull : g_frame;
    g_stPending[s] = true;
    ++g_stSerial;
  }
  g_curMeta.clear();
  if (g_bufReady.load(std::memory_order_relaxed)) PollStaging();
  if (!g_swapDone.load(std::memory_order_acquire) && g_swapReq.load(std::memory_order_acquire)) {  // in this order: the worker clears the request first
    g_taken = g_acc;
    g_acc = Acc{};
    if (scope) scopec::g_taken = scopec::g_acc, scopec::g_acc = scopec::Acc{};
    g_swapDone.store(true, std::memory_order_release);
  }
  g_frame = fc;
  ++g_acc.frames;
  const int every = g_emptyEvery.load(std::memory_order_relaxed);
  if (!g_bufReady.load(std::memory_order_relaxed) && g_createOnRt && every > 0) MakeBuffers();
  g_sampled = every > 0 && g_bufReady.load(std::memory_order_relaxed) && (scope ? scopec::Sampled(fc) : fc % static_cast<uint64_t>(every) == 0);
  if (g_sampled)
    ++g_acc.sampledFrames;
  else
    ++g_acc.timedFrames;
  g_nf = 0;
  g_itemSerial = 0;
  if (scope) scopec::NewFrame(fc);
}

// The HMD view of the G-buffer render call: the bound depth texture looked up in the learnt map.
int ViewOfDsv() {
  if (!g_ctx) return 4;
  ID3D11DepthStencilView* d = nullptr;
  g_ctx->OMGetRenderTargets(0, nullptr, &d);
  if (!d) return 4;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  d->Release();
  if (!r) return 4;
  r->Release();  // the pointer is an identity only: DCS holds its depth targets
  const void* t = r;
  int i = 0;
  while (i < g_nf && g_ftex[i] != t) ++i;
  if (i == g_nf && g_nf < 8) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    D3D11_TEXTURE2D_DESC td{};
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    g_ftex[g_nf] = t, g_fw[g_nf] = td.Width, ++g_nf;
  }
  return g_map.Lookup(t);
}

inline bool OnRt() { return GetCurrentThreadId() == dpass::g_rt.load(std::memory_order_relaxed); }

void Render(TerrFn next, void* self, int shading, void* ctx, uint32_t flags) {
  if (!g_on.load(std::memory_order_relaxed) || !OnRt()) return next(self, shading, ctx, flags);
  g_inHook.fetch_add(1, std::memory_order_relaxed);
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc != g_frame && g_depth == 0) NewFrame(fc);  // never inside an item
  const int sg = g_group, sv = g_view;
  if (g_depth == 0) {
    g_group = GroupOf(dpass::g_cur);
    g_view = g_group == 0 ? ViewOfDsv() : 0;
  }
  ++g_depth;
  const uint64_t t0 = __rdtsc();
  next(self, shading, ctx, flags);
  const uint64_t dt = __rdtsc() - t0;
  --g_depth;
  if (g_depth == 0) {
    ViewCell& v = g_acc.v[g_group][g_view];
    ++v.calls;
    if (!g_sampled) ++v.timedCalls, v.ticks += dt;
  }
  g_group = sg, g_view = sv;
  g_inHook.fetch_sub(1, std::memory_order_relaxed);
}

// One item's bookkeeping (also timed by ItemOverheadTicks).
inline void Account(Cell& c, uint64_t dt, bool sampled, double tscHz) {
  ++c.items;
  if (!sampled) {
    ++c.timedItems;
    c.ticks += dt;
    const double us = tscHz > 0 ? dt * 1e6 / tscHz : 0;
    int b = static_cast<int>(us * 4.0);
    c.hist[b < 0 ? 0 : b >= kBins ? kBins - 1 : b]++;
  }
}
void Item(MatFn orig, int cls, void* mat, void* item, void* ctx, void* r) {
  if (!g_on.load(std::memory_order_relaxed) || !OnRt() || g_depth == 0 || g_inItem) return orig(mat, item, ctx, r);
  g_inItem = true;
  g_itemCls = cls;
  const size_t at = g_curMeta.size();
  const uint64_t t0 = __rdtsc();
  orig(mat, item, ctx, r);
  const uint64_t dt = __rdtsc() - t0;
  g_inItem = false;
  ++g_itemSerial;
  Account(g_acc.c[g_group][g_view][cls], dt, g_sampled, g_tscHzLocal);
  if (!scopec::On()) return;
  const int col = scopec::ColOf(g_group, g_view);
  if (g_sampled) scopec::Seen(g_ctx, item, cls, col, static_cast<uint32_t>(at));
  else if (cls == 1 && col != scopec::kOther && scopec::Timed(g_frame)) scopec::Price(g_frame, item, col, dt, scopec::g_acc);
}
const tslots::Observer kObserver = {"terrain items", &Render, &Item};

// DCS passes the place of a draw's arguments in 4-byte words (4 x it is the D3D call's offset: empty_skip2.h ArgsOf). Taken as bytes until
// 2026-12-16: what was read were counts, base vertices and bucket numbers of other draws, so the empty figures of earlier logs are void.
inline uint64_t ArgsByteOffset(uint64_t e) { return static_cast<uint64_t>(static_cast<uint32_t>(e)) * 4; }

uint64_t __fastcall IndHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f,
                            uint64_t g) {
  const uint64_t ret = g_indOrig(r, a, b, c, d, e, f, g);
  if (g_on.load(std::memory_order_relaxed) && OnRt() && g_sampled && g_inItem) {
    const int col = scopec::On() ? scopec::ColOf(g_group, g_view) : scopec::kOther;
    if (g_curMeta.size() >= kMaxDraws) {
      ++g_acc.overflow;
      scopec::Drawn(g_ctx, col, false, false);
      return ret;
    }
    ID3D11Buffer* args = nullptr;  // argsObj + 0x20 = the ID3D11Buffer [V terrain recorder AfterDraw]
    const uint64_t at = ArgsByteOffset(e);
    D3D11_BUFFER_DESC ad{};
    if (d && allocslab::ReadBytes(reinterpret_cast<uint8_t*>(d) + 0x20, &args, sizeof(args)) && args) args->GetDesc(&ad);
    if (args && at + 8 <= ad.ByteWidth) {  // D3D drops a copy from past the end: the count would be an old one
      const UINT off = static_cast<UINT>(at);
      D3D11_BOX box{off + 4, 0, 0, off + 8, 1, 1};
      g_ctx->CopySubresourceRegion(g_gather, 0, static_cast<UINT>(g_curMeta.size() * 4), 0, 0, args, 0, &box);
      g_curMeta.push_back(PackMeta(g_group, g_view, g_itemCls, g_itemSerial));
    } else {
      args = nullptr;
    }
    scopec::Drawn(g_ctx, col, args != nullptr);
  }
  return ret;
}

// ---------------------------------------------------------------------------
// Install (worker)
// ---------------------------------------------------------------------------
// The four slots in engine `e` (production: the payload's; tests: a private one) for the images etg / dx. empties:
// DX11Renderer vt[37] too. "" when all are found, verified and not hooked already; else why not.
struct Slots {
  slotres::Slot terr, mat, inst, ind;
};
std::string ResolveIn(resolve::Engine& e, const uint8_t* etg, const uint8_t* dx, bool empties, Slots* out) {
  namespace rg = resolve::gen;
  std::string line;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg, bases[rg::kdx11backend] = dx;
  slotres::Slot three[3];
  if (const char* why = tslots::ResolveIn(e, etg, three, &line)) return why;
  out->terr = three[0], out->mat = three[1], out->inst = three[2];
  out->ind = slotres::Slot{};
  if (empties) {
    if (const char* why = slotres::Lever(e, rg::kLeverTerrainItemsIndirect, bases, &line)) return why;
    if (!sfilt::ImageRelIs(dx, e.Dep(rg::DX_rendererIndirect).rva, rg::kSig_DX_rendererIndirect,
                           rg::kImageRelHash_DX_rendererIndirect))
      return "DX11Renderer vt[37]'s switch table differs from the analysed one";
    out->ind = slotres::At(e, dx, rg::DX_rendererIndirect);
    if (!out->ind.ok()) return "DX11Renderer vt[37] has no write grant";
  }
  if (out->ind.slot && *out->ind.slot != SlotOriginal(out->ind.slot)) return "DX11Renderer vt[37] is hooked already";
  return "";
}

// What a pair of clock reads around a piece of work adds to it, on average. Not the smallest pair: on this PC's CPU the counter
// moves in steps of 46-47 ticks (10 ns), a quarter of all back-to-back pairs read 1 tick, so the smallest is 0.2 ns and took
// nothing off (smoke 2026-12-16: 0.052 ms read where about 0.040 was spent). Sums over many pieces need the mean (7.4 ns there).
constexpr size_t kFloorPairs = 2000;
constexpr double kFloorMin = 8, kFloorMax = 400;  // ticks: no x86 reads its clock twice in less; more is a disturbed run
// One batch: the mean without the pairs that were interrupted; 0 = impossible.
inline double FloorOf(std::vector<uint64_t>& v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  const uint64_t cut = std::max<uint64_t>(v[v.size() / 2], 1) * 5;
  double sum = 0;
  size_t n = 0;
  for (uint64_t x : v)
    if (x <= cut) sum += static_cast<double>(x), ++n;
  const double m = sum / static_cast<double>(n);
  return m >= kFloorMin && m <= kFloorMax ? m : 0;
}
inline void FloorPairs(std::vector<uint64_t>& v) {
  volatile int sink = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    for (size_t k = 0; k < i % 13; ++k) sink = sink + 1;  // not always at the same point of the counter's step
    const uint64_t a = __rdtsc();
    const uint64_t b = __rdtsc();
    v[i] = b - a;
  }
}
void (*g_floorPairs)(std::vector<uint64_t>&) = &FloorPairs;  // the tests plant their own
constexpr const char* kNoFloor = "the timer floor cannot be measured (impossible readings): nothing timed";
// The middle one of five possible batches, impossible ones repeated; 0 after 25 batches: the caller must refuse (kNoFloor).
double TimerFloorTicks() {
  std::vector<uint64_t> v(kFloorPairs);
  double ok[5];
  int n = 0;
  for (int i = 0; i < 25 && n < 5; ++i) {
    g_floorPairs(v);
    if (const double m = FloorOf(v)) ok[n++] = m;
  }
  if (n < 5) return 0;
  std::sort(ok, ok + 5);
  return ok[2];
}

// The instrument's work per timed item, in ticks: the item path (thread check, two __rdtsc, Account) around an empty
// call, minus the empty call alone; the lower of 5 runs of 2000 (a preempted run only raises it).
volatile int g_emptyItemSink = 0;
__declspec(noinline) void __fastcall EmptyItem(void*, void*, void*, void*) { g_emptyItemSink = 0; }
double ItemOverheadTicks(double tscHz) {
  MatFn volatile fn = &EmptyItem;
  Cell scratch;
  double best = 1e30;
  for (int rep = 0; rep < 5; ++rep) {
    const uint64_t a0 = __rdtsc();
    for (int i = 0; i < 2000; ++i) {
      volatile DWORD tid = GetCurrentThreadId();
      (void)tid;
      const uint64_t t0 = __rdtsc();
      fn(nullptr, nullptr, nullptr, nullptr);
      Account(scratch, __rdtsc() - t0, false, tscHz);
    }
    const uint64_t a1 = __rdtsc();
    for (int i = 0; i < 2000; ++i) fn(nullptr, nullptr, nullptr, nullptr);
    const uint64_t a2 = __rdtsc();
    const double per = (static_cast<double>(a1 - a0) - static_cast<double>(a2 - a1)) / 2000.0;
    if (per < best) best = per;
  }
  return best > 0 ? best : 0.0;
}

bool Held() { return tslots::Held() && (!g_indSlot || tslots::Holds(g_indSlot, reinterpret_cast<void*>(&IndHook))); }  // every slot it looks on from
// Worker: counting on, unless DCS began to close (QuiesceForExit) since the install's check.
void Publish() {
  g_on = true;
  if (qvexit::g_exiting.load()) g_on = false;
}
bool g_leaving = false;  // worker: a call was still in at the last Uninstall; what it uses is kept until it has left
bool Uninstall(int waitMs = 500);
// Hooks in (the render thread starts counting at its next frame). Returns "" or why not.
std::string Install(double tscHz, bool scope = false) {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!etg || !dx) return "edterrainGraphics41.dll / dx11backend.dll not loaded";
  const tslots::Pin pin(etg, dx);
  if (!pin.m[0] || !pin.m[1]) return "a module is being unloaded";
  if (qvexit::g_exiting.load()) return "DCS is closing";
  if (g_leaving && !Uninstall()) return "a call of the last run is still in";
  const bool empties = g_emptyEvery.load() > 0;
  Slots sl;
  std::string why;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), etg, dx, empties, &sl);
  }
  if (!why.empty()) return why;
  g_tscHzLocal = tscHz;
  if (scope && !empties) return "TerrainItemsScope needs the empty count (TerrainItemsEmptyEvery above 0)";
  scopec::Reset(scope);
  g_floorTicks = TimerFloorTicks();
  if (!g_floorTicks) return kNoFloor;
  g_itemOvhTicks = ItemOverheadTicks(tscHz);
  g_map = ViewMap{};
  g_nf = 0;
  g_sampled = false;  // the last install may have ended inside a read frame
  g_dev = perfmon::DcsDevice();
  if (g_dev) {
    g_dev->GetImmediateContext(&g_ctx);
    if (scope) scopec::g_uavs = g_dev->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
    g_createOnRt = shadowinst::g_deviceSingleThreaded;
    if (empties && !g_createOnRt) MakeBuffers();
  }
  why = tslots::SetObserver(&kObserver);
  if (!why.empty()) {
    Uninstall();
    return why;
  }
  bool ok = true;
  if (ok && empties && g_ctx) {
    g_indOrig = reinterpret_cast<DrawFn>(*sl.ind.slot);
    ok = !qvexit::g_exiting.load() && slotres::Hook(sl.ind, reinterpret_cast<void*>(&IndHook), nullptr) && (g_indSlot = sl.ind.slot);
  }
  if (!ok) {
    Uninstall();
    return "a vtable slot could not be written";
  }
  g_acc = Acc{};
  g_frame = ~0ull;
  Publish();
  return "";
}

// Hooks out, then, once every call has left, the D3D objects released (worker or shutdown). False: a call is still in after waitMs;
// nothing it uses is released, and the next Uninstall or Install tries again.
bool Uninstall(int waitMs) {
  g_on = false;
  if (tslots::Holds(g_indSlot, reinterpret_cast<void*>(&IndHook))) UnhookSlot(g_indSlot, reinterpret_cast<void*>(g_indOrig));  // else another part's now
  g_indSlot = nullptr;
  g_leaving = !tslots::RemoveObserver(&kObserver, waitMs) || g_inHook.load() != 0;  // IndHook works only inside an item call of the observer
  if (g_leaving) return false;
  ReleaseBuffers();
  scopec::Reset(false);
  if (g_ctx) g_ctx->Release(), g_ctx = nullptr;
  if (g_dev) g_dev->Release(), g_dev = nullptr;
  g_swapReq = false;
  g_swapDone = false;
  return true;
}

// ---------------------------------------------------------------------------
// Summary (pure; offline tested)
// ---------------------------------------------------------------------------
inline void Merge(Acc& a, const Acc& b) {
  a.frames += b.frames, a.timedFrames += b.timedFrames, a.sampledFrames += b.sampledFrames;
  a.readFrames += b.readFrames, a.lostFrames += b.lostFrames, a.overflow += b.overflow;
  for (int g = 0; g < kGroups; ++g)
    for (int v = 0; v < kViews; ++v) {
      a.v[g][v].calls += b.v[g][v].calls, a.v[g][v].timedCalls += b.v[g][v].timedCalls;
      a.v[g][v].ticks += b.v[g][v].ticks;
      for (int c = 0; c < kCls; ++c) {
        Cell& x = a.c[g][v][c];
        const Cell& y = b.c[g][v][c];
        x.items += y.items, x.timedItems += y.timedItems, x.ticks += y.ticks;
        for (int k = 0; k < kBins; ++k) x.hist[k] += y.hist[k];
        x.drawnItems += y.drawnItems, x.emptyItems += y.emptyItems, x.draws += y.draws, x.emptyDraws += y.emptyDraws;
      }
    }
}
// Upper edge (us) of the bin holding quantile q.
inline double HistQ(const uint64_t* h, double q) {
  uint64_t n = 0;
  for (int k = 0; k < kBins; ++k) n += h[k];
  if (!n) return 0;
  const uint64_t want = static_cast<uint64_t>(std::ceil(q * static_cast<double>(n)));
  uint64_t run = 0;
  for (int k = 0; k < kBins; ++k) {
    run += h[k];
    if (run >= want) return (k + 1) * 0.25;
  }
  return kBins * 0.25;
}
struct Verdict {
  double gbItemUs = 0, gbPatchUs = 0, gbInstUs = 0;  // floor taken off
  double focusRawMs = 0;                             // views 2 + 3 loop per frame, as timed
  double focusItems = 0;                             // items timed in views 2 + 3 per timed frame
  double focusMs = 0;                                // the same net of the instrument's per-item work (the verdict)
  bool recorderGo = false, twinReopen = false;
};
inline Verdict Decide(const Acc& a, double tscHz, double floorTicks, double itemOvhTicks = 0) {
  Verdict r;
  if (tscHz <= 0) return r;
  const double us = 1e6 / tscHz;
  uint64_t n[kCls] = {}, t[kCls] = {};
  for (int v = 0; v < kViews; ++v)
    for (int c = 0; c < kCls; ++c) n[c] += a.c[0][v][c].timedItems, t[c] += a.c[0][v][c].ticks;
  auto mean = [&](uint64_t ticks, uint64_t cnt) {
    return cnt ? (static_cast<double>(ticks) / cnt - floorTicks) * us : 0.0;
  };
  r.gbPatchUs = mean(t[0], n[0]);
  r.gbInstUs = mean(t[1], n[1]);
  r.gbItemUs = mean(t[0] + t[1], n[0] + n[1]);
  const double tf = a.timedFrames ? static_cast<double>(a.timedFrames) : 1.0;
  r.focusRawMs = (a.v[0][2].ticks + a.v[0][3].ticks) * us / 1000.0 / tf;
  uint64_t fi = 0;
  for (int v = 2; v <= 3; ++v)
    for (int c = 0; c < kCls; ++c) fi += a.c[0][v][c].timedItems;
  r.focusItems = fi / tf;
  r.focusMs = std::max(0.0, r.focusRawMs - r.focusItems * itemOvhTicks * us / 1000.0);
  r.recorderGo = r.gbItemUs >= 1.6;
  r.twinReopen = r.focusMs >= 3.0;
  return r;
}
// The summary lines: "terrain items: ..." (one), "terrain items view: ..." (one per group/view with items),
// "terrain items B1: ..." (the verdict). Every per-frame figure divides by the frames it was measured in.
inline std::vector<std::string> FormatLines(const Acc& a, double sec, double tscHz, double floorTicks,
                                            double itemOvhTicks = 0) {
  std::vector<std::string> out;
  char b[512];
  const double us = tscHz > 0 ? 1e6 / tscHz : 0;
  snprintf(b, sizeof(b),
           "terrain items: sec=%.1f frames=%llu timed=%llu sampled=%llu read=%llu lost=%llu overflow=%llu floor_ns=%.1f "
           "item_ovh_ns=%.1f",
           sec, static_cast<unsigned long long>(a.frames), static_cast<unsigned long long>(a.timedFrames),
           static_cast<unsigned long long>(a.sampledFrames), static_cast<unsigned long long>(a.readFrames),
           static_cast<unsigned long long>(a.lostFrames), static_cast<unsigned long long>(a.overflow),
           floorTicks * us * 1000.0, itemOvhTicks * us * 1000.0);
  out.push_back(b);
  const double f = a.frames ? static_cast<double>(a.frames) : 1.0;
  const double tf = a.timedFrames ? static_cast<double>(a.timedFrames) : 1.0;
  for (int g = 0; g < kGroups; ++g)
    for (int v = 0; v < kViews; ++v) {
      const ViewCell& vc = a.v[g][v];
      if (!vc.calls) continue;
      std::string s;
      uint64_t vi = 0;
      for (int c = 0; c < kCls; ++c) vi += a.c[g][v][c].timedItems;
      const double loopMs = vc.ticks * us / 1000.0 / tf;
      snprintf(b, sizeof(b), "terrain items view: group=%s view=%d(%s) calls=%.2f loop_ms=%.3f loop_net_ms=%.3f",
               kGroupNames[g], v, g == 0 ? kViewNames[v] : "all", vc.calls / f, loopMs,
               std::max(0.0, loopMs - vi / tf * itemOvhTicks * us / 1000.0));
      s += b;
      for (int c = 0; c < kCls; ++c) {
        const Cell& x = a.c[g][v][c];
        const double m = x.timedItems ? static_cast<double>(x.ticks) / x.timedItems : 0.0;
        snprintf(b, sizeof(b), " %s_n=%.1f %s_us=%.3f %s_us_net=%.3f %s_p50=%.2f %s_p90=%.2f %s_ms=%.3f", kClsNames[c],
                 x.items / f, kClsNames[c], m * us, kClsNames[c], m > floorTicks ? (m - floorTicks) * us : 0.0,
                 kClsNames[c], HistQ(x.hist, 0.5), kClsNames[c], HistQ(x.hist, 0.9), kClsNames[c],
                 x.ticks * us / 1000.0 / tf);
        s += b;
        if (x.drawnItems) {
          snprintf(b, sizeof(b), " %s_drawn=%llu %s_empty_items_pct=%.1f %s_draws=%llu %s_empty_draws_pct=%.1f",
                   kClsNames[c], static_cast<unsigned long long>(x.drawnItems), kClsNames[c],
                   100.0 * x.emptyItems / x.drawnItems, kClsNames[c], static_cast<unsigned long long>(x.draws),
                   kClsNames[c], x.draws ? 100.0 * x.emptyDraws / x.draws : 0.0);
          s += b;
        }
      }
      out.push_back(s);
    }
  const Verdict r = Decide(a, tscHz, floorTicks, itemOvhTicks);
  snprintf(b, sizeof(b),
           "terrain items B1: gbuffer_item_us=%.3f patch_us=%.3f inst_us=%.3f -> gbuffer recorder %s (threshold 1.6 us); "
           "focus_loop_ms=%.3f focus_items=%.1f focus_loop_net_ms=%.3f -> FocusTwin %s (threshold 3.0 ms per frame on "
           "the net loop, views 2+3 by depth target identity)",
           r.gbItemUs, r.gbPatchUs, r.gbInstUs, r.recorderGo ? "GO" : "NO-GO", r.focusRawMs, r.focusItems, r.focusMs,
           r.twinReopen ? "REOPEN" : "stays closed");
  out.push_back(b);
  return out;
}

}  // namespace titem
