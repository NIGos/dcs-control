// CPU costs of two reopened ideas, on synthetic data laid out like the real one. Neither DCS nor the GPU is used.
//
//   walk   terrain prefetch. DCS walks a view's item list: record (0x68 bytes, item at +0x58) -> item (+8 material,
//          +0x10 binder, +0x24) -> material vtable; then, deep in the item, binder -> slot table -> stream object and
//          stream table -> buffer object. Arms: the walk as it is; a hook per item that does nothing; that hook
//          prefetching the next item's chain ("one"); the same chain staged over the next four items ("staged");
//          the whole list prefetched once before the walk ("pre"). "hot" is the walk with every chain in L1: stock
//          minus hot is the stall the recorded samples show at these loads, so saved / (stock - hot) is the share an
//          arm can take from the recorded time. Each item also does other work: 10 other lines and about 300 ns.
//   guard  the G-buffer recorder's material check (gb_rec.h CheckSegmentRaw): dword loop over the guard mask, with
//          the prefetch of PayloadLean. Arms: the loop; precomputed contiguous runs; masked 16-byte compares (SSE2);
//          masked 64-byte compares (AVX-512). Every arm must give the loop's answer for a change of any single dword
//          under every mask, or the bench fails.
//
//   loop   the read-ahead as a lever would do it (terrain_ahead.h): DCS's loop over groups of records, with every check charged.
//          The loop reads each record, item and material vtable, makes a virtual call that can reject the item, reads
//          the item's later fields, then calls the material's draw (the work of "walk", its deep chain not prefetched).
//          Arms: stock; the hook in, read-ahead at 1 .. 16 items. "tenth": 9 of 10 records rejected by the virtual call;
//          "short": groups of 6 records. Rule, written before its first run: warm, the gain x 8,270 items must be
//          above 0.05 ms (6.05 ns an item) at the default lookahead, or the lever is killed.
//          The first run lost 18 ns at every lookahead, but its model was not valid: the next item's loads ran hidden
//          under the long tail of the one before, while DCS's samples show 42-62 ns an item of stall on exactly these
//          loads. Since then a drawn item ends in a fence (a d3d11 call ends in locked operations) and "hot" (the same
//          loop over 8 items that stay in L1) shows the stall the model has: the run counts only if warm is at or
//          below that range (a smaller stall than DCS's is the cautious side) and cold at or above it.
//          The second run failed that check (stall 1.5 ns warm, 10-13 cold; the read-ahead lost 4 ns): the binder chain
//          stood at the front of the draw and hid the same loads. Third and last model: the chain comes after the item's
//          other work, where DCS applies its binders. Whatever it gives is the answer; no further model.
//
// Cold: 256 MB read twice between passes. Warm: 4 MB read (out of L2, still in L3), like a later view of the same frame.
// Rules, written before the first run: an arm counts only if its median gain over stock clears the A/A arm's quartiles
// on the same line. walk is killed at a net gain of 0.05 ms or less per frame after its hook; guard survives with any
// gain. Usage: reopen_bench [masks.txt]   (lines "<hex mask of 76 dwords> <weight>")
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <immintrin.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <vector>

#include "../../src/terrain_ahead.h"

static uint64_t g_seed = 0x9e3779b97f4a7c15ull;
static uint32_t Rnd(uint32_t n) {
  g_seed ^= g_seed << 13, g_seed ^= g_seed >> 7, g_seed ^= g_seed << 17;
  return static_cast<uint32_t>((g_seed >> 16) % n);
}
static volatile uint64_t g_sink;
static double g_nsPerTick;
static inline void Pf(const void* p) { _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0); }

struct Arena {
  uint8_t* p; size_t size; std::vector<uint32_t> slot; size_t next = 0;
  explicit Arena(size_t n, uint32_t unit) : size(n) {
    p = static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!p) { printf("no memory\n"); exit(2); }
    for (uint32_t i = 0; i < n / unit; ++i) slot.push_back(i * (unit / 64));
    for (size_t i = slot.size(); i > 1; --i) std::swap(slot[i - 1], slot[Rnd(static_cast<uint32_t>(i))]);
  }
  uint8_t* Get() { return p + 64ull * slot[next++]; }
};
static std::vector<uint64_t> g_big(256u << 17, 1);
static void Evict(bool cold) {
  uint64_t s = 0;
  const size_t n = cold ? g_big.size() : (4u << 17);
  for (size_t i = 0; i < n; i += 8) s += g_big[i];
  g_sink = g_sink + s;
}
static double Q(std::vector<double> v, double q) {
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>(q * static_cast<double>(v.size() - 1) + 0.5)];
}

// ---- walk ------------------------------------------------------------------------------------------------------------
constexpr int kItems = 1700, kSlots = 3, kOther = 10;
struct Buf { void* vt; uint8_t pad[56]; };
struct Binder { void* vt; uint8_t** tab; uint8_t** tabEnd; uint64_t x; Buf*** streams; uint8_t pad[0x50]; };
struct Item { void* vt; void** mat; Binder* binder; uint64_t y; uint32_t z, bit; uint8_t pad[0x30]; };
#pragma pack(push, 1)
struct Record { uint8_t m[0x58]; Item* item; uint64_t tail; };
#pragma pack(pop)
static_assert(sizeof(Record) == 0x68);
static std::vector<Record> g_rec, g_hotRec;
static std::vector<uint64_t*> g_other;

__declspec(noinline) static uint64_t ItemWork(Item* it, int k) {
  uint64_t s = it->bit + reinterpret_cast<uint64_t>(*it->mat);  // the material's vtable pointer
  _ReadWriteBarrier();
  uint64_t h = s | 1;
  for (int i = 0; i < kOther; ++i) h = h * 0x9e3779b97f4a7c15ull + *g_other[static_cast<size_t>(k) * kOther + i];
  for (int i = 0; i < 240; ++i) h = (h ^ (h >> 29)) * 0xbf58476d1ce4e5b9ull;  // a dependent chain, as DCS's calls are
  Binder* b = it->binder + (h == 0);
  uint8_t** tab = b->tab;
  for (int i = 0; i < kSlots; ++i) s += *reinterpret_cast<uint64_t*>(tab[2 * i] + 8);
  Buf*** st = b->streams;
  for (int i = 0; i < kSlots; ++i) s += reinterpret_cast<uint64_t>((*st[i])->vt);
  return s + h;
}
static inline void Chain(const Item* it) {  // everything the item will load, reading the pointers on the way
  Pf(*reinterpret_cast<void* const*>(&it->mat));
  const Binder* b = it->binder;
  uint8_t** tab = b->tab;
  Buf*** st = b->streams;
  for (int i = 0; i < kSlots; ++i) Pf(tab[2 * i] + 8), Pf(*st[i]);
}
static const Record* g_list; static int g_at;
typedef uint64_t (*ItemFn)(Item*, int);
__declspec(noinline) static uint64_t HookNone(Item* it, int k) { ++g_at; return ItemWork(it, k); }
__declspec(noinline) static uint64_t HookOne(Item* it, int k) {
  const int n = ++g_at;
  if (n < kItems) Chain(g_list[n].item);
  return ItemWork(it, k);
}
__declspec(noinline) static uint64_t HookStaged(Item* it, int k) {
  const int n = g_at++;
  if (n + 5 < kItems) {
    const Record* r = g_list + n;
    Pf(&r[5].item), Pf(r[4].item);
    const Item* a = r[3].item;
    Pf(a->mat), Pf(a->binder);
    const Binder* b = r[2].item->binder;
    Pf(b->tab), Pf(b->streams);
    b = r[1].item->binder;
    for (int i = 0; i < kSlots; ++i) Pf(b->tab[2 * i] + 8), Pf(b->streams[i]);
    b = r[0].item->binder;
    for (int i = 0; i < kSlots; ++i) Pf(*b->streams[i]);
  }
  return ItemWork(it, k);
}
static void PreWalk(const Record* r) {
  constexpr int D = 8;
  for (int n = -4 * D; n < kItems; ++n) {
    if (n + 4 * D < kItems) Pf(r[n + 4 * D].item);
    if (n + 3 * D >= 0 && n + 3 * D < kItems) Pf(r[n + 3 * D].item->mat), Pf(r[n + 3 * D].item->binder);
    if (n + 2 * D >= 0 && n + 2 * D < kItems) { const Binder* b = r[n + 2 * D].item->binder; Pf(b->tab), Pf(b->streams); }
    if (n + D >= 0 && n + D < kItems) {
      const Binder* b = r[n + D].item->binder;
      for (int i = 0; i < kSlots; ++i) Pf(b->tab[2 * i] + 8), Pf(b->streams[i]);
    }
    if (n >= 0) { const Binder* b = r[n].item->binder; for (int i = 0; i < kSlots; ++i) Pf(*b->streams[i]); }
  }
}
static double Walk(const std::vector<Record>& rec, ItemFn volatile fn, bool pre) {
  const uint64_t t0 = __rdtsc();
  g_list = rec.data(), g_at = 0;
  if (pre) PreWalk(g_list);
  uint64_t s = 0;
  for (int k = 0; k < kItems; ++k) s += fn(g_list[k].item, k);
  const uint64_t t1 = __rdtsc();
  g_sink = g_sink + s;
  return static_cast<double>(t1 - t0) * g_nsPerTick / kItems;
}

// ---- loop ------------------------------------------------------------------------------------------------------------
constexpr size_t kItemBytes = 0x180;
typedef bool (*WantFn)(void* mat, uint64_t mask);
typedef void (*DrawFn)(void* mat, void* item, void* ctx, void* r);
static void* g_vt[9];
static tahead::Cursor g_cur;
static tahead::Stats g_st;
static volatile bool g_hookOn = true;
static DWORD g_owner;
static size_t g_ahead;
static uint64_t g_sum;
static int g_serial;
static std::vector<const Binder*> g_binders;
static bool Want(void* mat, uint64_t mask) { return (static_cast<uint64_t*>(mat)[1] & mask) != 0; }
// The work of one item behind its first lines: as ItemWork, with the binder from a list of its own.
__declspec(noinline) static void Draw(void* mat, void* item, void*, void*) {
  const int k = g_serial++ % kItems;
  uint64_t h = reinterpret_cast<uint64_t>(mat) | 1;
  (void)item;
  for (int i = 0; i < kOther; ++i) h = h * 0x9e3779b97f4a7c15ull + *g_other[static_cast<size_t>(k) * kOther + i];
  for (int i = 0; i < 240; ++i) h = (h ^ (h >> 29)) * 0xbf58476d1ce4e5b9ull;
  const Binder* b = g_binders[k] + (h == 0);
  for (int i = 0; i < kSlots; ++i) h += *reinterpret_cast<uint64_t*>(b->tab[2 * i] + 8);
  for (int i = 0; i < kSlots; ++i) h += reinterpret_cast<uint64_t>((*b->streams[i])->vt);
  g_sum += h;
  _mm_lfence();
}
__declspec(noinline) static void DrawHook(void* mat, void* item, void* ctx, void* r) {
  if (g_hookOn && GetCurrentThreadId() == g_owner) tahead::Step(g_cur, item, ctx, g_ahead, g_st);
  Draw(mat, item, ctx, r);
}
struct Group { uint8_t head[0x20]; const uint8_t *b, *e; uint64_t tail; };
static_assert(sizeof(Group) == tahead::kGroupSize);
struct Rend { uint8_t head[0x10]; const Group *b, *e; std::vector<Group> groups; std::vector<uint8_t> recs; int drawn = 0; };
__declspec(noinline) static void Loop(const Rend& r, const uint8_t* ctx, uint64_t mask) {  // TerrainRenderable::render's
  for (size_t g = 0; g < static_cast<size_t>(r.e - r.b); ++g) {
    const uint8_t* skip = tahead::Rd<const uint8_t*>(ctx, tahead::kCtxSkip);
    if (skip && g < tahead::kSkipGroups && skip[g]) continue;
    for (int i = 0; i < static_cast<int>((r.b[g].e - r.b[g].b) / 0x68); ++i) {
      uint8_t* it = tahead::Rd<uint8_t*>(r.b[g].b + static_cast<size_t>(i) * 0x68, 0x58);
      if (!it) continue;
      void* mat = tahead::Rd<void*>(it, 8);
      void** vt = *static_cast<void***>(mat);
      if (!reinterpret_cast<WantFn>(vt[7])(mat, mask)) continue;
      if (tahead::Rd<uint32_t>(it, 0x24) > 31 || it[0xa0] > 1) continue;
      reinterpret_cast<DrawFn>(vt[8])(mat, it, const_cast<uint8_t*>(ctx), const_cast<Rend*>(&r));
    }
  }
}
static double LoopRun(const Rend& r, size_t ahead) {  // 0: hook out; 1..: in
  static uint8_t ctx[0x400];
  g_vt[7] = reinterpret_cast<void*>(&Want), g_vt[8] = ahead ? reinterpret_cast<void*>(&DrawHook) : reinterpret_cast<void*>(&Draw);
  g_serial = 0, g_sum = 0;
  const uint64_t t0 = __rdtsc();
  if (ahead) g_owner = GetCurrentThreadId(), g_ahead = ahead, tahead::Begin(g_cur, &r);
  Loop(r, ctx, 2);
  if (ahead) g_cur.self = nullptr;
  const uint64_t t1 = __rdtsc();
  g_sink = g_sink + g_sum;
  return static_cast<double>(t1 - t0) * g_nsPerTick / r.drawn;
}

// ---- guard -----------------------------------------------------------------------------------------------------------
constexpr uint32_t kMats = 600, kDw = 76, kCbOff = 0x90;
struct Run { uint16_t off, len; };
struct MatRec {  // the recorder's record: the guard in its second line, then DCS's block as read by the job
  uint8_t* mat; uint8_t a[0x58];
  uint64_t guard[2]; uint32_t runN; Run run[16]; uint8_t cb[kDw * 4];
};
static std::vector<MatRec> g_mat; static std::vector<uint32_t> g_order;
static void SetMask(MatRec& m, uint64_t lo, uint64_t hi) {
  m.guard[0] = lo, m.guard[1] = hi, m.runN = 0;
  for (uint32_t d = 0; d < kDw; ++d) {
    if (!(m.guard[d >> 6] >> (d & 63) & 1)) continue;
    if (m.runN && m.run[m.runN - 1].off + m.run[m.runN - 1].len == static_cast<int>(d * 4)) m.run[m.runN - 1].len += 4;
    else if (m.runN < 16) m.run[m.runN++] = {static_cast<uint16_t>(d * 4), 4};
    else { printf("more than 16 runs\n"); exit(2); }
  }
}
static inline bool EqLoop(const MatRec& m) {
  for (uint32_t w = 0; w < 2; ++w)
    for (uint64_t bits = m.guard[w]; bits; bits &= bits - 1) {
      unsigned long b;
      _BitScanForward64(&b, bits);
      const uint32_t off = (w * 64 + b) * 4;
      if (memcmp(m.mat + kCbOff + off, m.cb + off, 4)) return false;
    }
  return true;
}
static inline bool EqRuns(const MatRec& m) {
  for (uint32_t i = 0; i < m.runN; ++i) {
    const uint8_t *a = m.mat + kCbOff + m.run[i].off, *b = m.cb + m.run[i].off;
    uint32_t n = m.run[i].len;
    for (; n >= 8; n -= 8, a += 8, b += 8)
      if (*reinterpret_cast<const uint64_t*>(a) != *reinterpret_cast<const uint64_t*>(b)) return false;
    if (n && *reinterpret_cast<const uint32_t*>(a) != *reinterpret_cast<const uint32_t*>(b)) return false;
  }
  return true;
}
static inline bool EqSse(const MatRec& m) {
  for (uint32_t w = 0; w < 2; ++w)
    for (uint64_t bits = m.guard[w]; bits;) {
      unsigned long b;
      _BitScanForward64(&b, bits);
      b &= ~3u;
      const uint32_t want = static_cast<uint32_t>(bits >> b) & 15u, off = (w * 64 + b) * 4;
      bits &= ~(15ull << b);
      const __m128i e = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(m.mat + kCbOff + off)),
                                        _mm_loadu_si128(reinterpret_cast<const __m128i*>(m.cb + off)));
      if (want & ~static_cast<uint32_t>(_mm_movemask_ps(_mm_castsi128_ps(e)))) return false;
    }
  return true;
}
static inline bool Eq512(const MatRec& m) {
  for (uint32_t g = 0; g < 5; ++g) {
    const __mmask16 k = static_cast<__mmask16>(m.guard[g / 4] >> (g % 4 * 16));
    if (!k) continue;
    if (_mm512_mask_cmpneq_epi32_mask(k, _mm512_maskz_loadu_epi32(k, m.mat + kCbOff + g * 64),
                                      _mm512_maskz_loadu_epi32(k, m.cb + g * 64)))
      return false;
  }
  return true;
}
template <bool (*Eq)(const MatRec&)>
__declspec(noinline) static double Guard() {
  const uint64_t t0 = __rdtsc();
  uint32_t ok = 0;
  for (uint32_t k = 0; k < kMats; ++k) {  // the prefetch of PayloadLean: record 8 ahead, guarded lines 4 ahead
    if (k + 8 < kMats) { const MatRec* r = &g_mat[g_order[k + 8]]; Pf(r), Pf(&r->guard[0]); }
    if (k + 4 < kMats) {
      const MatRec& r = g_mat[g_order[k + 4]];
      for (uint32_t g = 0; g < 5; ++g)
        if (r.guard[g / 4] >> (g % 4 * 16) & 0xffff) Pf(r.mat + kCbOff + g * 64), Pf(r.cb + g * 64);
    }
    if (!Eq(g_mat[g_order[k]])) break;
    ++ok;
  }
  const uint64_t t1 = __rdtsc();
  if (ok != kMats) { printf("guard: unexpected difference\n"); exit(1); }
  return static_cast<double>(t1 - t0) * g_nsPerTick / kMats;
}

struct Arm { const char* name; std::function<double()> run; };
// arms[0] is stock; "A/A" is stock again. Random order (an arm is not always behind the same one); gains are paired within a round.
static void Table(const char* title, bool cold, const std::vector<Arm>& arms, int rounds) {
  const size_t n = arms.size();
  std::vector<std::vector<double>> v(n), d(n);
  std::vector<size_t> order(n);
  for (size_t k = 0; k < n; ++k) order[k] = k;
  for (int r = -2; r < rounds; ++r) {
    std::vector<double> t(n);
    for (size_t k = n; k > 1; --k) std::swap(order[k - 1], order[Rnd(static_cast<uint32_t>(k))]);
    for (size_t k = 0; k < n; ++k) {
      const size_t a = order[k];
      Evict(cold);
      if (cold) Evict(true);
      t[a] = arms[a].run();
    }
    if (r < 0) continue;
    for (size_t a = 0; a < n; ++a) v[a].push_back(t[a]), d[a].push_back(t[0] - t[a]);
  }
  printf("%s, %s (ns each, gain over stock: median [quartiles])\n", title, cold ? "cold" : "warm");
  for (size_t a = 0; a < n; ++a)
    printf("  %-8s %8.1f   gain %+7.1f [%+.1f, %+.1f]\n", arms[a].name, Q(v[a], .5), Q(d[a], .5), Q(d[a], .25), Q(d[a], .75));
}

int main(int argc, char** argv) {
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  { LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); const uint64_t t0 = __rdtsc(); Sleep(200);
    QueryPerformanceCounter(&b); g_nsPerTick = double(b.QuadPart - a.QuadPart) * 1e9 / double(f.QuadPart) / double(__rdtsc() - t0); }
  int info[4]; __cpuidex(info, 7, 0);
  const bool z = (info[1] >> 16 & 1) && (_xgetbv(0) & 0xe6) == 0xe6;

  Arena lines(64u << 20, 128), blocks(64u << 20, 1024);
  auto make = [&](std::vector<Record>& rec, int distinct) {
    std::vector<Item*> items;
    for (int k = 0; k < distinct; ++k) {
      Item* it = reinterpret_cast<Item*>(lines.Get());
      Binder* b = reinterpret_cast<Binder*>(blocks.Get());
      it->mat = reinterpret_cast<void**>(lines.Get()), *it->mat = &g_nsPerTick, it->binder = b, it->bit = 3;
      b->tab = reinterpret_cast<uint8_t**>(lines.Get()), b->streams = reinterpret_cast<Buf***>(lines.Get());
      for (int i = 0; i < kSlots; ++i) {
        b->tab[2 * i] = lines.Get();
        b->streams[i] = reinterpret_cast<Buf**>(lines.Get());
        *b->streams[i] = reinterpret_cast<Buf*>(lines.Get());
      }
      items.push_back(it);
    }
    rec.resize(kItems);
    for (int k = 0; k < kItems; ++k) rec[k].item = items[k % distinct];
  };
  make(g_rec, kItems), make(g_hotRec, 1);
  for (int i = 0; i < kItems * kOther; ++i) g_other.push_back(reinterpret_cast<uint64_t*>(lines.p + 64ull * Rnd(1u << 20)));
  const std::vector<Arm> walk = {
      {"stock", [] { return Walk(g_rec, &ItemWork, false); }},    {"A/A", [] { return Walk(g_rec, &ItemWork, false); }},
      {"hot", [] { return Walk(g_hotRec, &ItemWork, false); }},   {"hook", [] { return Walk(g_rec, &HookNone, false); }},
      {"one", [] { return Walk(g_rec, &HookOne, false); }},       {"staged", [] { return Walk(g_rec, &HookStaged, false); }},
      {"pre", [] { return Walk(g_rec, &ItemWork, true); }}};
  for (bool cold : {true, false}) Table("walk, per item", cold, walk, 101);

  Arena items(64u << 20, kItemBytes / 64 * 64);
  for (const Record& q : g_rec) g_binders.push_back(q.item->binder);
  auto makeLoop = [&](Rend& r, int perGroup, int oneIn, int distinct = 1 << 30) {
    std::vector<uint8_t*> made;
    const int n = kItems * (oneIn > 1 ? 2 : 1);
    r.recs.assign(static_cast<size_t>(n) * 0x68, 0);
    for (int k = 0; k < n; ++k) {
      if (k >= distinct) {
        memcpy(&r.recs[static_cast<size_t>(k) * 0x68 + 0x58], &made[static_cast<size_t>(k % distinct)], 8), ++r.drawn;
        continue;
      }
      uint8_t* it = items.Get() + 16;  // DCS's heap gives 16-byte alignment, not a line
      made.push_back(it);
      uint64_t* mat = reinterpret_cast<uint64_t*>(lines.Get());
      const bool want = k % oneIn == 0;
      mat[0] = reinterpret_cast<uint64_t>(g_vt), mat[1] = want ? 3 : 1;
      memcpy(it + 8, &mat, 8), it[0x24] = 3;
      memcpy(&r.recs[static_cast<size_t>(k) * 0x68 + 0x58], &it, 8);
      r.drawn += want;
    }
    for (int k = 0; k < n; k += perGroup)
      r.groups.push_back({{}, &r.recs[static_cast<size_t>(k) * 0x68], r.recs.data() + static_cast<size_t>(std::min(n, k + perGroup)) * 0x68, 0});
    r.b = r.groups.data(), r.e = r.b + r.groups.size();
  };
  static Rend full, tenth, shortG, hot;
  makeLoop(hot, kItems, 1, 8);
  makeLoop(full, kItems, 1), makeLoop(tenth, 2 * kItems, 10), makeLoop(shortG, 6, 1);
  for (auto& c : {std::pair<const char*, const Rend*>{"loop, per drawn item", &full}, {"loop, a tenth drawn", &tenth}, {"loop, groups of 6", &shortG}}) {
    const Rend* r = c.second;
    std::vector<Arm> arms = {{"stock", [r] { return LoopRun(*r, 0); }}, {"A/A", [r] { return LoopRun(*r, 0); }}};
    if (r != &tenth) arms.push_back({"hot", [] { return LoopRun(hot, 0); }});
    static const char* names[] = {"2", "3", "4", "6", "8", "16"};
    for (const char* a : names) arms.push_back({a, [r, a] { return LoopRun(*r, static_cast<size_t>(atoi(a))); }});
    for (bool cold : {true, false}) Table(c.first, cold, arms, 101);
  }
  printf("loop: %llu steps, %llu items asked for, position lost %llu times\n", g_st.steps, g_st.hinted, g_st.lost);

  struct W { uint64_t lo, hi; uint32_t w; };
  std::vector<W> masks;
  if (argc > 1) {
    FILE* f = nullptr; char h[64]; unsigned w;
    if (fopen_s(&f, argv[1], "r")) { printf("no %s\n", argv[1]); return 2; }
    while (fscanf_s(f, "%63s %u", h, 64u, &w) == 2) {
      const size_t n = strlen(h);
      uint64_t hi = 0, lo = 0;
      for (size_t i = 0; i < n; ++i) { hi = hi << 4 | lo >> 60; char c[2] = {h[i], 0}; lo = lo << 4 | strtoull(c, nullptr, 16); }
      masks.push_back({lo, hi, w});
    }
    fclose(f);
  } else masks.push_back({0x3816040000000000ull, 0x30ull, 1});
  uint64_t total = 0;
  for (auto& m : masks) total += m.w;
  g_mat.resize(kMats);
  double dw = 0, runs = 0;
  for (uint32_t i = 0; i < kMats; ++i) {
    MatRec& m = g_mat[i];
    m.mat = blocks.Get();
    for (uint32_t b = 0; b < kDw * 4; ++b) m.mat[kCbOff + b] = m.cb[b] = static_cast<uint8_t>(Rnd(256));
    uint64_t at = (static_cast<uint64_t>(Rnd(1u << 30)) << 20 | Rnd(1u << 20)) % total;
    size_t k = 0;
    while (at >= masks[k].w) at -= masks[k].w, ++k;
    SetMask(m, masks[k].lo, masks[k].hi);
    dw += double(__popcnt64(m.guard[0]) + __popcnt64(m.guard[1])), runs += m.runN;
    g_order.push_back(i);
  }
  for (size_t i = kMats; i > 1; --i) std::swap(g_order[i - 1], g_order[Rnd(static_cast<uint32_t>(i))]);
  // Exactness: every mask of the list and 2,000 random ones, every single dword changed in each of 3 ways.
  uint64_t cases = 0, bad = 0;
  MatRec t = g_mat[0];
  for (size_t q = 0; q < masks.size() + 2000; ++q) {
    if (q < masks.size()) SetMask(t, masks[q].lo, masks[q].hi);
    else {
      uint64_t lo = 0, hi = 0;
      for (int r = 0; r < 12; ++r) {
        const uint32_t s = Rnd(kDw), e = std::min(kDw, s + 1 + Rnd(6));
        for (uint32_t d = s; d < e; ++d) (d < 64 ? lo : hi) |= 1ull << (d & 63);
      }
      SetMask(t, lo, hi);
    }
    for (uint32_t d = 0; d <= kDw; ++d)
      for (uint32_t x : {1u, 0x80000000u, 0x00010000u}) {
        uint32_t keep = 0, now;
        if (d < kDw) memcpy(&keep, t.cb + d * 4, 4), now = keep ^ x, memcpy(t.cb + d * 4, &now, 4);
        const bool want = EqLoop(t);
        bad += want != EqRuns(t), bad += want != EqSse(t);
        if (z) bad += want != Eq512(t);
        ++cases;
        if (d < kDw) memcpy(t.cb + d * 4, &keep, 4);
      }
  }
  printf("guard: %zu masks, %.1f dwords in %.1f runs per material; %llu single changes, %llu different answers\n",
         masks.size(), dw / kMats, runs / kMats, cases, bad);
  if (bad) return 1;
  std::vector<Arm> guard = {{"stock", &Guard<EqLoop>}, {"A/A", &Guard<EqLoop>}, {"runs", &Guard<EqRuns>}, {"sse", &Guard<EqSse>}};
  if (z) guard.push_back({"avx512", &Guard<Eq512>});
  for (bool cold : {true, false}) Table("guard, per material", cold, guard, 101);
  return 0;
}
