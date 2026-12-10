// Terrain draw counters (measurement only). edterrainGraphics41's
// TerrainRenderable vtable slot 6 = render(shadingModel, context, flags).
// Counts calls and time per (renderable, shading model) per frame, to see
// whether any terrain layer is drawn more often than the views and passes
// require. Update-robust S7c: the vtable by its RTTI name and render by its
// masked hash (resolve/manifest_gen.h kLeverTerrainCount; the LOD list reads
// below are hashed bytes of render), on any build; written only through the
// resolver's grant (slot_resolve.h). render is a render-stage function: kWrite,
// so the zone-check rule applies (forbid.h, the generator's zone_guard).
// Included once from main.cpp inside its anonymous namespace.
#pragma once

namespace terrcount {

constexpr int kSlot = 6;  // the manifest's ETG_terrRender is this slot
using Fn = void(__fastcall*)(void* self, int shading, void* ctx, uint32_t flags);
Fn g_orig = nullptr;
std::mutex g_mutex;
struct Stat {
  uint64_t calls = 0, cycles = 0;
  uint64_t lodPasses = 0;  // slot-5 calls the original makes (one per LOD-list entry, at least 1)
};

// Entries in the renderable's LOD list (small vector of int at +0x790, size
// word at +0x810: negative = inline with -size entries, -0x21 = empty, else
// heap begin/end), read the same way slot 6 does [V 0x12e41c].
uint64_t LodListSize(void* self) {
  auto* p = static_cast<uint8_t*>(self);
  int64_t v = *reinterpret_cast<int64_t*>(p + 0x810);
  if (v < 0) return v == -0x21 ? 0 : static_cast<uint64_t>(-v);
  auto* b = *reinterpret_cast<uint8_t**>(p + 0x790);
  auto* e = *reinterpret_cast<uint8_t**>(p + 0x798);
  return static_cast<uint64_t>(e - b) / 4;
}
std::map<std::pair<void*, int>, Stat> g_stats;
std::atomic<bool> g_on{false};
// rt-audit 2026-12-05 measure ([RtMeasure] TerrainRt, rt_measure.h; measure only, default 0): the same counters live,
// per (shading model, top-level pass). g_passTag: the pass the render thread is in (rt_measure.h's pass index, set by
// vb_spread.h's pass begin / end while TerrainRt is on; -1 otherwise). g_depth: > 0 while a terrain render call runs
// (render thread; rt_measure.h's empty-indirect counter tags the draws issued inside one). Both only move while g_on.
std::atomic<int> g_passTag{-1};
thread_local int g_depth = 0;  // this thread is inside a terrain render call
struct LiveStat {
  uint64_t calls = 0, cycles = 0, lodPasses = 0;
};
std::map<std::pair<int, int>, LiveStat> g_live;  // (shading, pass tag) -> counters, under g_mutex
std::atomic<bool> g_liveOn{false};

void __fastcall Hook(void* self, int shading, void* ctx, uint32_t flags) {
  if (!g_on.load(std::memory_order_relaxed)) return g_orig(self, shading, ctx, flags);
  ++g_depth;
  uint64_t t0 = __rdtsc();
  g_orig(self, shading, ctx, flags);
  uint64_t dt = __rdtsc() - t0;
  --g_depth;
  uint64_t k = LodListSize(self);
  std::lock_guard<std::mutex> lock(g_mutex);
  Stat& s = g_stats[{self, shading}];
  s.calls++;
  s.cycles += dt;
  s.lodPasses += k ? k : 1;
  if (g_liveOn.load(std::memory_order_relaxed)) {
    LiveStat& l = g_live[{shading, g_passTag.load(std::memory_order_relaxed)}];
    l.calls++;
    l.cycles += dt;
    l.lodPasses += k ? k : 1;
  }
}

// The slot in engine `e` (production: the payload's; tests: a private one). nullptr when found, else why not.
const char* ResolveIn(resolve::Engine& e, const uint8_t* etg, slotres::Slot* out) {
  static thread_local std::string line;
  const uint8_t* bases[resolve::gen::kModuleCount] = {};
  bases[resolve::gen::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, resolve::gen::kLeverTerrainCount, bases, &line)) return why;
  *out = slotres::At(e, etg, resolve::gen::ETG_terrRender);
  return out->ok() ? nullptr : "terrain counters: TerrainRenderable vt[6] has no write grant";
}

bool Install() {
  if (g_orig) return true;
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!base) return false;
  slotres::Slot s;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), base, &s);
  }
  if (why) {
    Log("terrain counters: %s; skipped", why);
    return false;
  }
  g_orig = reinterpret_cast<Fn>(SlotOriginal(s.slot));
  if (slotres::Hook(s, reinterpret_cast<void*>(&Hook), nullptr)) return true;
  g_orig = nullptr;
  return false;
}

void Measure(int ms, std::atomic<uint64_t>& frames, double tscHz) {
  if (!Install()) return;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stats.clear();
  }
  uint64_t f0 = frames.load();
  g_on = true;
  Sleep(ms);
  g_on = false;
  double f = static_cast<double>(frames.load() - f0);
  if (f <= 0) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  double total = 0;
  for (auto& kv : g_stats) total += kv.second.cycles;
  Log("  terrain render calls: %zu (renderable, shading) pairs, %.3f ms/frame total", g_stats.size(),
      total / tscHz * 1000.0 / f);
  for (auto& kv : g_stats)
    Log("    renderable %p shading %3d: %.2f calls/frame, %.3f ms/frame, %.2f LOD passes/call", kv.first.first,
        kv.first.second, kv.second.calls / f, kv.second.cycles / tscHz * 1000.0 / f,
        kv.second.calls ? static_cast<double>(kv.second.lodPasses) / kv.second.calls : 0.0);
}

}  // namespace terrcount
