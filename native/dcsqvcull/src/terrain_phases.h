// G6 (Fable audit 2026-12-07 REPORT.md G6): where the ~3.5 ms of terrain work outside the render passes goes, split by
// DCS's own phase timers. Measure only. [Diag] TerrainPhases=1 (default 0: nothing installed), TerrainPhasesSec
// (summary period, default 10 s).
//
// No code of DCS is patched and nothing is timed by us: edterrainGraphics41's per-frame terrain update [V 2.9.32 /
// 2.9.33] already measures its phases with ED_get_time (edCore, seconds as double) and stores the durations in its own
// object. ITerrainGraphicsImpl4's vtable slot 2 runs the update synchronously (its body, which calls the tail) with
// rcx = the object T; the stores are:
//   +0x15c0 total   start in the body, duration at the end of the tail
//   +0x1910 A       setup: options, Lua config, distances
//   +0x18f0 B       per-layer vt+0x50 loop (per layer at +0x15c8[i])
//   +0x1918 C       [+0xf58] vt+0x50
//   +0x1920 D       [+0xf58] vt+0x90
//   +0x18f8 E       per-layer vt+0x58 loop
//   +0x1928 F       graphics dispatch object vt+0x78
//   +0x1900 G       per-layer vt+0x28 loop
// rest = total - (A..G): the update's untimed code (and the code between the phases).
// Update-robust S7c: the vtable by its RTTI name, slot 2 by its masked hash, the body and the tail by call from it with
// their masked hashes (resolve/manifest_gen.h kLeverTerrainPhases): every store site, the layer vector (+0xf60 /
// +0xf68) and the inline-flag test (+0x18e8) are hashed bytes of those functions, so any change refuses. Slot 2 is
// hooked through the resolver's grant (kWrite: forbid.h and the generator's zone_guard apply).
// The hook calls the original and then reads the fields (SEH guarded). A phase whose field is bitwise unchanged since
// the last call, negative, or above 10 s (a start time never turned into a duration: the phase did not run) counts as
// skipped for that call. Per-layer B durations come with the layer's RTTI name.
//
// The terrain zone check (AGENT-RULES): never patched, hooked, timed, cached, skipped or fed. Phase B's loop calls each
// layer's vt+0x50; for surface5FileGraphics that is its parse (vf10), the per-frame quadtree walk whose visitor runs
// the zone check. So the update brackets the check, and this instrument does NOT time it: there is no clock of ours
// around the original call (S7c removed the old `wall_ms` __rdtsc). Every figure printed is DCS's own stored
// measurement, only read; B (and total, rest) include DCS's zone check time, as DCS measured it. The zone check and its
// decoder are neither hooked, patched nor read here.
//
// [Log] FrameBudget (diag_kit.h fbud) also installs this hook (main/diag.inc PhasesTick; the lines only with
// TerrainPhases=1): it takes DCS's fresh total (+0x15c0) per update, the same read, never a clock around the call.
//
// Included once from main.cpp (main/features.inc, after diag_kit.h) inside its anonymous namespace.
#pragma once

namespace tphase {

constexpr int kSlot = 2;  // the manifest's ETG_terrainUpdate
constexpr int kPhases = 8;  // total, A..G
const char* const kNames[kPhases] = {"total", "A_setup", "B_layers50", "C_f58_50", "D_f58_90",
                                     "E_layers58", "F_dispatch78", "G_layers28"};
constexpr uint32_t kOff[kPhases] = {0x15c0, 0x1910, 0x18f0, 0x1918, 0x1920, 0x18f8, 0x1928, 0x1900};
constexpr uint32_t kLayerBegin = 0xf60, kLayerEnd = 0xf68, kPerLayer = 0x15c8, kPerLayerFlags = 0x18e8;
constexpr int kInlineLayers = (kPerLayerFlags - kPerLayer) / 8;  // 100
constexpr int kMaxLayers = 24;

// One update's values (seconds), read from T after the call.
struct Sample {
  double v[kPhases] = {};
  uint64_t bits[kPhases] = {};
  int layers = 0;
  double layer[kMaxLayers] = {};
  uint64_t layerBits[kMaxLayers] = {};
  void* layerVt[kMaxLayers] = {};
};
bool ReadSampleRaw(const uint8_t* t, Sample* s) {
  __try {
    for (int k = 0; k < kPhases; ++k) {
      s->bits[k] = *reinterpret_cast<const uint64_t*>(t + kOff[k]);
      memcpy(&s->v[k], &s->bits[k], 8);
    }
    auto* b = *reinterpret_cast<void* const* const*>(t + kLayerBegin);
    auto* e = *reinterpret_cast<void* const* const*>(t + kLayerEnd);
    int n = b && e > b ? static_cast<int>(e - b) : 0;
    const bool inl = (*reinterpret_cast<const int64_t*>(t + kPerLayerFlags)) < 0;
    if (inl && n > kInlineLayers) n = kInlineLayers;
    if (n > kMaxLayers) n = kMaxLayers;
    const uint64_t* arr = inl ? reinterpret_cast<const uint64_t*>(t + kPerLayer)
                              : *reinterpret_cast<const uint64_t* const*>(t + kPerLayer);
    if (!arr) n = 0;
    for (int i = 0; i < n; ++i) {
      s->layerBits[i] = arr[i];
      memcpy(&s->layer[i], &arr[i], 8);
      const void* obj = b[i];
      s->layerVt[i] = obj ? *static_cast<void* const*>(obj) : nullptr;
    }
    s->layers = n;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// A field holds a duration of this call (pure): changed since the previous call and in [0, 10 s].
inline bool Fresh(uint64_t bits, uint64_t prevBits, bool havePrev) {
  double v;
  memcpy(&v, &bits, 8);
  return (!havePrev || bits != prevBits) && v >= 0.0 && v <= 10.0;
}

struct Acc {
  uint64_t calls = 0, readFails = 0;
  uint64_t n[kPhases] = {};   // calls in which the phase ran
  double ms[kPhases] = {};    // sum over those calls
  double maxMs[kPhases] = {};
  double restMs = 0;          // total - sum(A..G) over calls with a fresh total
  uint64_t restN = 0;
  int layers = 0;
  uint64_t ln[kMaxLayers] = {};
  double lms[kMaxLayers] = {};
  void* lvt[kMaxLayers] = {};
};
// Folds one read sample into acc (pure; offline tested).
inline void Fold(Acc& a, const Sample& s, const Sample& prev, bool havePrev) {
  ++a.calls;
  bool fresh[kPhases];
  for (int k = 0; k < kPhases; ++k) {
    fresh[k] = Fresh(s.bits[k], prev.bits[k], havePrev);
    if (!fresh[k]) continue;
    const double m = s.v[k] * 1000.0;
    ++a.n[k];
    a.ms[k] += m;
    if (m > a.maxMs[k]) a.maxMs[k] = m;
  }
  if (fresh[0]) {
    double sum = 0;
    for (int k = 1; k < kPhases; ++k)
      if (fresh[k]) sum += s.v[k] * 1000.0;
    a.restMs += s.v[0] * 1000.0 - sum;
    ++a.restN;
  }
  if (s.layers > a.layers) a.layers = s.layers;
  for (int i = 0; i < s.layers; ++i) {
    a.lvt[i] = s.layerVt[i];
    if (!Fresh(s.layerBits[i], i < prev.layers ? prev.layerBits[i] : ~0ull, havePrev && i < prev.layers)) continue;
    ++a.ln[i];
    a.lms[i] += s.layer[i] * 1000.0;
  }
}

// "terrain phases: sec= calls= total=ms(n) A_setup=ms(n) ... rest=ms | max total=.. A_setup=.. ... | read_fail=n |
// DCS's own timers, B includes its zone check" and "terrain phases B: <i>:<class>=ms(n) ..." (pure; ms per call in which
// the phase ran; n = those calls). `names` gives the layer class names (may be empty). No time of ours.
inline std::vector<std::string> FormatLines(const Acc& a, double sec, const std::vector<std::string>& names) {
  std::vector<std::string> out;
  char b[256];
  std::string s;
  snprintf(b, sizeof(b), "terrain phases: sec=%.1f calls=%llu per_sec=%.1f", sec,
           static_cast<unsigned long long>(a.calls), sec > 0 ? a.calls / sec : 0.0);
  s += b;
  for (int k = 0; k < kPhases; ++k) {
    snprintf(b, sizeof(b), " %s=%.3f(%llu)", kNames[k], a.n[k] ? a.ms[k] / a.n[k] : 0.0,
             static_cast<unsigned long long>(a.n[k]));
    s += b;
  }
  snprintf(b, sizeof(b), " rest=%.3f | max", a.restN ? a.restMs / a.restN : 0.0);
  s += b;
  for (int k = 0; k < kPhases; ++k) {
    snprintf(b, sizeof(b), " %s=%.3f", kNames[k], a.maxMs[k]);
    s += b;
  }
  snprintf(b, sizeof(b), " | read_fail=%llu | DCS's own timers, B includes its zone check",
           static_cast<unsigned long long>(a.readFails));
  s += b;
  out.push_back(s);
  if (a.layers) {
    s = "terrain phases B:";
    for (int i = 0; i < a.layers; ++i) {
      std::string nm = i < static_cast<int>(names.size()) && !names[i].empty() ? names[i] : "?";
      for (char& ch : nm)
        if (ch == ' ' || ch == '=') ch = '_';
      snprintf(b, sizeof(b), " %d:%s=%.3f(%llu)", i, nm.c_str(), a.ln[i] ? a.lms[i] / a.ln[i] : 0.0,
               static_cast<unsigned long long>(a.ln[i]));
      s += b;
    }
    out.push_back(s);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Hook
// ---------------------------------------------------------------------------
using UpdFn = void(__fastcall*)(void* self, void* arg);
UpdFn g_orig = nullptr;
void** g_slot = nullptr;
std::atomic<bool> g_on{false};
std::atomic<int> g_inHook{0};
std::mutex g_mu;  // the updating thread folds, the worker swaps
Acc g_acc;
Sample g_prev;
bool g_havePrev = false;
const void* g_prevSelf = nullptr;

void __fastcall Hook(void* self, void* arg) {
  if (!g_on.load(std::memory_order_relaxed)) return g_orig(self, arg);
  g_inHook.fetch_add(1, std::memory_order_relaxed);
  g_orig(self, arg);  // not timed: the update runs the terrain parse with DCS's zone check (see the header)
  // [Log] FrameBudget (diag_kit.h fbud): DCS's fresh total for its line, and this read's own cost (our code only,
  // after DCS's call returned) for its self_us.
  const bool bud = fbud::g_on.load(std::memory_order_relaxed);
  const uint64_t r0 = bud ? __rdtsc() : 0;
  Sample s;
  const bool ok = ReadSampleRaw(static_cast<const uint8_t*>(self), &s);
  {
    std::lock_guard<std::mutex> lock(g_mu);
    if (self != g_prevSelf) g_havePrev = false, g_prevSelf = self;  // a new terrain object (mission change)
    if (!ok) {
      ++g_acc.calls;
      ++g_acc.readFails;
    } else {
      if (bud && Fresh(s.bits[0], g_prev.bits[0], g_havePrev)) fbud::NoteTerrain(s.v[0]);
      Fold(g_acc, s, g_prev, g_havePrev);
      g_prev = s;
      g_havePrev = true;
    }
  }
  if (bud) fbud::g_extSelf.fetch_add(__rdtsc() - r0, std::memory_order_relaxed);
  g_inHook.fetch_sub(1, std::memory_order_relaxed);
}

// The slot in engine `e` (production: the payload's; tests: a private one). "" when found and verified, else why not.
std::string ResolveIn(resolve::Engine& e, const uint8_t* etg, slotres::Slot* out) {
  std::string line;
  const uint8_t* bases[resolve::gen::kModuleCount] = {};
  bases[resolve::gen::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, resolve::gen::kLeverTerrainPhases, bases, &line)) return why;
  *out = slotres::At(e, etg, resolve::gen::ETG_terrainUpdate);
  if (!out->ok()) return "ITerrainGraphicsImpl4 slot 2 has no write grant";
  if (*out->slot != SlotOriginal(out->slot)) return "ITerrainGraphicsImpl4 slot 2 is hooked already";
  return "";
}

std::string Install() {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!etg) return "edterrainGraphics41.dll not loaded";
  slotres::Slot sl;
  std::string why;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), etg, &sl);
  }
  if (!why.empty()) return why;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_acc = Acc{};
    g_havePrev = false;
    g_prevSelf = nullptr;
  }
  g_orig = reinterpret_cast<UpdFn>(*sl.slot);
  g_on = true;
  if (!slotres::Hook(sl, reinterpret_cast<void*>(&Hook), nullptr)) {
    g_on = false;
    return "the vtable slot could not be written";
  }
  g_slot = sl.slot;
  return "";
}

void Uninstall() {
  g_on = false;
  if (g_slot) UnhookSlot(g_slot, reinterpret_cast<void*>(g_orig)), g_slot = nullptr;
  for (int i = 0; i < 500 && g_inHook.load() != 0; ++i) Sleep(1);
  Sleep(20);
}

// Worker: the window's accumulator (and the layer class names, read while the lock holds the layers' vtables).
Acc Take(std::vector<std::string>* names) {
  Acc a;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    a = g_acc;
    g_acc = Acc{};
  }
  names->assign(a.layers, std::string());
  for (int i = 0; i < a.layers; ++i) {
    char n[128] = {};
    void* vtp = a.lvt[i];
    if (vtp) ptiming::RttiRaw(&vtp, n, sizeof(n));
    if (n[0]) {
      std::string x = n;
      if (x.rfind(".?AV", 0) == 0) x = x.substr(4);
      const size_t at = x.find("@@");
      if (at != std::string::npos) x = x.substr(0, at);
      (*names)[i] = x;
    }
  }
  return a;
}

}  // namespace tphase
