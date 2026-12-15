// CPU price of the walk an own terrain renderer needs (OWN-RENDERER.md, question 4): per frame and per view, go through DCS's
// visible list, look each item address up in a hash table and read our record. No D3D, no DCS.
// Shape of the data [M: instr-diag item census 2026-12-08, heavy Germany]: 1,551 / 1,582 / 1,131 / 1,169 items in the four
// G-buffer views; list records of 0x68 bytes with the item address at +0x58 [S]. Item objects lie at random places of a
// 512 MB arena, as heap blocks do. Records are 256 bytes, in first-seen order.
// Rows add up from left to right: list, + hash, + record; "item" reads one line of the item object, "item3" three lines behind
// one another (item, material, sub-item): the dereference the design wants to avoid.
// Cold = 256 MB of other memory is read before each view (DCS renders other passes between two views). Warm = nothing between.
// Usage: walk_bench [frames]
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>
#include <vector>

namespace {
constexpr int kViews = 4, kItems[kViews] = {1551, 1582, 1131, 1169}, kUnique = 1900;
constexpr size_t kArena = 512u << 20, kEvict = 256u << 20;
constexpr uint32_t kSlots = 8192;  // power of two, at most a quarter full

struct ListRec { uint8_t a[0x58]; uint8_t* item; uint8_t b[8]; };
static_assert(sizeof(ListRec) == 0x68);
struct Slot { uint8_t* key; uint32_t rec, pad; };
struct alignas(64) Rec { uint64_t v[32]; };

inline uint32_t Hash(const void* p) { return static_cast<uint32_t>((reinterpret_cast<uint64_t>(p) >> 4) * 0x9E3779B97F4A7C15ull >> 51); }
double Qpc() {
  LARGE_INTEGER t, f;
  QueryPerformanceCounter(&t), QueryPerformanceFrequency(&f);
  return 1e9 * static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}
volatile uint64_t g_sink;
}  // namespace

int main(int argc, char** argv) {
  const int frames = argc > 1 ? atoi(argv[1]) : 60;
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
  std::mt19937_64 rng(7);
  std::vector<uint8_t> arena(kArena + 64), evict(kEvict, 1);
  for (size_t i = 0; i < kArena; i += 4096) arena[i] = 1;
  std::vector<uint8_t*> items(kUnique);
  auto place = [&] { return arena.data() + (rng() % (kArena / 64 - 8)) * 64; };
  for (auto& p : items) p = place();
  for (auto* p : items) *reinterpret_cast<uint8_t**>(p + 8) = place();
  for (auto* p : items) *reinterpret_cast<uint8_t**>(*reinterpret_cast<uint8_t**>(p + 8) + 16) = place();

  std::vector<Slot> table(kSlots);
  std::vector<Rec> recs(kUnique);
  for (uint32_t i = 0; i < kUnique; ++i) {
    uint32_t h = Hash(items[i]);
    while (table[h].key && table[h].key != items[i]) h = (h + 1) & (kSlots - 1);
    table[h] = {items[i], i, 0};
    for (auto& x : recs[i].v) x = rng();
  }
  std::vector<ListRec> list[kViews];
  for (int v = 0; v < kViews; ++v) {  // a view sees a subset, in DCS's list order
    std::vector<uint32_t> pick(kUnique);
    std::iota(pick.begin(), pick.end(), 0u);
    std::shuffle(pick.begin(), pick.end(), rng);
    pick.resize(static_cast<size_t>(kItems[v]));
    std::sort(pick.begin(), pick.end());
    list[v].resize(pick.size());
    for (size_t i = 0; i < pick.size(); ++i) list[v][i].item = items[pick[i]];
  }
  enum Mode { kList, kHash, kRecord, kItem, kItem3, kModes };
  const char* names[kModes] = {"list", "+hash", "+record", "item", "item3"};
  auto walk = [&](int v, int m) {
    uint64_t s = 0;
    for (const ListRec& r : list[v]) {
      uint8_t* it = r.item;
      if (m == kList) { s += reinterpret_cast<uint64_t>(it); continue; }
      if (m == kItem) { s += *reinterpret_cast<uint64_t*>(it + 8); continue; }
      if (m == kItem3) { s += **reinterpret_cast<uint64_t**>(*reinterpret_cast<uint8_t**>(it + 8) + 16); continue; }
      uint32_t h = Hash(it);
      while (table[h].key != it) h = (h + 1) & (kSlots - 1);
      s += table[h].rec;
      if (m == kRecord)
        for (int k = 0; k < 32; k += 2) s += recs[table[h].rec].v[k];
    }
    g_sink = g_sink + s;
  };
  const double total = kItems[0] + kItems[1] + kItems[2] + kItems[3];
  printf("items per frame %.0f, unique %d, %d frames; ns per item, median (p10 .. p90)\n", total, kUnique, frames);
  for (int cold = 1; cold >= 0; --cold)
    for (int m = 0; m < kModes; ++m) {
      std::vector<double> t;
      for (int f = 0; f < frames; ++f) {
        double sum = 0;
        for (int v = 0; v < kViews; ++v) {
          if (cold) {
            uint64_t s = 0;
            for (size_t i = 0; i < kEvict; i += 64) s += evict[i];
            g_sink = g_sink + s;
          }
          const double a = Qpc();
          walk(v, m);
          sum += Qpc() - a;
        }
        t.push_back(sum / total);
      }
      std::sort(t.begin(), t.end());
      printf("%s %-8s %7.1f (%.1f .. %.1f)  = %.3f ms per frame\n", cold ? "cold" : "warm", names[m], t[t.size() / 2],
             t[t.size() / 10], t[t.size() * 9 / 10], t[t.size() / 2] * total / 1e6);
    }
  return 0;
}
