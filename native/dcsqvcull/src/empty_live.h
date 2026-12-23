// [RtMeasure] EmptyOracle=1: the read-only live check of empty_oracle.h (rt-audit 2026-12-05 lever L2,
// artifacts\empty-draws). Measure only, developer ini only, default 0 = nothing installed. Changes no draw and no
// dispatch: it copies DCS's buffers on the GPU and reads them back frames later without waiting.
//
// DCS's culling chain, per camera [M census s1c_cockpit_ramp, gdd_events frame 1; NOGO_AUDIT 2026-12-06 §1]. Every
// kernel below appends to the same mainBuffer (u1, 64-byte records) and counts in the same sums (u0):
//   S14  Parse with blocks (t7 32-byte instances, t8 20-byte blocks, t9 4-byte block list; X = list length): first.
//   S15 / S71  Parse family, X = 1, t7 52-byte (a CPU-written list of ~20-80 objects): cascades c0-c2 / c3 and views.
//   S125 Parse family, views only, t7 32-byte, t8 and t9 4-byte lists, X = 1743.
//   S16  addsubobjects, dispatched (469, 128, 1): its t1 is the 76-byte sub-object table.
//   S18  ParseChilds, a DispatchIndirect (not hooked): the children, after addsubobjects.
// Flights 20261206-0232..0325 proved nothing because of this instrument, not because of DCS: addsubobjects was dropped
// by a Y == 1 filter (noSub in every capture), S125 was latched as "other" (its records then fell into the Parse's
// range, which then failed the identification), and every capture copied the static buffers whole (1.2-2.4 GB).
//
// What it does now:
//   - A chain starts at every Parse-with-blocks dispatch (no draw needed in between). Every EmptyOracleEvery-th frame
//     (default 30) one chain of the frame is captured, the chains of a frame in turn.
//   - Each Parse-family or addsubobjects dispatch of the captured chain (before its first counted draw) is a producer:
//     its sums (u0, 32 bytes) are copied before it runs, so every producer's records are [its sums, the next one's).
//     The family is recognised by its shared UAV/SRV signature (cached per object); with blocks or not is decided per
//     dispatch by t7/t8/t9 (a family member without the 20-byte t8 is "aux": attributed, not predicted).
//   - Parse with blocks: the list (t9, X words), cb0, cb10, cb11 are copied. Its static tables (t3 objects, t4 LODs,
//     t8 blocks) and addsubobjects' t1 are mirrored once per buffer, re-read every 64th use and compared
//     ("mirrorChanged"). Instances (t7, ~1.2 GB) are never copied whole: the worker asks for the listed blocks only,
//     the render thread copies them (runs of consecutive blocks, <= 1024 runs / 16 MB per frame) into one staging
//     buffer, and they stay cached by block (refetched blocks are compared: "blocksChanged").
//   - At the chain's first counted draw: the final sums and mainBuffer [0, N) (N adaptive: a truncated capture
//     raises it), then every counted draw's 32-byte argument entry until the next chain.
//   - The worker identifies the Parse's layout by output (its records' pivots equal the decoded pivots of the listed
//     instances bit for bit, under exactly one layout), runs the proof, closes children over the sub-object table,
//     and for an orthographic camera also the tables-only proof (empty_oracle.h EvalTablesOrtho). Per draw: proven
//     empty by each proof, false empty (proven, count > 0) split by producer (aux kernels, children, other), and the
//     count check (a draw's count = the mainBuffer records of its bucket).
//   - Self-check: every line ends with "instrument=OK" or "instrument=FAIL(...)" over the whole run so far: no chain
//     evaluated, no layout identified, no sub-object table, a pass (gbuffer, c0-c3) never evaluated, inputs missing,
//     count check. A FAIL run is no evidence about DCS (artifacts\empty-draws\tools\parse_oracle.py says INVALID).
// Line: "empty oracle ..." every [RtMeasure] LogSec, per pass.
//
// Included from rt_measure.h (uses sfast, asubg, chainfast, eoracle, Log).
#pragma once
#include "empty_oracle.h"
#include "empty_item_proof.h"  // the proof and list of [D3D] EmptyItemSkip, made from the recordings in memory (empty_count.h LeverJob)
#include "empty_skip_live.h"  // [RtMeasure] EmptySkip: the skip's glue (state, hook, verify); called from here
#if defined(DCSQV_HAVE_COMMIT_STAMP)
#include "dcsqv_commit.h"
#else
#define DCSQV_COMMIT "unstamped"
#endif

// What [RtMeasure] EmptyItemsSkip (empty_item_skip.h, included later) needs of these hooks.
namespace eiskip {
std::atomic<bool> g_quiet{false};  // no captures, no proof jobs, MetaMaterial_Instancer2's slot given free
std::atomic<bool> g_itemsFree{false};  // [D3D] EmptyItemSkip holds MetaMaterial_Instancer2's slot (terrain_slots.h), also while it records
std::atomic<bool> g_watch{false};  // price what these hooks do at an upload and a dispatch
std::atomic<uint64_t> g_watchTicks{0};
std::atomic<uint64_t> g_watchOut{0};  // ticks inside a watched hook that are the measurement's own: a frame's end, the read-backs
struct Watch {
  const uint64_t t = g_watch.load(std::memory_order_relaxed) ? __rdtsc() : 0, out = g_watchOut.load(std::memory_order_relaxed);
  ~Watch() {
    if (!t) return;
    const uint64_t all = __rdtsc() - t, own = g_watchOut.load(std::memory_order_relaxed) - out;
    if (all > own) g_watchTicks.fetch_add(all - own, std::memory_order_relaxed);
  }
};
}  // namespace eiskip
#include "empty_item_guard.h"  // is what the proof read still what DCS's culling reads?
namespace eiskip {
void ChainStarts(ID3D11DeviceContext* c, const eiguard::Chain& in, int layout);
void ChainWithoutBlocks(ID3D11DeviceContext* c);
std::atomic<int> g_passIx{-1};     // rt_measure.h pass index of the pass that runs (vb_spread.h PassBegin), while g_quiet
void Producer(eilist::Why why);    // of a later producer of the chain: not kOk = its items are DCS's
void Aux(uint32_t x, uint32_t stride, uint32_t first, ID3D11Buffer* t3, ID3D11Buffer* t4, ID3D11Buffer* t7, ID3D11Buffer* const* cb, ID3D11Buffer* b0 = nullptr);
void Sub(ID3D11Buffer* t1);
bool ChainOpen();                  // from a chain's start to the frame's last terrain call, while its items may be left out: every kernel is looked at
void Filled(const void* b);  // a kernel after the chain's producers writes this buffer
}  // namespace eiskip

namespace eolive {

using Ctx = ID3D11DeviceContext;
// A state shared by the render thread and the worker (levers audit E14): atomic, still copyable for the resets.
struct AInt {
  std::atomic<int> v{0};
  AInt() = default;
  AInt(const AInt& o) : v(o.v.load()) {}
  AInt& operator=(const AInt& o) {
    v.store(o.v.load(), std::memory_order_release);
    return *this;
  }
  AInt& operator=(int x) {
    v.store(x, std::memory_order_release);
    return *this;
  }
  operator int() const { return v.load(std::memory_order_acquire); }
};
std::atomic<bool> g_on{false};
std::atomic<int> g_every{30};
inline bool On() { return g_on.load(std::memory_order_relaxed); }

// per object (cached): kParseFamily, kAsub, kOther; per producer: kParseBlocks, kParseAux, kAsub
enum Kind : uint8_t { kUnclassified = 0, kParseBlocks, kParseAux, kAsub, kOther, kParseFamily };
constexpr int kPassN = 6;

// ---------------------------------------------------------------------------
// staging copies (render thread)
// ---------------------------------------------------------------------------
struct Copy {  // one staging copy
  ID3D11Buffer* st = nullptr;
  UINT bytes = 0, cap = 0;     // bytes copied this time, staging size
  bool used = false;           // copied in the current capture
  const uint8_t* p = nullptr;  // mapped
};
uint64_t g_staging = 0;  // staging bytes held (render thread)
constexpr uint64_t kStagingBudget = 600ull << 20;
// EmptyItemsCount: the list of a producer without blocks, whole up to here. The ground details' had 7,138,912 bytes (flight 20261216-2105); 1 MiB cut it.
// A longer one is recorded cut, and the offline count then proves nothing for that chain.
constexpr UINT kAuxListMax = 16u << 20;
inline uint64_t StagingBytes() { return g_staging; }
std::atomic<uint64_t> c_copyFail{0};

inline void Rel(IUnknown* u) {
  if (u) u->Release();
}
inline ID3D11Buffer* BufOf(ID3D11View* v) {
  if (!v) return nullptr;
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  ID3D11Buffer* b = nullptr;
  if (r) r->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&b)), r->Release();
  return b;  // AddRef'd
}
// The same without asking for the interface: a resource whose type is a buffer is one (d3d11.h: ID3D11Buffer has no other base).
inline ID3D11Buffer* BufIn(ID3D11View* v) {
  if (!v) return nullptr;
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  if (!r) return nullptr;
  D3D11_RESOURCE_DIMENSION d = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&d);
  if (d == D3D11_RESOURCE_DIMENSION_BUFFER) return static_cast<ID3D11Buffer*>(r);  // AddRef'd
  return r->Release(), nullptr;
}
inline UINT Bytes(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC d{};
  if (b) b->GetDesc(&d);
  return d.ByteWidth;
}
inline bool EnsureStaging(ID3D11Device* d, Copy& out, UINT bytes) {
  if (out.st && out.cap < bytes) g_staging -= out.cap, Rel(out.st), out.st = nullptr, out.cap = 0;
  if (!out.st) {
    D3D11_BUFFER_DESC bd{bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (FAILED(d->CreateBuffer(&bd, nullptr, &out.st)) || !out.st) {
      out.st = nullptr;
      c_copyFail.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    out.cap = bytes;
    g_staging += bytes;
  }
  return true;
}
// A staging copy of [0, bytes) of b (bytes 0 = the whole buffer).
inline bool CopyOut(Ctx* c, ID3D11Device* d, ID3D11Buffer* b, UINT bytes, Copy& out) {
  if (!b) return false;
  const UINT whole = Bytes(b);
  if (!bytes || bytes > whole) bytes = whole;
  if (!bytes || !EnsureStaging(d, out, bytes)) return false;
  out.bytes = bytes;
  out.used = true;
  const D3D11_BOX box{0, 0, 0, bytes, 1, 1};
  c->CopySubresourceRegion(out.st, 0, 0, 0, 0, b, 0, &box);
  return true;
}
inline bool MapCopy(Ctx* c, Copy& k, bool& busy) {
  if (!k.st || k.p) return true;
  D3D11_MAPPED_SUBRESOURCE m{};
  const HRESULT hr = c->Map(k.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
  if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return busy = true, false;
  if (FAILED(hr)) return false;
  k.p = static_cast<const uint8_t*>(m.pData);
  return true;
}
inline void UnmapCopy(Ctx* c, Copy& k) {
  if (k.st && k.p) c->Unmap(k.st, 0);
  k.p = nullptr;
}

// ---------------------------------------------------------------------------
// mirrors of DCS's static tables and the instance block cache
// ---------------------------------------------------------------------------
struct Mir {  // CPU copy of one static DCS buffer (t3 objects, t4 LODs, t8 blocks, addsubobjects' t1)
  ID3D11Buffer* buf = nullptr;       // AddRef'd while listed (the key: no address reuse while we hold it); render thread
  std::vector<uint8_t> bytes;        // worker only
  std::atomic<bool> ready{false};
  std::atomic<bool> pending{false};  // a copy in flight
  uint32_t uses = 0;                 // render thread
  uint64_t lastFrame = 0;            // render thread
  // EmptySkip2 (empty_skip_watch.h): writes seen into the buffer (render thread adds), the count at the copy in flight's
  // issue, and the count the bytes are current for (worker sets at FillMirror). Fresh = ready && vseq == wseq.
  std::atomic<uint64_t> wseq{1}, cseq{0}, vseq{0};
  bool Fresh() const { return ready.load() && vseq.load(std::memory_order_acquire) == wseq.load(std::memory_order_acquire); }
};
using MirP = std::shared_ptr<Mir>;
std::vector<MirP> g_mirs;  // render thread
constexpr size_t kMirMax = 16;
constexpr uint32_t kMirRefresh = 8;  // levers audit E2: re-read every 8th use (the comparison counts as a recheck)

struct BlockCache {  // t7 blocks fetched on demand, keyed by the t7 buffer
  ID3D11Buffer* buf = nullptr;  // AddRef'd while current (render thread)
  UINT bytes = 0;
  std::unordered_map<uint32_t, std::vector<uint32_t>> blocks;  // worker only: block -> min(count,128) * 8 words
  std::unordered_set<uint32_t> asked;                          // worker only
  size_t words = 0;                                            // worker only
  // the t8 entry (position, count) each block was fetched for: a block whose entry changed since (DCS streams terrain
  // into reused block slots: flight 20261206-1835, 320 entries changed) is fetched again (worker only)
  std::unordered_map<uint32_t, eoracle::Block> ent;
  // EmptySkip2: writes into the buffer per 4096-byte block = per t8 block (render thread marks), the write count each
  // cached block's copy was issued at, and its content signature (worker, under fastp::g_dataLock)
  std::shared_ptr<eskip2::BlockSeq> seq;
  std::unordered_map<uint32_t, uint32_t> issued;
  std::unordered_map<uint32_t, uint64_t> sig;
  // The fetch each cached block's words came from (NextFetchId: never repeated, in any cache). The fast proof's
  // summaries are keyed by it: a block fetched again can get the freed vector's address and size back, and a new
  // cache the freed cache's address (worker writes under fastp::g_dataLock, the fast thread reads under it).
  std::unordered_map<uint32_t, uint64_t> fetchId;
  // v2: the block's cached bytes are DCS's current ones (worker / fast thread under g_dataLock, render thread shared)
  bool FreshSig(uint32_t b, uint64_t& s) const {
    auto i = issued.find(b);
    auto g = sig.find(b);
    if (!seq || i == issued.end() || g == sig.end() || !seq->Fresh(b, i->second)) return false;
    s = g->second;
    return true;
  }
};
using BcP = std::shared_ptr<BlockCache>;
inline std::atomic<uint64_t> g_fetchIds{0};
inline uint64_t NextFetchId() { return g_fetchIds.fetch_add(1, std::memory_order_relaxed) + 1; }
BcP g_bc;  // render thread: the current t7 buffer's cache
uint64_t g_bcFrame = 0;
constexpr size_t kBcMaxWords = 64ull << 20;  // 256 MB of instance words, then the cache restarts

struct Req {
  BcP bc;
  uint32_t block, count;
  eoracle::Block ent{};  // its t8 entry when asked for
};
std::mutex g_reqMu;
std::vector<Req> g_req;  // worker -> render thread
// Each caller's own are put in order here, on its thread: the render thread takes them from the end and orders nothing. (It sorted and copied all that were
// left, up to 23,000 of them, at every fetch: 1.4 ms of a frame while the lever recorded, round 20261222-1254; the copies themselves are 0.06 ms for 1,024 runs.)
void AskBlocks(std::vector<Req>& want) {
  if (want.empty()) return;
  std::sort(want.begin(), want.end(), [](const Req& a, const Req& b) { return a.bc != b.bc ? a.bc.get() < b.bc.get() : a.block < b.block; });
  std::lock_guard<std::mutex> lock(g_reqMu);
  g_req.insert(g_req.end(), std::make_move_iterator(want.begin()), std::make_move_iterator(want.end()));
}

struct Fetch {
  AInt state;  // 0 free, 1 copied, 2 mapped (worker owns), 3 done (unmap)
  Copy st;
  BcP bc;
  std::vector<Req> reqs;
  std::vector<UINT> off;  // staging byte offset of each request (UINT_MAX: past the buffer's end, zeros)
  int waits = 0;
  uint32_t issued = 0;    // EmptySkip2: the instance buffer's write count when the copy was issued
};
Fetch g_fetch;
constexpr UINT kFetchBytes = 16u << 20;
constexpr size_t kFetchRuns = 1024;

// ---------------------------------------------------------------------------
// capture (render thread)
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Fast proof timing (levers audit 2026-12-06 E10, measure only). A skip needs the proof before the chain's first draw,
// in the same frame, from inputs the CPU has: DCS's own uploads of the list (t9), b10 and b11 (UpdateSubresource,
// asub_grid.h H_TpUpdate -> ObsUpload), the mirrored tables and the cached instance blocks, as per-(block, type)
// summaries. Every kFastEvery-th frame each chain's proof is run on a thread of its own, started at the Parse dispatch;
// at the chain's first draw the render thread notes whether it was done. Measured: ready / late / not possible (why),
// proof time (p50 / p99 / max from the dispatch), dispatch-to-first-draw time per pass, CPU inputs = GPU inputs on the
// captured chains, and the fast result = the oracle's on them. Nothing of DCS's changes.
struct FastJob {
  uint64_t id = 0, tDisp = 0;
  uint32_t x = 0;
  const void* obj = nullptr;  // the Parse object (its layout, learnt by the oracle)
  bool listFresh = false;     // the list was uploaded after the previous Parse dispatch
  std::vector<uint32_t> t9;
  std::vector<uint8_t> cb10, cb11;
  MirP m3, m4, m8, mSub;
  BcP bc;
  std::atomic<int> status{0};  // 0 pending, 1 proven, 2 not possible
  int reason = 0;              // 1 no CPU list, 2 tables, 3 layout, 4 blocks missing, 5 camera, 6 sub-object table
  uint32_t missing = 0;
  uint64_t tStart = 0, tDone = 0;
  eoracle::Result res;
  // EmptySkip (empty_skip_live.h): the chain's cascade (-1: none), the data generation at the dispatch, its skip list
  int cascade = -1;
  uint64_t gen = 0;
  eskiplive::SkipP skip;
  bool v2 = false;  // EmptySkip2: only current mirrors and blocks, real block signatures
};
using FastP = std::shared_ptr<FastJob>;
// One MetaMaterial_Instancer2 item inside a captured chain (E9, ItemHook).
struct ItemRec {
  uint32_t ticks = 0;       // vt[8] entry to exit
  uint32_t draw0 = 0, n = 0;  // the capture's draws [draw0, draw0 + n) were issued by this item
};

struct Prod {
  uint8_t kind = 0;
  UINT x = 0;
  Copy sums;                 // u0 before
  Copy t9, cb0, cb10, cb11;  // Parse with blocks (aux with 4-byte t8 / t9: t9, cb10, cb11 too)
  Copy t8a;                  // aux with 4-byte t8 / t9: its t8 (<= 4 MB)
  Copy x0, x1, x2, x6, xcb1;  // E8 dump only: the Parse's other inputs (t0, t1, t2, t6, cb1)
  Copy c8cap;                 // the Parse's t8 at its dispatch (blocks: position, count), whole
  Copy a7, acb0;              // EmptyItemsCount only: an aux producer's own object list (t7, up to kAuxListMax) and cb0
  UINT a7stride = 0;
  bool sameT7 = false;       // aux: its t7 is the chain's instance buffer (the Parse's)
  const void* obj = nullptr; // the dispatched object (Parse: the fast proof learns its layout from the oracle)
  MirP m3, m4, m8, mSub;     // its tables (addsubobjects: mSub)
  Copy c3, c4, c8, cSub;     // mirror copies issued by this capture
  BcP bc;                    // its instances
};
inline bool Cascade3(int rtmPass) { return eskiplive::Cascade(rtmPass) >= 0; }
struct DrawRec {
  uint8_t pass;
  uint32_t gap;
  const void* im = nullptr;  // EmptySkip: the sub's instance manager and args offset (the last "yes" before the draw)
  int32_t aoff = 0;
  uint32_t off = 0;          // the draw's byte offset into DCS's args buffer
};
struct Cap {
  size_t n = 0;   // producers in use (prods keeps its staging copies between captures)
  AInt state;  // 0 free, 1 capturing, 2 waiting for the read-back, 3 mapped (worker owns), 4 done (unmap)
  int waits = 0;
  std::vector<Prod> prods;
  Copy sumsFinal, mainBuf, args;
  std::vector<DrawRec> draws;
  UINT argsCap = 0;
  int chainIx = -1, chains = 0;  // the chain's place in its frame, and the chains of the frame before
  uint64_t frame = 0;
  uint32_t dayMs = 0;    // local time of day, against the rig's marks
  bool odd = true;       // its frame had not g_frameChains chains, or is not over
  std::vector<int32_t> open;  // types of objects uploaded, but not seen dispatched, before its first draw (empty_item_guard.h Open)
  bool foreign = false;  // another kernel wrote the chain's mainBuffer before its first draw (levers audit E4)
  FastP fastJob;         // the chain's fast proof (E10): compared with the oracle's
  std::vector<ItemRec> items;  // E9: the chain's MetaMaterial_Instancer2 items
};
constexpr int kRing = 3;  // levers audit E7: one slot lost 64 % of the captures
Cap g_cap[kRing];
int g_cur = -1;
uint64_t g_frame = ~0ull;
int g_chainInFrame = 0, g_chainsLast = 9, g_target = -1;
uint64_t g_samples = 0;
ID3D11UnorderedAccessView* g_mainUav = nullptr;  // DCS's u1 of the captured chain (AddRef'd until copied)
ID3D11Buffer* g_sumsBuf = nullptr;               // DCS's u0 of the captured chain (AddRef'd until copied)
std::unordered_map<ID3D11ComputeShader*, uint8_t> g_kind;
std::atomic<UINT> g_mainCopyBytes{16u << 20};  // mainBuffer bytes copied per capture (the worker raises it)
std::atomic<uint64_t> c_caps{0}, c_lost{0}, c_argsOverflow{0}, c_budget{0}, c_binds{0}, c_seen{0};
std::atomic<uint64_t> c_stale{0}, c_chains{0}, c_starts{0}, c_noDraws{0}, c_fetchRuns{0}, c_fetchBlocks{0};
std::atomic<uint64_t> c_seenAux{0}, c_seenAsub{0}, c_dups{0};  // seen by kind (Parse with blocks = c_chains); repeats
std::atomic<uint64_t> c_argsOob{0}, c_missionResets{0}, c_otherInChain{0}, c_foreign{0};
std::atomic<bool> g_missionReq{false};     // a mission event: the render thread lets go of DCS's objects (levers audit E11)
constexpr int kCountChains = 64;
int g_frameChains = 9;               // EmptyItemsCount: the culling chains of a whole frame (all 192 recordings of 2026-12-16 and 17); the tests have 1
std::atomic<uint32_t> g_countNoDraw[kCountChains]{};  // EmptyItemsCount: captures of a chain that drew nothing, by its place in the frame
std::atomic<uint64_t> g_countFrom{0};     // ... only captures of later frames are recorded
std::atomic<bool> g_countOn{false};       // EmptyItemsCount: the aux producers' own inputs are copied too
// A chain is [Parse with blocks] (another producer)* addsubobjects: DCS dispatches addsubobjects once for each of the frame's chains, always. In flight the near
// cascades have no block in reach, and then their Parse does not come: the chain begins with another producer, or is its addsubobjects alone (round
// 20261222-0927: 7 Parses with blocks to 9 addsubobjects in every window; every recording was thrown away for it, "a frame with a chain missing").
bool g_headOpen = false;                          // a chain began, its addsubobjects has not come
std::atomic<uint32_t> g_noBlocks[kCountChains]{};  // by place in the frame: how often in a row it came without blocks
constexpr uint32_t kNoBlocksSure = 8;              // so often: it has none now, and no recording is waited for
std::atomic<uint64_t> c_noBlockChains{0};
uint16_t g_totals[16] = {};                        // chains of the last frames: how many make a whole frame here
uint32_t g_totalAt = 0;
constexpr int kTotalSeen = 4;  // a number seen in so many of them is a whole frame's (a mirror or a pod may bring chains of its own)
std::atomic<uint32_t> g_chainsMost{9};             // the most of them
// The lever's recordings (empty_count.h): which chains still want one, a bit each, as the worker sees it. Each frame records the next of them.
std::atomic<uint64_t> g_want{0};
std::atomic<bool> g_wantOn{false};
int g_wantAt = -1;                                 // render thread: the chain asked for last
std::atomic<bool> g_moreReq{false};                // recordings beside a list in use: all of it from copies made after this
std::atomic<size_t> g_moreMark{0};                 // ... and the writes seen up to then (empty_item_guard.h g_marks)
// Why a recording did not come about: every way it can end without one, for the lever's line.
enum Lost : int { kLoSlot, kLoNoDraw, kLoNoBlocks, kLoBudget, kLoDropped, kLoReadBack, kLoIncomplete, kLoTruncated, kLoPending, kLoTables, kLoBlocks, kLoOdd, kLoOld, kLoLayout, kLoAgain, kLoTable, kLoCamera, kLoArgs, kLosts };
const char* const kLostNames[kLosts] = {"no_free_slot", "drew_nothing", "no_blocks", "staging_budget", "watch_began", "read_back", "incomplete", "copy_too_short", "too_many_waiting", "tables_late", "blocks_late", "odd_frame",
                                        "older_than_watch", "no_layout", "block_changed", "table_missing", "no_camera", "arguments"};
std::atomic<uint32_t> c_lostWhy[kLosts]{};
std::atomic<uint32_t> g_oddTotal{0};               // the last odd frame's chains
std::atomic<uint32_t> g_fetchUsMost{0};            // the dearest issue of block copies
inline void Lose(Lost w) {
  if (g_countOn.load(std::memory_order_relaxed)) c_lostWhy[w].fetch_add(1, std::memory_order_relaxed);
}
std::atomic<bool> g_dumpExtra{false};      // E8 dump: the render thread copies the Parse's other inputs too
std::atomic<bool> g_upWithdrawReq{false};  // the oracle went off: the render thread takes the upload capture out
// the previous observed dispatch: one D3D dispatch can reach the observer twice (chain_fast.h's identification probe hook
// on top of ShaderFast's, each calling it); the second call has the same object and groups and no bind or setter between
struct LastDisp {
  ID3D11ComputeShader* cs = nullptr;
  UINT x = 0, y = 0, z = 0;
  uint64_t epoch = ~0ull;
};
LastDisp g_last;
uint64_t g_bindEpoch = 0;  // binds seen (ObsOnSet)
// whole-run coverage (self-check): every chain has exactly one Parse with blocks and one addsubobjects; addsubobjects is
// the reference (its dispatch is also asub_grid.h's), so Parse dispatches seen / addsubobjects seen = the share of chains
// the observer opened. A Parse hidden from the hook (d3d11's table toggled after DCS's last setter) shows here.
std::atomic<uint64_t> c_totChains{0}, c_totAsub{0};

inline UINT Stride(ID3D11ShaderResourceView* v) { return v ? chainfast::BufStride(v) : 0; }
inline UINT Stride(ID3D11UnorderedAccessView* v) { return v ? chainfast::BufStride(v) : 0; }

// ---------------------------------------------------------------------------
// Live sequence dump (measure only). Flight 20261206-1215 saw addsubobjects 3516 and aux 1561 times in 10 s but not one
// Parse with blocks (chains=0, stale=3906 of 5077): what DCS really does there is not what the replay models. So once
// per run, one whole frame ~1000 frames after the oracle goes on, every event the oracle can see is kept in order:
//   pass  a top-level pass begin (vb_spread.h FrameStep)
//   bind  chain_fast.h's CSSetShader hook (the object DCS binds)
//   set   asub_grid.h's CS setter hooks (consecutive calls with the same bound object merged, n = calls)
//   disp  shader_fast.h's Dispatch hook reaching the observer, before any filter ("dup" = dropped as a repeat)
// with the object bound (CSGetShader), the one chain_fast.h hinted, the cached family ("new" = classified right here),
// whether the Dispatch entry was ours and the toggle-point hooks were in, and the strides of t0-t9 / u0-u6 (- = none,
// 0 = not structured). Then every object classified so far, with the bindings it was classified on. Logged once as
// "empty oracle trace ..." lines on the next oracle line.
namespace trace {
constexpr int kMax = 512, kWhyMax = 128, kNs = 17;  // 10 SRVs, 7 UAVs
constexpr uint64_t kStartFrame = 1000;
enum Ev : uint8_t { kEvPass, kEvBind, kEvSet, kEvDisp };
struct E {
  uint8_t ev = 0, fam = 0xFF;
  bool dup = false, fresh = false, dispOurs = false, tpIn = false;
  void* cs = nullptr;
  void* hinted = nullptr;
  UINT x = 0, y = 0, z = 0;
  uint32_t n = 1;
  uint16_t st[kNs] = {};
};
struct Why {
  void* cs = nullptr;
  uint8_t fam = 0;
  UINT x = 0, y = 0, z = 0;
  uint16_t st[kNs] = {};
};
std::atomic<int> g_state{0};  // 0 waiting, 1 recording (render thread), 2 ready, 3 logged
uint64_t g_onFrames = 0;
E g_ev[kMax];
int g_n = 0;
uint32_t g_dropped = 0;
std::vector<Why> g_why, g_whySnap;

inline bool Rec() { return g_state.load(std::memory_order_relaxed) == 1; }
inline void Snap(Ctx* c, uint16_t* st) {
  ID3D11ShaderResourceView* sr[10] = {};
  ID3D11UnorderedAccessView* u[7] = {};
  c->CSGetShaderResources(0, 10, sr);
  c->CSGetUnorderedAccessViews(0, 7, u);
  for (int i = 0; i < 10; ++i) st[i] = sr[i] ? static_cast<uint16_t>(Stride(sr[i])) : 0xFFFF;
  for (int i = 0; i < 7; ++i) st[10 + i] = u[i] ? static_cast<uint16_t>(Stride(u[i])) : 0xFFFF;
  for (auto* v : sr)
    if (v) v->Release();
  for (auto* v : u)
    if (v) v->Release();
}
inline bool DispOurs() {
  return sfast::g_vt && sfast::g_slot >= 0 && sfast::g_vt[sfast::g_slot] == reinterpret_cast<void*>(&sfast::H_Dispatch);
}
inline E* Add(uint8_t ev) {
  if (g_n >= kMax) {
    ++g_dropped;
    return nullptr;
  }
  E* e = &g_ev[g_n++];
  *e = E{};
  e->ev = ev;
  e->dispOurs = DispOurs();
  e->tpIn = asubg::g_tpIn;
  e->hinted = chainfast::g_curCs;
  return e;
}
inline uint8_t FamOf(const std::unordered_map<ID3D11ComputeShader*, uint8_t>& m, ID3D11ComputeShader* cs) {
  auto it = m.find(cs);
  return it == m.end() ? 0xFF : it->second;
}
// a new frame (FrameStep, render thread, oracle on)
inline void OnFrame() {
  ++g_onFrames;
  const int s = g_state.load(std::memory_order_relaxed);
  if (s == 1) {
    g_whySnap = g_why;
    g_state.store(2, std::memory_order_release);
  } else if (s == 0 && g_onFrames >= kStartFrame) {
    g_n = 0, g_dropped = 0;
    g_state.store(1, std::memory_order_relaxed);
  }
}
inline void StartNow() {  // tests
  g_n = 0, g_dropped = 0;
  g_state.store(1, std::memory_order_relaxed);
}
inline void Reset() {
  g_state = 0, g_onFrames = 0, g_n = 0, g_dropped = 0;
  g_why.clear(), g_whySnap.clear();
}
inline const char* FamName(uint8_t f) {
  switch (f) {
    case kParseBlocks: return "blocks";
    case kParseAux: return "aux";
    case kAsub: return "asub";
    case kOther: return "other";
    case kParseFamily: return "parse";
    case 0xFF: return "unseen";
    default: return "?";
  }
}
inline std::string Strides(const uint16_t* st) {
  std::string s = "t:";
  char b[16];
  for (int i = 0; i < kNs; ++i) {
    if (i == 10) s += " u:";
    if (st[i] == 0xFFFF) snprintf(b, sizeof(b), "%s-", (i == 0 || i == 10) ? "" : ",");
    else snprintf(b, sizeof(b), "%s%u", (i == 0 || i == 10) ? "" : ",", static_cast<unsigned>(st[i]));
    s += b;
  }
  return s;
}
// The dump as lines (any thread, once ready); empty until the frame is complete.
inline std::vector<std::string> Lines() {
  std::vector<std::string> out;
  if (g_state.load(std::memory_order_acquire) < 2) return out;
  static const char* kEv[4] = {"pass", "bind", "set ", "disp"};
  char b[512];
  int counts[4] = {};
  for (int i = 0; i < g_n; ++i) ++counts[g_ev[i].ev & 3];
  snprintf(b, sizeof(b),
           "empty oracle trace: one frame (oracle frame %llu): events=%d dropped=%u pass=%d bind=%d set=%d disp=%d "
           "objects=%zu",
           (unsigned long long)kStartFrame, g_n, g_dropped, counts[0], counts[1], counts[2], counts[3], g_whySnap.size());
  out.emplace_back(b);
  for (int i = 0; i < g_n; ++i) {
    const E& e = g_ev[i];
    if (e.ev == kEvPass) {
      snprintf(b, sizeof(b), "empty oracle trace #%03d pass frame=%u disp=%s tp=%d", i, e.x, e.dispOurs ? "ours" : "d3d11",
               e.tpIn ? 1 : 0);
    } else {
      const std::string st = e.ev == kEvBind ? std::string() : " " + Strides(e.st);
      snprintf(b, sizeof(b), "empty oracle trace #%03d %s cs=%p hint=%p%s fam=%s%s%s grid=(%u,%u,%u) n=%u disp=%s tp=%d%s",
               i, kEv[e.ev & 3], e.cs, e.hinted, e.cs == e.hinted ? "" : " STALE", FamName(e.fam), e.fresh ? " new" : "",
               e.dup ? " dup" : "", e.x, e.y, e.z, e.n, e.dispOurs ? "ours" : "d3d11", e.tpIn ? 1 : 0, st.c_str());
    }
    out.emplace_back(b);
  }
  for (size_t i = 0; i < g_whySnap.size(); ++i) {
    const Why& w = g_whySnap[i];
    snprintf(b, sizeof(b), "empty oracle trace object %p fam=%s classified at grid=(%u,%u,%u) %s", w.cs, FamName(w.fam), w.x,
             w.y, w.z, Strides(w.st).c_str());
    out.emplace_back(b);
  }
  return out;
}
}  // namespace trace

// The object's family from its bindings at a dispatch (cached per object).
uint8_t Classify(Ctx* c, UINT x, UINT y, UINT z) {
  ID3D11ShaderResourceView* sr[10] = {};
  ID3D11UnorderedAccessView* u[7] = {};
  c->CSGetShaderResources(0, 10, sr);
  c->CSGetUnorderedAccessViews(0, 7, u);
  uint8_t k = kOther;
  // Only the bindings every Parse dispatch has. Trace flight 20261206-1259: most Parse-with-blocks dispatches run with
  // t6, u4, u5 unbound (only the gbuffer-shaped ones bind u4 48-byte / u5 80-byte). Requiring u4 / u5 classified the
  // object "other" when its first dispatch was a short one, cached for the whole run: flights 0852 and 1215, chains=0.
  const bool parse = Stride(sr[3]) == 64 && Stride(sr[4]) == 48 && Stride(u[1]) == 64 && Stride(u[2]) == 64 &&
                     Stride(u[3]) == 32 && u[0] && sr[7];
  if (parse) k = kParseFamily;
  else {
    asubg::BindSig b;
    b.x = b.y = b.z = 1;
    for (int i = 0; i < 5; ++i) b.srv[i] = asubg::SigOf(sr[i]);
    for (int i = 0; i < 4; ++i) b.uav[i] = asubg::SigOf(u[i]);
    ID3D11Buffer* cb = nullptr;
    c->CSGetConstantBuffers(0, 1, &cb);
    b.cb0 = cb != nullptr;
    Rel(cb);
    if (asubg::LooksLikeAddSub(b)) k = kAsub;
  }
  for (auto* v : sr) Rel(v);
  for (auto* v : u) Rel(v);
  if (trace::g_why.size() < trace::kWhyMax && trace::g_state.load(std::memory_order_relaxed) < 2) {
    trace::Why w;
    ID3D11ComputeShader* cs = nullptr;
    c->CSGetShader(&cs, nullptr, nullptr);
    if (cs) cs->Release();
    w.cs = cs, w.fam = k, w.x = x, w.y = y, w.z = z;
    trace::Snap(c, w.st);
    trace::g_why.push_back(w);
  }
  return k;
}

// The mirror of b (AddRef'd on first sight); copy = this capture copies it now.
MirP MirFor(ID3D11Buffer* b, bool& copy) {
  copy = false;
  if (!b) return nullptr;
  MirP m;
  for (auto& x : g_mirs)
    if (x->buf == b) m = x;
  if (!m) {
    if (g_mirs.size() >= kMirMax) {  // evict the least recent one without a copy in flight
      size_t ix = SIZE_MAX;
      for (size_t i = 0; i < g_mirs.size(); ++i)
        if (!g_mirs[i]->pending.load() && (ix == SIZE_MAX || g_mirs[i]->lastFrame < g_mirs[ix]->lastFrame)) ix = i;
      if (ix == SIZE_MAX) return nullptr;
      Rel(g_mirs[ix]->buf), g_mirs[ix]->buf = nullptr;
      g_mirs.erase(g_mirs.begin() + static_cast<ptrdiff_t>(ix));
    }
    m = std::make_shared<Mir>();
    eskiplive::BumpData();  // EmptySkip: a table buffer not seen before
    m->buf = b, b->AddRef();
    g_mirs.push_back(m);
  }
  m->lastFrame = g_frame;
  ++m->uses;
  if (!m->pending.load() && (!m->ready.load() || m->uses % kMirRefresh == 0 || !m->Fresh())) {
    copy = true, m->pending = true;
    m->cseq.store(m->wseq.load(std::memory_order_acquire), std::memory_order_release);  // the copy is issued next
  }
  return m;
}
// A mirror copy that will not reach the worker (capture dropped): the mirror may be copied again.
inline void Unpend(MirP& m, Copy& k) {
  if (m && k.used) m->pending = false;
  k.used = false;
}
void Discard(Cap& e) {
  for (size_t i = 0; i < e.n && i < e.prods.size(); ++i) {
    Prod& p = e.prods[i];
    Unpend(p.m3, p.c3), Unpend(p.m4, p.c4), Unpend(p.m8, p.c8), Unpend(p.mSub, p.cSub);
  }
  e.state = 0;
}
void EndCapture() {
  if (g_cur >= 0 && g_cap[g_cur].state == 1) {
    Cap& e = g_cap[g_cur];
    if (e.draws.empty()) {
      c_noDraws.fetch_add(1, std::memory_order_relaxed);
      Lose(kLoNoDraw);
      if (g_countOn.load(std::memory_order_relaxed) && e.chainIx >= 0 && e.chainIx < kCountChains) g_countNoDraw[e.chainIx].fetch_add(1, std::memory_order_relaxed);
      Discard(e);
    } else e.state = 2, e.waits = 0;
  }
  g_cur = -1;
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
}

// shader_fast.h observer: before every dispatch of DCS's immediate context that goes through the hook.
// ---------------------------------------------------------------------------
// Fast proof timing (E10): render-thread side, the thread, the statistics
// ---------------------------------------------------------------------------
namespace fastp {
constexpr int kFastEvery = 4;  // frames with a fast proof for every chain
constexpr size_t kQueueMax = 64;
struct Shadow {  // DCS's last upload into one buffer (the buffer is a key only: no reference)
  const void* buf = nullptr;
  std::vector<uint8_t> bytes;
  uint64_t seq = 0;
};
Shadow g_list, g_cb10, g_cb11;  // render thread
// EmptySkip2: the same three from every write the watch sees, with byte coverage in the watch's epoch (render thread)
eskip2::Shadow g_v2List, g_v2Cb10, g_v2Cb11;
uint64_t g_v2Seq = 0;
uint64_t g_upSeq = 0, g_parseSeq = 0, g_jobIds = 0;
MirP g_subMir;  // the last sub-object table mirror (render thread)
FastP g_chainJob;    // the current chain's job (render thread); null: not sampled
bool g_chainDrawn = false;
int g_chainPass = -1;
// thread
SRWLOCK g_dataLock = SRWLOCK_INIT;  // mirrors' bytes and the block cache: the worker writes exclusive, the thread reads shared
SRWLOCK g_qLock = SRWLOCK_INIT;
std::deque<FastP> g_q;
HANDLE g_wake = nullptr, g_thread = nullptr;
std::atomic<bool> g_run{false}, g_alive{false};
SRWLOCK g_varLock = SRWLOCK_INIT;
std::unordered_map<const void*, int> g_varOf;  // Parse object -> layout identified by the oracle
// statistics (render thread and thread add, Line takes)
SRWLOCK g_statLock = SRWLOCK_INIT;
std::vector<double> g_proofUs, g_computeUs, g_leadUs[kPassN];
uint64_t g_ready[kPassN] = {}, g_late[kPassN] = {}, g_notReady[kPassN] = {}, g_reason[7] = {};
std::atomic<uint64_t> c_jobs{0}, c_dropped{0}, c_tableWrites{0}, c_t7Writes{0}, c_cpuT9Same{0}, c_cpuT9Diff{0},
    c_cpuT9Missing{0}, c_cpuCbSame{0}, c_cpuCbDiff{0}, c_cpuCbMissing{0}, c_fastSame{0}, c_fastDiff{0}, c_fastNotReady{0};
double g_tscHz = 0;
}  // namespace fastp

// DCS's UpdateSubresource on its immediate context (asub_grid.h H_TpUpdate, render thread, after the call).
void ObsUpload(Ctx*, ID3D11Resource* r, const D3D11_BOX* b, const void* p) {
  using namespace fastp;
  if (!On() || !r || !p) return;
  eiguard::Direct(r, b, p);  // no clock on it: two reads of it cost more than the look, thousands of times a frame. Its time is in what a guard's call is charged (kPassUs)
  if (eskiplive::g_v2.load(std::memory_order_relaxed)) return;  // v2: the write watch sees these (V2OnWrite)
  Shadow* s = r == g_list.buf ? &g_list : r == g_cb10.buf ? &g_cb10 : r == g_cb11.buf ? &g_cb11 : nullptr;
  if (!s) {  // levers audit E2: DCS writing a table we mirror, or the instance buffer
    if (g_bc && r == static_cast<ID3D11Resource*>(g_bc->buf)) c_t7Writes.fetch_add(1, std::memory_order_relaxed), eskiplive::BumpData();
    else
      for (auto& m : g_mirs)
        if (r == static_cast<ID3D11Resource*>(m->buf)) {
          c_tableWrites.fetch_add(1, std::memory_order_relaxed);
          eskiplive::BumpData();
          m->uses = kMirRefresh - 1;  // the next use copies it again
          break;
        }
    return;
  }
  const UINT whole = Bytes(static_cast<ID3D11Buffer*>(r));
  const UINT x0 = b ? b->left : 0, x1 = b ? (std::min)(b->right, whole) : whole;
  if (x1 <= x0 || x1 > (16u << 20)) return;
  if (s->bytes.size() < whole) s->bytes.resize(whole);
  memcpy(s->bytes.data() + x0, p, x1 - x0);
  s->seq = ++g_upSeq;
}

inline MirP FindMir(ID3D11Buffer* b) {
  for (auto& m : g_mirs)
    if (m->buf == b) return m;
  return nullptr;
}

// ---------------------------------------------------------------------------
// EmptySkip2 glue: the watch's callbacks and the chain's inputs (render thread)
// ---------------------------------------------------------------------------
// the watch's fixed input indices (eswatch::Watch)
enum V2In : int { kInT3 = 0, kInT4, kInT8, kInSub, kInT7, kInT9, kInCb10, kInCb11, kInN };
inline eskip2::Shadow* V2ShadowOf(int idx) {
  using namespace fastp;
  return idx == kInT9 ? &g_v2List : idx == kInCb10 ? &g_v2Cb10 : idx == kInCb11 ? &g_v2Cb11 : nullptr;
}
inline void V2MirStale(const void* r) {
  for (auto& m : g_mirs)
    if (static_cast<const void*>(m->buf) == r) m->wseq.fetch_add(1, std::memory_order_acq_rel);
}
// A write the watch saw into a watched input.
void V2OnWrite(int idx, int role, int kind, UINT x0, UINT x1, const void* data) {
  using namespace fastp;
  const void* r = idx >= 0 && idx < eswatch::kMaxWatched ? eswatch::g_w[idx].r : nullptr;
  if (!r) return;
  if (role == eswatch::kTable) {  // the mirror is stale until a copy issued after this write is read
    c_tableWrites.fetch_add(1, std::memory_order_relaxed);
    V2MirStale(r);
    eskiplive::BumpData();
  } else if (role == eswatch::kInst) {  // the blocks it touches are stale until fetched again
    c_t7Writes.fetch_add(1, std::memory_order_relaxed);
    if (g_bc && g_bc->seq && static_cast<const void*>(g_bc->buf) == r) {
      if (kind == eswatch::kUpdate || kind == eswatch::kCopy) g_bc->seq->Write(x0, x1);
      else g_bc->seq->WriteAll();
    }
  } else if (eskip2::Shadow* s = V2ShadowOf(idx)) {
    if (s->buf != r) s->Reset(r, eswatch::g_w[idx].bytes);
    if (data && (kind == eswatch::kUpdate || kind == eswatch::kMapped)) s->Write(x0, x1, data, eswatch::Epoch(), ++g_v2Seq);
    else s->Unknown();  // a GPU copy into it, a discard, a mapped write of unknown content
  }
}
// The watch could not see some writes: nothing known before is trusted (shadows: their epoch is old now).
void V2OnGap(const char*) {
  eskiplive::BumpData();
  for (auto& m : g_mirs) m->wseq.fetch_add(1, std::memory_order_acq_rel);
  if (g_bc && g_bc->seq) g_bc->seq->WriteAll();
}
// A watched input is now another buffer (or watched for the first time): its writes meanwhile were not seen.
inline void V2OnWatchChange(int idx, ID3D11Buffer* b) {
  eskiplive::BumpData();
  if (!b) return;
  if (idx <= kInSub) V2MirStale(b);
  else if (idx == kInT7) {
    if (g_bc && g_bc->seq && g_bc->buf == b) g_bc->seq->WriteAll();
  } else if (eskip2::Shadow* s = V2ShadowOf(idx)) s->Reset(b, Bytes(b));
}
// A block's v2 signature now (0: unknown): FNV of its t8 entry and instance words, for a block cached for this exact
// entry with no write into it since its copy was issued; a block with no instances is its entry alone. Caller holds
// fastp::g_dataLock (shared or exclusive); m8 is the t8 mirror the caller checked fresh (or the proof's gen covers it).
inline uint64_t V2Sig(const BlockCache* bc, const Mir* m8, uint32_t b) {
  if (!m8 || b >= m8->bytes.size() / sizeof(eoracle::Block)) return 0;
  eoracle::Block blk;
  memcpy(&blk, m8->bytes.data() + static_cast<size_t>(b) * sizeof blk, sizeof blk);
  if (!blk.count) return eskip2::BlockSig(&blk, nullptr, 0);
  if (!bc) return 0;
  auto e = bc->ent.find(b);
  uint64_t s = 0;
  if (e == bc->ent.end() || memcmp(&e->second, &blk, sizeof blk) != 0 || !bc->FreshSig(b, s)) return 0;
  return s;
}
// The chain's inputs into the watch; kArmed when the list (x entries), b10 and b11 are whole and current.
inline int V2Inputs(ID3D11ShaderResourceView* const* sr, ID3D11Buffer* b9, ID3D11Buffer* const* cb, UINT x, BcP& bc) {
  using namespace fastp;
  ID3D11Buffer* own[4] = {BufOf(sr[3]), BufOf(sr[4]), BufOf(sr[8]), BufOf(sr[7])};
  ID3D11Buffer* in[kInN] = {own[0], own[1], own[2], g_subMir ? g_subMir->buf : nullptr, own[3], b9, cb[0], cb[1]};
  static const int kRole[kInN] = {eswatch::kTable, eswatch::kTable, eswatch::kTable, eswatch::kTable,
                                  eswatch::kInst,  eswatch::kList,  eswatch::kCb10,  eswatch::kCb11};
  for (int i = 0; i < kInN; ++i)
    if (eswatch::Watch(i, in[i], kRole[i])) V2OnWatchChange(i, in[i]);
  bc = g_bc && g_bc->buf == own[3] ? g_bc : nullptr;
  int why = eskip::kArmed;
  const uint64_t ep = eswatch::Epoch();
  if (!b9 || !cb[0] || !cb[1] || !own[3]) why = eskip::kStale;
  else if (g_v2List.buf != b9 || !g_v2List.Valid(ep, static_cast<size_t>(x) * 4)) why = eskip::kStale;
  else if (g_v2Cb10.buf != cb[0] || !g_v2Cb10.Valid(ep, eoracle::kCb10Bytes)) why = eskip::kStale;
  else if (g_v2Cb11.buf != cb[1] || !g_v2Cb11.Valid(ep, eoracle::kCb11Bytes)) why = eskip::kStale;
  for (ID3D11Buffer* b : own) Rel(b);
  return why;
}

// A Parse with blocks is dispatched (render thread, ObsDispatch): the CPU-side inputs, a job for the thread.
FastP FastOnParse(Ctx* c, ID3D11ComputeShader* cs, UINT x, ID3D11ShaderResourceView* const* sr, bool captured) {
  using namespace fastp;
  ID3D11Buffer* cb[2] = {};
  c->CSGetConstantBuffers(10, 2, cb);
  ID3D11Buffer* b9 = BufOf(sr[9]);
  // the buffers DCS uploads into (the same objects for every chain, census CHAIN_ORDER 1.1): learnt here
  if (g_list.buf != b9) g_list = Shadow{}, g_list.buf = b9;
  if (g_cb10.buf != cb[0]) g_cb10 = Shadow{}, g_cb10.buf = cb[0];
  if (g_cb11.buf != cb[1]) g_cb11 = Shadow{}, g_cb11.buf = cb[1];
  const bool fresh = g_list.seq > g_parseSeq;
  g_parseSeq = g_upSeq;
  const bool quiet = eiskip::g_quiet.load(std::memory_order_relaxed);
  // EmptySkip: arm this chain from its CPU inputs (a region proof of an earlier chain of the same cascade)
  const bool v2 = eskiplive::g_v2.load(std::memory_order_relaxed);
  bool v2In = false;  // v2: the list, b10, b11 shadows are DCS's current bytes
  if (v2) {
    BcP bc;
    const int inWhy = V2Inputs(sr, b9, cb, x, bc);
    v2In = inWhy == eskip::kArmed;
    const BlockCache* bcp = bc.get();
    ID3D11Buffer* b8 = BufOf(sr[8]);
    const MirP m8 = FindMir(b8);
    Rel(b8);
    const Mir* m8p = m8.get();
    eskiplive::ArmChainV2(v2In ? reinterpret_cast<const uint32_t*>(g_v2List.bytes.data()) : nullptr, v2In ? x : 0, inWhy,
                          g_v2Cb10.bytes, g_v2Cb11.bytes, &g_dataLock,
                          [bcp, m8p](uint32_t b) { return V2Sig(bcp, m8p, b); });  // 0: unknown, not armed
  } else {
    const bool listOk = fresh && g_list.bytes.size() >= static_cast<size_t>(x) * 4;
    eskiplive::ArmChain(listOk ? reinterpret_cast<const uint32_t*>(g_list.bytes.data()) : nullptr, listOk ? x : 0, listOk,
                        g_cb10.bytes, g_cb11.bytes);
  }
  const int skipCascade = eskiplive::g_on.load(std::memory_order_relaxed)
                              ? eskiplive::Cascade(eskiplive::g_pass.load(std::memory_order_relaxed)) : -1;
  FastP j;
  if (g_alive.load(std::memory_order_relaxed) && !quiet && (captured || g_frame % kFastEvery == 0)) {
    j = std::make_shared<FastJob>();
    j->id = ++g_jobIds;
    j->tDisp = __rdtsc();
    j->x = x;
    j->obj = cs;
    j->listFresh = fresh;
    j->cascade = skipCascade, j->gen = eskiplive::g_dataGen.load(std::memory_order_acquire), j->skip = eskiplive::g_chainList;
    j->v2 = v2;
    if (v2) {  // the shadows the watch keeps (only when whole and current: else no CPU list, no proof)
      if (v2In) {
        j->t9.assign(reinterpret_cast<const uint32_t*>(g_v2List.bytes.data()),
                     reinterpret_cast<const uint32_t*>(g_v2List.bytes.data()) + x);
        j->cb10 = g_v2Cb10.bytes, j->cb11 = g_v2Cb11.bytes;
      }
    } else {
      if (fresh && g_list.bytes.size() >= static_cast<size_t>(x) * 4)
        j->t9.assign(reinterpret_cast<const uint32_t*>(g_list.bytes.data()),
                     reinterpret_cast<const uint32_t*>(g_list.bytes.data()) + x);
      j->cb10 = g_cb10.bytes, j->cb11 = g_cb11.bytes;
    }
    ID3D11Buffer* b3 = BufOf(sr[3]);
    ID3D11Buffer* b4 = BufOf(sr[4]);
    ID3D11Buffer* b7 = BufOf(sr[7]);
    ID3D11Buffer* b8 = BufOf(sr[8]);
    j->m3 = FindMir(b3), j->m4 = FindMir(b4), j->m8 = FindMir(b8), j->mSub = g_subMir;
    if (g_bc && g_bc->buf == b7) j->bc = g_bc;
    for (ID3D11Buffer* b : {b3, b4, b7, b8}) Rel(b);
    bool queued = false;
    AcquireSRWLockExclusive(&g_qLock);
    if (g_q.size() < kQueueMax) g_q.push_back(j), queued = true;
    ReleaseSRWLockExclusive(&g_qLock);
    if (queued && g_wake) SetEvent(g_wake), c_jobs.fetch_add(1, std::memory_order_relaxed);
    if (!queued) c_dropped.fetch_add(1, std::memory_order_relaxed), j = nullptr;
  }
  Rel(b9);
  for (auto* b : cb) Rel(b);
  g_chainJob = j;
  g_chainDrawn = false;
  return j;
}

// The chain's first counted draw (render thread, OnDraw): was its fast proof done?
void FastAtDraw(int pass) {
  using namespace fastp;
  if (!g_chainJob || g_chainDrawn || pass < 0 || pass >= kPassN) return;
  g_chainDrawn = true;
  const uint64_t now = __rdtsc();
  FastJob& j = *g_chainJob;
  const int st = j.status.load(std::memory_order_acquire);
  AcquireSRWLockExclusive(&g_statLock);
  if (g_tscHz > 0) g_leadUs[pass].push_back((now - j.tDisp) / g_tscHz * 1e6);
  if (st == 1 && j.tDone <= now) ++g_ready[pass];
  else if (st == 2) ++g_notReady[pass];
  else ++g_late[pass];
  ReleaseSRWLockExclusive(&g_statLock);
  g_chainJob = nullptr;
}

// The thread: the proof from the job's CPU inputs and per-(block, type) summaries of the cached instances.
struct Sum {
  uint64_t fetch = 0;  // BlockCache::fetchId of the words the records were built from (0: none yet)
  size_t n = 0;
  uint32_t count = 0;
  int v = -1;
  std::vector<eoracle::Rec> recs;
};
inline uint64_t FetchIdOf(const BlockCache& bc, uint32_t b) {
  auto f = bc.fetchId.find(b);
  return f == bc.fetchId.end() ? 0 : f->second;
}
// A summary is reused only for the very fetch it was built from (a block without a fetch id is always rebuilt).
inline bool SumCurrent(const Sum& s, uint64_t fetch, size_t n, uint32_t count, int v) {
  return fetch && s.fetch == fetch && s.n == n && s.count == count && s.v == v;
}
void FastRun(FastJob& j, std::unordered_map<uint32_t, Sum>& sums, const BlockCache*& sumsOf,
             std::unordered_map<uint32_t, uint64_t>& asked) {
  using namespace fastp;
  j.tStart = __rdtsc();
  auto fail = [&](int why) {
    j.reason = why;
    j.tDone = __rdtsc();
    j.status.store(2, std::memory_order_release);
  };
  if (j.t9.empty()) return fail(1);
  int v = -1;
  AcquireSRWLockShared(&g_varLock);
  auto it = g_varOf.find(j.obj);
  if (it != g_varOf.end()) v = it->second;
  ReleaseSRWLockShared(&g_varLock);
  eoracle::Cam cam;
  if (!eoracle::CamFrom(j.cb10.data(), j.cb10.size(), j.cb11.data(), j.cb11.size(), cam)) return fail(5);
  if (v < 0) return fail(3);
  AcquireSRWLockShared(&g_dataLock);
  if (!j.m3 || !j.m4 || !j.m8 || !j.bc || !j.m3->ready.load() || !j.m4->ready.load() || !j.m8->ready.load()) {
    ReleaseSRWLockShared(&g_dataLock);
    return fail(2);
  }
  if (!j.mSub || !j.mSub->ready.load()) {
    ReleaseSRWLockShared(&g_dataLock);
    return fail(6);
  }
  // v2: a mirror with a write since its copy was issued is not DCS's table (a copy is asked at the next capture)
  if (j.v2 && (!j.m3->Fresh() || !j.m4->Fresh() || !j.m8->Fresh() || !j.mSub->Fresh())) {
    ReleaseSRWLockShared(&g_dataLock);
    return fail(!j.mSub->Fresh() ? 6 : 2);
  }
  if (sumsOf != j.bc.get()) sums.clear(), sumsOf = j.bc.get();
  eoracle::Tables tabs{};
  tabs.obj = reinterpret_cast<const eoracle::Obj*>(j.m3->bytes.data()), tabs.nObj = j.m3->bytes.size() / 64;
  tabs.lod = reinterpret_cast<const eoracle::Lod*>(j.m4->bytes.data()), tabs.nLod = j.m4->bytes.size() / 48;
  tabs.sub = reinterpret_cast<const eoracle::SubObj*>(j.mSub->bytes.data()), tabs.nSub = j.mSub->bytes.size() / 76;
  const auto* blocks = reinterpret_cast<const eoracle::Block*>(j.m8->bytes.data());
  const size_t n8 = j.m8->bytes.size() / 20;
  std::vector<Req> want;
  const uint64_t now = __rdtsc();
  for (uint32_t g = 0; g < j.x && g < j.t9.size(); ++g) {
    const uint32_t b = j.t9[g];
    if (b >= n8 || !blocks[b].count) continue;
    const eoracle::Block& blk = blocks[b];
    const size_t need = static_cast<size_t>((std::min)(blk.count, 128u)) * 8;
    auto bi = j.bc->blocks.find(b);
    // v2: only a block fetched for this t8 entry with no write into it since the fetch was issued (else fetched again)
    const bool v2Stale = j.v2 && !V2Sig(j.bc.get(), j.m8.get(), b);
    if (bi == j.bc->blocks.end() || bi->second.size() < need || v2Stale) {
      ++j.missing;
      auto a = asked.find(b);
      if ((a == asked.end() || now - a->second > static_cast<uint64_t>(2 * g_tscHz)) && want.size() < 256)
        asked[b] = now, want.push_back(Req{j.bc, b, blk.count, blk});
      continue;
    }
    Sum& s = sums[b];
    const uint64_t fetch = FetchIdOf(*j.bc, b);
    if (!SumCurrent(s, fetch, bi->second.size(), blk.count, v)) {
      s.fetch = fetch, s.n = bi->second.size(), s.count = blk.count, s.v = v;
      eoracle::BuildBlockW(static_cast<eoracle::Variant>(v), bi->second.data(), blk, s.recs);
    }
    for (const eoracle::Rec& r : s.recs) eoracle::EvalRec(tabs, cam, blk, r, j.res);
  }
  if (!j.missing) eoracle::CloseChildren(tabs, j.res);
  if (!j.missing && j.cascade >= 0 && eskiplive::g_on.load(std::memory_order_relaxed)) {
    // EmptySkip: the region proof of this cascade from the same summaries (blocks outside t8 or unfetched: none here)
    std::vector<eskip::BlockIn> bin;
    bin.reserve(j.t9.size());
    for (uint32_t g = 0; g < j.x && g < j.t9.size(); ++g) {
      const uint32_t b = j.t9[g];
      if (b >= n8) continue;  // MakeProof: a listed block without its entry proves nothing
      eskip::BlockIn bi;
      bi.id = b, bi.blk = blocks[b], bi.sig = 1;  // v1 (research only: REVIEW-3 §4 TODO 1)
      // v2: the signature Arm will compare (t8 entry + instance words, or the entry alone with no instances)
      if (j.v2 && !(bi.sig = V2Sig(j.bc.get(), j.m8.get(), b))) continue;
      if (blocks[b].count) {
        auto si = sums.find(b);
        if (si == sums.end()) continue;
        bi.recs = si->second.recs;
      }
      bin.push_back(std::move(bi));
    }
    std::vector<uint32_t> list(j.t9.begin(), j.t9.begin() + (std::min<size_t>)(j.x, j.t9.size()));
    eskiplive::PublishProof(j.cascade, tabs, j.gen, cam, list, bin, j.id);
  }
  ReleaseSRWLockShared(&g_dataLock);
  AskBlocks(want);
  if (j.missing) return fail(4);
  j.tDone = __rdtsc();
  j.status.store(1, std::memory_order_release);
}
DWORD WINAPI FastThread(LPVOID) {
  using namespace fastp;
  std::unordered_map<uint32_t, Sum> sums;
  const BlockCache* sumsOf = nullptr;
  std::unordered_map<uint32_t, uint64_t> asked;
  while (g_run.load()) {
    WaitForSingleObject(g_wake, 50);
    for (;;) {
      FastP j;
      AcquireSRWLockExclusive(&g_qLock);
      if (!g_q.empty()) j = g_q.front(), g_q.pop_front();
      ReleaseSRWLockExclusive(&g_qLock);
      if (!j || !g_run.load()) break;
      FastRun(*j, sums, sumsOf, asked);
      AcquireSRWLockExclusive(&g_statLock);
      if (g_tscHz > 0) {
        g_proofUs.push_back((j->tDone - j->tDisp) / g_tscHz * 1e6);
        g_computeUs.push_back((j->tDone - j->tStart) / g_tscHz * 1e6);
      }
      if (j->status.load() == 2 && j->reason >= 0 && j->reason < 7) ++g_reason[j->reason];
      ReleaseSRWLockExclusive(&g_statLock);
    }
    if (asked.size() > 100000) asked.clear();
  }
  g_alive = false;
  return 0;
}
void FastStart() {
  using namespace fastp;
  if (g_alive.load()) return;
  if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_run = true;
  g_alive = true;
  g_thread = CreateThread(nullptr, 0, &FastThread, nullptr, 0, nullptr);
  if (!g_thread) g_alive = false, g_run = false;
  else SetThreadPriority(g_thread, THREAD_PRIORITY_BELOW_NORMAL);
}
void FastStop() {
  using namespace fastp;
  if (!g_alive.load()) return;
  g_run = false;
  if (g_wake) SetEvent(g_wake);
  if (g_thread) WaitForSingleObject(g_thread, 1000), CloseHandle(g_thread), g_thread = nullptr;
  AcquireSRWLockExclusive(&g_qLock);
  g_q.clear();
  ReleaseSRWLockExclusive(&g_qLock);
}
// The oracle's identified layout of a Parse object (worker).
inline void FastLearnVariant(const void* obj, int v) {
  using namespace fastp;
  if (!obj || v < 0) return;
  AcquireSRWLockExclusive(&g_varLock);
  g_varOf[obj] = v;
  ReleaseSRWLockExclusive(&g_varLock);
}
inline double Pct(std::vector<double>& v, double q) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>((std::min)(v.size() - 1.0, q * (v.size() - 1) + 0.5))];
}
std::string FastLine(const char* const* passName) {
  using namespace fastp;
  std::vector<double> proof, comp, lead[kPassN];
  uint64_t ready[kPassN], late[kPassN], notReady[kPassN], reason[7];
  AcquireSRWLockExclusive(&g_statLock);
  proof.swap(g_proofUs), comp.swap(g_computeUs);
  for (int i = 0; i < kPassN; ++i) {
    lead[i].swap(g_leadUs[i]);
    ready[i] = g_ready[i], late[i] = g_late[i], notReady[i] = g_notReady[i];
    g_ready[i] = g_late[i] = g_notReady[i] = 0;
  }
  for (int i = 0; i < 7; ++i) reason[i] = g_reason[i], g_reason[i] = 0;
  ReleaseSRWLockExclusive(&g_statLock);
  const double p50 = Pct(proof, 0.5), p99 = Pct(proof, 0.99), pmax = proof.empty() ? 0.0 : proof.back();
  const double c50 = Pct(comp, 0.5), c99 = Pct(comp, 0.99);
  static uint64_t arms0 = 0, refused0 = 0;  // read, never written here (asub_grid.h Bump)
  const auto since = [](const std::atomic<uint64_t>& c, uint64_t& last) {
    const uint64_t now = c.load(std::memory_order_relaxed), n = now - last;
    last = now;
    return n;
  };
  char b[768];
  snprintf(b, sizeof(b),
           " | fast jobs=%llu dropped=%llu proof_us p50=%.0f p99=%.0f max=%.0f compute_us p50=%.0f p99=%.0f "
           "notPossible noCpuList=%llu tables=%llu layout=%llu blocks=%llu camera=%llu subTable=%llu "
           "cpu t9 same=%llu diff=%llu missing=%llu cb same=%llu diff=%llu missing=%llu fastVsOracle same=%llu diff=%llu notReady=%llu "
           "upload arms=%llu refused=%llu tableWrites=%llu t7Writes=%llu",
           (unsigned long long)c_jobs.exchange(0), (unsigned long long)c_dropped.exchange(0), p50, p99, pmax, c50, c99,
           (unsigned long long)reason[1], (unsigned long long)reason[2], (unsigned long long)reason[3],
           (unsigned long long)reason[4], (unsigned long long)reason[5], (unsigned long long)reason[6],
           (unsigned long long)c_cpuT9Same.exchange(0), (unsigned long long)c_cpuT9Diff.exchange(0),
           (unsigned long long)c_cpuT9Missing.exchange(0), (unsigned long long)c_cpuCbSame.exchange(0),
           (unsigned long long)c_cpuCbDiff.exchange(0), (unsigned long long)c_cpuCbMissing.exchange(0),
           (unsigned long long)c_fastSame.exchange(0),
           (unsigned long long)c_fastDiff.exchange(0), (unsigned long long)c_fastNotReady.exchange(0),
           (unsigned long long)since(asubg::c_upArms, arms0), (unsigned long long)since(asubg::c_upRefused, refused0),
           (unsigned long long)c_tableWrites.exchange(0), (unsigned long long)c_t7Writes.exchange(0));
  std::string s = b;
  for (int i = 0; i < kPassN; ++i) {
    if (!ready[i] && !late[i] && !notReady[i]) continue;
    const double l10 = Pct(lead[i], 0.1), l50 = Pct(lead[i], 0.5);
    snprintf(b, sizeof(b), " fast_%s ready=%llu late=%llu notPossible=%llu lead_us p10=%.0f p50=%.0f", passName[i],
             (unsigned long long)ready[i], (unsigned long long)late[i], (unsigned long long)notReady[i], l10, l50);
    s += b;
  }
  return s;
}

// ---------------------------------------------------------------------------
// Per-item cost (levers audit 2026-12-06 E9, measure only). The gain of a skip before DCS's draw setup is what DCS
// spends in MetaMaterial_Instancer2::render (edterrainGraphics41 vt[8] 0xb4180: setupParams / binders, the instance
// manager's setters, FX Apply, drawIndirect) for items whose every draw is empty, not draws x the gap between draws.
// While the oracle is on, vt[8] goes through ItemHook: its own time (TSC, entry to exit), and inside a captured chain
// which of the chain's counted draws it issued. The worker then counts an item as proven only when all of its draws are
// proven empty (whole items only), and adds up those items' own time. Update-robust S7c: MetaMaterial_Instancer2's
// vtable by its RTTI name and render (vt[8]) by its masked hash (resolve/manifest_gen.h kLeverEmptyOracleItems), any
// build; the slot written through the resolver's grant. A render-stage function (kWrite: the zone-check rule applies).
namespace itemt {
constexpr int kSlot = 8;  // the manifest's ETG_instancerRender
using Fn = uint64_t(__fastcall*)(void* mat, void* item, void* ctx, void* x);
void** g_slot = nullptr;
Fn g_orig = nullptr;
std::atomic<int> g_state{0};  // 0 not tried, 1 in, -1 not available
DWORD g_rtTid = 0;            // the render thread (FrameStep)
uint32_t g_item = 0;          // the item whose vt[8] is running (render thread; 0: none)
uint32_t g_seq = 0;
std::atomic<uint64_t> c_calls{0}, c_otherThread{0};
}  // namespace itemt

// One item call with the captures' bookkeeping around it: from this slot's hook, or from the terrain item slots' observer while
// [D3D] EmptyItemSkip holds the slot and records (empty_item_skip.h Item: the same grouping of draws into items as here).
template <class F>
uint64_t ItemAround(F&& call) {
  using namespace itemt;
  c_calls.fetch_add(1, std::memory_order_relaxed);
  if (!On() || GetCurrentThreadId() != g_rtTid) {
    if (On()) c_otherThread.fetch_add(1, std::memory_order_relaxed);
    return call();
  }
  const uint32_t prev = g_item;
  g_item = ++g_seq;
  const bool cap = ::eolive::g_cur >= 0 && g_cap[::eolive::g_cur].state == 1;
  const int capIx = ::eolive::g_cur;
  const uint32_t d0 = cap ? static_cast<uint32_t>(g_cap[capIx].draws.size()) : 0;
  // EmptySkip2: the skipped records of this call are copied when it returns (nothing in between writes DCS's args)
  const bool v2 = eskiplive::g_v2.load(std::memory_order_relaxed);
  if (v2) eskiplive::BeforeItem();
  const uint64_t t0 = __rdtsc();
  const uint64_t r = call();
  const uint64_t dt = __rdtsc() - t0;
  if (v2) eskiplive::AfterItem();
  g_item = prev;
  // the same capture still open: the item's draws are the ones added meanwhile
  if (cap && ::eolive::g_cur == capIx && g_cap[capIx].state == 1) {
    Cap& e = g_cap[capIx];
    ItemRec ir;
    ir.ticks = static_cast<uint32_t>((std::min)(dt, uint64_t(UINT32_MAX)));
    ir.draw0 = d0;
    ir.n = static_cast<uint32_t>(e.draws.size()) - d0;
    if (e.items.size() < 65536) e.items.push_back(ir);
  }
  return r;
}
uint64_t __fastcall ItemHook(void* mat, void* item, void* ctx, void* x) {
  return ItemAround([&] { return itemt::g_orig(mat, item, ctx, x); });
}
// The slot in engine `e` (production: the payload's; tests: a private one). nullptr when found, else why not.
const char* ItemsResolveIn(resolve::Engine& e, const uint8_t* etg, slotres::Slot* out) {
  static thread_local std::string line;
  const uint8_t* bases[resolve::gen::kModuleCount] = {};
  bases[resolve::gen::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, resolve::gen::kLeverEmptyOracleItems, bases, &line)) return why;
  *out = slotres::At(e, etg, resolve::gen::ETG_instancerRender);
  return out->ok() ? nullptr : "MetaMaterial_Instancer2 vt[8] has no write grant";
}
// TickOracle (oracle on): the hook in, once, where the resolver finds it (a line in the log either way).
void ItemsInstall() {
  using namespace itemt;
  if (g_state.load() != 0) return;
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  const char* why = nullptr;
  slotres::Slot sl;
  if (!etg) why = "edterrainGraphics41.dll not loaded";
  else {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ItemsResolveIn(resolve::payload::Get(), etg, &sl);
  }
  if (!why && !slotres::Hook(sl, reinterpret_cast<void*>(&ItemHook), reinterpret_cast<void**>(&g_orig)))
    why = "the vtable slot could not be written";
  if (why) {
    g_state = -1;
    Log("empty oracle items: not available (%s): per-item cost not measured", why);
    return;
  }
  g_slot = sl.slot;
  g_state = 1;
  Log("empty oracle items: MetaMaterial_Instancer2 vt[8] timed per item (measure only)");
}
void ItemsUninstall() {
  using namespace itemt;
  if (g_state.load() == 1 && g_slot) UnhookSlot(g_slot, reinterpret_cast<void*>(g_orig));
  g_slot = nullptr;
  g_state = 0;
}

// EmptyItemsSkip's guard looks at each producer before it runs (empty_item_guard.h), also while the recordings are made.
// An aux producer's shape: the stride of its list (t7). Of 24 bytes only the birds' is known, by its t8 too; another one: 0, nobody has read it.
UINT AuxStride(ID3D11ShaderResourceView* const* sr) {
  const UINT s = Stride(sr[7]);
  return s == eilist::kBirdStride && Stride(sr[8]) != eilist::kBirdRoute ? 0 : s;
}
void GuardProducer(Ctx* c, uint8_t k, ID3D11ComputeShader* cs, UINT x, ID3D11ShaderResourceView* const* sr, ID3D11UnorderedAccessView* const* u) {
  ID3D11Buffer *b[10] = {}, *cb[2] = {};
  const auto first = [&](int i) -> UINT {
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    if (sr[i]) sr[i]->GetDesc(&vd);
    return vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? vd.Buffer.FirstElement : vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX ? vd.BufferEx.FirstElement : 0;
  };
  const auto whole = [&](int i) { return first(i) ? nullptr : BufOf(sr[i]); };  // a view that starts later reads other elements: taken as none
  if (k == kAsub) b[1] = whole(1);
  else {
    for (int i : {3, 4, 7, 8, 9})
      if (k == kParseBlocks || i != 8) b[i] = k == kParseAux && i == 7 ? BufOf(sr[i]) : whole(i);
    c->CSGetConstantBuffers(10, 2, cb);
  }
  if (k == kAsub) eiskip::Sub(b[1]);
  else if (k == kParseAux) {
    const uint32_t stride = AuxStride(sr);
    ID3D11Buffer* c0 = nullptr;
    if (stride == eilist::kBirdStride) c->CSGetConstantBuffers(0, 1, &c0);
    eiskip::Aux(x, stride, first(7), b[3], b[4], b[7], cb, c0);
    Rel(c0);
  }
  else {
    int layout = -1;
    AcquireSRWLockShared(&fastp::g_varLock);
    if (auto it = fastp::g_varOf.find(cs); it != fastp::g_varOf.end()) layout = it->second;
    ReleaseSRWLockShared(&fastp::g_varLock);
    ID3D11Buffer* main = BufOf(u[1]);
    eiguard::OnParse(g_frame, x, b[3], b[4], b[7], b[8], b[9], cb, main, [&](const eiguard::Chain& in) { eiskip::ChainStarts(c, in, layout); });
    Rel(main);
  }
  for (ID3D11Buffer* p : b) Rel(p);
  for (ID3D11Buffer* p : cb) Rel(p);
}
// A kernel of none of the known kinds, between a chain's start and the frame's last terrain call: does it write the chain's records?
void GuardOther(Ctx* c) {
  ID3D11UnorderedAccessView* uu[8] = {};
  c->CSGetUnorderedAccessViews(0, 8, uu);
  bool hit = false;
  const bool lean = eilist::g_lean.load(std::memory_order_relaxed);
  for (auto* v : uu) {
    ID3D11Buffer* b = lean ? BufIn(v) : BufOf(v);
    hit = hit || (b && b == eiguard::g_main);
    eiskip::Filled(b);  // the arguments of the draws are filled so
    Rel(b), Rel(v);
  }
  if (hit) eiskip::Producer(eilist::kProducer);
}

void ObsDispatch(Ctx* c, ID3D11ComputeShader* hinted, UINT x, UINT y, UINT z) {
  (void)y, (void)z;  // addsubobjects is dispatched (n, 128, 1): no filter on Y / Z
  if (!On()) return;
  const eiskip::Watch watch;
  // the object actually bound: chain_fast.h's CSSetShader hook can miss binds (d3d11's table toggles)
  ID3D11ComputeShader* cs = nullptr;
  c->CSGetShader(&cs, nullptr, nullptr);
  if (cs) cs->Release();  // the pointer is a key only
  if (cs != hinted) c_stale.fetch_add(1, std::memory_order_relaxed);
  if (!cs) {
    if (trace::Rec())
      if (trace::E* te = trace::Add(trace::kEvDisp)) te->hinted = hinted, te->x = x, te->y = y, te->z = z;
    return;
  }
  const uint64_t epoch = g_bindEpoch + asubg::g_setterCalls.load(std::memory_order_relaxed) + eiguard::g_writes.load(std::memory_order_relaxed);
  trace::E* te = trace::Rec() ? trace::Add(trace::kEvDisp) : nullptr;
  if (te) {
    te->cs = cs, te->hinted = hinted, te->x = x, te->y = y, te->z = z;
    trace::Snap(c, te->st);
  }
  if (cs == g_last.cs && x == g_last.x && y == g_last.y && z == g_last.z && epoch == g_last.epoch) {
    c_dups.fetch_add(1, std::memory_order_relaxed);
    if (te) te->dup = true, te->fam = trace::FamOf(g_kind, cs);
    return;
  }
  g_last = LastDisp{cs, x, y, z, epoch};
  auto it = g_kind.find(cs);
  uint8_t fam;
  if (it == g_kind.end()) {
    fam = Classify(c, x, y, z);
    g_kind.emplace(cs, fam);
    cs->AddRef();  // levers audit E5: the key's object stays alive (no address reuse) until a mission event / reset
    if (te) te->fresh = true;
  } else fam = it->second;
  if (te) te->fam = fam;
  if (fam != kParseFamily && fam != kAsub) {
    if (eiskip::ChainOpen()) GuardOther(c);
    // levers audit E4: inside the captured chain (before its first draw) any other kernel the hook sees that binds the
    // chain's mainBuffer as a UAV writes into it: the chain is not of the known shape and proves nothing
    if (g_cur >= 0 && g_cap[g_cur].state == 1 && g_cap[g_cur].draws.empty() && g_mainUav) {
      c_otherInChain.fetch_add(1, std::memory_order_relaxed);
      ID3D11UnorderedAccessView* uu[8] = {};
      c->CSGetUnorderedAccessViews(0, 8, uu);
      ID3D11Buffer* mb = BufOf(g_mainUav);
      bool hit = false;
      for (auto* v : uu)
        if (v) {
          ID3D11Buffer* b = BufOf(v);
          hit = hit || (b && b == mb);
          Rel(b), Rel(v);
        }
      Rel(mb);
      if (hit) g_cap[g_cur].foreign = true, c_foreign.fetch_add(1, std::memory_order_relaxed);
    }
    return;
  }
  c_seen.fetch_add(1, std::memory_order_relaxed);
  ID3D11ShaderResourceView* sr[10] = {};
  ID3D11UnorderedAccessView* u[2] = {};
  c->CSGetShaderResources(0, 10, sr);
  c->CSGetUnorderedAccessViews(0, 2, u);
  uint8_t k = fam;
  if (fam == kParseFamily) k = (Stride(sr[7]) == 32 && Stride(sr[8]) == 20 && Stride(sr[9]) == 4) ? kParseBlocks : kParseAux;
  if (k == kParseAux) c_seenAux.fetch_add(1, std::memory_order_relaxed), eskiplive::OnAux();
  if (k == kAsub) c_seenAsub.fetch_add(1, std::memory_order_relaxed), c_totAsub.fetch_add(1, std::memory_order_relaxed);
  if (k != kParseBlocks && !g_headOpen) {  // a new chain, without blocks: nothing of it is recorded, or put to the chain before
    c_noBlockChains.fetch_add(1, std::memory_order_relaxed);
    EndCapture();
    const int ix = g_chainInFrame++;
    if (ix == g_target) Lose(kLoNoBlocks);
    if (ix < kCountChains) g_noBlocks[ix].fetch_add(1, std::memory_order_relaxed);
    eiguard::NoBlocks();
    eiskip::ChainWithoutBlocks(c);
  }
  g_headOpen = k != kAsub;
  if (eiguard::g_live.load(std::memory_order_relaxed) || eiskip::g_quiet.load(std::memory_order_relaxed)) GuardProducer(c, k, cs, x, sr, u);
  if (k == kParseBlocks) {  // a new chain
    c_chains.fetch_add(1, std::memory_order_relaxed);
    c_totChains.fetch_add(1, std::memory_order_relaxed);
    EndCapture();
    const int ix = g_chainInFrame++;
    if (ix < kCountChains) g_noBlocks[ix].store(0, std::memory_order_relaxed);
    if (ix == g_target) {
      c_starts.fetch_add(1, std::memory_order_relaxed);
      for (int i = 0; i < kRing; ++i)
        if (g_cap[i].state == 0) {
          g_cur = i;
          break;
        }
      if (g_cur < 0) {
        c_lost.fetch_add(1, std::memory_order_relaxed), Lose(kLoSlot);
        // no free slot: the same chain again next time, or a steady loss would always hit the same chains
        if (g_countOn.load(std::memory_order_relaxed) && g_samples) --g_samples;
      }
      else {
        Cap& e = g_cap[g_cur];
        e.state = 1;
        e.n = 0;
        e.draws.clear();
        e.mainBuf.p = e.sumsFinal.p = e.args.p = nullptr;
        e.chainIx = ix, e.chains = g_chainsLast, e.frame = g_frame;
        SYSTEMTIME st;
        GetLocalTime(&st);
        e.dayMs = ((st.wHour * 60u + st.wMinute) * 60u + st.wSecond) * 1000u + st.wMilliseconds;
        e.foreign = false, e.odd = true;
        e.open.clear();
        e.items.clear();
      }
    }
    FastP fj = FastOnParse(c, cs, x, sr, ix == g_target && g_cur >= 0);
    if (ix == g_target && g_cur >= 0) g_cap[g_cur].fastJob = fj;
  }
  ID3D11Device* d = nullptr;
  if (g_cur >= 0 && g_cap[g_cur].state == 1 && g_cap[g_cur].draws.empty()) c->GetDevice(&d);
  if (d && StagingBytes() > kStagingBudget) {  // never more than the budget held in staging copies
    c_budget.fetch_add(1, std::memory_order_relaxed), Lose(kLoBudget);
    Discard(g_cap[g_cur]);
    g_cur = -1;
    d->Release(), d = nullptr;
  }
  if (d) {
    Cap& e = g_cap[g_cur];
    if (e.n == e.prods.size()) e.prods.emplace_back();
    Prod& p = e.prods[e.n++];
    p.kind = k, p.x = x, p.obj = cs;
    for (Copy* q : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub, &p.x0, &p.x1, &p.x2, &p.x6, &p.xcb1, &p.c8cap, &p.a7, &p.acb0})
      q->p = nullptr, q->used = false;
    p.m3 = p.m4 = p.m8 = p.mSub = nullptr;
    p.bc = nullptr;
    p.sameT7 = false;
    ID3D11Buffer* sums = BufOf(u[0]);
    CopyOut(c, d, sums, 32, p.sums);
    if (k == kParseBlocks) {
      ID3D11Buffer* cb[12] = {};
      c->CSGetConstantBuffers(0, 12, cb);
      ID3D11Buffer* b3 = BufOf(sr[3]);
      ID3D11Buffer* b4 = BufOf(sr[4]);
      ID3D11Buffer* b7 = BufOf(sr[7]);
      ID3D11Buffer* b8 = BufOf(sr[8]);
      ID3D11Buffer* b9 = BufOf(sr[9]);
      bool cp = false;
      if ((p.m3 = MirFor(b3, cp)) && cp && !CopyOut(c, d, b3, 0, p.c3)) p.m3->pending = false;
      if ((p.m4 = MirFor(b4, cp)) && cp && !CopyOut(c, d, b4, 0, p.c4)) p.m4->pending = false;
      if ((p.m8 = MirFor(b8, cp)) && cp && !CopyOut(c, d, b8, 0, p.c8)) p.m8->pending = false;
      CopyOut(c, d, b8, 0, p.c8cap);  // t8 as this chain reads it (streaming changes it in flight)
      if (b7) {
        if (!g_bc || g_bc->buf != b7) {  // a new instance buffer (mission change): a new cache
          if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr;
          g_bc = std::make_shared<BlockCache>();
          eskiplive::BumpData();
          g_bc->buf = b7, b7->AddRef();
          g_bc->bytes = Bytes(b7);
          g_bc->seq = std::make_shared<eskip2::BlockSeq>(g_bc->bytes);
          // EmptySkip2: writes before now were not marked: nothing fetched before counts (a new cache has nothing)
          g_bc->seq->WriteAll();
        }
        g_bcFrame = g_frame;
        p.bc = g_bc;
      }
      CopyOut(c, d, b9, x * 4, p.t9);
      CopyOut(c, d, cb[0], 16, p.cb0), CopyOut(c, d, cb[10], 0, p.cb10), CopyOut(c, d, cb[11], 0, p.cb11);
      if (g_dumpExtra.load(std::memory_order_relaxed)) {  // E8: the Parse's other inputs, for the dump
        ID3D11Buffer* e0 = BufOf(sr[0]);
        ID3D11Buffer* e1 = BufOf(sr[1]);
        ID3D11Buffer* e2 = BufOf(sr[2]);
        ID3D11Buffer* e6 = BufOf(sr[6]);
        CopyOut(c, d, e0, 16u << 20, p.x0), CopyOut(c, d, e1, 16u << 20, p.x1), CopyOut(c, d, e2, 16u << 20, p.x2);
        CopyOut(c, d, e6, 16u << 20, p.x6), CopyOut(c, d, cb[1], 0, p.xcb1);
        for (ID3D11Buffer* b : {e0, e1, e2, e6}) Rel(b);
      }
      for (ID3D11Buffer* b : {b3, b4, b7, b8, b9}) Rel(b);
      for (auto* b : cb) Rel(b);
      if (!g_mainUav && u[1]) g_mainUav = u[1], u[1]->AddRef();
      if (!g_sumsBuf && sums) g_sumsBuf = sums, sums->AddRef();
    } else if (k == kParseAux) {  // its inputs, for the aux layout diagnosis (trace flight 1259: t8 / t9 4-byte lists)
      ID3D11Buffer* b7 = BufOf(sr[7]);
      ID3D11Buffer* b8 = BufOf(sr[8]);
      ID3D11Buffer* b9 = BufOf(sr[9]);
      p.sameT7 = b7 && g_bc && g_bc->buf == b7;
      if (g_countOn.load(std::memory_order_relaxed)) {
        ID3D11Buffer* c0 = nullptr;
        c->CSGetConstantBuffers(0, 1, &c0);
        p.a7stride = AuxStride(sr);
        // a list not read from its first element, or other tables than the Parse's: no proof is made from it (stride 0)
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        if (sr[7]) sr[7]->GetDesc(&vd);
        const UINT first = vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? vd.Buffer.FirstElement : vd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX ? vd.BufferEx.FirstElement : 0;
        ID3D11Buffer *a3 = BufOf(sr[3]), *a4 = BufOf(sr[4]);
        const Prod& par = e.prods[0];
        if (first || !par.m3 || !par.m4 || par.m3->buf != a3 || par.m4->buf != a4) p.a7stride = 0;
        Rel(a3), Rel(a4);
        ID3D11Buffer* kk[2] = {};
        c->CSGetConstantBuffers(10, 2, kk);
        CopyOut(c, d, kk[0], 0, p.cb10), CopyOut(c, d, kk[1], 0, p.cb11);
        Rel(kk[0]), Rel(kk[1]);
        CopyOut(c, d, b7, kAuxListMax, p.a7), CopyOut(c, d, c0, 0, p.acb0);
        Rel(c0);
      }
      if (Stride(sr[8]) == 4 && Stride(sr[9]) == 4) {
        ID3D11Buffer* cb[12] = {};
        c->CSGetConstantBuffers(0, 12, cb);
        CopyOut(c, d, b9, (std::min)(x, 1u << 18) * 4, p.t9);
        CopyOut(c, d, b8, 4u << 20, p.t8a);
        CopyOut(c, d, cb[10], 0, p.cb10), CopyOut(c, d, cb[11], 0, p.cb11);
        for (auto* b : cb) Rel(b);
      }
      for (ID3D11Buffer* b : {b7, b8, b9}) Rel(b);
    } else if (k == kAsub) {
      ID3D11Buffer* b1 = BufOf(sr[1]);
      bool cp = false;
      if ((p.mSub = MirFor(b1, cp)) && cp && !CopyOut(c, d, b1, 0, p.cSub)) p.mSub->pending = false;
      if (p.mSub) fastp::g_subMir = p.mSub;
      Rel(b1);
    }
    Rel(sums);
    d->Release();
  }
  for (auto* v : sr) Rel(v);
  for (auto* v : u) Rel(v);
}
bool ObsWants(ID3D11ComputeShader* cs) {
  if (!On() || !cs) return false;
  if (eiskip::ChainOpen() || (g_countOn.load(std::memory_order_relaxed) && g_cur >= 0 && g_cap[g_cur].state == 1)) return true;  // also one known as none of the chain's: what does it write?
  auto it = g_kind.find(cs);
  return it == g_kind.end() || it->second != kOther;  // unseen objects: their first dispatch classifies them
}
bool ObsOnSet(Ctx* c, ID3D11ComputeShader* cs) {
  ++g_bindEpoch;
  if (trace::Rec())
    if (trace::E* te = trace::Add(trace::kEvBind)) te->cs = cs, te->fam = trace::FamOf(g_kind, cs);  // every bind (also of objects it does not observe) separates two dispatches
  if (!ObsWants(cs)) {
    asubg::WithdrawTp();
    return false;
  }
  asubg::ArmTp(c);
  c_binds.fetch_add(1, std::memory_order_relaxed);
  asubg::ArmSetters(c);  // the CS setters put the Dispatch hook back for this object (asubg::g_obsWants)
  return true;
}

// asub_grid.h's CS setter hooks (render thread, DCS's context): the trace only.
void ObsSetter(Ctx* c) {
  if (!trace::Rec()) return;
  ID3D11ComputeShader* cs = nullptr;
  c->CSGetShader(&cs, nullptr, nullptr);
  if (cs) cs->Release();
  if (trace::g_n > 0) {
    trace::E& last = trace::g_ev[trace::g_n - 1];
    if (last.ev == trace::kEvSet && last.cs == cs) {
      ++last.n;
      trace::Snap(c, last.st);  // the bindings after the last call
      return;
    }
  }
  if (trace::E* te = trace::Add(trace::kEvSet)) {
    te->cs = cs, te->fam = trace::FamOf(g_kind, cs);
    trace::Snap(c, te->st);
  }
}
// The trace's lines once, after its frame (TickOracle).
void LogTrace() {
  if (trace::g_state.load(std::memory_order_acquire) != 2) return;
  for (const std::string& l : trace::Lines()) Log("%s", l.c_str());
  trace::g_state.store(3, std::memory_order_relaxed);
}

// vb_spread.h's counted draw (render thread; gap = DCS's time since our previous draw hook of the pass).
void OnDraw(Ctx* c, ID3D11Device* d, ID3D11Buffer* args, UINT off, int pass, uint32_t gap) {
  if (fastp::g_chainJob) FastAtDraw(pass);
  eskiplive::OnDrawV2(c, args, off, pass);  // EmptySkip2: the manager's args buffer, a seed read-back
  const void* skIm = eskiplive::g_lastValid ? eskiplive::g_lastIm : nullptr;  // EmptySkip: this draw's sub
  const int32_t skAoff = eskiplive::g_lastAoff;
  eskiplive::g_lastValid = false;
  if (g_cur < 0 || !args || !d) return;
  Cap& e = g_cap[g_cur];
  if (e.state != 1 || e.n == 0) return;
  if (e.draws.empty()) {  // the chain's results: sums and mainBuffer as the draws read them
    ID3D11Buffer* m = BufOf(g_mainUav);
    const bool okM = CopyOut(c, d, m, g_mainCopyBytes.load(std::memory_order_relaxed), e.mainBuf);
    const bool okS = CopyOut(c, d, g_sumsBuf, 32, e.sumsFinal);
    Rel(m), Rel(g_mainUav), g_mainUav = nullptr;
    Rel(g_sumsBuf), g_sumsBuf = nullptr;
    const UINT cap = 16384;
    if (!okM || !okS || !EnsureStaging(d, e.args, cap * 32)) {
      Lose(kLoReadBack);
      Discard(e);
      g_cur = -1;
      return;
    }
    if (g_countOn.load(std::memory_order_relaxed) && eiguard::g_live.load(std::memory_order_relaxed)) e.open = eiguard::Open();
    e.argsCap = cap, e.args.bytes = cap * 32, e.args.used = true;
  }
  if (e.draws.size() >= e.argsCap) {
    c_argsOverflow.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (static_cast<uint64_t>(off) + 32 > Bytes(args)) {  // levers audit E15: D3D drops such a box (stale staging)
    c_argsOob.fetch_add(1, std::memory_order_relaxed), Lose(kLoArgs);
    Discard(e);
    g_cur = -1;
    return;
  }
  const D3D11_BOX box{off, 0, 0, off + 32, 1, 1};
  c->CopySubresourceRegion(e.args.st, 0, static_cast<UINT>(e.draws.size() * 32), 0, 0, args, 0, &box);
  e.draws.push_back(DrawRec{static_cast<uint8_t>(pass), gap, skIm, skAoff, off});
}

template <class F>
inline void ForCopies(Cap& e, F f) {
  for (size_t i = 0; i < e.n && i < e.prods.size(); ++i) {
    Prod& p = e.prods[i];
    for (Copy* k : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub, &p.x0, &p.x1, &p.x2, &p.x6, &p.xcb1, &p.c8cap, &p.a7, &p.acb0})
      if (k->used) f(*k);
  }
  f(e.mainBuf), f(e.sumsFinal), f(e.args);
}

std::mutex g_jobMu;
std::vector<int> g_jobs;  // capture slots in state 3 for the worker
std::atomic<bool> g_fetchReady{false};

// The worker's block requests: runs of consecutive blocks, at most kFetchRuns runs and kFetchBytes per frame.
void IssueFetch(Ctx* c, ID3D11Device* d) {
  std::vector<Req> take;
  BcP bc;
  {
    std::unique_lock<std::mutex> lock(g_reqMu, std::try_to_lock);
    if (!lock) return;  // the worker is adding to it: the next frame
    while (!g_req.empty() && !g_req.back().bc->buf) g_req.pop_back();  // its buffer is gone: the job times out
    if (g_req.empty()) return;
    bc = g_req.back().bc;
    size_t from = g_req.size(), runs = 0;
    UINT bytes = 0;
    for (; from > 0 && g_req[from - 1].bc == bc && bytes + 4096 <= kFetchBytes; --from, bytes += 4096) {
      const bool joins = from < g_req.size() && g_req[from - 1].block + 1 == g_req[from].block;
      if (!joins && runs >= kFetchRuns) break;
      runs += !joins;
    }
    take.assign(std::make_move_iterator(g_req.begin() + static_cast<ptrdiff_t>(from)), std::make_move_iterator(g_req.end()));
    g_req.resize(from);
  }
  if (take.empty() || !bc->buf) return;
  if (!EnsureStaging(d, g_fetch.st, kFetchBytes)) {
    std::lock_guard<std::mutex> lock(g_reqMu);
    g_req.insert(g_req.end(), take.begin(), take.end());
    return;
  }
  g_fetch.off.assign(take.size(), UINT_MAX);
  g_fetch.issued = bc->seq ? bc->seq->Now() : 0;  // every write numbered above it comes after these copies
  UINT dst = 0;
  size_t i = 0;
  uint64_t runs = 0;
  while (i < take.size()) {  // one copy per run of consecutive blocks: [b0 * 4096, b_last * 4096 + n_last * 32)
    size_t j = i;
    while (j + 1 < take.size() && take[j + 1].block == take[j].block + 1) ++j;
    const uint64_t s0 = static_cast<uint64_t>(take[i].block) * 4096;
    uint64_t s1 = static_cast<uint64_t>(take[j].block) * 4096 + (std::min)(take[j].count, 128u) * 32;
    s1 = (std::min)(s1, static_cast<uint64_t>(bc->bytes));
    if (s0 < s1) {
      const D3D11_BOX box{static_cast<UINT>(s0), 0, 0, static_cast<UINT>(s1), 1, 1};
      c->CopySubresourceRegion(g_fetch.st.st, 0, dst, 0, 0, bc->buf, 0, &box);
      for (size_t k = i; k <= j; ++k) {
        const uint64_t o = static_cast<uint64_t>(take[k].block) * 4096;
        if (o < s1) g_fetch.off[k] = dst + static_cast<UINT>(o - s0);
      }
      dst += static_cast<UINT>(((s1 - s0) + 15) & ~uint64_t(15));
      ++runs;
    }
    i = j + 1;
  }
  g_fetch.st.bytes = dst ? dst : 16;
  g_fetch.st.used = true;
  g_fetch.bc = bc;
  g_fetch.reqs.swap(take);
  g_fetch.state = 1;
  g_fetch.waits = 0;
  c_fetchRuns.fetch_add(runs, std::memory_order_relaxed);
  c_fetchBlocks.fetch_add(g_fetch.reqs.size(), std::memory_order_relaxed);
}

// EmptyItemsCount starts a folder (empty_count.h): from here on writes are seen, and all that is recorded comes from copies made after this.
void ForgetCopies(uint64_t frame) {
  if (g_cur >= 0 && g_cap[g_cur].state == 1) Lose(kLoDropped), Discard(g_cap[g_cur]);
  g_cur = -1;
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
  if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr, g_bc = nullptr;
  for (auto& m : g_mirs) Rel(m->buf), m->buf = nullptr;
  g_mirs.clear();
  fastp::g_subMir = nullptr, fastp::g_chainJob = nullptr;
  eskiplive::BumpData();
  g_countFrom = frame;
}
void WatchBegin(uint64_t frame, uint32_t gen) {
  ForgetCopies(frame);
  for (auto& x : g_noBlocks) x = 0;
  std::fill(std::begin(g_totals), std::end(g_totals), uint16_t{0});
  g_wantAt = -1;
  eiguard::Begin(gen);
}
// The next chain that wants a recording and has none on its way; -1: none, or no slot is free for it.
int NextWanted() {
  const uint64_t want = g_want.load(std::memory_order_acquire);
  const int n = (std::min)(kCountChains, (std::max)(1, static_cast<int>(g_chainsMost.load(std::memory_order_relaxed))));
  if (std::none_of(std::begin(g_cap), std::end(g_cap), [](const Cap& e) { return e.state == 0; })) {
    if (want) Lose(kLoSlot);
    return -1;
  }
  for (int i = 1; i <= n; ++i) {
    const int c = (g_wantAt + i) % n;
    if (!(want >> c & 1) || g_noBlocks[c].load(std::memory_order_relaxed) >= kNoBlocksSure) continue;
    if (std::any_of(std::begin(g_cap), std::end(g_cap), [&](const Cap& e) { return e.state != 0 && e.state != 4 && e.chainIx == c; })) continue;
    return g_wantAt = c;
  }
  return -1;
}
// Every top-level pass begin (vb_spread.h FrameStep, render thread).
// A mission event (render thread, next FrameStep): every reference on DCS's objects goes (instance buffer, mirrored
// tables, classified shader objects); the capture in progress is dropped. Jobs already with the worker keep their bytes.
void MissionReset() {
  c_missionResets.fetch_add(1, std::memory_order_relaxed);
  eiguard::Mission();
  eskiplive::BumpData(), eskiplive::ForgetMap();  // EmptySkip: new managers, new tables
  if (g_cur >= 0 && g_cap[g_cur].state == 1) Discard(g_cap[g_cur]);
  g_cur = -1;
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
  if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr, g_bc = nullptr;
  for (auto& m : g_mirs) Rel(m->buf), m->buf = nullptr;  // a copy in flight is in our staging already
  g_mirs.clear();
  for (auto& kv : g_kind) Rel(kv.first);
  g_kind.clear();
  // The layouts learnt per Parse object go with the references that kept those objects' addresses theirs (a new
  // object at a freed address would be read with the old one's layout); the oracle learns them again.
  AcquireSRWLockExclusive(&fastp::g_varLock);
  fastp::g_varOf.clear();
  ReleaseSRWLockExclusive(&fastp::g_varLock);
  g_last = LastDisp{};
  fastp::g_subMir = nullptr;
  fastp::g_chainJob = nullptr;
  fastp::g_list = fastp::Shadow{}, fastp::g_cb10 = fastp::Shadow{}, fastp::g_cb11 = fastp::Shadow{};
  // EmptySkip2: DCS's managers and buffers are new; the watch lets go of the old ones (re-watched at the next chain)
  eskiplive::g_argsOf.Forget(), eskiplive::g_loc.Forget();
  eswatch::UnwatchAll();
  fastp::g_v2List = eskip2::Shadow{}, fastp::g_v2Cb10 = eskip2::Shadow{}, fastp::g_v2Cb11 = eskip2::Shadow{};
}
inline void NoteMissionEvent() { g_missionReq.store(true, std::memory_order_release); }

std::atomic<uint32_t> g_stepUsMost{0};  // the longest of these steps since the recordings began
void FrameStep(Ctx* c, uint64_t frame) {
  struct Most {
    LARGE_INTEGER a;
    Most() { QueryPerformanceCounter(&a); }
    ~Most() {
      LARGE_INTEGER b, f;
      QueryPerformanceCounter(&b), QueryPerformanceFrequency(&f);
      const auto us = static_cast<uint32_t>((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart);
      if (us > g_stepUsMost.load(std::memory_order_relaxed)) g_stepUsMost.store(us, std::memory_order_relaxed);
    }
  } const most;
  itemt::g_rtTid = GetCurrentThreadId();
  if (g_missionReq.exchange(false, std::memory_order_acq_rel)) MissionReset();
  if (const uint32_t want = eiguard::g_req.load(std::memory_order_acquire); want && want != eiguard::g_gen.load(std::memory_order_relaxed)) WatchBegin(frame, want), g_moreReq = false;
  if (g_moreReq.exchange(false, std::memory_order_acq_rel)) {
    ForgetCopies(frame);
    g_moreMark.store(eiguard::MarksNow(), std::memory_order_release);
  }
  // EmptySkip2: the write watch (in, checked), the read-backs judged, this frame's staging slot
  if (!eswatch::g_onWrite) eswatch::g_onWrite = &V2OnWrite, eswatch::g_onGap = &V2OnGap;
  eskiplive::FrameStepV2(c, frame != g_frame);
  asubg::WithdrawTp();
  if (g_upWithdrawReq.exchange(false)) asubg::WithdrawUpload();  // the toggle points never stay in across a top-level pass begin (graphics passes arm their own)
  if (frame != g_frame && On()) trace::OnFrame();
  if (trace::Rec())
    if (trace::E* te = trace::Add(trace::kEvPass)) te->x = static_cast<UINT>(frame);
  if (frame != g_frame) {
    if (g_frame != ~0ull && g_chainInFrame > 0) {
      const auto seen = std::count(std::begin(g_totals), std::end(g_totals), static_cast<uint16_t>(g_chainInFrame));
      g_totals[g_totalAt++ % std::size(g_totals)] = static_cast<uint16_t>(g_chainInFrame);
      const bool odd = g_chainInFrame != g_frameChains && !(g_wantOn.load(std::memory_order_relaxed) && seen + 1 >= kTotalSeen);
      if (odd) g_oddTotal = static_cast<uint32_t>(g_chainInFrame);
      g_chainsMost.store(*std::max_element(std::begin(g_totals), std::end(g_totals)), std::memory_order_relaxed);
      for (Cap& e : g_cap)  // one was not seen: the numbers behind it are another chain's
        if ((e.state == 1 || e.state == 2) && e.frame == g_frame) e.chains = g_chainInFrame, e.odd = odd;
      g_chainsLast = g_chainInFrame;
    }
    g_frame = frame;
    g_chainInFrame = 0;
    g_target = -1, g_headOpen = false;
    if (On() && !eiskip::g_quiet.load(std::memory_order_relaxed)) {
      const int every = (std::max)(1, g_every.load(std::memory_order_relaxed));
      if (g_wantOn.load(std::memory_order_relaxed)) g_target = NextWanted();
      else if (frame % static_cast<uint64_t>(every) == 0)
        g_target = static_cast<int>(g_samples++ % static_cast<uint64_t>((std::max)(1, g_chainsLast)));
    }
    EndCapture();  // a frame boundary ends the capture
    // an instance buffer no capture has used for 600 frames is not held (its VRAM is DCS's to free)
    if (g_bc && g_frame - g_bcFrame > 600) Rel(g_bc->buf), g_bc->buf = nullptr, g_bc = nullptr;
  }
  for (int i = 0; i < kRing; ++i) {
    Cap& e = g_cap[i];
    if (e.state == 4) {
      ForCopies(e, [&](Copy& k) { UnmapCopy(c, k); });
      e.state = 0;
    } else if (e.state == 2) {
      if (e.frame == g_frame && g_countOn.load(std::memory_order_relaxed)) continue;  // its frame's number of chains is not known yet
      bool busy = false, ok = true;
      ForCopies(e, [&](Copy& k) {
        if (ok && !busy && !MapCopy(c, k, busy) && !busy) ok = false;
      });
      if (busy && ++e.waits < 240) continue;
      if (!ok || busy) {
        ForCopies(e, [&](Copy& k) { UnmapCopy(c, k); });
        Discard(e);
        c_lost.fetch_add(1, std::memory_order_relaxed), Lose(kLoReadBack);
        continue;
      }
      e.state = 3;
      c_caps.fetch_add(1, std::memory_order_relaxed);
      std::lock_guard<std::mutex> lock(g_jobMu);
      g_jobs.push_back(i);
    }
  }
  // block fetches
  if (g_fetch.state == 3) {
    UnmapCopy(c, g_fetch.st);
    g_fetch.state = 0;
    g_fetch.bc = nullptr;
  }
  if (g_fetch.state == 1) {
    bool busy = false;
    if (MapCopy(c, g_fetch.st, busy)) g_fetch.state = 2, g_fetchReady = true;
    else if (!busy || ++g_fetch.waits > 240) {  // failed: ask again
      std::lock_guard<std::mutex> lock(g_reqMu);
      g_req.insert(g_req.end(), g_fetch.reqs.begin(), g_fetch.reqs.end());
      g_fetch.reqs.clear();
      g_fetch.bc = nullptr;
      g_fetch.state = 0;
    }
  }
  if (g_fetch.state == 0 && On()) {
    ID3D11Device* d = nullptr;
    c->GetDevice(&d);
    if (d) {
      LARGE_INTEGER a, b, f;
      QueryPerformanceCounter(&a);
      IssueFetch(c, d), d->Release();
      QueryPerformanceCounter(&b), QueryPerformanceFrequency(&f);
      const auto us = static_cast<uint32_t>((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart);
      if (us > g_fetchUsMost.load(std::memory_order_relaxed)) g_fetchUsMost.store(us, std::memory_order_relaxed);
    }
  }
  // E10: DCS's uploads of the chain's list and constants, seen on the CPU. Armed last: our own Maps above can toggle
  // d3d11's table, and an arm over a toggled table is lost at the first call
  if (On()) asubg::ArmUpload(c);
}

// ---------------------------------------------------------------------------
// evaluation (worker)
// ---------------------------------------------------------------------------
struct PassAgg {
  uint64_t jobs = 0, draws = 0, empty = 0, proven = 0, falseEmpty = 0, tproven = 0, tfalse = 0;
  uint64_t opp = 0;  // levers audit C2 / E1: non-empty draws of evaluated chains (each one a chance for a false empty)
  // E9: MetaMaterial_Instancer2 items of the evaluated chains: all, with draws, every draw empty, every draw proven
  // empty (whole items: what a skip at vt[8] could drop), and their own vt[8] time
  uint64_t items = 0, itemsDraws = 0, itemsEmpty = 0, itemsProven = 0;
  double itemUs = 0, itemEmptyUs = 0, itemProvenUs = 0;
  double provenGapUs = 0, emptyGapUs = 0, tprovenGapUs = 0;
  int ortho = -1;
  float orthoDist = 0, factor = 0;
};
struct Agg {
  uint64_t jobs = 0, incomplete = 0, truncated = 0, noInput = 0, timeouts = 0, dropped = 0;
  uint64_t parses = 0, simple = 0, packed = 0, unidentified = 0, aux = 0, asub = 0, noSub = 0;
  uint64_t countOk = 0, countBad = 0, feAux = 0, feChild = 0, feOther = 0, tfeAux = 0, tfeChild = 0, tfeOther = 0, badBucket = 0;
  uint64_t mirrorChanged = 0, blocksChanged = 0, mirrorRechecked = 0, blocksRechecked = 0, blocksStale = 0;
  uint64_t foreignJobs = 0, t8Checked = 0, t8Stale = 0;
  // aux producers (their kernel is not in any readable archive): a chain with one proves nothing (exact exclusion).
  // auxRaw = what the instance proof alone would have said there; auxPred = with the aux list run through the Parse
  // rule when its output identifies it; auxDiag = the aux layout diagnosis.
  uint64_t auxJobs = 0, auxExcluded = 0, auxRawProven = 0, auxRawFalse = 0, auxPredJobs = 0, auxPredProven = 0,
           auxPredFalse = 0, auxSameT7 = 0, auxListBlocks = 0, auxIdent[2] = {0, 0}, auxIdentNone = 0;
  double evalMs = 0;
  PassAgg p[kPassN];
};
std::mutex g_aggMu;
Agg g_agg;    // window
Agg g_total;  // the whole run (self-check)

inline uint32_t W32(const Copy& k, size_t i) {
  uint32_t v = 0;
  if (k.p && (i + 1) * 4 <= k.bytes) memcpy(&v, k.p + i * 4, 4);
  return v;
}
inline std::vector<uint8_t> BytesOf(const Copy& k) {
  return k.p ? std::vector<uint8_t>(k.p, k.p + k.bytes) : std::vector<uint8_t>{};
}

struct JProd {
  uint8_t kind = 0;
  uint32_t x = 0, snap = 0;
  bool sameT7 = false;
  const void* obj = nullptr;
  std::vector<uint32_t> t9, t8a;
  std::vector<uint8_t> cb0b, x0, x1, x2, x6, xcb1;  // E8 dump
  std::vector<uint8_t> t8cap;                       // the Parse's t8 at its dispatch
  std::vector<uint8_t> cb10, cb11;
  std::vector<uint8_t> a7, acb0;  // EmptyItemsCount
  uint32_t a7stride = 0;
  MirP m3, m4, m8, mSub;
  BcP bc;
};
struct Job {
  std::vector<JProd> prods;
  uint32_t end = 0;
  std::vector<uint32_t> main;  // mainBuffer words [0, end * 16)
  std::vector<uint32_t> args;  // 8 words per draw
  std::vector<DrawRec> draws;
  int ticks = 0;
  bool rechecked = false;  // its rotating block re-reads asked for
  bool foreign = false;    // Cap::foreign
  bool odd = false;        // Cap::odd
  std::vector<int32_t> open;  // Cap::open
  mutable int evPass = -1, evVariant = -1;  // set by Evaluate (E8 dump)
  mutable bool evAux = false;
  FastP fastJob;
  std::vector<ItemRec> items;
  int chainIx = -1, chains = 0;  // EmptyItemsCount
  uint64_t frame = 0;
  uint32_t dayMs = 0;
  bool nearDone = false;         // the blocks around the camera are chosen
  std::vector<uint32_t> nearB;   // they, the listed ones included
  size_t nearAll = 0;            // how many there are; more than nearB: cut
  double farListed = 0;
};
std::vector<Job> g_pend;  // worker only
constexpr size_t kPendMax = 6, kPendLever = 16;  // the lever asks for each chain once: all of a frame may wait for their blocks together
constexpr int kPendTicks = 60;  // worker ticks (~1 s each) a job may wait for its blocks and tables

// A mapped mirror copy into its mirror (worker).
void FillMirror(MirP& m, Copy& k, Agg& a) {
  if (!m || !k.used) return;
  if (k.p) {
    std::vector<uint8_t> b(k.p, k.p + k.bytes);
    if (m->ready.load()) {  // a real re-read: an opportunity to see a change
      ++a.mirrorRechecked;
      if (b != m->bytes) ++a.mirrorChanged, eskiplive::BumpData();
    }
    AcquireSRWLockExclusive(&fastp::g_dataLock);  // the fast proof's thread reads the bytes
    m->bytes.swap(b);
    m->vseq.store(m->cseq.load(std::memory_order_acquire), std::memory_order_release);  // v2: current as of the issue
    ReleaseSRWLockExclusive(&fastp::g_dataLock);
    m->ready = true;
  }
  m->pending = false;
}

// The mapped capture e into a job (worker). false: nothing to evaluate.
bool MakeJob(Cap& e, Job& j, Agg& a) {
  for (size_t i = 0; i < e.n; ++i) {
    Prod& p = e.prods[i];
    FillMirror(p.m3, p.c3, a), FillMirror(p.m4, p.c4, a), FillMirror(p.m8, p.c8, a), FillMirror(p.mSub, p.cSub, a);
  }
  // complete: starts at an empty mainBuffer with a Parse with blocks; the snapshots never go down (a chain start the
  // hook missed would merge another chain's producers, whose sums restart at 0)
  if (e.n == 0 || e.prods[0].kind != kParseBlocks || W32(e.prods[0].sums, 0) != 0 || !e.sumsFinal.p || !e.mainBuf.p ||
      !e.args.p) {
    ++a.incomplete, Lose(kLoIncomplete);
    return false;
  }
  uint32_t prev = 0;
  for (size_t i = 0; i < e.n; ++i) {
    const uint32_t s = W32(e.prods[i].sums, 0);
    if (s < prev) {
      ++a.incomplete, Lose(kLoIncomplete);
      return false;
    }
    prev = s;
  }
  const uint32_t final = W32(e.sumsFinal, 0);
  if (final < prev) {
    ++a.incomplete, Lose(kLoIncomplete);
    return false;
  }
  const uint32_t cap = W32(e.prods[0].cb0, 0);
  const uint32_t whole = e.mainBuf.bytes / 64;
  const uint32_t end = cap ? (std::min)(final, cap) : final;
  if (end > whole) {  // the mainBuffer copy was too short: the next captures copy more
    ++a.truncated, Lose(kLoTruncated);
    const uint64_t want = (static_cast<uint64_t>(end) * 64 * 5 / 4 + 0xfffff) & ~uint64_t(0xfffff);
    g_mainCopyBytes = static_cast<UINT>((std::min)(want, uint64_t(0xfff00000u)));
    return false;
  }
  j.end = end;
  j.foreign = e.foreign;
  j.fastJob = e.fastJob;
  e.fastJob = nullptr;
  j.items = e.items;
  j.chainIx = e.chainIx, j.odd = e.odd, j.open = e.open, j.chains = e.chains, j.frame = e.frame, j.dayMs = e.dayMs;
  const auto* mw = reinterpret_cast<const uint32_t*>(e.mainBuf.p);
  j.main.assign(mw, mw + static_cast<size_t>(end) * 16);
  j.draws = e.draws;
  const auto* aw = reinterpret_cast<const uint32_t*>(e.args.p);
  j.args.assign(aw, aw + (std::min)(e.draws.size(), static_cast<size_t>(e.argsCap)) * 8);
  for (size_t i = 0; i < e.n; ++i) {
    const Prod& p = e.prods[i];
    JProd q;
    q.kind = p.kind, q.x = p.x, q.snap = W32(p.sums, 0), q.obj = p.obj;
    if (p.kind == kParseBlocks) {
      if (p.t9.p) q.t9.assign(reinterpret_cast<const uint32_t*>(p.t9.p), reinterpret_cast<const uint32_t*>(p.t9.p) + p.t9.bytes / 4);
      q.cb10 = BytesOf(p.cb10), q.cb11 = BytesOf(p.cb11);
      q.m3 = p.m3, q.m4 = p.m4, q.m8 = p.m8, q.bc = p.bc;
      q.cb0b = BytesOf(p.cb0), q.x0 = BytesOf(p.x0), q.x1 = BytesOf(p.x1), q.x2 = BytesOf(p.x2), q.x6 = BytesOf(p.x6);
      q.xcb1 = BytesOf(p.xcb1);
      q.t8cap = BytesOf(p.c8cap);
    } else if (p.kind == kParseAux) {
      q.sameT7 = p.sameT7, q.a7stride = p.a7stride, q.a7 = BytesOf(p.a7), q.acb0 = BytesOf(p.acb0);
      if (p.t9.p) q.t9.assign(reinterpret_cast<const uint32_t*>(p.t9.p), reinterpret_cast<const uint32_t*>(p.t9.p) + p.t9.bytes / 4);
      if (p.t8a.p)
        q.t8a.assign(reinterpret_cast<const uint32_t*>(p.t8a.p), reinterpret_cast<const uint32_t*>(p.t8a.p) + p.t8a.bytes / 4);
      q.cb10 = BytesOf(p.cb10), q.cb11 = BytesOf(p.cb11);
    }
    q.mSub = p.mSub;
    j.prods.push_back(std::move(q));
  }
  return true;
}

// The chain's t8 as captured with it (per capture since 2026-12-06: t8 changes in flight), else the mirror.
inline const eoracle::Block* T8(const JProd& q, size_t& n) {
  if (!q.t8cap.empty()) return n = q.t8cap.size() / 20, reinterpret_cast<const eoracle::Block*>(q.t8cap.data());
  if (q.m8 && q.m8->ready.load()) return n = q.m8->bytes.size() / 20, reinterpret_cast<const eoracle::Block*>(q.m8->bytes.data());
  n = 0;
  return nullptr;
}
// An aux producer's t9 is a list of the Parse's blocks: X entries, every one a block of the Parse's block table.
bool AuxListIsBlocks(const JProd& q, const JProd& par) {
  size_t n8 = 0;
  if (!T8(par, n8) || q.x == 0 || q.t9.size() < q.x) return false;
  for (uint32_t g = 0; g < q.x; ++g)
    if (q.t9[g] >= n8) return false;
  return true;
}

// Ready to evaluate: tables mirrored and every listed block cached (asks for the missing ones once).
// Block b is cached with the slice its current t8 count needs (levers audit E2 / E3).
inline bool Cached(const BcP& bc, uint32_t b, const eoracle::Block& blk) {
  auto it = bc->blocks.find(b);
  if (it == bc->blocks.end() || it->second.size() < static_cast<size_t>((std::min)(blk.count, 128u)) * 8) return false;
  auto e = bc->ent.find(b);
  return e != bc->ent.end() && !memcmp(&e->second, &blk, sizeof(blk));
}
constexpr uint32_t kRecheck = 16;  // cached listed blocks fetched again per job and compared (blocksRechecked)
uint32_t g_recheckPos = 0;          // worker
// The listed blocks a recheck may pick from: the list's count, never more than the words copied (0: no recheck).
inline uint32_t RecheckSpan(uint32_t x, size_t listed) {
  return static_cast<uint32_t>((std::min<size_t>)(x, listed));
}

extern std::atomic<bool> g_leverCount;
bool NearReady(Job& j);  // empty_count.h
void CountJob(const Job& j, int parV);
void CountTick();

bool Ready(Job& j, bool& missingTable, Agg& a) {
  missingTable = false;
  bool ok = true;
  const JProd* par = !j.prods.empty() && j.prods[0].kind == kParseBlocks ? &j.prods[0] : nullptr;
  for (JProd& q : j.prods) {
    if (q.kind == kAsub && q.mSub && !q.mSub->ready.load()) ok = false, missingTable = true;
    (void)a;
    // aux diagnosis: when its t9 lists blocks of the chain's instance buffer, those blocks are fetched too
    size_t nPar8 = 0;
    if (q.kind == kParseAux && par && q.sameT7 && par->bc && T8(*par, nPar8) && AuxListIsBlocks(q, *par)) {
      const auto* blocks = T8(*par, nPar8);
      std::vector<Req> want;
      for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
        const uint32_t b = q.t9[g];
        if (!blocks[b].count || Cached(par->bc, b, blocks[b])) continue;
        ok = false;
        if (par->bc->asked.insert(b).second) want.push_back(Req{par->bc, b, blocks[b].count, blocks[b]});
      }
      AskBlocks(want);
      continue;
    }
    if (q.kind != kParseBlocks) continue;
    size_t n8 = 0;
    if (!q.m3 || !q.m4 || !q.bc || !q.m3->ready.load() || !q.m4->ready.load() || !T8(q, n8)) {
      ok = false, missingTable = true;
      continue;
    }
    const auto* blocks = T8(q, n8);
    std::vector<Req> want;
    bool all = true;
    for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
      const uint32_t b = q.t9[g];
      if (b >= n8 || !blocks[b].count || Cached(q.bc, b, blocks[b])) continue;
      ok = false, all = false;
      if (q.bc->blocks.count(b)) ++a.blocksStale;  // cached with a smaller count than t8's now: fetched again
      if (q.bc->asked.insert(b).second) want.push_back(Req{q.bc, b, blocks[b].count, blocks[b]});
    }
    // every listed block cached: a few of them read again and compared. A list whose copy failed (no staging
    // buffer: t9 empty with x > 0) has nothing to read again; Evaluate refuses it.
    const uint32_t span = RecheckSpan(q.x, q.t9.size());
    if (all && !j.rechecked && span) {
      j.rechecked = true;
      for (uint32_t k = 0; k < kRecheck && k < span; ++k) {
        const uint32_t b = q.t9[(g_recheckPos++) % span];
        if (b < n8 && blocks[b].count && q.bc->asked.insert(b).second) want.push_back(Req{q.bc, b, blocks[b].count, blocks[b]});
      }
    }
    AskBlocks(want);
  }
  return ok && (!g_countOn.load(std::memory_order_relaxed) || NearReady(j));
}

// The fetched blocks into their cache (worker).
void TakeFetch(Agg& a) {
  if (!g_fetchReady.exchange(false) || g_fetch.state != 2) return;
  BcP bc = g_fetch.bc;
  AcquireSRWLockExclusive(&fastp::g_dataLock);  // the fast proof's thread reads the cache
  if (bc) {
    if (bc->words > kBcMaxWords) {  // what a waiting chain still needs stays: thrown away with the rest it was fetched again and again (round 20261222-0927: 419,846 blocks)
      std::unordered_set<uint32_t> need;
      if (g_leverCount.load())
        for (const Job& j : g_pend) {
          need.insert(j.nearB.begin(), j.nearB.end());
          for (const JProd& q : j.prods) need.insert(q.t9.begin(), q.t9.end());
        }
      for (auto it = bc->blocks.begin(); it != bc->blocks.end();) {
        if (need.count(it->first)) {
          ++it;
          continue;
        }
        bc->sig.erase(it->first), bc->issued.erase(it->first), bc->fetchId.erase(it->first);
        bc->words -= it->second.size(), it = bc->blocks.erase(it);
      }
    }
    for (size_t i = 0; i < g_fetch.reqs.size(); ++i) {
      const Req& r = g_fetch.reqs[i];
      const size_t n = (std::min)(r.count, 128u);
      std::vector<uint32_t> w(n * 8, 0);
      const UINT o = g_fetch.off[i];
      const uint64_t start = static_cast<uint64_t>(r.block) * 4096;
      if (o != UINT_MAX && g_fetch.st.p && start < bc->bytes) {
        const uint64_t avail = (std::min)(static_cast<uint64_t>(bc->bytes) - start, static_cast<uint64_t>(n * 32));
        if (o + avail <= g_fetch.st.cap) memcpy(w.data(), g_fetch.st.p + o, static_cast<size_t>(avail));
      }
      auto it = bc->blocks.find(r.block);
      if (it != bc->blocks.end()) {  // a re-read of a cached block (levers audit E2): compared
        ++a.blocksRechecked;
        // v2: the block's own signature carries a change (BumpData would void every cascade's proof)
        if (it->second != w) ++a.blocksChanged, (eskiplive::g_v2.load() ? void() : eskiplive::BumpData());
        bc->words -= it->second.size();
      }
      bc->words += w.size();
      bc->sig[r.block] = eskip2::BlockSig(&r.ent, w.data(), w.size());
      bc->issued[r.block] = g_fetch.issued;
      bc->blocks[r.block] = std::move(w);
      bc->fetchId[r.block] = NextFetchId();
      bc->ent[r.block] = r.ent;
      bc->asked.erase(r.block);
    }
  }
  ReleaseSRWLockExclusive(&fastp::g_dataLock);
  g_fetch.state = 3;
}

// Which layout produced records [r0, r1): the pivot (record words 2..4) equals inst.pos + (block.pos - origin) in float
// for a listed instance of exactly one layout. -1: neither or both. list / x: the block list (the Parse's own, or an aux
// producer's run against the Parse's tables: q gives the block table and the instances).
int IdentifyList(const JProd& q, const std::vector<uint32_t>& list, uint32_t x, const eoracle::Cam& cam, const Job& j,
                 uint32_t r0, uint32_t r1) {
  if (r1 <= r0) return -1;
  size_t n8 = 0;
  const auto* blocks = T8(q, n8);
  if (!blocks) return -1;
  int verdict = -1;
  for (int v = 0; v < 2; ++v) {
    std::unordered_set<uint64_t> piv;
    for (uint32_t g = 0; g < x && g < list.size(); ++g) {
      const uint32_t b = list[g];
      if (b >= n8 || !blocks[b].count) continue;
      auto it = q.bc->blocks.find(b);
      if (it == q.bc->blocks.end()) continue;
      const eoracle::Block& blk = blocks[b];
      float rel[3];
      for (int k = 0; k < 3; ++k) rel[k] = blk.pos[k] - cam.origin[k];
      const size_t n = it->second.size() / 8;
      for (size_t i = 0; i < n; ++i) {
        const eoracle::Inst in = eoracle::Decode(static_cast<eoracle::Variant>(v), it->second.data() + i * 8);
        if (in.type < 0) continue;
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = in.pos[k] + rel[k];
        uint32_t u[3];
        memcpy(u, p, 12);
        piv.insert((static_cast<uint64_t>(u[0]) * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(u[1]) << 21) ^ u[2]);
      }
    }
    int match = 0, tried = 0;
    const uint32_t step = (std::max)(1u, (r1 - r0) / 256);
    for (uint32_t r = r0; r < r1; r += step) {
      const size_t w = static_cast<size_t>(r) * 16;
      const uint32_t a = j.main[w + 2], b2 = j.main[w + 3], c3 = j.main[w + 4];
      ++tried;
      if (piv.count((static_cast<uint64_t>(a) * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(b2) << 21) ^ c3)) ++match;
    }
    if (tried && match == tried) {
      if (verdict >= 0) return -1;
      verdict = v;
    }
  }
  return verdict;
}
int IdentifyVariant(const JProd& q, const eoracle::Cam& cam, const Job& j, uint32_t r0, uint32_t r1) {
  return IdentifyList(q, q.t9, q.x, cam, j, r0, r1);
}

void Evaluate(const Job& j, double tscHz, Agg& a) {
  ++a.jobs;
  const uint32_t end = j.end;
  eoracle::Result res, tres;  // the instance proof; the tables-only proof (ortho cameras)
  bool tOn = false;
  std::vector<uint8_t> auxB, childB;
  auto markRange = [&](std::vector<uint8_t>& v, uint32_t r0, uint32_t r1) {
    for (uint32_t r = r0; r < r1; ++r) {
      const uint32_t b = j.main[static_cast<size_t>(r) * 16] & 0xffffff;
      if (b >= v.size()) v.resize(b + 1, 0);
      v[b] = 1;
    }
  };
  const eoracle::SubObj* sub = nullptr;
  size_t nSub = 0;
  for (const JProd& q : j.prods)
    if (q.kind == kAsub && q.mSub && q.mSub->ready.load())
      sub = reinterpret_cast<const eoracle::SubObj*>(q.mSub->bytes.data()), nSub = q.mSub->bytes.size() / 76;
  eoracle::Tables tabs{};
  eoracle::Cam cam0{};
  bool haveCam = false;
  std::vector<size_t> auxIx;
  int parV = -1;  // the Parse's identified layout
  auto rangeOf = [&](size_t i, uint32_t& r0, uint32_t& r1) {
    r0 = (std::min)(j.prods[i].snap, end), r1 = (std::min)(i + 1 < j.prods.size() ? j.prods[i + 1].snap : end, end);
  };
  for (size_t i = 0; i < j.prods.size(); ++i) {
    const JProd& q = j.prods[i];
    uint32_t r0, r1;
    rangeOf(i, r0, r1);
    if (q.kind == kParseAux) {
      ++a.aux;
      markRange(auxB, r0, r1);
      auxIx.push_back(i);
      continue;
    }
    if (q.kind == kAsub) {  // everything after it in the chain: children (ParseChilds) and later appends
      ++a.asub;
      markRange(childB, r0, end);
      continue;
    }
    ++a.parses;
    eoracle::Cam cam;
    size_t qn8 = 0;
    const eoracle::Block* qb8 = T8(q, qn8);
    if (!q.m3 || !q.m4 || !qb8 || !q.bc || q.t9.empty() ||
        !eoracle::CamFrom(q.cb10.data(), q.cb10.size(), q.cb11.data(), q.cb11.size(), cam)) {
      res.all = tres.all = true;
      ++a.noInput;
      continue;
    }
    tabs.obj = reinterpret_cast<const eoracle::Obj*>(q.m3->bytes.data()), tabs.nObj = q.m3->bytes.size() / 64;
    tabs.lod = reinterpret_cast<const eoracle::Lod*>(q.m4->bytes.data()), tabs.nLod = q.m4->bytes.size() / 48;
    tabs.sub = sub, tabs.nSub = nSub;
    if (!haveCam) cam0 = cam, haveCam = true;
    if (cam.ortho == 1) tOn = true, eoracle::EvalTablesOrtho(tabs, cam, tres);
    else tres.all = true;
    const int v = IdentifyVariant(q, cam, j, r0, r1);
    if (v < 0) {
      res.all = true;  // an unknown layout proves nothing
      ++a.unidentified;
      continue;
    }
    ++(v ? a.packed : a.simple);
    if (parV < 0) parV = v;
    FastLearnVariant(q.obj, v);
    // how wrong the mirrored t8 would have been for this chain's listed blocks (the fast proof uses the mirror)
    if (!q.t8cap.empty() && q.m8 && q.m8->ready.load()) {
      const auto* mb = reinterpret_cast<const eoracle::Block*>(q.m8->bytes.data());
      const size_t mn = q.m8->bytes.size() / 20;
      for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
        const uint32_t b = q.t9[g];
        if (b >= qn8) continue;
        ++a.t8Checked;
        if (b >= mn || memcmp(&mb[b], &qb8[b], sizeof(eoracle::Block))) ++a.t8Stale;
      }
    }
    eoracle::EvalDispatchS(static_cast<eoracle::Variant>(v), tabs, cam, q.t9.data(), q.t9.size(), q.x, qb8, qn8,
                           [&](uint32_t b, uint32_t count) -> const uint32_t* {
                             // levers audit E3: a cached slice shorter than the current count (the block grew after
                             // its fetch) is no slice: the proof then says "everything possible"; so is a slice
                             // fetched for another t8 entry (a reused block slot)
                             auto it = q.bc->blocks.find(b);
                             const size_t need = static_cast<size_t>((std::min)(count, 128u)) * 8;
                             if (it == q.bc->blocks.end() || it->second.size() < need) return nullptr;
                             auto e = q.bc->ent.find(b);
                             if (b >= qn8 || e == q.bc->ent.end() || memcmp(&e->second, &qb8[b], sizeof(eoracle::Block)))
                               return nullptr;
                             return it->second.data();
                           },
                           res);
  }
  if (!sub) ++a.noSub;
  // Aux producers. Their kernel is in no readable archive (metashaders.edce is encrypted), so what they can write is not
  // known: a chain with one proves nothing (exact). Diagnosis: is its t9 a list of the Parse's blocks, and do its records
  // come from those blocks' instances under one layout (by output, as for the Parse)? Then auxPred: the instance proof
  // with the aux list run through the Parse rule too (a measurement only, never the proof used).
  const bool hasAux = !auxIx.empty() || j.foreign;  // a foreign writer: excluded like an aux producer
  if (j.foreign) ++a.foreignJobs;
  eoracle::Result resP = res;
  bool predOk = hasAux && tabs.obj && !res.all;
  const JProd* par = !j.prods.empty() && j.prods[0].kind == kParseBlocks ? &j.prods[0] : nullptr;
  for (size_t i : auxIx) {
    const JProd& q = j.prods[i];
    uint32_t r0, r1;
    rangeOf(i, r0, r1);
    if (q.sameT7) ++a.auxSameT7;
    const bool listB = par && q.sameT7 && par->bc && AuxListIsBlocks(q, *par);
    if (listB) ++a.auxListBlocks;
    eoracle::Cam ac;
    int av = -1;
    if (listB && eoracle::CamFrom(q.cb10.data(), q.cb10.size(), q.cb11.data(), q.cb11.size(), ac))
      av = r1 > r0 ? IdentifyList(*par, q.t9, q.x, ac, j, r0, r1) : -2;  // -2: no records, nothing to identify by
    if (av >= 0) ++a.auxIdent[av];
    else if (av == -1) ++a.auxIdentNone;
    if (av == -2) av = parV;  // no output to identify by: the Parse's layout (the prediction still bounds the list)
    if (av < 0 || !predOk) {
      predOk = false;
      continue;
    }
    size_t pn8 = 0;
    const eoracle::Block* pb8 = T8(*par, pn8);
    eoracle::EvalDispatchS(static_cast<eoracle::Variant>(av), tabs, ac, q.t9.data(), q.t9.size(), q.x, pb8, pn8,
                           [&](uint32_t b, uint32_t count) -> const uint32_t* {
                             auto it = par->bc->blocks.find(b);
                             const size_t need = static_cast<size_t>((std::min)(count, 128u)) * 8;
                             return it == par->bc->blocks.end() || it->second.size() < need ? nullptr : it->second.data();
                           },
                           resP);
  }
  if (hasAux) ++a.auxJobs;
  if (predOk) {
    ++a.auxPredJobs;
    eoracle::CloseChildren(tabs, resP);
  }
  if (tabs.obj) eoracle::CloseChildren(tabs, res);
  // E10: the captured chain's CPU-side inputs against the GPU's, and the fast proof against this one
  int cpuInputs = -1;  // EmptySkip verify: -1 not compared, 0 differ, 1 same
  if (j.fastJob && !j.prods.empty() && j.prods[0].kind == kParseBlocks) {
    const FastJob& fj = *j.fastJob;
    const JProd& q0 = j.prods[0];
    if (fj.t9.empty()) fastp::c_cpuT9Missing.fetch_add(1, std::memory_order_relaxed);
    else (fj.t9 == q0.t9 ? fastp::c_cpuT9Same : fastp::c_cpuT9Diff).fetch_add(1, std::memory_order_relaxed), cpuInputs = fj.t9 == q0.t9;
    if (fj.cb10.empty() || fj.cb11.empty()) fastp::c_cpuCbMissing.fetch_add(1, std::memory_order_relaxed);
    else {
      const bool cbSame = fj.cb10.size() >= q0.cb10.size() && fj.cb11.size() >= q0.cb11.size() &&
                          !memcmp(fj.cb10.data(), q0.cb10.data(), q0.cb10.size()) &&
                          !memcmp(fj.cb11.data(), q0.cb11.data(), q0.cb11.size());
      (cbSame ? fastp::c_cpuCbSame : fastp::c_cpuCbDiff).fetch_add(1, std::memory_order_relaxed);
      if (!cbSame) cpuInputs = 0;
    }
    if (fj.status.load(std::memory_order_acquire) != 1 || res.all) fastp::c_fastNotReady.fetch_add(1, std::memory_order_relaxed);
    else {
      bool same = fj.res.all == res.all;
      const size_t nb = (std::max)(fj.res.bucket.size(), res.bucket.size());
      for (size_t b2 = 0; same && b2 < nb; ++b2) same = fj.res.Possible(static_cast<uint32_t>(b2)) == res.Possible(static_cast<uint32_t>(b2));
      (same ? fastp::c_fastSame : fastp::c_fastDiff).fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (tabs.obj && tOn) eoracle::CloseChildren(tabs, tres);
  if (!tOn) tres.all = true;
  // per-bucket record counts (the draw's count check)
  std::unordered_map<uint32_t, uint32_t> recCount;
  for (uint32_t r = 0; r < end; ++r) ++recCount[j.main[static_cast<size_t>(r) * 16] & 0xffffff];
  if (j.fastJob && j.fastJob->skip)  // EmptySkip: the chain was armed: its skipped buckets against DCS's records
    eskiplive::VerifyChain(j.fastJob->skip, [&](uint32_t b) {
      auto it = recCount.find(b);
      return it == recCount.end() ? 0u : it->second;
    }, cpuInputs != 0, hasAux);
  int jobPass = -1;
  std::vector<uint8_t> dEmpty(j.draws.size(), 0), dProven(j.draws.size(), 0), dValid(j.draws.size(), 0);  // E9
  for (size_t k = 0; k < j.draws.size() && k * 8 + 7 < j.args.size(); ++k) {
    const DrawRec& dr = j.draws[k];
    if (dr.pass >= kPassN) continue;
    if (jobPass < 0) jobPass = dr.pass;
    const uint32_t count = j.args[k * 8 + 1], bucket = j.args[k * 8 + 7];
    if (dr.im && Cascade3(dr.pass)) eskiplive::Learn(dr.im, dr.aoff, bucket, dr.off);  // EmptySkip: (manager, args offset) -> bucket
    dValid[k] = 1, dEmpty[k] = count == 0, dProven[k] = !hasAux && !res.Possible(bucket);
    PassAgg& pa = a.p[dr.pass];
    ++pa.draws;
    const bool empty = count == 0;
    const double gapUs = dr.gap != UINT32_MAX && tscHz > 0 ? dr.gap / tscHz * 1e6 : 0.0;
    if (empty) ++pa.empty, pa.emptyGapUs += gapUs;
    auto rc = recCount.find(bucket);
    const uint32_t recs = rc == recCount.end() ? 0 : rc->second;
    (recs == count) ? ++a.countOk : ++a.countBad;
    if (bucket > 0xffffff) ++a.badBucket;
    const bool inAux = bucket < auxB.size() && auxB[bucket], inChild = bucket < childB.size() && childB[bucket];
    if (hasAux) {  // excluded: nothing proven here (raw and predicted only measured)
      ++a.auxExcluded;
      if (!res.Possible(bucket)) empty ? ++a.auxRawProven : ++a.auxRawFalse;
      if (predOk && !resP.Possible(bucket)) empty ? ++a.auxPredProven : ++a.auxPredFalse;
      continue;
    }
    if (!empty && !res.all) ++pa.opp;  // a non-empty draw the proof had to get right
    if (!res.Possible(bucket)) {
      if (empty) ++pa.proven, pa.provenGapUs += gapUs;
      else ++pa.falseEmpty, inAux ? ++a.feAux : (inChild ? ++a.feChild : ++a.feOther);
    }
    if (!tres.Possible(bucket)) {
      if (empty) ++pa.tproven, pa.tprovenGapUs += gapUs;
      else ++pa.tfalse, inAux ? ++a.tfeAux : (inChild ? ++a.tfeChild : ++a.tfeOther);
    }
  }
  // E9: whole items. An item counts as proven only when each of its draws is proven empty (and it issued one).
  if (jobPass >= 0 && tscHz > 0) {
    PassAgg& pi = a.p[jobPass];
    for (const ItemRec& it : j.items) {
      const double us = it.ticks / tscHz * 1e6;
      ++pi.items, pi.itemUs += us;
      if (!it.n || it.draw0 + it.n > j.draws.size()) continue;
      bool allEmpty = true, allProven = true;
      for (uint32_t k = it.draw0; k < it.draw0 + it.n; ++k)
        allEmpty = allEmpty && dValid[k] && dEmpty[k], allProven = allProven && dValid[k] && dProven[k] && dEmpty[k];
      ++pi.itemsDraws;
      if (allEmpty) ++pi.itemsEmpty, pi.itemEmptyUs += us;
      if (allProven) ++pi.itemsProven, pi.itemProvenUs += us;
    }
  }
  j.evPass = jobPass, j.evVariant = parV, j.evAux = hasAux;
  if (jobPass >= 0) {
    PassAgg& pa = a.p[jobPass];
    ++pa.jobs;
    if (haveCam) pa.ortho = cam0.ortho, pa.orthoDist = cam0.orthoDist, pa.factor = cam0.factor;
  }
}

inline void AddAgg(Agg& g, const Agg& a) {
  g.jobs += a.jobs, g.incomplete += a.incomplete, g.truncated += a.truncated, g.noInput += a.noInput;
  g.timeouts += a.timeouts, g.dropped += a.dropped;
  g.parses += a.parses, g.simple += a.simple, g.packed += a.packed, g.unidentified += a.unidentified;
  g.aux += a.aux, g.asub += a.asub, g.noSub += a.noSub;
  g.countOk += a.countOk, g.countBad += a.countBad, g.badBucket += a.badBucket;
  g.feAux += a.feAux, g.feChild += a.feChild, g.feOther += a.feOther;
  g.tfeAux += a.tfeAux, g.tfeChild += a.tfeChild, g.tfeOther += a.tfeOther;
  g.mirrorChanged += a.mirrorChanged, g.blocksChanged += a.blocksChanged, g.evalMs += a.evalMs;
  g.mirrorRechecked += a.mirrorRechecked, g.blocksRechecked += a.blocksRechecked, g.blocksStale += a.blocksStale;
  g.foreignJobs += a.foreignJobs, g.t8Checked += a.t8Checked, g.t8Stale += a.t8Stale;
  g.auxJobs += a.auxJobs, g.auxExcluded += a.auxExcluded, g.auxRawProven += a.auxRawProven;
  g.auxRawFalse += a.auxRawFalse, g.auxPredJobs += a.auxPredJobs, g.auxPredProven += a.auxPredProven;
  g.auxPredFalse += a.auxPredFalse, g.auxSameT7 += a.auxSameT7, g.auxListBlocks += a.auxListBlocks;
  g.auxIdent[0] += a.auxIdent[0], g.auxIdent[1] += a.auxIdent[1], g.auxIdentNone += a.auxIdentNone;
  for (int i = 0; i < kPassN; ++i) {
    PassAgg& d = g.p[i];
    const PassAgg& s = a.p[i];
    d.jobs += s.jobs, d.draws += s.draws, d.empty += s.empty, d.proven += s.proven, d.falseEmpty += s.falseEmpty;
    d.tproven += s.tproven, d.tfalse += s.tfalse, d.opp += s.opp;
    d.items += s.items, d.itemsDraws += s.itemsDraws, d.itemsEmpty += s.itemsEmpty, d.itemsProven += s.itemsProven;
    d.itemUs += s.itemUs, d.itemEmptyUs += s.itemEmptyUs, d.itemProvenUs += s.itemProvenUs;
    d.provenGapUs += s.provenGapUs, d.emptyGapUs += s.emptyGapUs, d.tprovenGapUs += s.tprovenGapUs;
    if (s.ortho >= 0) d.ortho = s.ortho, d.orthoDist = s.orthoDist, d.factor = s.factor;
  }
}

// Worker: take the fetched blocks and the mapped captures; evaluate the jobs that are ready (at most 3 per call).
// ---------------------------------------------------------------------------
// Chain dump (levers audit 2026-12-06 E8, developer key [RtMeasure] EmptyOracleDump=N): the first N complete captured
// chains of each pass, written as files for the offline tests (empty_oracle_test.h FixtureTests): every input of DCS's
// Parse (t0-t4, t6, the listed blocks of t7, t8, t9, cb0, cb1, cb10, cb11), the sub-object table, the Parse's own
// mainBuffer records, the draws' arguments. The test runs DCS's real Parse on them (does the capture hold every
// input?) and the oracle (is every bucket the kernel writes "possible"?). Measure only.
std::atomic<int> g_dumpReq{0};
std::mutex g_dumpMu;
std::wstring g_dumpBaseReq;
int g_dumpLeft[kPassN] = {};  // worker
std::wstring g_dumpDir;       // worker
std::atomic<uint64_t> c_dumped{0};
void DumpRequest(int n, const std::wstring& base) {
  {
    std::lock_guard<std::mutex> lock(g_dumpMu);
    g_dumpBaseReq = base;
  }
  g_dumpReq = n;
  g_dumpExtra = true;
}
inline bool WriteBin(const std::wstring& dir, const wchar_t* name, const void* p, size_t n) {
  FILE* f = nullptr;
  if (_wfopen_s(&f, (dir + name).c_str(), L"wb") || !f) return false;
  const bool ok = !n || fwrite(p, 1, n, f) == n;
  fclose(f);
  return ok;
}
// Worker: a new request opens a folder; a complete job of a pass still wanted is written.
void DumpTick() {
  if (const int n = g_dumpReq.exchange(0)) {
    std::wstring base;
    {
      std::lock_guard<std::mutex> lock(g_dumpMu);
      base = g_dumpBaseReq;
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t sub[48];
    swprintf_s(sub, L"%04u%02u%02u_%02u%02u%02u\\", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CreateDirectoryW(base.c_str(), nullptr);
    g_dumpDir = base + sub;
    CreateDirectoryW(g_dumpDir.c_str(), nullptr);
    for (int i = 0; i < kPassN; ++i) g_dumpLeft[i] = i <= 4 ? n : 0;  // G-buffer and the four cascades
  }
  bool any = false;
  for (int i = 0; i < kPassN; ++i) any = any || g_dumpLeft[i] > 0;
  if (!any) g_dumpExtra = false;
}
void DumpJob(const Job& j, int jobPass, int parV, bool hasAux) {
  if (jobPass < 0 || jobPass >= kPassN || g_dumpLeft[jobPass] <= 0 || parV < 0 || j.prods.empty()) return;
  const JProd& q = j.prods[0];
  size_t dn8 = 0;
  const eoracle::Block* db8 = T8(q, dn8);
  if (q.kind != kParseBlocks || q.x0.empty() || !q.m3 || !q.m4 || !db8 || !q.bc || q.t9.empty()) return;
  const JProd* asub = nullptr;
  for (const JProd& p : j.prods)
    if (p.kind == kAsub && p.mSub && p.mSub->ready.load()) asub = &p;
  wchar_t sub[64];
  swprintf_s(sub, L"p%d_%llu\\", jobPass, static_cast<unsigned long long>(c_dumped.load()));
  const std::wstring dir = g_dumpDir + sub;
  CreateDirectoryW(dir.c_str(), nullptr);
  const uint32_t r1 = (std::min)(j.prods.size() > 1 ? j.prods[1].snap : j.end, j.end);
  bool ok = true;
  ok = ok && WriteBin(dir, L"t0.bin", q.x0.data(), q.x0.size()) && WriteBin(dir, L"t1.bin", q.x1.data(), q.x1.size());
  ok = ok && WriteBin(dir, L"t2.bin", q.x2.data(), q.x2.size()) && WriteBin(dir, L"t6.bin", q.x6.data(), q.x6.size());
  ok = ok && WriteBin(dir, L"t3.bin", q.m3->bytes.data(), q.m3->bytes.size());
  ok = ok && WriteBin(dir, L"t4.bin", q.m4->bytes.data(), q.m4->bytes.size());
  ok = ok && WriteBin(dir, L"t8.bin", db8, dn8 * 20);
  ok = ok && WriteBin(dir, L"t9.bin", q.t9.data(), q.t9.size() * 4);
  ok = ok && WriteBin(dir, L"cb0.bin", q.cb0b.data(), q.cb0b.size()) && WriteBin(dir, L"cb1.bin", q.xcb1.data(), q.xcb1.size());
  ok = ok && WriteBin(dir, L"cb10.bin", q.cb10.data(), q.cb10.size()) && WriteBin(dir, L"cb11.bin", q.cb11.data(), q.cb11.size());
  if (asub) ok = ok && WriteBin(dir, L"sub.bin", asub->mSub->bytes.data(), asub->mSub->bytes.size());
  ok = ok && WriteBin(dir, L"main.bin", j.main.data(), static_cast<size_t>(r1) * 64);  // the Parse's own records
  ok = ok && WriteBin(dir, L"args.bin", j.args.data(), j.args.size() * 4);
  {  // the listed blocks of t7: [block, words, words...]
    std::vector<uint32_t> out;
    std::unordered_set<uint32_t> seen;
    for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
      const uint32_t b = q.t9[g];
      auto it = q.bc->blocks.find(b);
      if (it == q.bc->blocks.end() || !seen.insert(b).second) continue;
      out.push_back(b), out.push_back(static_cast<uint32_t>(it->second.size()));
      out.insert(out.end(), it->second.begin(), it->second.end());
    }
    ok = ok && WriteBin(dir, L"blocks.bin", out.data(), out.size() * 4);
  }
  char meta[256];
  const int mn = snprintf(meta, sizeof(meta), "x=%u variant=%d pass=%d parseRecords=%u end=%u aux=%d draws=%zu build=%s\n",
                          q.x, parV, jobPass, r1, j.end, hasAux ? 1 : 0, j.draws.size(), DCSQV_COMMIT);
  ok = ok && WriteBin(dir, L"meta.txt", meta, static_cast<size_t>(mn > 0 ? mn : 0));
  if (ok) --g_dumpLeft[jobPass], c_dumped.fetch_add(1, std::memory_order_relaxed);
}

#include "empty_count.h"

void WorkerRun(double tscHz) {
  Agg a;
  DumpTick();
  CountTick();
  TakeFetch(a);
  std::vector<int> jobs;
  {
    std::lock_guard<std::mutex> lock(g_jobMu);
    jobs.swap(g_jobs);
  }
  for (int i : jobs) {
    Job j;
    if (MakeJob(g_cap[i], j, a)) {
      if (g_pend.size() < (g_leverCount.load() ? kPendLever : kPendMax)) g_pend.push_back(std::move(j));
      else ++a.dropped, Lose(kLoPending);
    }
    g_cap[i].state = 4;
  }
  int done = 0;
  for (size_t i = 0; i < g_pend.size();) {
    Job& j = g_pend[i];
    bool missingTable = false;
    const bool ready = Ready(j, missingTable, a);
    if (!ready && ++j.ticks <= (g_countOn.load(std::memory_order_relaxed) ? kPendTicks * 4 : kPendTicks)) {
      ++i;
      continue;
    }
    if (ready && done >= 3) {
      ++i;
      continue;
    }
    if (!ready) missingTable ? ++a.noInput : ++a.timeouts, Lose(missingTable ? kLoTables : kLoBlocks);
    else {
      const auto t0 = std::chrono::steady_clock::now();
      Evaluate(j, tscHz, a);
      DumpJob(j, j.evPass, j.evVariant, j.evAux);
      if (g_countOn.load(std::memory_order_relaxed)) g_leverCount.load() ? LeverJob(j, j.evVariant) : CountJob(j, j.evVariant);
      a.evalMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ++done;
    }
    g_pend.erase(g_pend.begin() + static_cast<ptrdiff_t>(i));
  }
  LeverWants();
  std::lock_guard<std::mutex> lock(g_aggMu);
  AddAgg(g_agg, a);
  AddAgg(g_total, a);
}

// The instrument's own verdict over the whole run: OK, or FAIL with the reasons (a FAIL run is no evidence about DCS).
std::string SelfCheck(const Agg& t, const char* const* passName) {
  std::string why;
  auto add = [&](const std::string& s) { why += why.empty() ? s : "," + s; };
  if (t.jobs == 0) add("no-chain-evaluated");
  if (t.jobs && t.simple + t.packed == 0) add("no-layout-identified");
  if (t.jobs && t.noSub >= t.jobs) add("no-subobject-table");
  // levers audit E6: no tolerance on the count check; inputs missing for more than 5 % of the chains fails the run
  if ((t.noInput + t.timeouts) * 20 > t.jobs) add("inputs-missing");
  if (t.countBad > 0) add("count-check");
  const uint64_t ch = c_totChains.load(), as = c_totAsub.load();
  if (as >= 50 && (ch * 10 < as * 9 || ch * 10 > as * 11)) add("parse-coverage");  // chains opened outside 90-110 %
  for (int i = 0; i <= 4; ++i)
    if (t.p[i].jobs == 0) add(std::string("never-") + passName[i]);
  return why.empty() ? std::string("instrument=OK") : "instrument=FAIL(" + why + ")";
}

std::string Line(double sec, int block, const char* const* passName) {
  Agg a, t;
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    a = g_agg;
    t = g_total;
    g_agg = Agg{};
  }
  char b[3072];
  std::string s;
  snprintf(b, sizeof(b),
           "empty oracle %.1f s block=%d every=%d: captures=%llu incomplete=%llu truncated=%llu noInput=%llu timeouts=%llu "
           "dropped=%llu lost=%llu copyFail=%llu argsOverflow=%llu parses=%llu (simple %llu packed %llu unidentified %llu) "
           "aux=%llu asub=%llu noSub=%llu countCheck ok=%llu bad=%llu badBucket=%llu falseEmpty aux=%llu child=%llu "
           "other=%llu tablesFalseEmpty aux=%llu child=%llu other=%llu mirrorChanged=%llu blocksChanged=%llu "
           "staging_mb=%.0f main_mb=%.0f budgetSkips=%llu fetch runs=%llu blocks=%llu pending=%zu eval_ms=%.1f "
           "producerBinds=%llu seen=%llu (aux %llu asub %llu) dups=%llu stale=%llu chains=%llu starts=%llu noDraws=%llu "
           "auxJobs=%llu auxExcluded=%llu auxRaw proven=%llu falseEmpty=%llu auxPred jobs=%llu proven=%llu "
           "falseEmpty=%llu auxDiag sameT7=%llu listBlocks=%llu ident simple=%llu packed=%llu none=%llu "
           "rechecks mirror=%llu changed=%llu blocks=%llu changed=%llu stale=%llu foreign jobs=%llu writers=%llu "
           "seenOther=%llu argsOob=%llu missionResets=%llu t8 listed=%llu mirrorStale=%llu build=%s",
           sec, block, g_every.load(), (unsigned long long)a.jobs, (unsigned long long)a.incomplete,
           (unsigned long long)a.truncated, (unsigned long long)a.noInput, (unsigned long long)a.timeouts,
           (unsigned long long)a.dropped, (unsigned long long)c_lost.exchange(0),
           (unsigned long long)c_copyFail.exchange(0), (unsigned long long)c_argsOverflow.exchange(0),
           (unsigned long long)a.parses, (unsigned long long)a.simple, (unsigned long long)a.packed,
           (unsigned long long)a.unidentified, (unsigned long long)a.aux, (unsigned long long)a.asub,
           (unsigned long long)a.noSub, (unsigned long long)a.countOk, (unsigned long long)a.countBad,
           (unsigned long long)a.badBucket, (unsigned long long)a.feAux, (unsigned long long)a.feChild,
           (unsigned long long)a.feOther, (unsigned long long)a.tfeAux, (unsigned long long)a.tfeChild,
           (unsigned long long)a.tfeOther, (unsigned long long)a.mirrorChanged, (unsigned long long)a.blocksChanged,
           g_staging / 1048576.0, g_mainCopyBytes.load() / 1048576.0, (unsigned long long)c_budget.exchange(0),
           (unsigned long long)c_fetchRuns.exchange(0), (unsigned long long)c_fetchBlocks.exchange(0), g_pend.size(),
           a.evalMs, (unsigned long long)c_binds.exchange(0), (unsigned long long)c_seen.exchange(0),
           (unsigned long long)c_seenAux.exchange(0), (unsigned long long)c_seenAsub.exchange(0),
           (unsigned long long)c_dups.exchange(0),
           (unsigned long long)c_stale.exchange(0), (unsigned long long)c_chains.exchange(0),
           (unsigned long long)c_starts.exchange(0), (unsigned long long)c_noDraws.exchange(0),
           (unsigned long long)a.auxJobs, (unsigned long long)a.auxExcluded, (unsigned long long)a.auxRawProven,
           (unsigned long long)a.auxRawFalse, (unsigned long long)a.auxPredJobs, (unsigned long long)a.auxPredProven,
           (unsigned long long)a.auxPredFalse, (unsigned long long)a.auxSameT7, (unsigned long long)a.auxListBlocks,
           (unsigned long long)a.auxIdent[0], (unsigned long long)a.auxIdent[1], (unsigned long long)a.auxIdentNone,
           (unsigned long long)a.mirrorRechecked, (unsigned long long)a.mirrorChanged,
           (unsigned long long)a.blocksRechecked, (unsigned long long)a.blocksChanged, (unsigned long long)a.blocksStale,
           (unsigned long long)a.foreignJobs, (unsigned long long)c_foreign.exchange(0),
           (unsigned long long)c_otherInChain.exchange(0), (unsigned long long)c_argsOob.exchange(0),
           (unsigned long long)c_missionResets.exchange(0), (unsigned long long)a.t8Checked,
           (unsigned long long)a.t8Stale, DCSQV_COMMIT);
  s = b;
  // DcsQvCull.log cuts a line at 2048 characters (flights 20261206-1827 / 1835 lost the passes' end, the fast proof and
  // the self-check): the header keeps the self-check at its end; each pass and the fast proof get a line of their own,
  // tagged with the block (separated by '\n'; TickOracle logs each piece)
  std::string passes;
  for (int i = 0; i < kPassN; ++i) {
    const PassAgg& p = a.p[i];
    passes += "\nempty oracle pass block=" + std::to_string(block);
    snprintf(b, sizeof(b),
             " | %s jobs=%llu draws=%llu empty=%llu proven=%llu (%.1f %%) falseEmpty=%llu tables=%llu (%.1f %%) "
             "tablesFalse=%llu gap_us empty=%.1f proven=%.1f tables=%.1f cam ortho=%d dist=%g factor=%g opp=%llu "
             "items=%llu withDraws=%llu allEmpty=%llu proven=%llu item_us all=%.1f empty=%.1f proven=%.1f",
             passName[i], (unsigned long long)p.jobs, (unsigned long long)p.draws, (unsigned long long)p.empty,
             (unsigned long long)p.proven, p.empty ? 100.0 * p.proven / p.empty : 0.0, (unsigned long long)p.falseEmpty,
             (unsigned long long)p.tproven, p.empty ? 100.0 * p.tproven / p.empty : 0.0, (unsigned long long)p.tfalse,
             p.emptyGapUs, p.provenGapUs, p.tprovenGapUs, p.ortho, p.orthoDist, p.factor, (unsigned long long)p.opp,
             (unsigned long long)p.items, (unsigned long long)p.itemsDraws, (unsigned long long)p.itemsEmpty,
             (unsigned long long)p.itemsProven, p.itemUs, p.itemEmptyUs, p.itemProvenUs);
    passes += b;
  }
  snprintf(b, sizeof(b), " | total jobs=%llu identified=%llu withSub=%llu parseCoverage=%llu/%llu ",
           (unsigned long long)t.jobs, (unsigned long long)(t.simple + t.packed),
           (unsigned long long)(t.jobs - (std::min)(t.jobs, t.noSub)), (unsigned long long)c_totChains.load(),
           (unsigned long long)c_totAsub.load());
  s += b;
  s += SelfCheck(t, passName);
  s += passes;
  s += "\nempty oracle fast block=" + std::to_string(block) + FastLine(passName);
  (void)sec;
  return s;
}

void ReleaseAll() {
  trace::Reset();
  for (Cap& e : g_cap) {
    if (e.state == 3) continue;  // the worker holds it (shutdown only: left to the process exit)
    for (Prod& p : e.prods)
      for (Copy* k : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub, &p.x0, &p.x1, &p.x2, &p.x6, &p.xcb1, &p.c8cap, &p.a7, &p.acb0})
        Rel(k->st), k->st = nullptr;
    for (Copy* k : {&e.mainBuf, &e.sumsFinal, &e.args}) Rel(k->st), k->st = nullptr;
    e = Cap{};
  }
  // A mapped fetch (state 2) is the worker's: it stays, with its ready flag, so the worker's next TakeFetch takes it and
  // the next FrameStep unmaps it. Clearing the flag alone stranded it in state 2: FrameStep issues a fetch only from
  // state 0, so no block was ever fetched again and every later job timed out (WARP test flake, 2026-12-08).
  if (g_fetch.state != 2) Rel(g_fetch.st.st), g_fetch = Fetch{}, g_fetchReady = false;
  for (auto& m : g_mirs) Rel(m->buf), m->buf = nullptr;
  g_mirs.clear();
  if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr, g_bc = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_reqMu);
    g_req.clear();
  }
  g_pend.clear();
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
  g_cur = -1;
  g_frame = ~0ull;
  g_chainInFrame = 0;
  g_target = -1, g_headOpen = false, g_wantAt = -1;
  std::fill(std::begin(g_totals), std::end(g_totals), uint16_t{0});
  for (auto& x : g_noBlocks) x = 0;
  for (auto& kv : g_kind) Rel(kv.first);
  g_kind.clear();
  g_last = LastDisp{};
  g_missionReq = false;
  fastp::g_subMir = nullptr;
  fastp::g_chainJob = nullptr;
  fastp::g_list = fastp::Shadow{}, fastp::g_cb10 = fastp::Shadow{}, fastp::g_cb11 = fastp::Shadow{};
  fastp::g_upSeq = fastp::g_parseSeq = 0;
  c_totChains = 0;
  c_totAsub = 0;
  g_staging = 0;
  g_mainCopyBytes = 16u << 20;
  {
    std::lock_guard<std::mutex> lock(g_jobMu);
    g_jobs.clear();
  }
  std::lock_guard<std::mutex> lock(g_aggMu);
  g_agg = Agg{};
  g_total = Agg{};
}

}  // namespace eolive
