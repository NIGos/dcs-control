// EmptySkip v2 write watch ([RtMeasure] EmptySkip2; installed only while it is on). Sees every D3D11 entry point that
// can write a buffer the skip's proof reads, on DCS's immediate context, and says when it could not see them.
//
// Inputs watched (empty_live.h FastOnParse names them per chain): the Parse's t3 objects, t4 LODs, t8 blocks and
// addsubobjects' t1 sub-objects (tables), t7 instances, t9 block list, b10 and b11. A watched buffer that can be bound
// for a GPU write (UAV, stream output, render target bind flags) is "writable": its writes would come through draws and
// dispatches, which are not watched, so the glue never arms on it. For every other buffer the writes are exactly
// [D3D11 / D3D11.1; Hermes corpus audit 1, dx11backend's entry list]: Map (WRITE*) + Unmap, UpdateSubresource(1),
// CopyResource, CopySubresourceRegion(1), CopyStructureCount, DiscardResource, DiscardView(1); plus ExecuteCommandList
// (contents unknown: a gap) and SwapDeviceContextState (no buffer written; a gap only when it brings another context
// table, audit 2026-12-08 I2). Each of those entries is hooked here;
// ClearUnorderedAccessView* / ClearView / Dispatch* need a view that a non-writable buffer cannot have.
//   - ExecuteCommandList: DCS's lists are a gap. So is every list of this payload, except the shadow and G-buffer
//     recorders' inside their defrec::OwnedWritesEcl scope: those lists write only buffers tagged at creation
//     (deferred_rec.h "List writes"), so they are a gap only when a watched buffer carries the tag (Watched::listOwned).
//     Before 2026-12-08 every list of this payload passed as write-free; the recorders' lists hold the replayed casters'
//     constant buffers and offsets, written inside the list.
//   - Predication (SetPredication: W1's water blocks, w1_water.h BeginUnpred, or DCS's own): an UpdateSubresource made
//     while a predicate is set may be dropped by the GPU, so its bytes are not taken: the write is reported with its
//     content unknown (the glue's shadow of that buffer is then unknown until a write it can see settles it).
//
// Coverage, and d3d11's table toggle (vb_spread.h / fixation_depth.h R32 4.5: every draw, dispatch, copy, update,
// clear entry is one of d3d11's 22 toggled entries; a Flush, a GetData, a waiting Map or an ExecuteCommandList writes
// d3d11's "after flush" entries over them, the first call through one writes the normal entries back; neither ever
// puts a hook of ours back):
//   - our entries are 16-byte thunks outside this payload's image (absolute jumps to the hooks below), so the
//     payload's other context hooks (asub_grid.h's toggle points and upload capture, fixation_depth.h's) chain over
//     them as over d3d11's own entry (their R48 rule refuses only this image). A thunk is only ever put over d3d11's
//     own code (fixdepth::InD3d11), so it never forwards to another hook of ours: no mutual forwarding.
//   - a slot is covered when its chain reaches our thunk: the head is the thunk, or a registered co-tenant (a hook of
//     this payload whose forward pointer is a variable read at each call and refreshed from the slot at each re-arm:
//     asub_grid.h H_Tp*, fixation_depth.h UsHook / Us1Hook / toggle points, split_filter.h's ExecuteCommandList and
//     SwapDeviceContextState hooks) whose forward pointer leads to it.
//     Live 2026-12-08 (first EmptySkip2 flight): the split filter hooks ExecuteCommandList and SwapDeviceContextState
//     on DCS's context before the watch installs. They were not registered, so Arm found a payload hook at the head of
//     those two slots and refused it at every repair (refused = 2 x gaps), no check ever saw full coverage and every
//     toggle point became a gap (covered=0, skipped=0 for the whole flight). They are co-tenants now. Through the
//     split filter's hook our return address is that hook's: W_Ecl reads the real caller from sfilt::t_eclCaller.
//   - d3d11 never writes a thunk back, and a co-tenant re-arm takes the slot's current entry: once lost, coverage only
//     comes back through Arm here, which counts it. So "covered at two checks and no re-arm between" means no write
//     went past the watch in between. A loss found at a check, a re-arm outside a toggle point, an unknown command list:
//     a GAP. A gap starts a new epoch and calls g_onGap: the glue then treats every shadow, mirror and cached block as
//     unknown, and bumps its data generation (no proof made before the gap can arm).
//   - the toggle points we wrap (Map, Flush, GetData, ExecuteCommandList, SwapDeviceContextState) repair right after d3d11's call returns: if
//     every slot was covered before the call and some are lost after it, the toggle happened inside this call and no
//     other call ran since; one private 16-byte upload puts d3d11's normal entries back, then the thunks are put in
//     again (not a gap). A toggle inside a call we do not wrap is found at the next check: a gap.
//     Present (DXGI, not wrapped: the payload has no Present hook) is such a call: on WARP it leaves d3d11's NORMAL
//     entries in 6 watched slots (audit 2026-12-08 I2, empty_skip2_test.h RunPresentBoundary). The next check cannot tell
//     that from DCS writing through them after the Present, so it stays a gap; repairing it at the frame boundary would
//     be unsound. Only a hook around Present itself (inside it run DXGI, d3d11 and overlays, never DCS's terrain
//     writes) could make it a toggle point.
// Writes of this payload's own copies (staging buffers, read-backs) go to buffers that are never watched.
#pragma once
#include <intrin.h>

namespace eswatch {

using Ctx = ID3D11DeviceContext;
enum Slot : int {
  wMap = 0, wUnmap, wUpdate, wUpdate1, wCopy, wCopyRegion, wCopyRegion1, wCopyCount, wDiscardRes, wDiscardView,
  wDiscardView1, wEcl, wSwap, wFlush, wGetData, kSlots
};
const char* const kName[kSlots] = {"Map", "Unmap", "UpdateSubresource", "UpdateSubresource1", "CopyResource",
                                   "CopySubresourceRegion", "CopySubresourceRegion1", "CopyStructureCount",
                                   "DiscardResource", "DiscardView", "DiscardView1", "ExecuteCommandList",
                                   "SwapDeviceContextState", "Flush", "GetData"};
// what the glue registers (role) and how a buffer was written (kind)
enum Role : int { kTable = 0, kInst, kList, kCb10, kCb11, kRoles };
enum Kind : int { kUpdate = 0, kCopy, kMapped, kMapWrite, kDiscard, kKinds };
constexpr int kMaxWatched = 12;

struct Watched {
  ID3D11Resource* r = nullptr;  // AddRef'd while watched (an address can not come back as another buffer meanwhile)
  int role = -1;
  bool writable = false;        // UAV / SO / RT bind flags, or not a buffer: GPU writes possible, never proven
  bool listOwned = false;       // tagged as written inside the recorders' command lists (defrec::ListOwned)
  UINT bytes = 0;
  void* mapped = nullptr;       // a Map(WRITE*) in progress: its pointer (the content is taken at Unmap)
};

// glue callbacks (render thread). x0 / x1: the byte range written (x1 = the buffer's size when the whole of it);
// data: the new bytes of [x0, x1) when known (an upload, an unmapped write), else null.
void (*g_onWrite)(int idx, int role, int kind, UINT x0, UINT x1, const void* data) = nullptr;
void (*g_onGap)(const char* why) = nullptr;

std::atomic<bool> g_live{false};
Ctx* g_ctx = nullptr;  // DCS's immediate context (a key; chain_fast.h holds the reference)
extern void** g_vt;    // its context table (below, with the co-tenants)
int g_slot[kSlots];
void* volatile g_orig[kSlots] = {};  // our forward pointers: d3d11's own entries
void* g_thunk[kSlots] = {};
uint8_t* g_thunkPage = nullptr;  // never freed: a co-tenant may still forward into a thunk
Watched g_w[kMaxWatched];
std::atomic<uint64_t> g_epoch{1};
bool g_eclAllForeign = false;  // tests: the test program is this payload's image, so its command lists look like ours
ID3D11Buffer* g_tiny = nullptr;     // our 16-byte upload target (Normalize)
ID3D11Device* g_tinyDev = nullptr;  // its device (a key only)
thread_local bool t_inRepair = false;
std::atomic<uint64_t> c_writes{0}, c_gaps{0}, c_repairs{0}, c_rearms{0}, c_refused{0}, c_unmapCaptures{0},
    c_foreignEcl{0}, c_checks{0}, c_ownedEcl{0};
const char* g_lastGap = "";
// Why coverage is missing: the first slot whose chain does not reach our thunk, as found at the last check or toggle
// point that lost an entry, and per cause how often (render thread writes; Line() reads).
enum Lost : int { kLostNone = 0, kLostToggled, kLostNormal, kLostOurs, kLostOther, kLostCount };
const char* const kLostName[kLostCount] = {
    "none", "d3d11's after-flush entry (d3d11 toggled inside a call the watch does not wrap)",
    "d3d11's normal entry (written back outside a toggle point)", "a hook of this payload the watch cannot sit under",
    "another module's hook"};
int g_lastLostSlot = -1;
int g_lastLostKind = kLostNone;
const void* g_lastLostHead = nullptr;
std::atomic<uint64_t> c_lost[kLostCount] = {};

// A co-tenant: a hook of this payload sitting in one of our slots, and the variable it forwards through. A hook that
// keeps one forward variable per context table (d3dstate.h's D3D meter) names it through origOf(table) instead (null:
// that table is not one of its own, so the hook is not a co-tenant there).
struct Cotenant {
  int slot = -1;
  const void* hook = nullptr;
  void* volatile* orig = nullptr;
  void* volatile* (*origOf)(void** vt) = nullptr;
};
constexpr int kMaxCo = 32;
Cotenant g_co[kMaxCo];
int g_coN = 0;
// Hooks of headers included behind this one (compute_cull_lever.h): set before Install, put in by RegisterCotenants.
constexpr int kMaxLate = 4;
Cotenant g_late[kMaxLate];
int g_lateN = 0;
inline void AddCotenant(int slot, const void* hook, void* volatile* orig) {
  if (g_coN < kMaxCo && hook && orig) g_co[g_coN++] = Cotenant{slot, hook, orig, nullptr};
}
inline void AddCotenantPerTable(int slot, const void* hook, void* volatile* (*origOf)(void** vt)) {
  if (g_coN < kMaxCo && hook && origOf) g_co[g_coN++] = Cotenant{slot, hook, nullptr, origOf};
}
void** g_vt = nullptr;
// The forward variable of the co-tenant hook h in slot `slot`, or null when h is not a co-tenant there.
inline void* volatile* FindCo(int slot, const void* h) {
  for (int i = 0; i < g_coN; ++i) {
    if (g_co[i].slot != slot || g_co[i].hook != h) continue;
    if (g_co[i].orig) return g_co[i].orig;
    if (void* volatile* o = g_co[i].origOf(g_vt)) return o;
  }
  return nullptr;
}

// A second listener ([D3D] ComputeCull=2, compute_cull_lever.h), beside the watched set above: told of every write to any
// resource (from: the entry it came through), on whatever thread made it. Coverage it reads from Check and Epoch.
std::atomic<void (*)(ID3D11Resource* r, int from)> g_also{nullptr};
inline void Also(ID3D11Resource* r, int from) {
  if (auto f = g_also.load(std::memory_order_acquire)) f(r, from);
}

inline uint64_t Epoch() { return g_epoch.load(std::memory_order_acquire); }
inline void Gap(const char* why) {
  g_epoch.fetch_add(1, std::memory_order_acq_rel);
  c_gaps.fetch_add(1, std::memory_order_relaxed);
  g_lastGap = why;
  if (g_onGap) g_onGap(why);
}

// ---- the watched set (render thread) ----------------------------------------------------------------------------
inline bool WritableDesc(ID3D11Resource* r, UINT* bytes) {
  ID3D11Buffer* b = nullptr;
  if (!r || FAILED(r->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&b))) || !b) return true;
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  b->Release();
  if (bytes) *bytes = d.ByteWidth;
  // tiled: CopyTiles / UpdateTiles (ID3D11DeviceContext2) are not watched either
  return (d.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_RENDER_TARGET)) != 0 ||
         (d.MiscFlags & D3D11_RESOURCE_MISC_TILED) != 0;
}
// idx: the glue's fixed index of this input. True: a new resource there (the glue bumps its data generation).
inline bool Watch(int idx, ID3D11Resource* r, int role) {
  if (idx < 0 || idx >= kMaxWatched) return false;
  Watched& w = g_w[idx];
  if (w.r == r && w.role == role) return false;
  if (w.r) w.r->Release();
  w = Watched{};
  if (r) {
    r->AddRef();
    w.r = r, w.role = role;
    w.writable = WritableDesc(r, &w.bytes);
    w.listOwned = defrec::ListOwned(r);
  }
  return true;
}
inline void UnwatchAll() {
  for (Watched& w : g_w) {
    if (w.r) w.r->Release();
    w = Watched{};
  }
}
inline int Find(const void* r) {
  if (!r) return -1;
  for (int i = 0; i < kMaxWatched; ++i)
    if (g_w[i].r == r) return i;
  return -1;
}
inline bool AnyWritable() {
  for (const Watched& w : g_w)
    if (w.r && w.writable) return true;
  return false;
}
inline bool AnyListOwned() {
  for (const Watched& w : g_w)
    if (w.r && w.listOwned) return true;
  return false;
}
// A predicate set on the context: an UpdateSubresource now may be dropped by the GPU (its bytes are not taken).
std::atomic<uint64_t> c_predicated{0};
inline bool Predicated(Ctx* c) {
  ID3D11Predicate* p = nullptr;
  BOOL v = FALSE;
  c->GetPredication(&p, &v);
  if (!p) return false;
  p->Release();
  c_predicated.fetch_add(1, std::memory_order_relaxed);
  return true;
}
inline void Note(int idx, int kind, UINT x0, UINT x1, const void* data) {
  c_writes.fetch_add(1, std::memory_order_relaxed);
  if (g_onWrite) g_onWrite(idx, g_w[idx].role, kind, x0, x1, data);
}
inline bool Mine(Ctx* c) { return c == g_ctx && g_live.load(std::memory_order_relaxed) && !t_inRepair; }

// ---- coverage -----------------------------------------------------------------------------------------------------
inline bool SlotOk(int i) {
  if (!g_vt || g_slot[i] < 0) return false;
  const void* h = g_vt[g_slot[i]];
  for (int depth = 0; depth < 8; ++depth) {
    if (h == g_thunk[i]) return true;
    void* volatile* const co = FindCo(i, h);
    if (!co) return false;
    h = *co;
  }
  return false;
}
// The context's table is the one we sit in (audit 2026-12-08 I2). Another one (a SwapDeviceContextState to a state made
// for another interface): its calls are not seen; g_away remembers it until a check finds ours back (a gap there too).
bool g_away = false;  // render thread
inline bool TableHome(Ctx* c) {
  const bool home = c && g_vt && *reinterpret_cast<void***>(c) == g_vt;
  if (!home) g_away = true;
  return home;
}
inline bool HeadsOk() {
  if (g_ctx && g_vt && *reinterpret_cast<void***>(g_ctx) != g_vt) return false;
  for (int i = 0; i < kSlots; ++i)
    if (!SlotOk(i)) return false;
  return true;
}
// Slot i's chain end (the first entry that is neither our thunk nor a registered co-tenant) and what it is.
inline int LostKind(int i, const void** end) {
  if (end) *end = nullptr;
  if (!g_vt || g_slot[i] < 0) return kLostOther;
  const void* h = g_vt[g_slot[i]];
  for (int depth = 0; depth < 8; ++depth) {
    if (h == g_thunk[i]) return kLostNone;
    void* volatile* const co = FindCo(i, h);
    if (!co) break;
    h = *co;
  }
  if (end) *end = h;
  if (fixdepth::InD3d11(h)) return h == g_orig[i] ? kLostNormal : kLostToggled;
  return d3ds::InPayload(h) ? kLostOurs : kLostOther;
}
// The first slot not covered: remembered for the log line, counted by cause.
inline void NoteLost() {
  for (int i = 0; i < kSlots; ++i) {
    const void* end = nullptr;
    const int k = LostKind(i, &end);
    if (k == kLostNone) continue;
    g_lastLostSlot = i, g_lastLostKind = k, g_lastLostHead = end;
    c_lost[k].fetch_add(1, std::memory_order_relaxed);
    return;
  }
}
// Our thunk in slot i: at the head over d3d11's entry, or under the last registered co-tenant of the chain.
inline bool Arm(int i) {
  if (!g_vt || g_slot[i] < 0 || !g_thunk[i]) return false;
  void* volatile* via = nullptr;
  void* h = g_vt[g_slot[i]];
  for (int depth = 0; depth < 8; ++depth) {
    if (h == g_thunk[i]) return true;
    void* volatile* const co = FindCo(i, h);
    if (!co) break;
    via = co;
    h = *co;
  }
  if (h == g_thunk[i]) return true;
  if (!fixdepth::InD3d11(h)) {  // a proxy's entry, a third party's hook, an unregistered hook of ours: not over it
    c_refused.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  g_orig[i] = h;
  if (via) *via = g_thunk[i];
  else d3ds::WriteTablePointer(&g_vt[g_slot[i]], g_thunk[i]);
  c_rearms.fetch_add(1, std::memory_order_relaxed);
  return true;
}
// One private upload through d3d11's current entry: an "after flush" table is normal again after it.
inline void Normalize(Ctx* c) {
  ID3D11Device* d = nullptr;
  c->GetDevice(&d);
  if (g_tiny && d != g_tinyDev) g_tiny->Release(), g_tiny = nullptr;  // another device (the tests make several)
  if (!g_tiny) {
    g_tinyDev = d;
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (d && FAILED(d->CreateBuffer(&bd, nullptr, &g_tiny))) g_tiny = nullptr;
  }
  if (d) d->Release();
  static const uint32_t zero[4] = {};
  if (g_tiny) c->UpdateSubresource(g_tiny, 0, nullptr, zero, 0, 0);
}
inline bool Repair(Ctx* c) {
  t_inRepair = true;
  Normalize(c);
  bool all = true;
  for (int i = 0; i < kSlots; ++i)
    if (!SlotOk(i)) all = Arm(i) && all;
  t_inRepair = false;
  return all && HeadsOk();
}
// The glue's check (render thread; FrameStep and every chain it may arm): true = covered since the last check. A loss
// found here is a gap (repaired, but false: writes may have gone past the watch; the caller does not arm on it).
// Back-off. Live 2026-12-08 (block 2, before the co-tenant fix): no check ever covered, and every failed check and
// toggle point paid a repair (rearms 1.35 M, refused 59 M; ON - OFF about +2.4 ms in all 6 pairs) for no skip. A watch
// with no covered check for g_giveUpSec takes itself out for the session: one log line with the reason, the skip stays
// inert (no arm ever covered), nothing of it runs any more.
double g_giveUpSec = 10.0;  // the tests shorten it
std::atomic<bool> g_gaveUp{false};
int64_t g_coveredQpc = 0;  // render thread: the install, or the last check that found every slot covered
char g_gaveUpWhy[400] = "";
inline int64_t QpcNow() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
inline int64_t QpcFreq() {
  static const int64_t f = [] {
    LARGE_INTEGER x;
    QueryPerformanceFrequency(&x);
    return x.QuadPart;
  }();
  return f;
}
inline void Uninstall();
inline std::string WhyUncovered();
inline void GiveUp() {
  snprintf(g_gaveUpWhy, sizeof g_gaveUpWhy, "%s", WhyUncovered().c_str());
  g_gaveUp = true;
  Uninstall();
  Log("empty skip2 watch: no covered check for %.0f s (uncovered: %s; refused %llu, rearms %llu): watch taken out, the "
      "skip (and the compute cull, which reads it too) stays off for this session",
      g_giveUpSec, g_gaveUpWhy, (unsigned long long)c_refused.load(), (unsigned long long)c_rearms.load());
}
// Another component's give-up (the glue's: no chain armed for a long time, empty_skip_live.h GiveUpNoArm): the same
// end, with its reason (logged by the caller).
inline void GiveUpFor(const char* why) {
  snprintf(g_gaveUpWhy, sizeof g_gaveUpWhy, "%s", why);
  g_gaveUp = true;
  Uninstall();
}
inline bool Check(Ctx* c) {
  if (!g_live.load(std::memory_order_relaxed) || c != g_ctx || t_inRepair) return false;
  c_checks.fetch_add(1, std::memory_order_relaxed);
  if (!TableHome(c)) {
    Gap("the context's table is another one (its calls are not seen)");
    return false;
  }
  if (g_away) {  // back: what ran through the other table was not seen
    g_away = false;
    Gap("the context's table came back");
    Repair(c);
    return false;
  }
  if (HeadsOk()) {
    g_coveredQpc = QpcNow();
    return true;
  }
  NoteLost();
  Gap("an entry was lost between two checks");
  Repair(c);
  if (static_cast<double>(QpcNow() - g_coveredQpc) > g_giveUpSec * static_cast<double>(QpcFreq())) GiveUp();
  return false;
}
// HeadsOk for a caller that asks before each of hundreds of calls (compute_cull_lever.h): the heads, and the variable under
// a co-tenant at the head, are what they were when HeadsOk last said yes. Anything else: HeadsOk itself.
struct Seen {
  const void* head = nullptr;
  void* volatile* co = nullptr;
  const void* under = nullptr;
} g_seenHead[kSlots];
bool g_seenOk = false;  // render thread
inline bool HeadsOkFast() {
  if (g_seenOk && g_vt && g_ctx && *reinterpret_cast<void***>(g_ctx) == g_vt) {
    int i = 0;
    while (i < kSlots && g_vt[g_slot[i]] == g_seenHead[i].head && (!g_seenHead[i].co || *g_seenHead[i].co == g_seenHead[i].under)) ++i;
    if (i == kSlots) return true;
  }
  g_seenOk = false;
  if (!HeadsOk()) return false;
  for (int i = 0; i < kSlots; ++i) {
    Seen& s = g_seenHead[i];
    s = Seen{g_vt[g_slot[i]], nullptr, nullptr};
    if (s.head == g_thunk[i]) continue;
    s.co = FindCo(i, s.head), s.under = *s.co;
    if (s.under != g_thunk[i]) return true;  // two hooks above ours: asked in full each time
  }
  return g_seenOk = true;
}
// toggle points: before / after d3d11's call
inline bool TogglePre(Ctx* c) { return Mine(c) && HeadsOk(); }
inline void ToggleAfter(Ctx* c, bool pre) {
  if (!Mine(c) || HeadsOk()) return;
  if (!pre) NoteLost();  // lost before this call: why (a toggle inside this call is the expected case, not counted)
  const bool ok = Repair(c);
  if (pre && ok) {
    c_repairs.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Gap(pre ? "an entry could not be put back after a toggle" : "a toggle point ran while an entry was lost");
}

// ---- hooks --------------------------------------------------------------------------------------------------------
template <class F>
inline F O(int i) {
  return reinterpret_cast<F>(g_orig[i]);
}
using MapFn = HRESULT(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using UnmapFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT);
using UpdFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using Upd1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT,
                                         UINT, UINT);
using CopyFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, ID3D11Resource*);
using CopyRegFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT,
                                            const D3D11_BOX*);
using CopyReg1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*, UINT, UINT, UINT, UINT,
                                             ID3D11Resource*, UINT, const D3D11_BOX*, UINT);
using CopyCountFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Buffer*, UINT, ID3D11UnorderedAccessView*);
using DiscResFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*);
using DiscViewFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11View*);
using DiscView1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11View*, const D3D11_RECT*, UINT);
using EclFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11CommandList*, BOOL);
using SwapFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3DDeviceContextState*, ID3DDeviceContextState**);
using FlushFn = void(STDMETHODCALLTYPE*)(Ctx*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(Ctx*, ID3D11Asynchronous*, void*, UINT, UINT);

inline bool ShadowRole(int role) { return role == kList || role == kCb10 || role == kCb11; }

HRESULT STDMETHODCALLTYPE W_Map(Ctx* c, ID3D11Resource* r, UINT s, D3D11_MAP t, UINT f, D3D11_MAPPED_SUBRESOURCE* m) {
  const bool pre = TogglePre(c);
  const HRESULT hr = O<MapFn>(wMap)(c, r, s, t, f, m);
  if (Mine(c)) {
    if (SUCCEEDED(hr) && t != D3D11_MAP_READ) Also(r, wMap);
    const int k = SUCCEEDED(hr) && t != D3D11_MAP_READ ? Find(r) : -1;
    if (k >= 0) {
      Watched& w = g_w[k];
      if (ShadowRole(w.role) && s == 0 && m && m->pData && w.bytes) w.mapped = m->pData;  // the content comes at Unmap
      else Note(k, kMapWrite, 0, w.bytes, nullptr);
    }
    ToggleAfter(c, pre);
  }
  return hr;
}
void STDMETHODCALLTYPE W_Unmap(Ctx* c, ID3D11Resource* r, UINT s) {
  if (Mine(c))
    if (const int k = Find(r); k >= 0 && g_w[k].mapped) {
      // the mapped memory now holds exactly what the GPU will read (written bytes and, for a discard, whatever the
      // rest holds: the GPU reads that too)
      c_unmapCaptures.fetch_add(1, std::memory_order_relaxed);
      Note(k, kMapped, 0, g_w[k].bytes, g_w[k].mapped);
      g_w[k].mapped = nullptr;
    }
  O<UnmapFn>(wUnmap)(c, r, s);
}
inline void Range(const D3D11_BOX* b, UINT bytes, UINT& x0, UINT& x1) {
  x0 = b ? b->left : 0;
  x1 = b ? (std::min)(b->right, bytes) : bytes;
}
void STDMETHODCALLTYPE W_Update(Ctx* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  O<UpdFn>(wUpdate)(c, r, s, b, p, rp, dp);
  if (Mine(c)) Also(r, wUpdate);
  if (Mine(c))
    if (const int k = Find(r); k >= 0) {
      UINT x0, x1;
      Range(b, g_w[k].bytes, x0, x1);
      Note(k, kUpdate, x0, x1, s == 0 && !Predicated(c) ? p : nullptr);
    }
}
void STDMETHODCALLTYPE W_Update1(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p,
                                 UINT rp, UINT dp, UINT fl) {
  O<Upd1Fn>(wUpdate1)(c, r, s, b, p, rp, dp, fl);
  if (Mine(c)) Also(r, wUpdate1);
  if (Mine(c))
    if (const int k = Find(r); k >= 0) {
      UINT x0, x1;
      Range(b, g_w[k].bytes, x0, x1);
      if (fl & D3D11_COPY_DISCARD) Note(k, kDiscard, 0, g_w[k].bytes, nullptr);  // the rest is undefined now
      Note(k, kUpdate, x0, x1, s == 0 && !Predicated(c) ? p : nullptr);
    }
}
void STDMETHODCALLTYPE W_Copy(Ctx* c, ID3D11Resource* d, ID3D11Resource* src) {
  O<CopyFn>(wCopy)(c, d, src);
  if (Mine(c)) Also(d, wCopy);
  if (Mine(c))
    if (const int k = Find(d); k >= 0) Note(k, kCopy, 0, g_w[k].bytes, nullptr);
}
inline void CopyRange(int k, UINT x, ID3D11Resource* src, const D3D11_BOX* b) {
  UINT w = 0;
  if (b) w = b->right > b->left ? b->right - b->left : 0;
  else WritableDesc(src, &w);  // the whole source
  const UINT x1 = static_cast<UINT>((std::min)(static_cast<uint64_t>(x) + w, static_cast<uint64_t>(g_w[k].bytes)));
  Note(k, kCopy, x, (std::max)(x1, x), nullptr);
}
void STDMETHODCALLTYPE W_CopyRegion(Ctx* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource* src,
                                    UINT ss, const D3D11_BOX* b) {
  O<CopyRegFn>(wCopyRegion)(c, d, ds, x, y, z, src, ss, b);
  if (Mine(c)) Also(d, wCopyRegion);
  if (Mine(c))
    if (const int k = Find(d); k >= 0) CopyRange(k, x, src, b);
}
void STDMETHODCALLTYPE W_CopyRegion1(ID3D11DeviceContext1* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z,
                                     ID3D11Resource* src, UINT ss, const D3D11_BOX* b, UINT fl) {
  O<CopyReg1Fn>(wCopyRegion1)(c, d, ds, x, y, z, src, ss, b, fl);
  if (Mine(c)) Also(d, wCopyRegion1);
  if (Mine(c))
    if (const int k = Find(d); k >= 0) {
      if (fl & D3D11_COPY_DISCARD) Note(k, kDiscard, 0, g_w[k].bytes, nullptr);
      CopyRange(k, x, src, b);
    }
}
void STDMETHODCALLTYPE W_CopyCount(Ctx* c, ID3D11Buffer* d, UINT off, ID3D11UnorderedAccessView* v) {
  O<CopyCountFn>(wCopyCount)(c, d, off, v);
  if (Mine(c)) Also(d, wCopyCount);
  if (Mine(c))
    if (const int k = Find(d); k >= 0) Note(k, kCopy, off, off + 4, nullptr);
}
void STDMETHODCALLTYPE W_DiscardRes(ID3D11DeviceContext1* c, ID3D11Resource* r) {
  O<DiscResFn>(wDiscardRes)(c, r);
  if (Mine(c)) Also(r, wDiscardRes);
  if (Mine(c))
    if (const int k = Find(r); k >= 0) Note(k, kDiscard, 0, g_w[k].bytes, nullptr);
}
inline void DiscardOfView(ID3D11View* v) {
  if (!v) return;
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  if (!r) return;
  Also(r, wDiscardView);
  const int k = Find(r);
  r->Release();
  if (k >= 0) Note(k, kDiscard, 0, g_w[k].bytes, nullptr);
}
void STDMETHODCALLTYPE W_DiscardView(ID3D11DeviceContext1* c, ID3D11View* v) {
  O<DiscViewFn>(wDiscardView)(c, v);
  if (Mine(c)) DiscardOfView(v);
}
void STDMETHODCALLTYPE W_DiscardView1(ID3D11DeviceContext1* c, ID3D11View* v, const D3D11_RECT* rc, UINT n) {
  O<DiscView1Fn>(wDiscardView1)(c, v, rc, n);
  if (Mine(c)) DiscardOfView(v);
}
void STDMETHODCALLTYPE W_Ecl(Ctx* c, ID3D11CommandList* l, BOOL restore) {
  const bool pre = TogglePre(c);
  // Our caller, or under the split filter's hook (a co-tenant: our return address is then inside it) its caller.
  const void* caller = _ReturnAddress();
  if (sfilt::t_eclCaller && d3ds::InPayload(caller)) caller = sfilt::t_eclCaller;
  const bool foreign = g_eclAllForeign || !d3ds::InPayload(caller);
  const bool ownedOnly = defrec::t_ownedWritesEcl > 0;  // a recorder's lists: tagged buffers written only
  O<EclFn>(wEcl)(c, l, restore);
  if (Mine(c)) {
    if (foreign) c_foreignEcl.fetch_add(1, std::memory_order_relaxed);
    ToggleAfter(c, pre);
    if (foreign) Gap("a command list of DCS's ran (its writes are not seen)");
    else if (!ownedOnly) Gap("a command list of this payload outside a recorder's scope ran (its writes are not seen)");
    else if (AnyListOwned()) Gap("a recorder's command list ran while a watched buffer is one it writes");
    else c_ownedEcl.fetch_add(1, std::memory_order_relaxed);
  }
}
// Audit 2026-12-08 I2: a toggle point. Quad Views swaps its own state in and out inside every xrEndFrame; a gap here
// made every frame a new data generation. A state swap changes bindings, never a buffer's bytes; what could go past the
// watch is a context table other than the one we sit in (a state made for another interface): then a gap, and the
// table must come back before anything is covered again (TableHome, Check).
void STDMETHODCALLTYPE W_Swap(ID3D11DeviceContext1* c, ID3DDeviceContextState* s, ID3DDeviceContextState** prev) {
  const bool pre = TogglePre(c);
  O<SwapFn>(wSwap)(c, s, prev);
  if (!Mine(c)) return;
  if (!TableHome(c)) {
    Gap("SwapDeviceContextState put another context table in (its calls are not seen)");
    return;
  }
  ToggleAfter(c, pre);
}
void STDMETHODCALLTYPE W_Flush(Ctx* c) {
  const bool pre = TogglePre(c);
  O<FlushFn>(wFlush)(c);
  ToggleAfter(c, pre);
}
HRESULT STDMETHODCALLTYPE W_GetData(Ctx* c, ID3D11Asynchronous* a, void* p, UINT n, UINT f) {
  const bool pre = TogglePre(c);
  const HRESULT hr = O<GetDataFn>(wGetData)(c, a, p, n, f);
  ToggleAfter(c, pre);
  return hr;
}
void* const kHook[kSlots] = {
    reinterpret_cast<void*>(&W_Map),         reinterpret_cast<void*>(&W_Unmap),       reinterpret_cast<void*>(&W_Update),
    reinterpret_cast<void*>(&W_Update1),     reinterpret_cast<void*>(&W_Copy),        reinterpret_cast<void*>(&W_CopyRegion),
    reinterpret_cast<void*>(&W_CopyRegion1), reinterpret_cast<void*>(&W_CopyCount),   reinterpret_cast<void*>(&W_DiscardRes),
    reinterpret_cast<void*>(&W_DiscardView), reinterpret_cast<void*>(&W_DiscardView1), reinterpret_cast<void*>(&W_Ecl),
    reinterpret_cast<void*>(&W_Swap),        reinterpret_cast<void*>(&W_Flush),       reinterpret_cast<void*>(&W_GetData)};

// ---- install ------------------------------------------------------------------------------------------------------
inline bool MakeThunks() {
  if (g_thunkPage) return true;
  auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!p) return false;
  for (int i = 0; i < kSlots; ++i) {
    uint8_t* t = p + i * 16;
    const uint8_t jmp[6] = {0xff, 0x25, 0, 0, 0, 0};  // jmp qword ptr [rip+0]
    memcpy(t, jmp, 6);
    const uint64_t a = reinterpret_cast<uint64_t>(kHook[i]);
    memcpy(t + 6, &a, 8);
    t[14] = t[15] = 0xcc;
    g_thunk[i] = t;
  }
  DWORD old;
  VirtualProtect(p, 4096, PAGE_EXECUTE_READ, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 4096);
  g_thunkPage = p;
  return true;
}
// The payload's hooks that may sit in our slots and forward through a variable (see the header).
inline void RegisterCotenants() {
  g_coN = 0;
  AddCotenant(wMap, reinterpret_cast<const void*>(&asubg::H_TpMap), &asubg::g_tpOrig[asubg::kTpMap]);
  AddCotenant(wFlush, reinterpret_cast<const void*>(&asubg::H_TpFlush), &asubg::g_tpOrig[asubg::kTpFlush]);
  AddCotenant(wGetData, reinterpret_cast<const void*>(&asubg::H_TpGetData), &asubg::g_tpOrig[asubg::kTpGetData]);
  AddCotenant(wUpdate, reinterpret_cast<const void*>(&asubg::H_TpUpdate), &asubg::g_tpOrig[asubg::kTpUpdate]);
  AddCotenant(wUpdate, reinterpret_cast<const void*>(&fixdepth::UsHook), reinterpret_cast<void* volatile*>(&fixdepth::g_usOrig));
  AddCotenant(wUpdate1, reinterpret_cast<const void*>(&fixdepth::Us1Hook), reinterpret_cast<void* volatile*>(&fixdepth::g_us1Orig));
  AddCotenant(wFlush, fixdepth::TogglePointHook(fixdepth::kTpFlush), reinterpret_cast<void* volatile*>(&fixdepth::g_tpOrig[fixdepth::kTpFlush]));
  AddCotenant(wMap, fixdepth::TogglePointHook(fixdepth::kTpMap), reinterpret_cast<void* volatile*>(&fixdepth::g_tpOrig[fixdepth::kTpMap]));
  AddCotenant(wGetData, fixdepth::TogglePointHook(fixdepth::kTpGetData), reinterpret_cast<void* volatile*>(&fixdepth::g_tpOrig[fixdepth::kTpGetData]));
  AddCotenant(wUnmap, fixdepth::TogglePointHook(fixdepth::kTpUnmap), reinterpret_cast<void* volatile*>(&fixdepth::g_tpOrig[fixdepth::kTpUnmap]));
  // the split filter (live: hooked on DCS's context before the watch installs); both forward through sfilt::g_orig,
  // read at each call, taken from the slot at each re-hook
  AddCotenant(wEcl, sfilt::kHooks[sfilt::kHExecuteCommandList], &sfilt::g_orig[sfilt::kHExecuteCommandList]);
  AddCotenant(wSwap, sfilt::kHooks[sfilt::kHSwap], &sfilt::g_orig[sfilt::kHSwap]);
  // Audit 2026-12-08 I1 (every d3ds::WriteTablePointer of the payload checked against the 15 slots):
  //   - W1's predicated water block (w1_water.h BeginUnpred / EndUnpred, every frame with [Water] SkipHiddenWater on)
  //     puts H_Upd over UpdateSubresource and takes the slot's entry, our thunk, as g_origUpd. Unregistered, every
  //     frame was a gap (V2OnGap -> BumpData) and every arm was refused as "tables changed".
  //   - GPU pass timing's copy / update hooks (gpu_pass_timing.h, suite phases): re-armed after each call, the slot's
  //     entry taken as g_orig.
  //   - the D3D meter's ExecuteCommandList / SwapDeviceContextState hooks (d3dstate.h, [D3D] Meter / Filter): one
  //     forward variable per context table, refreshed from the slot by its refresher.
  //   - the GPU map's Map / Unmap re-arm points (gap_ablate.h, [GapDev] Enable, development only).
  //   - the VRS probe's upload hooks (vrs_probe.h, research build only).
  // The other WriteTablePointer users write slots outside these 15 (draws, dispatches, setters, CreateBuffer).
  AddCotenant(wUpdate, reinterpret_cast<const void*>(&w1::H_Upd), &w1::g_origUpd);
  AddCotenant(wCopy, gpt::kHooks[gpt::kCopyResource], &gpt::g_orig[gpt::kCopyResource]);
  AddCotenant(wCopyRegion, gpt::kHooks[gpt::kCopySubresourceRegion], &gpt::g_orig[gpt::kCopySubresourceRegion]);
  AddCotenant(wUpdate, gpt::kHooks[gpt::kUpdateSubresource], &gpt::g_orig[gpt::kUpdateSubresource]);
  AddCotenantPerTable(wEcl, d3ds::kHooks[d3ds::kExecuteCommandList], [](void** vt) -> void* volatile* {
    const int n = d3ds::g_vtblCount.load(std::memory_order_acquire);
    for (int v = 0; v < n; ++v)
      if (d3ds::g_vtbl[v] == vt) return &d3ds::g_origs[v][d3ds::kExecuteCommandList];
    return nullptr;
  });
  AddCotenantPerTable(wSwap, d3ds::kHooks[d3ds::kSwapDeviceContextState], [](void** vt) -> void* volatile* {
    const int n = d3ds::g_vtblCount.load(std::memory_order_acquire);
    for (int v = 0; v < n; ++v)
      if (d3ds::g_vtbl[v] == vt) return &d3ds::g_origs[v][d3ds::kSwapDeviceContextState];
    return nullptr;
  });
  AddCotenant(wMap, gap::AuxHookOf(4), &gap::g_auxOrig[4]);
  AddCotenant(wUnmap, gap::AuxHookOf(5), &gap::g_auxOrig[5]);
  for (int i = 0; i < g_lateN; ++i) AddCotenant(g_late[i].slot, g_late[i].hook, g_late[i].orig);
#if DCSQV_DEV_RESEARCH
  AddCotenant(wUpdate, vrsp::HookFn(vrsp::kHUs), &vrsp::g_hOrig[vrsp::kHUs]);
  AddCotenant(wUpdate1, vrsp::HookFn(vrsp::kHUs1), &vrsp::g_hOrig[vrsp::kHUs1]);
#endif
}
// Render thread, on DCS's context. False: not installed (logged by the glue from Line()).
inline bool Install(Ctx* c) {
  if (g_live.load()) return true;
  if (g_gaveUp.load() || !c || !MakeThunks()) return false;  // gave up: never again this session
  for (int i = 0; i < kSlots; ++i) g_slot[i] = DcsQv_ContextSlot(kName[i]);
  for (int i = 0; i < kSlots; ++i)
    if (g_slot[i] < 0) return false;
  RegisterCotenants();
  g_ctx = c;
  g_vt = *reinterpret_cast<void***>(c);
  g_away = g_seenOk = false;
  const bool ok = Repair(c);
  g_coveredQpc = QpcNow();
  g_live = true;
  Gap("installed");  // nothing seen before now
  return ok;
}
// Back to d3d11's entries wherever ours is (head or under a co-tenant). The thunks stay (forwarding, never observing).
// elsewhere: not on the render thread, which may be inside a repair: it gets time to leave (nothing new starts).
inline void UninstallNow(bool elsewhere) {
  if (!g_live.exchange(false) || !g_vt) return;
  if (elsewhere) Sleep(50);
  g_seenOk = false;
  for (int i = 0; i < kSlots; ++i) {
    if (g_slot[i] < 0) continue;
    void* volatile* via = nullptr;
    const void* h = g_vt[g_slot[i]];
    for (int depth = 0; depth < 8 && h != g_thunk[i]; ++depth) {
      void* volatile* const co = FindCo(i, h);
      if (!co) break;
      via = co;
      h = *co;
    }
    if (h != g_thunk[i]) continue;
    if (via) *via = g_orig[i];
    else d3ds::WriteTablePointer(&g_vt[g_slot[i]], g_orig[i]);
  }
  UnwatchAll();
  if (g_tiny) g_tiny->Release(), g_tiny = nullptr;
  g_tinyDev = nullptr;
  g_ctx = nullptr;
}
inline void Uninstall() { UninstallNow(false); }
inline bool Covered() { return g_live.load(std::memory_order_relaxed) && HeadsOk(); }

// One short reason coverage is missing now (or was missing last): the slot and what its chain ends in.
inline std::string WhyUncovered() {
  int slot = -1, kind = kLostNone;
  const void* end = nullptr;
  if (g_live.load(std::memory_order_relaxed))
    for (int i = 0; i < kSlots && slot < 0; ++i)
      if ((kind = LostKind(i, &end)) != kLostNone) slot = i;
  const bool now = slot >= 0;
  if (!now) slot = g_lastLostSlot, kind = g_lastLostKind, end = g_lastLostHead;
  if (slot < 0 || kind == kLostNone) return "never lost";
  char where[160] = "";
  if (kind == kLostOurs || kind == kLostOther) {
    char d[128];
    d3ds::DescribeAddress(const_cast<void*>(end), d, sizeof d);
    snprintf(where, sizeof where, " (%s)", d);
  }
  char b[320];
  snprintf(b, sizeof b, "%s %s: %s%s", now ? "now" : "last", kName[slot], kLostName[kind], where);
  return b;
}
inline std::string Line() {
  char b[900];
  snprintf(b, sizeof b,
           "empty skip2 watch: live=%d gaveUp=%d covered=%d epoch=%llu gaps=%llu (last: %s) repairs=%llu rearms=%llu refused=%llu "
           "writes=%llu unmapCaptures=%llu foreignEcl=%llu recorderEcl=%llu predicatedUpdates=%llu checks=%llu "
           "writableInputs=%d; lost found: toggled=%llu "
           "normal=%llu ours=%llu other=%llu; uncovered: %s",
           g_live.load() ? 1 : 0, g_gaveUp.load() ? 1 : 0, Covered() ? 1 : 0, (unsigned long long)Epoch(), (unsigned long long)c_gaps.load(),
           g_lastGap, (unsigned long long)c_repairs.load(), (unsigned long long)c_rearms.load(),
           (unsigned long long)c_refused.load(), (unsigned long long)c_writes.load(),
           (unsigned long long)c_unmapCaptures.load(), (unsigned long long)c_foreignEcl.load(),
           (unsigned long long)c_ownedEcl.load(), (unsigned long long)c_predicated.load(),
           (unsigned long long)c_checks.load(), AnyWritable() ? 1 : 0, (unsigned long long)c_lost[kLostToggled].load(),
           (unsigned long long)c_lost[kLostNormal].load(), (unsigned long long)c_lost[kLostOurs].load(),
           (unsigned long long)c_lost[kLostOther].load(), WhyUncovered().c_str());
  return b;
}

// The tests' fresh state (after Uninstall).
inline void ResetCountersForTests() {
  c_writes = 0, c_gaps = 0, c_repairs = 0, c_rearms = 0, c_refused = 0, c_unmapCaptures = 0, c_foreignEcl = 0, c_checks = 0, c_ownedEcl = 0, c_predicated = 0;
  for (auto& n : c_lost) n = 0;
  g_lastLostSlot = -1, g_lastLostKind = kLostNone, g_lastLostHead = nullptr;
  g_gaveUp = false, g_gaveUpWhy[0] = 0, g_giveUpSec = 10.0;
  g_away = false;
}

}  // namespace eswatch
