// G6 (Fable audit 2026-12-07 REPORT.md G6): where the ~3.5 ms of terrain work outside the render passes goes, split by
// DCS's own phase timers. Measure only. [Diag] TerrainPhases=1 (default 0: nothing installed), TerrainPhasesSec
// (summary period, default 10 s).
//
// No code of DCS is patched and nothing is timed by us inside the update: edterrainGraphics41's per-frame terrain update
// [V 2.9.32, ts 0x6afebe5e] already measures its phases with ED_get_time (edCore, seconds as double) and stores the
// durations in its own object. ITerrainGraphicsImpl4's vtable (0x156b88) slot 2 (0x10a380) runs the update
// synchronously (0x10a4d0, which calls 0x107ec0) with rcx = the object T; the stores (each site's bytes checked at
// install, kSites) are:
//   +0x15c0 total   start 0x10a7e8 (0x10a4d0), duration 0x1085ec (end of 0x107ec0)
//   +0x1910 A       setup: options, Lua config, distances            0x10a7f1 -> 0x10ab31
//   +0x18f0 B       per-layer vt+0x50 loop (per layer at +0x15c8[i])  0x10acf5 -> 0x10af70
//   +0x1918 C       [+0xf58] vt+0x50                                  0x10afb8 -> 0x10b01a
//   +0x1920 D       [+0xf58] vt+0x90                                  0x10b023 -> 0x10b070
//   +0x18f8 E       per-layer vt+0x58 loop                            0x10806d -> 0x108102
//   +0x1928 F       graphics dispatch object vt+0x78                  0x10810b -> 0x108156
//   +0x1900 G       per-layer vt+0x28 loop                            0x108551 -> 0x1085a6
// rest = total - (A..G): the update's untimed code (0x11ea40 and the code between the phases).
// The hook on slot 2 calls the original, times it with __rdtsc (`wall`), then reads the fields (SEH guarded). A phase
// whose field is bitwise unchanged since the last call, negative, or above 10 s (a start time never turned into a
// duration: the phase did not run) counts as skipped for that call. Per-layer B durations come with the layer's RTTI name.
//
// What is NOT touched (AGENT-RULES): the terrain zone check (+0x6ef35 in 0x6ed87..0x6f294) and the decoder-adjacent
// functions (0x61050..0x613a2, 0x61d50..0x620e6, 0x62586..0x626a2, 0x5f475..0x5f4cd) are neither hooked, patched nor
// read; they are not called directly by 0x10a4d0 / 0x107ec0 (checked on the binary). When they run inside a phase (through
// a layer's virtual call), their time is part of that phase's figure, which DCS measured, not us; we do not split them.
//
// Included once from main.cpp (main/features.inc, after diag_kit.h) inside its anonymous namespace.
#pragma once

namespace tphase {

constexpr uint32_t kEtgStamp = 0x6afebe5e;
constexpr uint32_t kVt = 0x156b88, kUpdate = 0x10a380;
constexpr int kSlot = 2;
constexpr int kPhases = 8;  // total, A..G
const char* const kNames[kPhases] = {"total", "A_setup", "B_layers50", "C_f58_50", "D_f58_90",
                                     "E_layers58", "F_dispatch78", "G_layers28"};
constexpr uint32_t kOff[kPhases] = {0x15c0, 0x1910, 0x18f0, 0x1918, 0x1920, 0x18f8, 0x1928, 0x1900};
constexpr uint32_t kLayerBegin = 0xf60, kLayerEnd = 0xf68, kPerLayer = 0x15c8, kPerLayerFlags = 0x18e8;
constexpr int kInlineLayers = (kPerLayerFlags - kPerLayer) / 8;  // 100
constexpr int kMaxLayers = 24;

struct Site {
  uint32_t rva;
  uint8_t n;
  uint8_t b[9];
};
// The instruction bytes every assumption above rests on (store sites, the layer vector, the inline-flag test, the
// function prologues).
const Site kSites[] = {
    {0x10a7e8, 9, {0xf2, 0x41, 0x0f, 0x11, 0x86, 0xc0, 0x15, 0x00, 0x00}},
    {0x1085ec, 9, {0xf2, 0x41, 0x0f, 0x11, 0x87, 0xc0, 0x15, 0x00, 0x00}},
    {0x10ab31, 9, {0xf2, 0x41, 0x0f, 0x11, 0x86, 0x10, 0x19, 0x00, 0x00}},
    {0x10af70, 9, {0xf2, 0x41, 0x0f, 0x11, 0x86, 0xf0, 0x18, 0x00, 0x00}},
    {0x10b01a, 9, {0xf2, 0x41, 0x0f, 0x11, 0x86, 0x18, 0x19, 0x00, 0x00}},
    {0x10b070, 9, {0xf2, 0x41, 0x0f, 0x11, 0x86, 0x20, 0x19, 0x00, 0x00}},
    {0x108102, 9, {0xf2, 0x41, 0x0f, 0x11, 0x87, 0xf8, 0x18, 0x00, 0x00}},
    {0x108156, 9, {0xf2, 0x41, 0x0f, 0x11, 0x87, 0x28, 0x19, 0x00, 0x00}},
    {0x1085a6, 9, {0xf2, 0x41, 0x0f, 0x11, 0x87, 0x00, 0x19, 0x00, 0x00}},
    {0x10ad64, 7, {0x49, 0x8b, 0x86, 0xe8, 0x18, 0x00, 0x00}},
    {0x10ad73, 7, {0x4d, 0x8d, 0xbe, 0xc8, 0x15, 0x00, 0x00}},
    {0x10ad80, 7, {0x49, 0x8b, 0x86, 0xc8, 0x15, 0x00, 0x00}},
    {0x10ade6, 4, {0xf2, 0x0f, 0x11, 0x07}},
    {0x10ad39, 7, {0x49, 0x8b, 0x9e, 0x60, 0x0f, 0x00, 0x00}},
    {0x10ad40, 7, {0x49, 0x3b, 0x9e, 0x68, 0x0f, 0x00, 0x00}},
    {0x10a4d0, 8, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57}},
    {0x10a380, 8, {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74}},
};
// "" when every site matches in the image at `base` (a loaded module or an image-mapped file); else the first mismatch.
inline std::string CheckSites(const uint8_t* base) {
  for (const Site& s : kSites) {
    uint8_t cur[9] = {};
    if (!allocslab::ReadBytes(base + s.rva, cur, s.n) || memcmp(cur, s.b, s.n) != 0) {
      char m[64];
      snprintf(m, sizeof(m), "code at +0x%x differs", s.rva);
      return m;
    }
  }
  return "";
}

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
  double wallMs = 0;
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
inline void Fold(Acc& a, const Sample& s, const Sample& prev, bool havePrev, double wallMs) {
  ++a.calls;
  a.wallMs += wallMs;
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

// "terrain phases: sec= calls= wall_ms= total=ms(n) A_setup=ms(n) ... rest=ms | max total=.. A_setup=.. ..." and
// "terrain phases B: <i>:<class>=ms(n) ..." (pure; ms per call in which the phase ran; n = those calls). `names` gives the
// layer class names (may be empty).
inline std::vector<std::string> FormatLines(const Acc& a, double sec, const std::vector<std::string>& names) {
  std::vector<std::string> out;
  char b[256];
  std::string s;
  const double c = a.calls ? static_cast<double>(a.calls) : 1.0;
  snprintf(b, sizeof(b), "terrain phases: sec=%.1f calls=%llu per_sec=%.1f wall_ms=%.3f", sec,
           static_cast<unsigned long long>(a.calls), sec > 0 ? a.calls / sec : 0.0, a.wallMs / c);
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
  snprintf(b, sizeof(b), " | read_fail=%llu", static_cast<unsigned long long>(a.readFails));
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
double g_tscHzLocal = 0;
std::mutex g_mu;  // the updating thread folds, the worker swaps
Acc g_acc;
Sample g_prev;
bool g_havePrev = false;
const void* g_prevSelf = nullptr;

void __fastcall Hook(void* self, void* arg) {
  if (!g_on.load(std::memory_order_relaxed)) return g_orig(self, arg);
  g_inHook.fetch_add(1, std::memory_order_relaxed);
  const uint64_t t0 = __rdtsc();
  g_orig(self, arg);
  const uint64_t dt = __rdtsc() - t0;
  Sample s;
  const bool ok = ReadSampleRaw(static_cast<const uint8_t*>(self), &s);
  {
    std::lock_guard<std::mutex> lock(g_mu);
    if (self != g_prevSelf) g_havePrev = false, g_prevSelf = self;  // a new terrain object (mission change)
    if (!ok) {
      ++g_acc.calls;
      ++g_acc.readFails;
    } else {
      Fold(g_acc, s, g_prev, g_havePrev, g_tscHzLocal > 0 ? dt * 1000.0 / g_tscHzLocal : 0.0);
      g_prev = s;
      g_havePrev = true;
    }
  }
  g_inHook.fetch_sub(1, std::memory_order_relaxed);
}

std::string Install(double tscHz) {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!etg) return "edterrainGraphics41.dll not loaded";
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(etg + reinterpret_cast<IMAGE_DOS_HEADER*>(etg)->e_lfanew);
  if (nt->FileHeader.TimeDateStamp != kEtgStamp) return "edterrainGraphics41 is not the analysed build (DCS 2.9.32)";
  std::string why = CheckSites(etg);
  if (!why.empty()) return why;
  auto** v = reinterpret_cast<void**>(etg + kVt);
  char name[128] = {};
  void* vtp = v;
  ptiming::RttiRaw(&vtp, name, sizeof(name));
  if (strcmp(name, ".?AVITerrainGraphicsImpl4@@") != 0)
    return "vtable 0x156b88 is not ITerrainGraphicsImpl4";
  if (SlotOriginal(&v[kSlot]) != etg + kUpdate) return "ITerrainGraphicsImpl4 slot 2 moved";
  if (v[kSlot] != SlotOriginal(&v[kSlot])) return "ITerrainGraphicsImpl4 slot 2 is hooked already";
  g_tscHzLocal = tscHz;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_acc = Acc{};
    g_havePrev = false;
    g_prevSelf = nullptr;
  }
  g_orig = reinterpret_cast<UpdFn>(v[kSlot]);
  g_on = true;
  if (!HookSlot(&v[kSlot], reinterpret_cast<void*>(&Hook), nullptr)) {
    g_on = false;
    return "the vtable slot could not be written";
  }
  g_slot = &v[kSlot];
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
