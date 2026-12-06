// [RtMeasure] EmptyOracle=1: the read-only live check of empty_oracle.h (rt-audit 2026-12-05 lever L2,
// artifacts\empty-draws). Measure only, developer ini only, default 0 = nothing installed. Changes no draw and no
// dispatch: it copies DCS's buffers on the GPU and reads them back frames later without waiting.
//
// Every EmptyOracleEvery-th frame (default 30) one culling chain is captured (the chains of a frame in turn: cascades,
// height map, views). A chain starts at a Parse-family dispatch after a draw (the chain's kernels run back to back;
// its draws come after it, until the next chain). Captured, before each dispatch of the chain, through shader_fast.h's
// Dispatch hook (sfast::g_obsDispatch, an observer that never takes the dispatch):
//   - Parse with blocks (t7 32-byte, t8 20-byte, t9 4-byte structured; the two variants INSTANCER50 / 52): its t3
//     objects, t4 LODs, t7 instances, t8 blocks, the first X words of t9 (the list), cb0, cb10, cb11; sums (u0).
//   - Parse-family without blocks (census S71, a kernel not in a readable archive): sums only (its output is
//     attributed, not predicted).
//   - addsubobjects (asub_grid.h's signature): its t1 sub-object data; sums.
// At the chain's first counted draw (vb_spread.h's arm, as rt_measure.h's EmptyIndirect): sums and the whole
// mainBuffer (DCS's u1 of the chain); at every counted draw until the next chain: the draw's 32-byte argument entry
// (word 1 = InstanceCount, word 7 = the bucket fillindirect read the count from) and the render-thread gap before it.
// The worker then: identifies each Parse's variant by output (its mainBuffer records' pivots equal, bit for bit, the
// decoded pivots of the listed instances under exactly one layout), runs the oracle on the captured inputs, closes
// children over the sub-object table, and classifies each draw: proven empty (bucket not possible) and its count,
// false empty (proven but count > 0: by producer: the block-less Parse, children, or other), and checks the bucket
// mapping (a draw's count = the mainBuffer records of its bucket below the counts' limit).
// Line: "empty oracle ..." every [RtMeasure] LogSec, per pass.
//
// Included from rt_measure.h (uses sfast, asubg, chainfast, eoracle, Log).
#pragma once
#include "empty_oracle.h"

namespace eolive {

using Ctx = ID3D11DeviceContext;
std::atomic<bool> g_on{false};
std::atomic<int> g_every{30};
inline bool On() { return g_on.load(std::memory_order_relaxed); }

enum Kind : uint8_t { kUnclassified = 0, kParseBlocks, kParseFlat, kAsub, kOther };
constexpr int kPassN = 6;

// ---------------------------------------------------------------------------
// capture (render thread)
// ---------------------------------------------------------------------------
struct Copy {  // one staging copy
  ID3D11Buffer* st = nullptr;
  UINT bytes = 0, cap = 0;  // bytes copied this time, staging size
  bool used = false;        // copied in the current capture
  const uint8_t* p = nullptr;  // mapped
};
struct Prod {
  uint8_t kind = 0;
  UINT x = 0;
  Copy sums;                                        // u0 before
  Copy t3, t4, t7, t8, t9, cb0, cb10, cb11, sub;   // Parse blocks: t3..cb11; asub: sub
};
struct DrawRec {
  uint8_t pass;
  uint32_t gap;
};
struct Cap {
  size_t n = 0;  // producers in use (prods keeps its staging copies between captures: no leak, no churn)
  int binds = 0;  // producer binds seen after the chain's first dispatch (coverage: must be n - 1)
  int state = 0;  // 0 free, 1 capturing, 2 waiting for the read-back, 3 mapped (worker owns), 4 done (unmap)
  int waits = 0;
  std::vector<Prod> prods;
  Copy sumsFinal, mainBuf, args;
  std::vector<DrawRec> draws;
  UINT argsCap = 0;
  int chainIx = -1;
};
constexpr int kRing = 1;  // one capture in flight: at DCS's sizes one capture holds ~1.3 GB of staging (flight 20261206-0316)
Cap g_cap[kRing];
int g_cur = -1;              // capturing slot
uint64_t g_frame = ~0ull;
int g_chainInFrame = 0, g_target = -1;
uint64_t g_samples = 0;
bool g_drawSince = true;     // a draw since the last Parse-family dispatch: the next one starts a chain
ID3D11UnorderedAccessView* g_mainUav = nullptr;  // DCS's u1 of the captured chain (AddRef'd until copied)
ID3D11Buffer* g_sumsBuf = nullptr;               // DCS's u0 of the captured chain (AddRef'd until copied)
std::unordered_map<ID3D11ComputeShader*, uint8_t> g_kind;
std::atomic<uint64_t> c_caps{0}, c_lost{0}, c_copyFail{0}, c_argsOverflow{0}, c_budget{0}, c_binds{0}, c_seen{0};
std::atomic<uint64_t> c_stale{0}, c_chains{0}, c_starts{0}, c_noDraws{0};
// staging bytes held by all captures (render thread); the budget caps it
uint64_t g_staging = 0;
constexpr uint64_t kStagingBudget = 1600ull << 20;  // one capture at DCS's sizes: 1324 MB measured, held flat, no slowdown
inline uint64_t StagingBytes() { return g_staging; }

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
// A staging copy of [0, bytes) of b (bytes 0 = the whole buffer).
inline bool CopyOut(Ctx* c, ID3D11Device* d, ID3D11Buffer* b, UINT bytes, Copy& out) {
  if (!b) return false;
  const UINT whole = Bytes(b);
  if (!bytes || bytes > whole) bytes = whole;
  if (!bytes) return false;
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
  out.bytes = bytes;
  out.used = true;
  const D3D11_BOX box{0, 0, 0, bytes, 1, 1};
  c->CopySubresourceRegion(out.st, 0, 0, 0, 0, b, 0, &box);
  return true;
}

inline UINT Stride(ID3D11ShaderResourceView* v) { return v ? chainfast::BufStride(v) : 0; }
inline UINT Stride(ID3D11UnorderedAccessView* v) { return v ? chainfast::BufStride(v) : 0; }

uint8_t Classify(Ctx* c) {
  ID3D11ShaderResourceView* sr[10] = {};
  ID3D11UnorderedAccessView* u[7] = {};
  c->CSGetShaderResources(0, 10, sr);
  c->CSGetUnorderedAccessViews(0, 7, u);
  uint8_t k = kOther;
  const bool parse = Stride(sr[3]) == 64 && Stride(sr[4]) == 48 && Stride(u[1]) == 64 && Stride(u[2]) == 64 &&
                     Stride(u[3]) == 32 && Stride(u[4]) == 48 && Stride(u[5]) == 80 && u[0] && sr[7];
  if (parse) k = (Stride(sr[7]) == 32 && Stride(sr[8]) == 20 && Stride(sr[9]) == 4) ? kParseBlocks : (sr[8] ? kOther : kParseFlat);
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
  return k;
}

// shader_fast.h observer: before every dispatch of DCS's immediate context that goes through the hook.
void ObsDispatch(Ctx* c, ID3D11ComputeShader* hinted, UINT x, UINT y, UINT z) {
  if (!On()) return;
  // the object actually bound: chain_fast.h's CSSetShader hook can miss binds (d3d11's table toggles), so its pointer
  // may be stale; classifying a stale pointer with another kernel's bindings latched Parse objects as "other" for the
  // session (flight 20261206-0258: only addsubobjects seen, no chain ever started)
  ID3D11ComputeShader* cs = nullptr;
  c->CSGetShader(&cs, nullptr, nullptr);
  if (cs) cs->Release();  // the pointer is a key only
  if (cs != hinted) c_stale.fetch_add(1, std::memory_order_relaxed);
  if (!cs) return;
  auto it = g_kind.find(cs);
  uint8_t k;
  if (it == g_kind.end()) {
    k = Classify(c);
    g_kind.emplace(cs, k);
  } else k = it->second;
  if (k == kOther || k == kUnclassified) return;
  c_seen.fetch_add(1, std::memory_order_relaxed);
  const bool parseFamily = k == kParseBlocks || k == kParseFlat;
  if (parseFamily && g_drawSince) {  // a new chain
    g_drawSince = false;
    c_chains.fetch_add(1, std::memory_order_relaxed);
    if (g_cur >= 0 && g_cap[g_cur].state == 1) {  // the captured chain ends
      Cap& e = g_cap[g_cur];
      if (e.draws.empty()) c_noDraws.fetch_add(1, std::memory_order_relaxed);
      e.state = e.draws.empty() ? 0 : 2;
      e.waits = 0;
      g_cur = -1;
    }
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
        e.binds = 0;
        e.draws.clear();
        e.mainBuf.p = e.sumsFinal.p = e.args.p = nullptr;
        e.chainIx = ix;
        Rel(g_mainUav), g_mainUav = nullptr;
        Rel(g_sumsBuf), g_sumsBuf = nullptr;
      }
    }
  }
  if (g_cur < 0 || g_cap[g_cur].state != 1 || !g_cap[g_cur].draws.empty()) return;
  if (z != 1 || y != 1) return;
  Cap& e = g_cap[g_cur];
  ID3D11Device* d = nullptr;
  c->GetDevice(&d);
  if (!d) return;
  if (StagingBytes() > kStagingBudget) {  // never more than the budget held in staging copies
    c_budget.fetch_add(1, std::memory_order_relaxed);
    e.state = 0, g_cur = -1;
    d->Release();
    return;
  }
  if (e.n == e.prods.size()) e.prods.emplace_back();
  Prod& p = e.prods[e.n++];
  p.kind = k, p.x = x;
  for (Copy* q : {&p.sums, &p.t3, &p.t4, &p.t7, &p.t8, &p.t9, &p.cb0, &p.cb10, &p.cb11, &p.sub}) q->p = nullptr, q->used = false;
  ID3D11ShaderResourceView* sr[10] = {};
  ID3D11UnorderedAccessView* u[2] = {};
  c->CSGetShaderResources(0, 10, sr);
  c->CSGetUnorderedAccessViews(0, 2, u);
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
    CopyOut(c, d, b3, 0, p.t3), CopyOut(c, d, b4, 0, p.t4), CopyOut(c, d, b7, 0, p.t7), CopyOut(c, d, b8, 0, p.t8);
    CopyOut(c, d, b9, x * 4, p.t9);
    CopyOut(c, d, cb[0], 16, p.cb0), CopyOut(c, d, cb[10], 0, p.cb10), CopyOut(c, d, cb[11], 0, p.cb11);
    for (ID3D11Buffer* b : {b3, b4, b7, b8, b9}) Rel(b);
    for (auto* b : cb) Rel(b);
    if (!g_mainUav && u[1]) g_mainUav = u[1], u[1]->AddRef();
    if (!g_sumsBuf && sums) g_sumsBuf = sums, sums->AddRef();
  } else if (k == kAsub) {
    ID3D11Buffer* b1 = BufOf(sr[1]);
    CopyOut(c, d, b1, 0, p.sub);
    Rel(b1);
  }
  Rel(sums);
  for (auto* v : sr) Rel(v);
  for (auto* v : u) Rel(v);
  d->Release();
}
bool ObsWants(ID3D11ComputeShader* cs) {
  if (!On() || !cs) return false;
  auto it = g_kind.find(cs);
  return it == g_kind.end() || it->second != kOther;  // unseen objects: their first dispatch classifies them
}
bool ObsOnSet(Ctx* c, ID3D11ComputeShader* cs) {
  if (!ObsWants(cs)) return false;
  auto it = g_kind.find(cs);
  const bool producer = it == g_kind.end() || it->second == kParseBlocks || it->second == kParseFlat || it->second == kAsub;
  if (producer) {
    c_binds.fetch_add(1, std::memory_order_relaxed);
    if (g_cur >= 0 && g_cap[g_cur].state == 1 && g_cap[g_cur].draws.empty()) ++g_cap[g_cur].binds;
  }
  asubg::ArmSetters(c);  // the CS setters put the Dispatch hook back for this object (asubg::g_obsWants)
  return true;
}

// vb_spread.h's counted draw (render thread; gap = DCS's time since our previous draw hook of the pass).
void OnDraw(Ctx* c, ID3D11Device* d, ID3D11Buffer* args, UINT off, int pass, uint32_t gap) {
  g_drawSince = true;
  if (g_cur < 0 || !args || !d) return;
  Cap& e = g_cap[g_cur];
  if (e.state != 1) return;
  if (e.n == 0) return;
  if (e.draws.empty()) {  // the chain's results: sums and mainBuffer as the draws read them
    ID3D11Buffer* m = BufOf(g_mainUav);
    CopyOut(c, d, m, 0, e.mainBuf);
    CopyOut(c, d, g_sumsBuf, 32, e.sumsFinal);
    Rel(m), Rel(g_mainUav), g_mainUav = nullptr;
    Rel(g_sumsBuf), g_sumsBuf = nullptr;
    const UINT cap = 16384;
    if (!e.args.st || e.argsCap < cap) {
      Rel(e.args.st), e.args.st = nullptr;
      D3D11_BUFFER_DESC bd{cap * 32, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
      if (FAILED(d->CreateBuffer(&bd, nullptr, &e.args.st))) {
        e.args.st = nullptr;
        e.state = 0, g_cur = -1;
        c_copyFail.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      e.argsCap = cap, e.args.bytes = cap * 32;
    }
  }
  if (e.draws.size() >= e.argsCap) {
    c_argsOverflow.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const D3D11_BOX box{off, 0, 0, off + 32, 1, 1};
  c->CopySubresourceRegion(e.args.st, 0, static_cast<UINT>(e.draws.size() * 32), 0, 0, args, 0, &box);
  e.draws.push_back(DrawRec{static_cast<uint8_t>(pass), gap});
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
template <class F>
inline void ForCopies(Cap& e, F f) {
  for (size_t i = 0; i < e.n && i < e.prods.size(); ++i) {
    Prod& p = e.prods[i];
    for (Copy* k : {&p.sums, &p.t3, &p.t4, &p.t7, &p.t8, &p.t9, &p.cb0, &p.cb10, &p.cb11, &p.sub})
      if (k->used) f(*k);
  }
  f(e.mainBuf), f(e.sumsFinal), f(e.args);
}

std::mutex g_jobMu;
std::vector<int> g_jobs;  // slots in state 3 for the worker

// Every top-level pass begin (vb_spread.h FrameStep, render thread).
void FrameStep(Ctx* c, uint64_t frame) {
  if (frame != g_frame) {
    g_frame = frame;
    g_chainInFrame = 0;
    g_target = -1;
    if (On()) {
      const int every = (std::max)(1, g_every.load(std::memory_order_relaxed));
      if (frame % static_cast<uint64_t>(every) == 0) g_target = static_cast<int>(g_samples++ % 9);
    }
    if (g_cur >= 0 && g_cap[g_cur].state == 1) {  // a frame boundary ends the capture
      Cap& e = g_cap[g_cur];
      if (e.draws.empty()) c_noDraws.fetch_add(1, std::memory_order_relaxed);
      e.state = e.draws.empty() ? 0 : 2;
      e.waits = 0;
      g_cur = -1;
    }
    g_drawSince = true;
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
        e.state = 0;
        c_lost.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      e.state = 3;
      c_caps.fetch_add(1, std::memory_order_relaxed);
      std::lock_guard<std::mutex> lock(g_jobMu);
      g_jobs.push_back(i);
    }
  }
}

// ---------------------------------------------------------------------------
// evaluation (worker)
// ---------------------------------------------------------------------------
struct PassAgg {
  uint64_t draws = 0, empty = 0, proven = 0, falseEmpty = 0;
  double provenGapUs = 0, emptyGapUs = 0;
};
struct Agg {
  uint64_t jobs = 0, incomplete = 0, parses = 0, simple = 0, packed = 0, unidentified = 0, flatProds = 0, noSub = 0;
  uint64_t countOk = 0, countBad = 0, feFlat = 0, feChild = 0, feOther = 0, badBucket = 0;
  PassAgg p[kPassN];
};
std::mutex g_aggMu;
Agg g_agg;

inline uint32_t W32(const Copy& k, size_t i) {
  uint32_t v = 0;
  if (k.p && (i + 1) * 4 <= k.bytes) memcpy(&v, k.p + i * 4, 4);
  return v;
}

// Which layout produced records [r0, r1) of mainBuffer: the pivot (record words 2..4) equals inst.pos + (block.pos -
// origin) in float for a listed instance of exactly one layout. -1: neither or both.
int IdentifyVariant(const Prod& p, const eoracle::Cam& cam, const Copy& mainBuf, uint32_t r0, uint32_t r1) {
  if (r1 <= r0) return -1;
  const auto* blocks = reinterpret_cast<const eoracle::Block*>(p.t8.p);
  const size_t n8 = p.t8.bytes / 20, n7 = p.t7.bytes / 32, n9 = p.t9.bytes / 4;
  const auto* t7 = reinterpret_cast<const uint32_t*>(p.t7.p);
  int verdict = -1, hits = 0;
  for (int v = 0; v < 2; ++v) {
    std::unordered_set<uint64_t> piv;
    for (uint32_t g = 0; g < p.x && g < n9; ++g) {
      const uint32_t b = W32(p.t9, g);
      if (b >= n8) continue;
      const eoracle::Block& blk = blocks[b];
      float rel[3];
      for (int k = 0; k < 3; ++k) rel[k] = blk.pos[k] - cam.origin[k];
      for (uint32_t i = 0; i < (std::min)(blk.count, 128u); ++i) {
        const size_t e = (static_cast<size_t>(b) << 7) | i;
        if (e >= n7) continue;
        const eoracle::Inst in = eoracle::Decode(static_cast<eoracle::Variant>(v), t7 + e * 8);
        if (in.type < 0) continue;
        float q[3];
        for (int k = 0; k < 3; ++k) q[k] = in.pos[k] + rel[k];
        uint32_t u[3];
        memcpy(u, q, 12);
        piv.insert((static_cast<uint64_t>(u[0]) * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(u[1]) << 21) ^ u[2]);
      }
    }
    int match = 0, tried = 0;
    const uint32_t step = (std::max)(1u, (r1 - r0) / 256);
    for (uint32_t r = r0; r < r1; r += step) {
      const uint32_t a = W32(mainBuf, r * 16 + 2), b2 = W32(mainBuf, r * 16 + 3), c3 = W32(mainBuf, r * 16 + 4);
      ++tried;
      if (piv.count((static_cast<uint64_t>(a) * 0x9E3779B97F4A7C15ull) ^ (static_cast<uint64_t>(b2) << 21) ^ c3)) ++match;
    }
    if (tried && match == tried) {
      if (verdict >= 0) return -1;
      verdict = v, hits = match;
    }
  }
  (void)hits;
  return verdict;
}

void Evaluate(Cap& e, double tscHz) {
  Agg a;
  a.jobs = 1;
  const uint32_t mainRecs = e.mainBuf.bytes / 64;
  // the sums snapshots: producer i's range is [its sums[0], the next snapshot's sums[0])
  std::vector<uint32_t> snap;
  for (size_t i = 0; i < e.n; ++i) snap.push_back(W32(e.prods[i].sums, 0));
  // final count: mainBuffer records with a type word set after the last snapshot are not known without the final sums;
  // the counts check below uses the records up to the cap of the first Parse's cb0
  uint32_t cap = 0;
  for (size_t i = 0; i < e.n; ++i)
    if (const Prod& p = e.prods[i]; p.kind == kParseBlocks && p.cb0.p) {
      cap = W32(p.cb0, 0);
      break;
    }
  if (!cap) cap = mainRecs;
  cap = (std::min)(cap, mainRecs);
  // the chain's records: [0, final sums[0]) below the cap; a capture that does not start at an empty mainBuffer (its
  // first Parse missed by the hook) proves nothing
  const uint32_t end = (std::min)(W32(e.sumsFinal, 0), cap);
  // complete: starts at an empty mainBuffer with a Parse, has the chain's addsubobjects, and every producer bind of the
  // chain after its first dispatch was seen as a dispatch: binds = producers - 1 (a missed dispatch would merge its records into another producer's range)
  bool hasAsub = false;
  for (size_t i = 0; i < e.n; ++i) hasAsub |= e.prods[i].kind == kAsub;
  (void)hasAsub;  // no gate: a producer missed by the hook merges its records into a captured range, which then fails
                  // the identification by output (the whole capture proves nothing) or shows as a classified false empty
  if (snap.empty() || snap[0] != 0 || e.prods[0].kind != kParseBlocks || !e.sumsFinal.p) {
    std::lock_guard<std::mutex> lock(g_aggMu);
    ++g_agg.incomplete;
    return;
  }
  eoracle::Result res;
  std::vector<uint8_t> flatB, childB;
  const eoracle::SubObj* sub = nullptr;
  size_t nSub = 0;
  for (size_t i = 0; i < e.n; ++i)
    if (const Prod& p = e.prods[i]; p.kind == kAsub && p.sub.p) sub = reinterpret_cast<const eoracle::SubObj*>(p.sub.p), nSub = p.sub.bytes / 76;
  eoracle::Tables tabs{};
  for (size_t i = 0; i < e.n; ++i) {
    const Prod& p = e.prods[i];
    const uint32_t r0 = (std::min)(snap[i], end), r1 = (std::min)(i + 1 < snap.size() ? snap[i + 1] : end, end);
    if (p.kind == kParseFlat) {
      ++a.flatProds;
      for (uint32_t r = r0; r < r1; ++r) {
        const uint32_t b = W32(e.mainBuf, r * 16) & 0xffffff;
        if (b >= flatB.size()) flatB.resize(b + 1, 0);
        flatB[b] = 1;
      }
      continue;
    }
    if (p.kind == kAsub) {  // everything after it in the chain: children (ParseChilds) and later appends
      const uint32_t c0 = (std::min)(snap[i], end);
      for (uint32_t r = c0; r < end; ++r) {
        const uint32_t b = W32(e.mainBuf, r * 16) & 0xffffff;
        if (b >= childB.size()) childB.resize(b + 1, 0);
        childB[b] = 1;
      }
      continue;
    }
    if (p.kind != kParseBlocks) continue;
    ++a.parses;
    eoracle::Cam cam;
    if (!p.cb10.p || !p.cb11.p || !p.t3.p || !p.t4.p || !p.t7.p || !p.t8.p || !p.t9.p ||
        !eoracle::CamFrom(p.cb10.p, p.cb10.bytes, p.cb11.p, p.cb11.bytes, cam)) {
      res.all = true;
      ++a.unidentified;
      continue;
    }
    const int v = IdentifyVariant(p, cam, e.mainBuf, r0, r1);
    if (v < 0) {
      res.all = true;  // an unknown layout proves nothing
      ++a.unidentified;
      continue;
    }
    ++(v ? a.packed : a.simple);
    tabs.obj = reinterpret_cast<const eoracle::Obj*>(p.t3.p), tabs.nObj = p.t3.bytes / 64;
    tabs.lod = reinterpret_cast<const eoracle::Lod*>(p.t4.p), tabs.nLod = p.t4.bytes / 48;
    tabs.sub = sub, tabs.nSub = nSub;
    eoracle::EvalDispatch(static_cast<eoracle::Variant>(v), tabs, cam, reinterpret_cast<const uint32_t*>(p.t9.p),
                          p.t9.bytes / 4, p.x, reinterpret_cast<const eoracle::Block*>(p.t8.p), p.t8.bytes / 20,
                          reinterpret_cast<const uint32_t*>(p.t7.p), p.t7.bytes / 32, res);
  }
  if (!sub) ++a.noSub;
  if (tabs.obj) eoracle::CloseChildren(tabs, res);
  // per-bucket record counts (the draw's count check)
  std::unordered_map<uint32_t, uint32_t> recCount;
  for (uint32_t r = 0; r < end; ++r) ++recCount[W32(e.mainBuf, r * 16) & 0xffffff];
  for (size_t j = 0; j < e.draws.size(); ++j) {
    const DrawRec& dr = e.draws[j];
    if (dr.pass >= kPassN) continue;
    const uint32_t count = W32(e.args, j * 8 + 1), bucket = W32(e.args, j * 8 + 7);
    PassAgg& pa = a.p[dr.pass];
    ++pa.draws;
    const bool empty = count == 0;
    const double gapUs = dr.gap != UINT32_MAX && tscHz > 0 ? dr.gap / tscHz * 1e6 : 0.0;
    if (empty) ++pa.empty, pa.emptyGapUs += gapUs;
    auto rc = recCount.find(bucket);
    const uint32_t recs = rc == recCount.end() ? 0 : rc->second;
    (recs == count) ? ++a.countOk : ++a.countBad;
    if (bucket > 0xffffff) ++a.badBucket;
    const bool proven = !res.Possible(bucket);
    if (!proven) continue;
    if (empty) ++pa.proven, pa.provenGapUs += gapUs;
    else {
      ++pa.falseEmpty;
      const bool inFlat = bucket < flatB.size() && flatB[bucket], inChild = bucket < childB.size() && childB[bucket];
      inFlat ? ++a.feFlat : (inChild ? ++a.feChild : ++a.feOther);
    }
  }
  std::lock_guard<std::mutex> lock(g_aggMu);
  Agg& g = g_agg;
  g.jobs += a.jobs, g.parses += a.parses, g.simple += a.simple, g.packed += a.packed, g.unidentified += a.unidentified;
  g.flatProds += a.flatProds, g.noSub += a.noSub, g.countOk += a.countOk, g.countBad += a.countBad;
  g.feFlat += a.feFlat, g.feChild += a.feChild, g.feOther += a.feOther, g.badBucket += a.badBucket;
  for (int i = 0; i < kPassN; ++i) {
    PassAgg& d = g.p[i];
    const PassAgg& s = a.p[i];
    d.draws += s.draws, d.empty += s.empty, d.proven += s.proven, d.falseEmpty += s.falseEmpty;
    d.provenGapUs += s.provenGapUs, d.emptyGapUs += s.emptyGapUs;
  }
}

// Worker: evaluate the mapped captures, then hand them back for the unmap.
void WorkerRun(double tscHz) {
  std::vector<int> jobs;
  {
    std::lock_guard<std::mutex> lock(g_jobMu);
    jobs.swap(g_jobs);
  }
  for (int i : jobs) {
    Evaluate(g_cap[i], tscHz);
    g_cap[i].state = 4;
  }
}

std::string Line(double sec, int block, const char* const* passName) {
  Agg a;
  {
    std::lock_guard<std::mutex> lock(g_aggMu);
    a = g_agg;
    g_agg = Agg{};
  }
  char b[1024];
  std::string s;
  snprintf(b, sizeof(b),
           "empty oracle %.1f s block=%d every=%d: captures=%llu incomplete=%llu lost=%llu copyFail=%llu argsOverflow=%llu parses=%llu "
           "(simple %llu packed %llu unidentified %llu) flat=%llu noSub=%llu countCheck ok=%llu bad=%llu badBucket=%llu "
           "falseEmpty flat=%llu child=%llu other=%llu staging_mb=%.0f budgetSkips=%llu producerBinds=%llu seen=%llu stale=%llu chains=%llu starts=%llu noDraws=%llu",
           sec, block, g_every.load(), (unsigned long long)a.jobs, (unsigned long long)a.incomplete,
           (unsigned long long)c_lost.exchange(0),
           (unsigned long long)c_copyFail.exchange(0), (unsigned long long)c_argsOverflow.exchange(0),
           (unsigned long long)a.parses, (unsigned long long)a.simple, (unsigned long long)a.packed,
           (unsigned long long)a.unidentified, (unsigned long long)a.flatProds, (unsigned long long)a.noSub,
           (unsigned long long)a.countOk, (unsigned long long)a.countBad, (unsigned long long)a.badBucket,
           (unsigned long long)a.feFlat, (unsigned long long)a.feChild, (unsigned long long)a.feOther,
           g_staging / 1048576.0, (unsigned long long)c_budget.exchange(0), (unsigned long long)c_binds.exchange(0),
           (unsigned long long)c_seen.exchange(0), (unsigned long long)c_stale.exchange(0),
           (unsigned long long)c_chains.exchange(0), (unsigned long long)c_starts.exchange(0),
           (unsigned long long)c_noDraws.exchange(0));
  s = b;
  for (int i = 0; i < kPassN; ++i) {
    const PassAgg& p = a.p[i];
    snprintf(b, sizeof(b), " | %s draws=%llu empty=%llu proven=%llu (%.1f %%) falseEmpty=%llu gap_us empty=%.1f proven=%.1f",
             passName[i], (unsigned long long)p.draws, (unsigned long long)p.empty, (unsigned long long)p.proven,
             p.empty ? 100.0 * p.proven / p.empty : 0.0, (unsigned long long)p.falseEmpty, p.emptyGapUs, p.provenGapUs);
    s += b;
  }
  (void)sec;
  return s;
}

void ReleaseAll() {
  for (Cap& e : g_cap) {
    if (e.state == 3) continue;  // the worker holds it (shutdown only: left to the process exit)
    for (Prod& p : e.prods)
      for (Copy* k : {&p.sums, &p.t3, &p.t4, &p.t7, &p.t8, &p.t9, &p.cb0, &p.cb10, &p.cb11, &p.sub}) Rel(k->st), k->st = nullptr;
    for (Copy* k : {&e.mainBuf, &e.sumsFinal, &e.args}) Rel(k->st), k->st = nullptr;
    e = Cap{};
  }
  Rel(g_mainUav), g_mainUav = nullptr;
  Rel(g_sumsBuf), g_sumsBuf = nullptr;
  g_cur = -1;
  g_kind.clear();
  g_staging = 0;
}

}  // namespace eolive
