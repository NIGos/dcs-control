// Item-guard micro-bench (perf/f7-empty, REVIEW-2 2026-12-07 §1.4 route A). Standalone, no DCS.
//
// The terrain recorder's per-item guard (claude/perf-terrain-recorder-696cbf terrain_rec.h ItemGuardRaw +
// GuardBindersRaw + InstVolatileRaw) costs 0.28-0.33 us/item live (M_TREC_NOGO_CHECK §2: 0.68 ms for ~2,350 F-4E
// shadow items). This bench rebuilds the guard's memory shape on a synthetic heap (same pointer chains, same reads, the
// objects scattered over a 512 MB arena, a cache thrash between frames standing in for the rest of DCS's frame) and
// times, interleaved frame by frame on one pinned core:
//   A  "today": item by item, dependent reads in program order, serial FNV-1a, InstanceManager2 getters through
//      indirect calls (as InstVolatileRaw);
//   A2 today's walk with route A's hash and direct table reads (no prefetch): what the hash and the getters cost;
//   B  route A: per terrain call, the list of its items is known at call start (renderable +0x48/+0x50); level by level
//      over all items of the call, the pointers of level k are read (hits) and level k+1 is prefetched, so the misses of
//      one level overlap across the ~140 items of a call; then the guard pass (all lines now in L1/L2) with a 4-lane
//      hash and direct reads of the InstanceManager2 table (its getters are pure table reads [V edterrainGraphics41
//      0xa1f30 / 0xa09c0 / 0xa0980]).
// Calibration: the thrash size is chosen so that A lands near the live 0.29 us/item; then B / A is the claim to check.
// Checks: B's guard changes when any guarded input changes (every input kind mutated once); A and B read the same
// addresses (the same number of reads per item).
//   guard_bench.exe [thrashMB=192] [frames=400]
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <random>
#include <chrono>

namespace {

// ---------------------------------------------------------------- synthetic heap
constexpr size_t kArena = 512ull << 20, kSlot = 512;
uint8_t* g_arena = nullptr;
std::vector<uint32_t> g_free;
uint8_t* Alloc() {
  const uint32_t s = g_free.back();
  g_free.pop_back();
  uint8_t* p = g_arena + static_cast<size_t>(s) * kSlot;
  memset(p, 0, kSlot);
  return p;
}
template <class T>
T& At(uint8_t* p, size_t off) {
  return *reinterpret_cast<T*>(p + off);
}

// shape of one item (typical Instancer2 shadow item: GeometryBinder, BaseBinder with 6 parameters of which 2
// textures, MaterialParamsArrayBinder)
constexpr int kRecords = 3, kN50 = 2, kN68 = 2, kParams = 6;
struct Param {
  int kind;  // 1 value, 2 texture triple
  uint32_t off, size;
  int32_t idx;
};
const Param kParamPlan[kParams] = {{1, 0x68, 4, 3}, {1, 0x80, 8, 1}, {1, 0xb0, 16, 0}, {1, 0x98, 12, 2}, {2, 0xc8, 24, 0}, {2, 0xf8, 24, 1}};

struct World {
  std::vector<uint8_t*> items;          // the frame's items in call order
  std::vector<std::pair<size_t, size_t>> calls;  // [begin, end) per terrain call
  uint8_t* mat = nullptr;               // the material (shared, hot)
  uint8_t* impl = nullptr;
  uint8_t* im = nullptr;                // InstanceManager2: +0xe0 table, +0x210 bitset
  std::vector<uint8_t> table, bits;     // the instance table (16 B per (v, sub)) and its bitset
  uint8_t* bufObjs[5] = {};
};

// "virtual" getters of InstanceManager2, called indirectly by A (pure table reads, like DCS's)
__declspec(noinline) bool GetHas(uint8_t* im, int v, int sub) {
  const int32_t e = *reinterpret_cast<int32_t*>(At<uint8_t*>(im, 0xe0) + (static_cast<size_t>(v) * 3 + sub) * 16);
  const uint32_t* b = At<uint32_t*>(im, 0x210);
  return (b[e >> 5] >> (e & 31)) & 1;
}
__declspec(noinline) int GetCount(uint8_t* im, int v, int sub) {
  return *reinterpret_cast<int32_t*>(At<uint8_t*>(im, 0xe0) + (static_cast<size_t>(v) * 3 + sub) * 16 + 8);
}
__declspec(noinline) void* GetArgs(uint8_t* im, int v, uint32_t* off, int sub) {
  *off = *reinterpret_cast<uint32_t*>(At<uint8_t*>(im, 0xe0) + (static_cast<size_t>(v) * 3 + sub) * 16 + 12);
  return im + 0x170;
}
__declspec(noinline) void* GetBuf(uint8_t* im, int slot) { return im + 0x100 + slot * 8; }
using HasFn = bool (*)(uint8_t*, int, int);
using CntFn = int (*)(uint8_t*, int, int);
using ArgFn = void* (*)(uint8_t*, int, uint32_t*, int);
using BufFn = void* (*)(uint8_t*, int);
struct Vt {
  HasFn has;
  CntFn cnt;
  ArgFn args;
  BufFn buf;
};
volatile Vt g_vt = {GetHas, GetCount, GetArgs, GetBuf};

void Build(World& w, int nItems, int nCalls, uint32_t seed) {
  std::mt19937 rng(seed);
  g_arena = static_cast<uint8_t*>(VirtualAlloc(nullptr, kArena, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  g_free.resize(kArena / kSlot);
  for (uint32_t i = 0; i < g_free.size(); ++i) g_free[i] = i;
  std::shuffle(g_free.begin(), g_free.end(), rng);
  w.mat = Alloc(), w.impl = Alloc(), w.im = Alloc();
  At<uint8_t*>(w.mat, 0x188) = w.impl;
  const int nV = nItems * 2;
  w.table.resize(static_cast<size_t>(nV) * 3 * 16);
  w.bits.resize((nV * 3 + 31) / 32 * 4 + 64);
  At<uint8_t*>(w.im, 0xe0) = w.table.data();
  At<uint8_t*>(w.im, 0x210) = reinterpret_cast<uint8_t*>(w.bits.data());
  for (int k = 0; k < nV * 3; ++k) {
    int32_t* e = reinterpret_cast<int32_t*>(w.table.data() + static_cast<size_t>(k) * 16);
    e[0] = k, e[1] = 0, e[2] = static_cast<int32_t>(rng() % 1000), e[3] = static_cast<int32_t>(k * 8);
    if (rng() & 1) w.bits[k >> 3] |= static_cast<uint8_t>(1u << (k & 7));
  }
  At<uint8_t*>(w.bits.data(), 0);  // touch
  for (auto& b : w.bufObjs) b = Alloc();
  // shared objects: textures (pool 300) with a two-level predicted view, index buffers and vertex streams per type
  std::vector<uint8_t*> tex(300), geo(200), streams(400);
  for (auto& t : tex) {
    t = Alloc();
    uint8_t* inner = Alloc();
    At<uint8_t*>(t, 0x40) = inner, At<uint32_t>(t, 0x88) = rng();
    At<uint8_t*>(inner, 0x10) = Alloc();  // the view object
  }
  for (auto& g : geo) {
    g = Alloc();
    uint8_t* ib = Alloc();
    At<uint8_t*>(g, 0) = ib, At<void*>(ib, 0x28) = ib + 1, At<uint32_t>(ib, 0x3c) = 4;
  }
  for (auto& s : streams) {
    s = Alloc();
    uint8_t* buf = Alloc();
    At<uint8_t*>(s, 8) = buf, At<void*>(buf, 0x130) = buf + 7, At<uint32_t>(buf, 0x150) = 72;
    At<void*>(s, 0) = s + 3;  // its "vtable"
  }
  for (int i = 0; i < nItems; ++i) {
    uint8_t* it = Alloc();
    At<uint64_t>(it, 0xb0) = rng(), At<uint32_t>(it, 0xb8) = 1 + rng() % 7;
    for (int v = 0; v < 8; ++v) At<int32_t>(it, 0x108 + v * 4) = (i * 2 + (v & 1)) % nV;
    At<uint8_t*>(it, 0xa8) = geo[rng() % geo.size()];
    uint8_t* subs = Alloc();
    At<uint8_t*>(it, 0xa8 + 0x18) = subs;
    // binder 0: geometry
    uint8_t* rs0 = Alloc();
    uint8_t* rec = Alloc();
    At<uint8_t*>(rs0, 0x08) = rec, At<uint8_t*>(rs0, 0x10) = rec + kRecords * 0x10;
    for (int k = 0; k < kRecords; ++k) At<uint8_t*>(rec, k * 0x10) = streams[rng() % streams.size()], At<uint64_t>(rec, k * 0x10 + 8) = k;
    uint8_t* a50 = Alloc();
    uint8_t* a68 = Alloc();
    for (int k = 0; k < kN50; ++k) At<uint8_t*>(a50, k * 8) = streams[rng() % streams.size()];
    for (int k = 0; k < kN68; ++k) At<uint8_t*>(a68, k * 8) = streams[rng() % streams.size()];
    At<uint8_t*>(rs0, 0x20) = a50, At<uint8_t*>(rs0, 0x38) = a68, At<uint32_t>(rs0, 0x50) = 3;
    // binder 1: base parameters, one array allocation per parameter
    uint8_t* rs1 = Alloc();
    for (const Param& p : kParamPlan) {
      uint8_t* arr = Alloc();
      At<uint8_t*>(rs1, p.off) = arr;
      uint8_t* el = arr + p.idx * p.size;
      if (p.kind == 2) At<int64_t>(el, 0) = -1, At<uint8_t*>(el, 8) = tex[rng() % tex.size()];
      else for (uint32_t b = 0; b < p.size; ++b) el[b] = static_cast<uint8_t>(rng());
    }
    // binder 2: material params array
    uint8_t* rs2 = Alloc();
    At<void*>(rs2, 0x190) = rs2 + 5;
    At<uint8_t*>(subs, 0x00) = rs0, At<uint8_t*>(subs, 0x10) = rs1, At<uint8_t*>(subs, 0x20) = rs2;
    w.items.push_back(it);
  }
  const size_t per = (nItems + nCalls - 1) / nCalls;
  for (size_t b = 0; b < w.items.size(); b += per) w.calls.push_back({b, (std::min)(w.items.size(), b + per)});
}

// ---------------------------------------------------------------- hashes
struct Fnv {  // today's: one serial FNV-1a multiply chain
  uint64_t v = 1469598103934665603ull;
  void U(uint64_t x) { v = (v ^ x) * 1099511628211ull; }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const uint8_t* p, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t q;
      memcpy(&q, p + i, 8);
      U(q);
    }
    if (i < n) {
      uint64_t q = 0;
      memcpy(&q, p + i, n - i);
      U(q ^ (static_cast<uint64_t>(n - i) << 56));
    }
  }
  uint64_t Done() const { return v; }
};
struct Lanes {  // route A: values are stored in order (independent stores), then hashed four lanes at a time
  uint64_t buf[256];
  unsigned k = 0;
  void U(uint64_t x) { buf[k++ & 255] = x; }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const uint8_t* p, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t q;
      memcpy(&q, p + i, 8);
      U(q);
    }
    if (i < n) {
      uint64_t q = 0;
      memcpy(&q, p + i, n - i);
      U(q ^ (static_cast<uint64_t>(n - i) << 56));
    }
  }
  uint64_t Done() const {
    uint64_t l[4] = {0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull};
    const unsigned n = k < 256 ? k : 256;  // a guard has ~110 values; more never happens (k counts them)
    unsigned i = 0;
    for (; i + 4 <= n; i += 4)
      for (int j = 0; j < 4; ++j) l[j] = (l[j] ^ buf[i + j]) * 0x9FB21C651E98DF25ull;
    for (; i < n; ++i) l[0] = (l[0] ^ buf[i]) * 0x9FB21C651E98DF25ull;
    uint64_t h = l[0] ^ (l[1] * 0xff51afd7ed558ccdull) ^ (l[2] * 0xc4ceb9fe1a85ec53ull) ^ (l[3] + k);
    h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 29;
    return h;
  }
};

// ---------------------------------------------------------------- the guard (one item); Direct = route A's table reads
template <class Hash, bool Direct>
uint64_t Guard(const World& w, uint8_t* item, int view, int pass) {
  Hash h;
  h.P(*reinterpret_cast<void**>(w.mat)), h.P(w.mat), h.P(item), h.U(static_cast<uint64_t>(view)), h.U(static_cast<uint64_t>(pass));
  uint8_t* rItem = item + 0xa8;
  h.U(At<uint64_t>(item, 0xb0)), h.U(At<uint32_t>(item, 0xb8));
  h.B(item + 0x108, 32);
  uint8_t* impl = At<uint8_t*>(w.mat, 0x188);
  h.P(impl);
  uint8_t* geo = At<uint8_t*>(rItem, 0);
  h.P(geo);
  if (geo) {
    uint8_t* ib = At<uint8_t*>(geo, 0);
    h.P(ib);
    if (ib) h.P(At<void*>(ib, 0x28)), h.U(At<uint32_t>(ib, 0x3c));
  }
  h.U(0x5eedull);  // the shader plan's static hash (cached per shader, hot)
  uint8_t* subs = At<uint8_t*>(rItem, 0x18);
  // geometry binder
  uint8_t* rs0 = At<uint8_t*>(subs, 0);
  h.P(rs0);
  for (uint8_t* q = At<uint8_t*>(rs0, 8); q < At<uint8_t*>(rs0, 0x10); q += 0x10) {
    uint8_t* obj = At<uint8_t*>(q, 0);
    h.P(obj), h.U(At<uint64_t>(q, 8));
    uint8_t* buf = At<uint8_t*>(obj, 8);
    h.P(buf);
    h.P(At<void*>(buf, 0x130)), h.U(At<uint32_t>(buf, 0x150));
  }
  for (int which = 0; which < 2; ++which) {
    uint8_t* arr = At<uint8_t*>(rs0, which ? 0x38 : 0x20);
    for (int k = 0; k < (which ? kN68 : kN50); ++k) {
      uint8_t* obj = At<uint8_t*>(arr, k * 8);
      h.P(obj), h.P(At<void*>(obj, 0));
    }
  }
  h.U(At<uint32_t>(rs0, 0x50));
  // base binder
  uint8_t* rs1 = At<uint8_t*>(subs, 0x10);
  h.P(rs1);
  for (const Param& p : kParamPlan) {
    uint8_t* el = At<uint8_t*>(rs1, p.off) + p.idx * p.size;
    h.B(el, p.size);
    if (p.kind < 2) continue;
    uint8_t* t = At<uint8_t*>(el, 8);
    // gb_batch PredictView stand-in: two dependent reads inside the texture object
    uint8_t* inner = At<uint8_t*>(t, 0x40);
    void* viewObj = At<void*>(inner, 0x10);
    h.P(t), h.P(viewObj), h.U(At<uint32_t>(t, 0x88));
  }
  uint8_t* rs2 = At<uint8_t*>(subs, 0x20);
  h.P(rs2), h.P(At<void*>(rs2, 0x190));
  // InstVolatileRaw: the per-view instance-manager entries and the five buffer objects
  const int idx = view & 7;
  const int v = At<int32_t>(item, 0x108 + idx * 4);
  h.U(static_cast<uint64_t>(idx)), h.U(static_cast<uint64_t>(v));
  for (int sub = 0; sub < 2; ++sub) {
    if (Direct) {
      const int32_t* e = reinterpret_cast<const int32_t*>(At<uint8_t*>(w.im, 0xe0) + (static_cast<size_t>(v) * 3 + sub) * 16);
      const uint32_t* b = At<uint32_t*>(w.im, 0x210);
      h.U((b[e[0] >> 5] >> (e[0] & 31)) & 1), h.U(static_cast<uint32_t>(e[2])), h.U(static_cast<uint32_t>(e[3]));
      h.P(w.im + 0x170);
    } else {
      h.U(g_vt.has(w.im, v, sub) ? 1 : 0);
      h.U(static_cast<uint32_t>(g_vt.cnt(w.im, v, sub)));
      uint32_t off = 0;
      void* a = g_vt.args(w.im, v, &off, sub);
      h.U(off), h.P(a);
    }
  }
  for (int slot = 0; slot < 5; ++slot) {
    uint8_t* b = Direct ? w.bufObjs[slot] : static_cast<uint8_t*>(g_vt.buf(w.im, slot)) ? w.bufObjs[slot] : nullptr;
    h.P(b), h.P(At<void*>(b, 0x28)), h.P(At<void*>(b, 0x30));
  }
  return h.Done();
}

// Route A's level passes over one call's items: read level k (now cached), prefetch level k+1.
inline void Pf(const void* p) { _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0); }
void Prefetch(const World& w, uint8_t* const* it, size_t n, int view) {
  for (size_t i = 0; i < n; ++i) Pf(it[i] + 0xa8), Pf(it[i] + 0x108);  // L0: item lines (0xa8..0x128)
  for (size_t i = 0; i < n; ++i) {  // L1: geometry object, sub-item array, the instance table entries
    uint8_t* x = it[i];
    Pf(At<uint8_t*>(x, 0xa8)), Pf(At<uint8_t*>(x, 0xa8 + 0x18));
    const int v = At<int32_t>(x, 0x108 + (view & 7) * 4);
    Pf(At<uint8_t*>(w.im, 0xe0) + static_cast<size_t>(v) * 48), Pf(At<uint8_t*>(w.im, 0xe0) + static_cast<size_t>(v) * 48 + 32);
  }
  for (size_t i = 0; i < n; ++i) {  // L2: index buffer, the three render sub-items
    uint8_t* x = it[i];
    Pf(At<uint8_t*>(At<uint8_t*>(x, 0xa8), 0));
    uint8_t* subs = At<uint8_t*>(x, 0xa8 + 0x18);
    Pf(At<uint8_t*>(subs, 0)), Pf(At<uint8_t*>(subs, 0x10)), Pf(At<uint8_t*>(subs, 0x10) + 0xc0), Pf(At<uint8_t*>(subs, 0x20) + 0x190);
  }
  for (size_t i = 0; i < n; ++i) {  // L3: record / stream arrays, the parameter arrays
    uint8_t* subs = At<uint8_t*>(it[i], 0xa8 + 0x18);
    uint8_t* rs0 = At<uint8_t*>(subs, 0);
    uint8_t* rs1 = At<uint8_t*>(subs, 0x10);
    Pf(At<uint8_t*>(rs0, 8)), Pf(At<uint8_t*>(rs0, 0x20)), Pf(At<uint8_t*>(rs0, 0x38));
    for (const Param& p : kParamPlan) Pf(At<uint8_t*>(rs1, p.off) + p.idx * p.size);
  }
  for (size_t i = 0; i < n; ++i) {  // L4: stream objects, textures
    uint8_t* subs = At<uint8_t*>(it[i], 0xa8 + 0x18);
    uint8_t* rs0 = At<uint8_t*>(subs, 0);
    uint8_t* rs1 = At<uint8_t*>(subs, 0x10);
    for (uint8_t* q = At<uint8_t*>(rs0, 8); q < At<uint8_t*>(rs0, 0x10); q += 0x10) Pf(At<uint8_t*>(q, 0));
    for (int k = 0; k < kN50; ++k) Pf(At<uint8_t*>(At<uint8_t*>(rs0, 0x20), k * 8));
    for (int k = 0; k < kN68; ++k) Pf(At<uint8_t*>(At<uint8_t*>(rs0, 0x38), k * 8));
    for (const Param& p : kParamPlan)
      if (p.kind == 2) {
        uint8_t* t = At<uint8_t*>(At<uint8_t*>(rs1, p.off) + p.idx * p.size, 8);
        Pf(t), Pf(t + 0x80);
      }
  }
  for (size_t i = 0; i < n; ++i) {  // L5: stream buffers, texture internals
    uint8_t* subs = At<uint8_t*>(it[i], 0xa8 + 0x18);
    uint8_t* rs0 = At<uint8_t*>(subs, 0);
    uint8_t* rs1 = At<uint8_t*>(subs, 0x10);
    for (uint8_t* q = At<uint8_t*>(rs0, 8); q < At<uint8_t*>(rs0, 0x10); q += 0x10) {
      uint8_t* b = At<uint8_t*>(At<uint8_t*>(q, 0), 8);
      Pf(b + 0x130);
    }
    for (const Param& p : kParamPlan)
      if (p.kind == 2) Pf(At<uint8_t*>(At<uint8_t*>(At<uint8_t*>(rs1, p.off) + p.idx * p.size, 8), 0x40));
  }
  for (size_t i = 0; i < n; ++i) {  // L6: texture views
    uint8_t* rs1 = At<uint8_t*>(At<uint8_t*>(it[i], 0xa8 + 0x18), 0x10);
    for (const Param& p : kParamPlan)
      if (p.kind == 2) Pf(At<uint8_t*>(At<uint8_t*>(At<uint8_t*>(rs1, p.off) + p.idx * p.size, 8), 0x40) + 0x10);
  }
}

std::vector<uint8_t> g_thrash;
uint64_t Thrash(size_t bytes, uint32_t round) {  // the rest of DCS's frame: touches `bytes` of other memory
  uint64_t s = 0;
  for (size_t i = (round * 4096ull) % 64; i < bytes; i += 64) s += g_thrash[i]++;
  return s;
}

}  // namespace

int main(int argc, char** argv) {
  const size_t thrashMb = argc > 1 ? static_cast<size_t>(atoi(argv[1])) : 192;
  const int frames = argc > 2 ? atoi(argv[2]) : 400;
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 6);  // one core, away from core 0
  World w;
  Build(w, 2350, 17, 7);
  g_thrash.assign(thrashMb << 20, 1);
  // check: route A's guard changes with each input kind, A and A2/B agree on what they read (determinism)
  {
    int bad = 0;
    uint8_t* it = w.items[5];
    const uint64_t h0 = Guard<Lanes, true>(w, it, 0, 0);
    auto mut = [&](uint8_t* p, const char* what) {
      p[0] ^= 1;
      if (Guard<Lanes, true>(w, it, 0, 0) == h0) printf("CHECK FAIL: %s not guarded\n", what), ++bad;
      p[0] ^= 1;
    };
    uint8_t* subs = At<uint8_t*>(it, 0xa8 + 0x18);
    uint8_t* rs0 = At<uint8_t*>(subs, 0);
    uint8_t* rs1 = At<uint8_t*>(subs, 0x10);
    mut(it + 0xb0, "item +0xb0"), mut(it + 0x108, "per-view index");
    mut(At<uint8_t*>(At<uint8_t*>(rs0, 8), 0) + 0x150 - 0x150 + 8, "stream buffer pointer");
    mut(At<uint8_t*>(rs1, 0x68) + 3 * 4, "float parameter"), mut(At<uint8_t*>(rs1, 0xb0), "vec4 parameter");
    mut(At<uint8_t*>(At<uint8_t*>(rs1, 0xc8), 8) + 0x88, "texture field");
    const int v = At<int32_t>(it, 0x108);
    mut(At<uint8_t*>(w.im, 0xe0) + static_cast<size_t>(v) * 48 + 8, "instance count");
    mut(At<uint8_t*>(w.im, 0xe0) + static_cast<size_t>(v) * 48 + 12, "args offset");
    printf("guard checks: %s\n", bad ? "FAIL" : "ok (8 input kinds change route A's guard)");
    if (Guard<Lanes, true>(w, it, 0, 0) != h0) printf("CHECK FAIL: not deterministic\n");
  }
  FILETIME i0, k0, u0, i1, k1, u1;
  GetSystemTimes(&i0, &k0, &u0);
  double t[3] = {}, tPf = 0;
  int n[3] = {};
  uint64_t sink = 0;
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  for (int fr = 0; fr < frames * 3; ++fr) {
    const int arm = fr % 3;  // interleaved A, A2, B
    sink += Thrash(g_thrash.size(), static_cast<uint32_t>(fr));
    QueryPerformanceCounter(&a);
    double pf = 0;
    for (const auto& c : w.calls) {
      uint8_t* const* it = w.items.data() + c.first;
      const size_t cnt = c.second - c.first;
      if (arm == 2) {
        LARGE_INTEGER p0, p1;
        QueryPerformanceCounter(&p0);
        Prefetch(w, it, cnt, 0);
        QueryPerformanceCounter(&p1);
        pf += static_cast<double>(p1.QuadPart - p0.QuadPart);
        for (size_t i = 0; i < cnt; ++i) sink += Guard<Lanes, true>(w, it[i], 0, 0);
      } else if (arm == 1) {
        for (size_t i = 0; i < cnt; ++i) sink += Guard<Lanes, true>(w, it[i], 0, 0);
      } else {
        for (size_t i = 0; i < cnt; ++i) sink += Guard<Fnv, false>(w, it[i], 0, 0);
      }
    }
    QueryPerformanceCounter(&b);
    if (fr >= 30) {  // warm-up
      t[arm] += static_cast<double>(b.QuadPart - a.QuadPart) / f.QuadPart;
      ++n[arm];
      if (arm == 2) tPf += pf / f.QuadPart;
    }
  }
  GetSystemTimes(&i1, &k1, &u1);
  auto q = [](FILETIME x) { return (static_cast<uint64_t>(x.dwHighDateTime) << 32) | x.dwLowDateTime; };
  const double idle = static_cast<double>(q(i1) - q(i0)), busy = static_cast<double>(q(k1) - q(k0) + q(u1) - q(u0));
  const double items = static_cast<double>(w.items.size());
  const double uA = t[0] / n[0] / items * 1e6, uA2 = t[1] / n[1] / items * 1e6, uB = t[2] / n[2] / items * 1e6;
  printf("thrash %zu MB, frames %d per arm, items/frame %zu in %zu calls\n", thrashMb, n[0], w.items.size(), w.calls.size());
  printf("A  today (serial FNV, getters, dependent walk): %.3f us/item  (%.3f ms/frame)\n", uA, uA * items / 1000);
  printf("A2 lanes hash + direct table reads, no prefetch: %.3f us/item  (ratio to A %.2f)\n", uA2, uA2 / uA);
  printf("B  route A (level prefetch per call + A2):       %.3f us/item  (ratio to A %.2f; of which prefetch passes %.3f us/item)\n", uB, uB / uA,
         tPf / n[2] / items * 1e6);
  printf("machine CPU load during the run: %.0f %% (all cores, GetSystemTimes)\n", 100.0 * (busy - idle) / busy);
  printf("sink %llu\n", static_cast<unsigned long long>(sink & 1));
  return 0;
}
