// srv_tail_trim.h Update() alone: the shipped scalar scan against grouped compares, at the span lengths recorded in
// flight (dev/srv-glass, 2026-12-14). Built by hand, no DCS, no GPU; not part of the suite:
//   scripts\msvc.cmd cl /nologo /W4 /O2 /EHsc /std:c++17 /DNOMINMAX native\dcsqvcull\test\srv_update_bench.cpp
//   srv_update_bench.exe check     exactness only (cache bytes, count, range against the scalar)
//   srv_update_bench.exe [rounds]  exactness, then the cost per frame (default 3 rounds, the spread is printed)
//
// Workload: the two-way histogram [passed span][changed span] of the srv span counter, run 20261211-0405 (23,025 calls
// a frame; run 20261214-0612 gives the same within 3 %), the recorded share of changed slots inside the span and the
// recorded number of shrinking calls. Not recorded, so an ASSUMPTION: the length of the identical prefix, i.e. the
// count itself. The bench runs several minimum counts (kMinCounts) and prints each.
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

struct Range {
  uint32_t first, end, stockEnd;
};
using UpdateFn = Range (*)(void**, uint32_t*, uint32_t, void* const*);

// srv_tail_trim.h Update() as shipped until 2026-12-15, verbatim (TwoEnds below replaced it).
__declspec(noinline) Range Scalar(void** cache, uint32_t* countSlot, uint32_t count, void* const* views) {
  const uint32_t old = *countSlot;
  uint32_t i = 0;
  while (i < count && cache[i] == views[i]) ++i;
  const uint32_t first = i;
  uint32_t end = first;
  for (; i < count; ++i) {
    void* const v = views[i];
    if (cache[i] != v) {
      cache[i] = v;
      end = i + 1;
    }
  }
  if (old > count) {
    memset(cache + count, 0, (old - count) * sizeof(void*));
    end = old;
  }
  *countSlot = count;
  return {first, end, count > old ? count : old};
}

inline Range Finish(void** cache, uint32_t* countSlot, uint32_t count, uint32_t old, uint32_t first, uint32_t end) {
  if (old > count) {
    memset(cache + count, 0, (old - count) * sizeof(void*));
    end = old;
  }
  *countSlot = count;
  return {first, end, count > old ? count : old};
}

// Prefix forwards, tail backwards, the slots between copied without a compare (equal ones are written with their own
// value: the same bytes). One slot at a time.
__declspec(noinline) Range TwoEnds(void** cache, uint32_t* countSlot, uint32_t count, void* const* views) {
  const uint32_t old = *countSlot;
  uint32_t i = 0;
  while (i < count && cache[i] == views[i]) ++i;
  uint32_t e = count;
  while (e > i && cache[e - 1] == views[e - 1]) --e;
  for (uint32_t k = i; k < e; ++k) cache[k] = views[k];
  return Finish(cache, countSlot, count, old, i, e);
}

// Two slots (16 bytes) are equal: bit 0 / bit 1 of the result set when slot 0 / 1 differs. SSE2 is the x64 baseline.
inline uint32_t Diff2(void* const* a, void* const* b) {
  const __m128i eq = _mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)),
                                     _mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
  const uint32_t m = static_cast<uint32_t>(_mm_movemask_ps(_mm_castsi128_ps(eq))) ^ 15u;  // a 32-bit half differs
  return ((m & 3u) ? 1u : 0u) | ((m & 12u) ? 2u : 0u);
}

// SSE2: the same two-ended scan, two slots at a time.
__declspec(noinline) Range Sse2(void** cache, uint32_t* countSlot, uint32_t count, void* const* views) {
  const uint32_t old = *countSlot;
  uint32_t i = 0;
  while (i + 2 <= count) {
    const uint32_t d = Diff2(cache + i, views + i);
    if (d) {
      i += (d & 1u) ? 0u : 1u;
      goto differs;
    }
    i += 2;
  }
  if (i < count && cache[i] == views[i]) ++i;
  if (i == count) return Finish(cache, countSlot, count, old, i, i);
differs:
  uint32_t e = count;
  while (e >= i + 2) {
    const uint32_t d = Diff2(cache + e - 2, views + e - 2);
    if (d) {
      e -= (d & 2u) ? 0u : 1u;
      break;
    }
    e -= 2;
  }
  uint32_t k = i;
  for (; k + 2 <= e; k += 2)
    _mm_storeu_si128(reinterpret_cast<__m128i*>(cache + k), _mm_loadu_si128(reinterpret_cast<const __m128i*>(views + k)));
  if (k < e) cache[k] = views[k];
  return Finish(cache, countSlot, count, old, i, e);
}

// SSE2 without a data-dependent loop exit: the difference bits of every slot first (the loop runs count / 2 times),
// first and last from the bits. The fewest mispredicted branches of the SSE2 forms, at the price of no early out.
__declspec(noinline) Range Sse2Bits(void** cache, uint32_t* countSlot, uint32_t count, void* const* views) {
  const uint32_t old = *countSlot;
  if (count > 64) return Scalar(cache, countSlot, count, views);
  uint64_t bits = 0;
  uint32_t i = 0;
  for (; i + 2 <= count; i += 2) bits |= static_cast<uint64_t>(Diff2(cache + i, views + i)) << i;
  if (i < count) bits |= static_cast<uint64_t>(cache[i] != views[i]) << i;
  if (!bits) return Finish(cache, countSlot, count, old, count, count);
  unsigned long f, l;
  _BitScanForward64(&f, bits);
  _BitScanReverse64(&l, bits);
  for (uint32_t k = f; k <= l; ++k) cache[k] = views[k];
  return Finish(cache, countSlot, count, old, f, l + 1);
}

// AVX2, four slots at a time: a ceiling only. The payload is built without /arch:AVX2 and checks no CPU flag.
__declspec(noinline) Range Avx2Ceiling(void** cache, uint32_t* countSlot, uint32_t count, void* const* views) {
  const uint32_t old = *countSlot;
  if (count > 64) return Scalar(cache, countSlot, count, views);
  uint64_t bits = 0;
  uint32_t i = 0;
  for (; i + 4 <= count; i += 4) {
    const __m256i eq = _mm256_cmpeq_epi64(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(cache + i)),
                                          _mm256_loadu_si256(reinterpret_cast<const __m256i*>(views + i)));
    bits |= static_cast<uint64_t>(static_cast<uint32_t>(_mm256_movemask_pd(_mm256_castsi256_pd(eq))) ^ 15u) << i;
  }
  _mm256_zeroupper();
  for (; i < count; ++i) bits |= static_cast<uint64_t>(cache[i] != views[i]) << i;
  if (!bits) return Finish(cache, countSlot, count, old, count, count);
  unsigned long f, l;
  _BitScanForward64(&f, bits);
  _BitScanReverse64(&l, bits);
  for (uint32_t k = f; k <= l; ++k) cache[k] = views[k];
  return Finish(cache, countSlot, count, old, f, l + 1);
}

// The call itself with nothing to scan: the floor no variant can go below.
__declspec(noinline) Range Empty(void**, uint32_t* countSlot, uint32_t count, void* const*) {
  const uint32_t old = *countSlot;
  *countSlot = count;
  return {count, count, count > old ? count : old};
}

struct Variant {
  const char* name;
  UpdateFn fn;
  bool exact;
};
const Variant kVariants[] = {{"scalar (shipped)", &Scalar, true},   {"two ends, scalar", &TwoEnds, true},
                             {"SSE2 pairs", &Sse2, true},           {"SSE2 difference bits", &Sse2Bits, true},
                             {"AVX2 bits (ceiling)", &Avx2Ceiling, true}, {"call only (floor)", &Empty, false}};
constexpr int kN = static_cast<int>(sizeof(kVariants) / sizeof(kVariants[0]));

uint64_t g_rng = 0x9e3779b97f4a7c15ull;
uint32_t Rand() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
  return static_cast<uint32_t>(g_rng >> 11);
}
void* V(uint32_t i) { return i ? reinterpret_cast<void*>(0x20000000000ull + 0x140ull * i) : nullptr; }

bool g_avx2 = false;

// ---------------------------------------------------------------------------------------------------------------------
// Exactness: every difference pattern of up to 10 slots with every old count, at both 16-byte alignments, then random
// calls up to 128 slots, values that differ in one half only. The whole 130-slot arena (guards too), the count and the
// range are compared with the scalar.
// ---------------------------------------------------------------------------------------------------------------------
bool Same(UpdateFn fn, const void* const* cache0, uint32_t old, uint32_t count, void* const* views, int align) {
  alignas(32) void* a[136];
  alignas(32) void* b[136];
  for (int i = 0; i < 136; ++i) a[i] = b[i] = reinterpret_cast<void*>(0xDEADull + i);
  memcpy(a + 2 + align, cache0, 128 * 8);
  memcpy(b + 2 + align, cache0, 128 * 8);
  uint32_t ca = old, cb = old;
  const Range x = Scalar(a + 2 + align, &ca, count, views), y = fn(b + 2 + align, &cb, count, views);
  return ca == cb && x.first == y.first && x.end == y.end && x.stockEnd == y.stockEnd && memcmp(a, b, sizeof(a)) == 0;
}
int Exactness() {
  int bad = 0;
  for (int vi = 1; vi < kN; ++vi) {
    if (!kVariants[vi].exact || (kVariants[vi].fn == &Avx2Ceiling && !g_avx2)) continue;
    uint64_t n = 0, diff = 0;
    void* cache[128] = {};
    void* viewsBuf[131];
    for (int av = 0; av < 2; ++av)
      for (uint32_t count = 0; count <= 10; ++count)
        for (uint32_t old = 0; old <= 12; ++old)
          for (uint32_t pat = 0; pat < (1u << count); ++pat) {
            void** views = viewsBuf + av;
            for (uint32_t i = 0; i < 128; ++i) cache[i] = i < old ? V(i + 1) : nullptr;
            for (uint32_t i = 0; i < count; ++i) views[i] = (pat >> i & 1u) ? V(100 + i) : cache[i];
            for (int al = 0; al < 2; ++al) diff += !Same(kVariants[vi].fn, cache, old, count, views, al), ++n;
          }
    for (int k = 0; k < 2000000; ++k) {
      const uint32_t old = Rand() % 4 ? Rand() % 24 : Rand() % 129, count = Rand() % 4 ? Rand() % 24 : Rand() % 129;
      void** views = viewsBuf + (Rand() & 1u);
      for (uint32_t i = 0; i < 128; ++i) cache[i] = i < old && Rand() % 8 ? V(Rand() % 5) : nullptr;
      for (uint32_t i = 0; i < count; ++i) views[i] = cache[i];
      for (uint32_t c = Rand() % 5; c && count; --c) {
        const uint32_t i = Rand() % count;
        const uint64_t v = reinterpret_cast<uint64_t>(views[i]);
        // another view, null, or the same value with only its low / high half changed
        views[i] = reinterpret_cast<void*>(Rand() % 3 == 0 ? 0ull : Rand() % 2 ? v ^ 0x40ull : v ^ 0x100000000ull);
      }
      diff += !Same(kVariants[vi].fn, cache, old, count, views, static_cast<int>(Rand() & 1u)), ++n;
    }
    printf("  exactness, %-20s %llu calls, %llu different\n", kVariants[vi].name, n, diff);
    bad += diff != 0;
  }
  return bad;
}

// ---------------------------------------------------------------------------------------------------------------------
// The recorded workload
// ---------------------------------------------------------------------------------------------------------------------
struct Cell {
  uint32_t pLo, pHi, sLo, sHi;  // passed span, changed span (inclusive)
  double calls;                 // per frame
};
const Cell kHist[] = {
    {0, 0, 0, 0, 7930.2},  {1, 1, 0, 0, 39.6},     {1, 1, 1, 1, 2643.4},  {2, 2, 0, 0, 17.1},     {2, 2, 1, 1, 43.8},
    {2, 2, 2, 2, 698.5},   {3, 3, 0, 0, 4.7},      {3, 3, 1, 1, 61.7},    {3, 3, 2, 2, 126.4},    {3, 3, 3, 3, 660.8},
    {4, 4, 0, 0, 5.6},     {4, 4, 1, 1, 29.0},     {4, 4, 2, 2, 17.0},    {4, 4, 4, 4, 422.2},    {5, 8, 0, 0, 12.0},
    {5, 8, 1, 1, 4979.4},  {5, 8, 2, 2, 847.2},    {5, 8, 3, 3, 1279.5},  {5, 8, 4, 4, 114.0},    {5, 8, 5, 8, 2252.7},
    {9, 16, 1, 1, 6.1},    {9, 16, 3, 3, 1.9},     {9, 16, 5, 8, 13.0},   {9, 16, 9, 16, 819.0}};
struct Call {
  uint32_t stage, count, at;  // views = pool + at
};
struct Frame {
  std::vector<Call> calls;
  std::vector<void*> pool;
  double passed = 0, span = 0, changed = 0, shrinks = 0, scanned = 0;
};
// One frame: the histogram's calls in random order (runLen 1) or in runs of similar calls (runLen > 1: a branch
// predictor's easier case; the true order was not recorded), on two stages as recorded (VS and PS, half each).
Frame MakeFrame(uint32_t minCount, uint32_t runLen) {
  Frame f;
  std::vector<uint32_t> order;
  for (uint32_t c = 0; c < sizeof(kHist) / sizeof(kHist[0]); ++c)
    for (uint32_t k = static_cast<uint32_t>(kHist[c].calls + 0.5); k >= 1; k -= std::min(k, runLen)) order.push_back(c | std::min(k, runLen) << 8);
  for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[Rand() % i]);
  void* cache[2][128] = {};
  uint32_t cnt[2] = {}, serial = 1;
  for (uint32_t o : order)
    for (uint32_t n = o >> 8; n; --n) {
      const Cell& h = kHist[o & 255u];
      const uint32_t s = Rand() & 1u;
      uint32_t passed = h.pLo + Rand() % (h.pHi - h.pLo + 1);
      uint32_t span = std::min(passed, h.sLo + Rand() % (h.sHi - h.sLo + 1));
      // The count stays while it can hold the span (the prefix is then count - passed); a call that only drops slots
      // (the recorded 1,238 shrinks a frame) is made of the cells whose changed span is the whole passed span.
      uint32_t old = cnt[s], count = std::max({old, passed, minCount});
      const bool shrink = passed && span == passed && old > passed && old >= minCount + passed / 2 && Rand() % 100 < 22;
      uint32_t first = count - passed;
      if (shrink) count = old - (passed + 1) / 2, first = old - passed;
      const uint32_t at = static_cast<uint32_t>(f.pool.size());
      for (uint32_t i = 0; i < count; ++i) {
        void* v = cache[s][i];
        // 31,940 of the 41,647 slots in changed spans differ: both ends, and 60 % of those between.
        if (i >= first && i < first + span && (i == first || i == first + span - 1 || Rand() % 100 < 60)) v = V(serial++ % 60000 + 1);
        f.pool.push_back(v);
      }
      if (f.pool.size() & 1 && Rand() & 1u) f.pool.push_back(nullptr);  // both alignments
      f.calls.push_back({s, count, at});
      const Range r = Scalar(cache[s], &cnt[s], count, f.pool.data() + at);
      f.passed += r.stockEnd > r.first ? r.stockEnd - r.first : 0, f.span += r.end - r.first;
      f.shrinks += old > count, f.scanned += count;
    }
  return f;
}

int main(int argc, char** argv) {
  int info[4] = {};
  __cpuidex(info, 7, 0);
  g_avx2 = (info[1] & (1 << 5)) != 0;
  const int bad = Exactness();
  if (argc > 1 && strcmp(argv[1], "check") == 0) return bad;
  const int rounds = argc > 1 ? std::max(1, atoi(argv[1])) : 3;
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
  LARGE_INTEGER qf;
  QueryPerformanceFrequency(&qf);
  const uint32_t kMinCounts[] = {0, 8, 16, 24};
  for (uint32_t run : {1u, 32u})
    for (uint32_t mc : kMinCounts) {
      std::vector<Frame> fr;
      for (int i = 0; i < 8; ++i) fr.push_back(MakeFrame(mc, run));
      const Frame& f0 = fr[0];
      printf("\norder %s, count at least %u: %zu calls/frame, passed %.0f, changed span %.0f, shrinks %.0f, slots offered %.0f\n",
             run == 1 ? "random" : "in runs of 32", mc, f0.calls.size(), f0.passed, f0.span, f0.shrinks, f0.scanned);
      std::vector<double> med[kN];
      for (int r = 0; r < rounds; ++r) {
        std::vector<double> us[kN];
        for (int rep = 0; rep < 240; ++rep) {
          const Frame& f = fr[rep & 7];
          for (int k = 0; k < kN; ++k) {
            const int vi = (k + rep) % kN;
            if (kVariants[vi].fn == &Avx2Ceiling && !g_avx2) continue;
            alignas(32) static uint8_t mem[2][128 * 8 + 16];  // the renderer's cache sits at +0x118: 8 mod 16
            memset(mem, 0, sizeof(mem));
            void** cache[2] = {reinterpret_cast<void**>(mem[0] + 8), reinterpret_cast<void**>(mem[1] + 8)};
            uint32_t cnt[2] = {}, sink = 0;
            const UpdateFn fn = kVariants[vi].fn;
            LARGE_INTEGER a, b;
            QueryPerformanceCounter(&a);
            for (const Call& c : f.calls) {
              const Range x = fn(cache[c.stage], &cnt[c.stage], c.count, f.pool.data() + c.at);
              sink += x.end - x.first;
            }
            QueryPerformanceCounter(&b);
            static volatile uint32_t keep;
            keep = sink;
            us[vi].push_back(static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(qf.QuadPart));
          }
        }
        for (int k = 0; k < kN; ++k)
          if (!us[k].empty()) std::sort(us[k].begin(), us[k].end()), med[k].push_back(us[k][us[k].size() / 2]);
      }
      const size_t mid = static_cast<size_t>(rounds) / 2;
      std::vector<double> base = med[0];
      std::sort(base.begin(), base.end());
      for (int k = 0; k < kN; ++k) {
        if (med[k].empty()) continue;
        std::vector<double> saved;
        for (int r = 0; r < rounds; ++r) saved.push_back(med[0][r] - med[k][r]);
        std::sort(med[k].begin(), med[k].end()), std::sort(saved.begin(), saved.end());
        printf("  %-21s %6.1f us/frame [%.1f, %.1f], %4.2f ns/call; saved %+6.1f us [%+.1f, %+.1f]\n", kVariants[k].name,
               med[k][mid], med[k].front(), med[k].back(), med[k][mid] * 1000.0 / f0.calls.size(), saved[mid], saved.front(), saved.back());
      }
    }
  return bad;
}
