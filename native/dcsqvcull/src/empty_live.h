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
#if defined(DCSQV_HAVE_COMMIT_STAMP)
#include "dcsqv_commit.h"
#else
#define DCSQV_COMMIT "unstamped"
#endif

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
};
using BcP = std::shared_ptr<BlockCache>;
BcP g_bc;  // render thread: the current t7 buffer's cache
uint64_t g_bcFrame = 0;
constexpr size_t kBcMaxWords = 64ull << 20;  // 256 MB of instance words, then the cache restarts

struct Req {
  BcP bc;
  uint32_t block, count;
};
std::mutex g_reqMu;
std::vector<Req> g_req;  // worker -> render thread

struct Fetch {
  AInt state;  // 0 free, 1 copied, 2 mapped (worker owns), 3 done (unmap)
  Copy st;
  BcP bc;
  std::vector<Req> reqs;
  std::vector<UINT> off;  // staging byte offset of each request (UINT_MAX: past the buffer's end, zeros)
  int waits = 0;
};
Fetch g_fetch;
constexpr UINT kFetchBytes = 16u << 20;
constexpr size_t kFetchRuns = 1024;

// ---------------------------------------------------------------------------
// capture (render thread)
// ---------------------------------------------------------------------------
struct Prod {
  uint8_t kind = 0;
  UINT x = 0;
  Copy sums;                 // u0 before
  Copy t9, cb0, cb10, cb11;  // Parse with blocks (aux with 4-byte t8 / t9: t9, cb10, cb11 too)
  Copy t8a;                  // aux with 4-byte t8 / t9: its t8 (<= 4 MB)
  bool sameT7 = false;       // aux: its t7 is the chain's instance buffer (the Parse's)
  MirP m3, m4, m8, mSub;     // its tables (addsubobjects: mSub)
  Copy c3, c4, c8, cSub;     // mirror copies issued by this capture
  BcP bc;                    // its instances
};
struct DrawRec {
  uint8_t pass;
  uint32_t gap;
};
struct Cap {
  size_t n = 0;   // producers in use (prods keeps its staging copies between captures)
  AInt state;  // 0 free, 1 capturing, 2 waiting for the read-back, 3 mapped (worker owns), 4 done (unmap)
  int waits = 0;
  std::vector<Prod> prods;
  Copy sumsFinal, mainBuf, args;
  std::vector<DrawRec> draws;
  UINT argsCap = 0;
  int chainIx = -1;
  bool foreign = false;  // another kernel wrote the chain's mainBuffer before its first draw (levers audit E4)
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
std::atomic<uint64_t> c_seenAux{0}, c_seenAsub{0}, c_dups{0};
std::atomic<uint64_t> c_argsOob{0}, c_missionResets{0}, c_otherInChain{0}, c_foreign{0};
std::atomic<bool> g_missionReq{false};  // a mission event: the render thread lets go of DCS's objects (levers audit E11)  // seen by kind (Parse with blocks = c_chains); repeats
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
    m->buf = b, b->AddRef();
    g_mirs.push_back(m);
  }
  m->lastFrame = g_frame;
  ++m->uses;
  if (!m->pending.load() && (!m->ready.load() || m->uses % kMirRefresh == 0)) copy = true, m->pending = true;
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
      Discard(e);
    } else e.state = 2, e.waits = 0;
  }
  g_cur = -1;
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
}

// shader_fast.h observer: before every dispatch of DCS's immediate context that goes through the hook.
void ObsDispatch(Ctx* c, ID3D11ComputeShader* hinted, UINT x, UINT y, UINT z) {
  (void)y, (void)z;  // addsubobjects is dispatched (n, 128, 1): no filter on Y / Z
  if (!On()) return;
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
  const uint64_t epoch = g_bindEpoch + asubg::g_setterCalls.load(std::memory_order_relaxed);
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
  if (k == kParseAux) c_seenAux.fetch_add(1, std::memory_order_relaxed);
  if (k == kAsub) c_seenAsub.fetch_add(1, std::memory_order_relaxed), c_totAsub.fetch_add(1, std::memory_order_relaxed);
  if (k == kParseBlocks) {  // a new chain
    c_chains.fetch_add(1, std::memory_order_relaxed);
    c_totChains.fetch_add(1, std::memory_order_relaxed);
    EndCapture();
    const int ix = g_chainInFrame++;
    if (ix == g_target) {
      c_starts.fetch_add(1, std::memory_order_relaxed);
      for (int i = 0; i < kRing; ++i)
        if (g_cap[i].state == 0) {
          g_cur = i;
          break;
        }
      if (g_cur < 0) c_lost.fetch_add(1, std::memory_order_relaxed);
      else {
        Cap& e = g_cap[g_cur];
        e.state = 1;
        e.n = 0;
        e.draws.clear();
        e.mainBuf.p = e.sumsFinal.p = e.args.p = nullptr;
        e.chainIx = ix;
        e.foreign = false;
      }
    }
  }
  ID3D11Device* d = nullptr;
  if (g_cur >= 0 && g_cap[g_cur].state == 1 && g_cap[g_cur].draws.empty()) c->GetDevice(&d);
  if (d && StagingBytes() > kStagingBudget) {  // never more than the budget held in staging copies
    c_budget.fetch_add(1, std::memory_order_relaxed);
    Discard(g_cap[g_cur]);
    g_cur = -1;
    d->Release(), d = nullptr;
  }
  if (d) {
    Cap& e = g_cap[g_cur];
    if (e.n == e.prods.size()) e.prods.emplace_back();
    Prod& p = e.prods[e.n++];
    p.kind = k, p.x = x;
    for (Copy* q : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub})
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
      if (b7) {
        if (!g_bc || g_bc->buf != b7) {  // a new instance buffer (mission change): a new cache
          if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr;
          g_bc = std::make_shared<BlockCache>();
          g_bc->buf = b7, b7->AddRef();
          g_bc->bytes = Bytes(b7);
        }
        g_bcFrame = g_frame;
        p.bc = g_bc;
      }
      CopyOut(c, d, b9, x * 4, p.t9);
      CopyOut(c, d, cb[0], 16, p.cb0), CopyOut(c, d, cb[10], 0, p.cb10), CopyOut(c, d, cb[11], 0, p.cb11);
      for (ID3D11Buffer* b : {b3, b4, b7, b8, b9}) Rel(b);
      for (auto* b : cb) Rel(b);
      if (!g_mainUav && u[1]) g_mainUav = u[1], u[1]->AddRef();
      if (!g_sumsBuf && sums) g_sumsBuf = sums, sums->AddRef();
    } else if (k == kParseAux) {  // its inputs, for the aux layout diagnosis (trace flight 1259: t8 / t9 4-byte lists)
      ID3D11Buffer* b7 = BufOf(sr[7]);
      ID3D11Buffer* b8 = BufOf(sr[8]);
      ID3D11Buffer* b9 = BufOf(sr[9]);
      p.sameT7 = b7 && g_bc && g_bc->buf == b7;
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
      Discard(e);
      g_cur = -1;
      return;
    }
    e.argsCap = cap, e.args.bytes = cap * 32, e.args.used = true;
  }
  if (e.draws.size() >= e.argsCap) {
    c_argsOverflow.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (static_cast<uint64_t>(off) + 32 > Bytes(args)) {  // levers audit E15: D3D drops such a box (stale staging)
    c_argsOob.fetch_add(1, std::memory_order_relaxed);
    Discard(e);
    g_cur = -1;
    return;
  }
  const D3D11_BOX box{off, 0, 0, off + 32, 1, 1};
  c->CopySubresourceRegion(e.args.st, 0, static_cast<UINT>(e.draws.size() * 32), 0, 0, args, 0, &box);
  e.draws.push_back(DrawRec{static_cast<uint8_t>(pass), gap});
}

template <class F>
inline void ForCopies(Cap& e, F f) {
  for (size_t i = 0; i < e.n && i < e.prods.size(); ++i) {
    Prod& p = e.prods[i];
    for (Copy* k : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub})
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
    std::lock_guard<std::mutex> lock(g_reqMu);
    if (g_req.empty()) return;
    std::sort(g_req.begin(), g_req.end(),
              [](const Req& a, const Req& b) { return a.bc != b.bc ? a.bc.get() < b.bc.get() : a.block < b.block; });
    bc = g_req.front().bc;
    std::vector<Req> rest;
    UINT bytes = 0;
    size_t runs = 0;
    uint32_t last = UINT32_MAX;
    for (Req& r : g_req) {
      if (!r.bc->buf) continue;  // its buffer is gone: the job times out
      if (r.bc != bc) {
        rest.push_back(r);
        continue;
      }
      const bool joins = last != UINT32_MAX && r.block == last + 1;
      if (bytes + 4096 > kFetchBytes || (!joins && runs >= kFetchRuns)) {
        rest.push_back(r);
        continue;
      }
      if (!joins) ++runs;
      bytes += 4096;
      last = r.block;
      take.push_back(r);
    }
    g_req.swap(rest);
  }
  if (take.empty() || !bc->buf) return;
  if (!EnsureStaging(d, g_fetch.st, kFetchBytes)) {
    std::lock_guard<std::mutex> lock(g_reqMu);
    g_req.insert(g_req.end(), take.begin(), take.end());
    return;
  }
  g_fetch.off.assign(take.size(), UINT_MAX);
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

// Every top-level pass begin (vb_spread.h FrameStep, render thread).
// A mission event (render thread, next FrameStep): every reference on DCS's objects goes (instance buffer, mirrored
// tables, classified shader objects); the capture in progress is dropped. Jobs already with the worker keep their bytes.
void MissionReset() {
  c_missionResets.fetch_add(1, std::memory_order_relaxed);
  if (g_cur >= 0 && g_cap[g_cur].state == 1) Discard(g_cap[g_cur]);
  g_cur = -1;
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
  if (g_bc) Rel(g_bc->buf), g_bc->buf = nullptr, g_bc = nullptr;
  for (auto& m : g_mirs) Rel(m->buf), m->buf = nullptr;  // a copy in flight is in our staging already
  g_mirs.clear();
  for (auto& kv : g_kind) Rel(kv.first);
  g_kind.clear();
  g_last = LastDisp{};
}
inline void NoteMissionEvent() { g_missionReq.store(true, std::memory_order_release); }

void FrameStep(Ctx* c, uint64_t frame) {
  if (g_missionReq.exchange(false, std::memory_order_acq_rel)) MissionReset();
  asubg::WithdrawTp();  // the toggle points never stay in across a top-level pass begin (graphics passes arm their own)
  if (frame != g_frame && On()) trace::OnFrame();
  if (trace::Rec())
    if (trace::E* te = trace::Add(trace::kEvPass)) te->x = static_cast<UINT>(frame);
  if (frame != g_frame) {
    if (g_frame != ~0ull && g_chainInFrame > 0) g_chainsLast = g_chainInFrame;
    g_frame = frame;
    g_chainInFrame = 0;
    g_target = -1;
    if (On()) {
      const int every = (std::max)(1, g_every.load(std::memory_order_relaxed));
      if (frame % static_cast<uint64_t>(every) == 0)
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
      bool busy = false, ok = true;
      ForCopies(e, [&](Copy& k) {
        if (ok && !busy && !MapCopy(c, k, busy) && !busy) ok = false;
      });
      if (busy && ++e.waits < 240) continue;
      if (!ok || busy) {
        ForCopies(e, [&](Copy& k) { UnmapCopy(c, k); });
        Discard(e);
        c_lost.fetch_add(1, std::memory_order_relaxed);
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
    if (d) IssueFetch(c, d), d->Release();
  }
}

// ---------------------------------------------------------------------------
// evaluation (worker)
// ---------------------------------------------------------------------------
struct PassAgg {
  uint64_t jobs = 0, draws = 0, empty = 0, proven = 0, falseEmpty = 0, tproven = 0, tfalse = 0;
  uint64_t opp = 0;  // levers audit C2 / E1: non-empty draws of evaluated chains (each one a chance for a false empty)
  double provenGapUs = 0, emptyGapUs = 0, tprovenGapUs = 0;
  int ortho = -1;
  float orthoDist = 0, factor = 0;
};
struct Agg {
  uint64_t jobs = 0, incomplete = 0, truncated = 0, noInput = 0, timeouts = 0, dropped = 0;
  uint64_t parses = 0, simple = 0, packed = 0, unidentified = 0, aux = 0, asub = 0, noSub = 0;
  uint64_t countOk = 0, countBad = 0, feAux = 0, feChild = 0, feOther = 0, tfeAux = 0, tfeChild = 0, tfeOther = 0, badBucket = 0;
  uint64_t mirrorChanged = 0, blocksChanged = 0, mirrorRechecked = 0, blocksRechecked = 0, blocksStale = 0;
  uint64_t foreignJobs = 0;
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
  std::vector<uint32_t> t9, t8a;
  std::vector<uint8_t> cb10, cb11;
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
};
std::vector<Job> g_pend;  // worker only
constexpr size_t kPendMax = 6;
constexpr int kPendTicks = 60;  // worker ticks (~1 s each) a job may wait for its blocks and tables

// A mapped mirror copy into its mirror (worker).
void FillMirror(MirP& m, Copy& k, Agg& a) {
  if (!m || !k.used) return;
  if (k.p) {
    std::vector<uint8_t> b(k.p, k.p + k.bytes);
    if (m->ready.load()) {  // a real re-read: an opportunity to see a change
      ++a.mirrorRechecked;
      if (b != m->bytes) ++a.mirrorChanged;
    }
    m->bytes.swap(b);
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
    ++a.incomplete;
    return false;
  }
  uint32_t prev = 0;
  for (size_t i = 0; i < e.n; ++i) {
    const uint32_t s = W32(e.prods[i].sums, 0);
    if (s < prev) {
      ++a.incomplete;
      return false;
    }
    prev = s;
  }
  const uint32_t final = W32(e.sumsFinal, 0);
  if (final < prev) {
    ++a.incomplete;
    return false;
  }
  const uint32_t cap = W32(e.prods[0].cb0, 0);
  const uint32_t whole = e.mainBuf.bytes / 64;
  const uint32_t end = cap ? (std::min)(final, cap) : final;
  if (end > whole) {  // the mainBuffer copy was too short: the next captures copy more
    ++a.truncated;
    const uint64_t want = (static_cast<uint64_t>(end) * 64 * 5 / 4 + 0xfffff) & ~uint64_t(0xfffff);
    g_mainCopyBytes = static_cast<UINT>((std::min)(want, uint64_t(0xfff00000u)));
    return false;
  }
  j.end = end;
  j.foreign = e.foreign;
  const auto* mw = reinterpret_cast<const uint32_t*>(e.mainBuf.p);
  j.main.assign(mw, mw + static_cast<size_t>(end) * 16);
  j.draws = e.draws;
  const auto* aw = reinterpret_cast<const uint32_t*>(e.args.p);
  j.args.assign(aw, aw + (std::min)(e.draws.size(), static_cast<size_t>(e.argsCap)) * 8);
  for (size_t i = 0; i < e.n; ++i) {
    const Prod& p = e.prods[i];
    JProd q;
    q.kind = p.kind, q.x = p.x, q.snap = W32(p.sums, 0);
    if (p.kind == kParseBlocks) {
      if (p.t9.p) q.t9.assign(reinterpret_cast<const uint32_t*>(p.t9.p), reinterpret_cast<const uint32_t*>(p.t9.p) + p.t9.bytes / 4);
      q.cb10 = BytesOf(p.cb10), q.cb11 = BytesOf(p.cb11);
      q.m3 = p.m3, q.m4 = p.m4, q.m8 = p.m8, q.bc = p.bc;
    } else if (p.kind == kParseAux) {
      q.sameT7 = p.sameT7;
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

// An aux producer's t9 is a list of the Parse's blocks: X entries, every one a block of the Parse's block table.
bool AuxListIsBlocks(const JProd& q, const JProd& par) {
  if (!par.m8 || !par.m8->ready.load() || q.x == 0 || q.t9.size() < q.x) return false;
  const size_t n8 = par.m8->bytes.size() / 20;
  for (uint32_t g = 0; g < q.x; ++g)
    if (q.t9[g] >= n8) return false;
  return true;
}

// Ready to evaluate: tables mirrored and every listed block cached (asks for the missing ones once).
// Block b is cached with the slice its current t8 count needs (levers audit E2 / E3).
inline bool Cached(const BcP& bc, uint32_t b, uint32_t count) {
  auto it = bc->blocks.find(b);
  return it != bc->blocks.end() && it->second.size() >= static_cast<size_t>((std::min)(count, 128u)) * 8;
}
constexpr uint32_t kRecheck = 16;  // cached listed blocks fetched again per job and compared (blocksRechecked)
uint32_t g_recheckPos = 0;          // worker

bool Ready(Job& j, bool& missingTable, Agg& a) {
  missingTable = false;
  bool ok = true;
  const JProd* par = !j.prods.empty() && j.prods[0].kind == kParseBlocks ? &j.prods[0] : nullptr;
  for (JProd& q : j.prods) {
    if (q.kind == kAsub && q.mSub && !q.mSub->ready.load()) ok = false, missingTable = true;
    (void)a;
    // aux diagnosis: when its t9 lists blocks of the chain's instance buffer, those blocks are fetched too
    if (q.kind == kParseAux && par && q.sameT7 && par->m8 && par->bc && par->m8->ready.load() && AuxListIsBlocks(q, *par)) {
      const auto* blocks = reinterpret_cast<const eoracle::Block*>(par->m8->bytes.data());
      std::vector<Req> want;
      for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
        const uint32_t b = q.t9[g];
        if (!blocks[b].count || Cached(par->bc, b, blocks[b].count)) continue;
        ok = false;
        if (par->bc->asked.insert(b).second) want.push_back(Req{par->bc, b, blocks[b].count});
      }
      if (!want.empty()) {
        std::lock_guard<std::mutex> lock(g_reqMu);
        g_req.insert(g_req.end(), want.begin(), want.end());
      }
      continue;
    }
    if (q.kind != kParseBlocks) continue;
    if (!q.m3 || !q.m4 || !q.m8 || !q.bc || !q.m3->ready.load() || !q.m4->ready.load() || !q.m8->ready.load()) {
      ok = false, missingTable = true;
      continue;
    }
    const auto* blocks = reinterpret_cast<const eoracle::Block*>(q.m8->bytes.data());
    const size_t n8 = q.m8->bytes.size() / 20;
    std::vector<Req> want;
    bool all = true;
    for (uint32_t g = 0; g < q.x && g < q.t9.size(); ++g) {
      const uint32_t b = q.t9[g];
      if (b >= n8 || !blocks[b].count || Cached(q.bc, b, blocks[b].count)) continue;
      ok = false, all = false;
      if (q.bc->blocks.count(b)) ++a.blocksStale;  // cached with a smaller count than t8's now: fetched again
      if (q.bc->asked.insert(b).second) want.push_back(Req{q.bc, b, blocks[b].count});
    }
    if (all && !j.rechecked && q.x) {  // every listed block cached: a few of them read again and compared
      j.rechecked = true;
      for (uint32_t k = 0; k < kRecheck && k < q.x; ++k) {
        const uint32_t b = q.t9[(g_recheckPos++) % (std::min)(q.x, static_cast<uint32_t>(q.t9.size()))];
        if (b < n8 && blocks[b].count && q.bc->asked.insert(b).second) want.push_back(Req{q.bc, b, blocks[b].count});
      }
    }
    if (!want.empty()) {
      std::lock_guard<std::mutex> lock(g_reqMu);
      g_req.insert(g_req.end(), want.begin(), want.end());
    }
  }
  return ok;
}

// The fetched blocks into their cache (worker).
void TakeFetch(Agg& a) {
  if (!g_fetchReady.exchange(false) || g_fetch.state != 2) return;
  BcP bc = g_fetch.bc;
  if (bc) {
    if (bc->words > kBcMaxWords) bc->blocks.clear(), bc->words = 0;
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
        if (it->second != w) ++a.blocksChanged;
        bc->words -= it->second.size();
      }
      bc->words += w.size();
      bc->blocks[r.block] = std::move(w);
      bc->asked.erase(r.block);
    }
  }
  g_fetch.state = 3;
}

// Which layout produced records [r0, r1): the pivot (record words 2..4) equals inst.pos + (block.pos - origin) in float
// for a listed instance of exactly one layout. -1: neither or both. list / x: the block list (the Parse's own, or an aux
// producer's run against the Parse's tables: q gives the block table and the instances).
int IdentifyList(const JProd& q, const std::vector<uint32_t>& list, uint32_t x, const eoracle::Cam& cam, const Job& j,
                 uint32_t r0, uint32_t r1) {
  if (r1 <= r0) return -1;
  const auto* blocks = reinterpret_cast<const eoracle::Block*>(q.m8->bytes.data());
  const size_t n8 = q.m8->bytes.size() / 20;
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
    if (!q.m3 || !q.m4 || !q.m8 || !q.bc || q.t9.empty() ||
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
    eoracle::EvalDispatchS(static_cast<eoracle::Variant>(v), tabs, cam, q.t9.data(), q.t9.size(), q.x,
                           reinterpret_cast<const eoracle::Block*>(q.m8->bytes.data()), q.m8->bytes.size() / 20,
                           [&](uint32_t b, uint32_t count) -> const uint32_t* {
                             // levers audit E3: a cached slice shorter than the current count (the block grew after
                             // its fetch) is no slice: the proof then says "everything possible"
                             auto it = q.bc->blocks.find(b);
                             const size_t need = static_cast<size_t>((std::min)(count, 128u)) * 8;
                             return it == q.bc->blocks.end() || it->second.size() < need ? nullptr : it->second.data();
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
    eoracle::EvalDispatchS(static_cast<eoracle::Variant>(av), tabs, ac, q.t9.data(), q.t9.size(), q.x,
                           reinterpret_cast<const eoracle::Block*>(par->m8->bytes.data()), par->m8->bytes.size() / 20,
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
  if (tabs.obj && tOn) eoracle::CloseChildren(tabs, tres);
  if (!tOn) tres.all = true;
  // per-bucket record counts (the draw's count check)
  std::unordered_map<uint32_t, uint32_t> recCount;
  for (uint32_t r = 0; r < end; ++r) ++recCount[j.main[static_cast<size_t>(r) * 16] & 0xffffff];
  int jobPass = -1;
  for (size_t k = 0; k < j.draws.size() && k * 8 + 7 < j.args.size(); ++k) {
    const DrawRec& dr = j.draws[k];
    if (dr.pass >= kPassN) continue;
    if (jobPass < 0) jobPass = dr.pass;
    const uint32_t count = j.args[k * 8 + 1], bucket = j.args[k * 8 + 7];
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
  g.foreignJobs += a.foreignJobs;
  g.auxJobs += a.auxJobs, g.auxExcluded += a.auxExcluded, g.auxRawProven += a.auxRawProven;
  g.auxRawFalse += a.auxRawFalse, g.auxPredJobs += a.auxPredJobs, g.auxPredProven += a.auxPredProven;
  g.auxPredFalse += a.auxPredFalse, g.auxSameT7 += a.auxSameT7, g.auxListBlocks += a.auxListBlocks;
  g.auxIdent[0] += a.auxIdent[0], g.auxIdent[1] += a.auxIdent[1], g.auxIdentNone += a.auxIdentNone;
  for (int i = 0; i < kPassN; ++i) {
    PassAgg& d = g.p[i];
    const PassAgg& s = a.p[i];
    d.jobs += s.jobs, d.draws += s.draws, d.empty += s.empty, d.proven += s.proven, d.falseEmpty += s.falseEmpty;
    d.tproven += s.tproven, d.tfalse += s.tfalse, d.opp += s.opp;
    d.provenGapUs += s.provenGapUs, d.emptyGapUs += s.emptyGapUs, d.tprovenGapUs += s.tprovenGapUs;
    if (s.ortho >= 0) d.ortho = s.ortho, d.orthoDist = s.orthoDist, d.factor = s.factor;
  }
}

// Worker: take the fetched blocks and the mapped captures; evaluate the jobs that are ready (at most 3 per call).
void WorkerRun(double tscHz) {
  Agg a;
  TakeFetch(a);
  std::vector<int> jobs;
  {
    std::lock_guard<std::mutex> lock(g_jobMu);
    jobs.swap(g_jobs);
  }
  for (int i : jobs) {
    Job j;
    if (MakeJob(g_cap[i], j, a)) {
      if (g_pend.size() < kPendMax) g_pend.push_back(std::move(j));
      else ++a.dropped;
    }
    g_cap[i].state = 4;
  }
  int done = 0;
  for (size_t i = 0; i < g_pend.size();) {
    Job& j = g_pend[i];
    bool missingTable = false;
    const bool ready = Ready(j, missingTable, a);
    if (!ready && ++j.ticks <= kPendTicks) {
      ++i;
      continue;
    }
    if (ready && done >= 3) {
      ++i;
      continue;
    }
    if (!ready) missingTable ? ++a.noInput : ++a.timeouts;
    else {
      const auto t0 = std::chrono::steady_clock::now();
      Evaluate(j, tscHz, a);
      a.evalMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ++done;
    }
    g_pend.erase(g_pend.begin() + static_cast<ptrdiff_t>(i));
  }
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
           "seenOther=%llu argsOob=%llu missionResets=%llu build=%s",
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
           (unsigned long long)c_missionResets.exchange(0), DCSQV_COMMIT);
  s = b;
  for (int i = 0; i < kPassN; ++i) {
    const PassAgg& p = a.p[i];
    snprintf(b, sizeof(b),
             " | %s jobs=%llu draws=%llu empty=%llu proven=%llu (%.1f %%) falseEmpty=%llu tables=%llu (%.1f %%) "
             "tablesFalse=%llu gap_us empty=%.1f proven=%.1f tables=%.1f cam ortho=%d dist=%g factor=%g opp=%llu",
             passName[i], (unsigned long long)p.jobs, (unsigned long long)p.draws, (unsigned long long)p.empty,
             (unsigned long long)p.proven, p.empty ? 100.0 * p.proven / p.empty : 0.0, (unsigned long long)p.falseEmpty,
             (unsigned long long)p.tproven, p.empty ? 100.0 * p.tproven / p.empty : 0.0, (unsigned long long)p.tfalse,
             p.emptyGapUs, p.provenGapUs, p.tprovenGapUs, p.ortho, p.orthoDist, p.factor, (unsigned long long)p.opp);
    s += b;
  }
  snprintf(b, sizeof(b), " | total jobs=%llu identified=%llu withSub=%llu parseCoverage=%llu/%llu ",
           (unsigned long long)t.jobs, (unsigned long long)(t.simple + t.packed),
           (unsigned long long)(t.jobs - (std::min)(t.jobs, t.noSub)), (unsigned long long)c_totChains.load(),
           (unsigned long long)c_totAsub.load());
  s += b;
  s += SelfCheck(t, passName);
  (void)sec;
  return s;
}

void ReleaseAll() {
  trace::Reset();
  for (Cap& e : g_cap) {
    if (e.state == 3) continue;  // the worker holds it (shutdown only: left to the process exit)
    for (Prod& p : e.prods)
      for (Copy* k : {&p.sums, &p.t9, &p.t8a, &p.cb0, &p.cb10, &p.cb11, &p.c3, &p.c4, &p.c8, &p.cSub})
        Rel(k->st), k->st = nullptr;
    for (Copy* k : {&e.mainBuf, &e.sumsFinal, &e.args}) Rel(k->st), k->st = nullptr;
    e = Cap{};
  }
  if (g_fetch.state != 2) Rel(g_fetch.st.st), g_fetch = Fetch{};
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
  g_target = -1;
  for (auto& kv : g_kind) Rel(kv.first);
  g_kind.clear();
  g_last = LastDisp{};
  g_missionReq = false;
  c_totChains = 0;
  c_totAsub = 0;
  g_staging = 0;
  g_mainCopyBytes = 16u << 20;
  g_fetchReady = false;
  {
    std::lock_guard<std::mutex> lock(g_jobMu);
    g_jobs.clear();
  }
  std::lock_guard<std::mutex> lock(g_aggMu);
  g_agg = Agg{};
  g_total = Agg{};
}

}  // namespace eolive
