// Cost-weighted culling partition.
//
// Scene.dll splits each object collection into contiguous chunks for the job
// pool by a per-entry weight (IView+0x190 + k*0x18: {begin, end, cap}, entry
// stride 0x48, object pointer at +0x08, float weight at +0x10). The weight is
// a constant per object type (1, 15, 100, 125), so a run of heavy aircraft
// lands in one chunk and the render thread waits for it.
//
// This measures each object's real culling cost (Graphics::GraphSceneObject::
// collectRenderables, Visualizer's GraphSceneObject vtable slot 1, called once
// per object per frame with all its views) and, before each collect, rewrites
// the weights of measured entries to their cost, scaled so the collection's
// total weight is unchanged. Only the chunk boundaries move: the same objects
// are culled with the same views and produce the same renderables.
// Update-robust (wave 1, S4): that "only the chunk boundaries move" rests on
// Scene's partition code (the two functions that store the getter's value in
// the entries, and collectSceneObjectsRenderables, which multiplies it by the
// visible count and splits by it). Install requires all three found and
// verified by content (resolve/manifest_gen.h kLeverCostWeights, masked hash
// of each whole function: the layout below is inside them) on any build; the
// vtables and slots stay on reloc.h (RTTI + masked hash, no stamp).
// Included once from main.cpp inside its anonymous namespace.
#pragma once

namespace partw {

// Visualizer .?AVGraphSceneObject@Graphics@@ (COL offset 0x48). The recorded RVA of hook_sigs.h's analysed build
// (DCS 2.9.31 since R147; 2.9.30 had 0x20d7e8, found there by reloc.h's RTTI scan).
constexpr uint32_t kVtableRva = 0x23bef8;
constexpr int kSlot = 1;
constexpr size_t kCollections = 0x190;
constexpr size_t kEntryStride = 0x48;
constexpr int kCollectionCount = 7;
using Fn = void(__fastcall*)(void* self, uint32_t count, void* infos, void* flags, void* outs, void* probe);
using GetterFn = float(__fastcall*)(void* self);
// Object classes whose vtable has collectRenderables at slot 1 and the
// partition weight getter at slot 2.
struct Target {
  const wchar_t* module;
  uint32_t vtRva;
  const char* rtti;
  Fn collect = nullptr;
  GetterFn getter = nullptr;
};
// vtRva: the analysed build's (2.9.31; oracle only). Update-robust wave 2: each class is found by content on any
// build (TargetIn below: resolve/manifest_gen.h kLeverCostWeightsVis / kLeverCostWeightsAnim), its two slots written
// only through the resolver's grant.
Target g_targets[] = {
    {L"Visualizer.dll", 0x23bef8, ".?AVGraphSceneObject@Graphics@@"},
    {L"animator.dll", 0x93650, ".?AVCharacterInstanceGraphicsReflection@Animator@@"},
};
constexpr int kTargets = sizeof(g_targets) / sizeof(g_targets[0]);

// Target i in its image `base` through Engine `e`: nullptr and its vtable RVA and the grants of vt[1] and vt[2], or
// the refusal. GraphSceneObject: vt[1] the import thunk `jmp [iat]` to graphicsvista's collectRenderables (the verified
// import), vt[2] the getter's exact bytes. CharacterInstanceGraphicsReflection: vt[1] by its masked hash, vt[2]
// `movss xmm0, [rip+k]; ret`.
const char* TargetIn(resolve::Engine& e, int i, const uint8_t* base, uint32_t* vtRva, resolve::Grant slots[2]) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  const uint8_t module = i == 0 ? rg::kVisualizer : rg::kanimator;
  const uint16_t lever = i == 0 ? rg::kLeverCostWeightsVis : rg::kLeverCostWeightsAnim;
  e.ResolveModule(module, base);
  const resolve::Engine::Decision d = e.Lever(lever);
  if (!d.ready) {
    line = "partition weights: " + d.line;
    return line.c_str();
  }
  uint8_t b[16] = {};
  if (i == 0) {
    const uint32_t c = e.Dep(rg::VIS_gsoCollect).rva;
    int32_t disp = 0;
    if (!allocslab::ReadBytes(base + c, b, 6) || b[0] != 0xFF || b[1] != 0x25)
      return "partition weights: GraphSceneObject vt[1] is not an import thunk";
    memcpy(&disp, b + 2, 4);
    if (static_cast<uint32_t>(static_cast<int64_t>(c) + 6 + disp) != e.Dep(rg::VIS_gsoCollectImport).rva)
      return "partition weights: GraphSceneObject vt[1] does not jump through graphicsvista's collectRenderables";
    if (const char* bad = resolve::LeavesOk(e, base, lever)) {
      line = std::string("partition weights: ") + bad + " differs from the analysed bytes";
      return line.c_str();
    }
    *vtRva = e.Dep(rg::VIS_gsoVtbl).rva;
  } else {
    const uint32_t w = e.Dep(rg::AN_cigrWeight).rva;
    if (!allocslab::ReadBytes(base + w, b, 9) || b[0] != 0xF3 || b[1] != 0x0F || b[2] != 0x10 || b[3] != 0x05 ||
        b[8] != 0xC3)
      return "partition weights: CharacterInstanceGraphicsReflection vt[2] is not `movss xmm0, [rip+k]; ret`";
    *vtRva = e.Dep(rg::AN_cigrVtbl).rva;
  }
  const uint16_t vt = i == 0 ? rg::VIS_gsoVtbl : rg::AN_cigrVtbl;
  slots[0] = e.GrantFor(vt, 1 * sizeof(void*), sizeof(void*));
  slots[1] = e.GrantFor(vt, 2 * sizeof(void*), sizeof(void*));
  if (!slots[0].ok() || !slots[1].ok()) return "partition weights: no write grant for vt[1] / vt[2]";
  return nullptr;
}
Fn g_orig = nullptr;  // non-null once installed
void** g_slot = nullptr;
std::atomic<bool>& g_on = g_costWeightsOn;
std::atomic<bool>& g_sanity = g_costWeightsSanity;

// Open-addressing table: object pointer -> smoothed cost (TSC cycles).
//
// Long sessions: objects come and go (mission loads, spawned and destroyed
// units), so every slot remembers the epoch (Apply call) it was last measured
// or asked for; Apply ages a few slots per call (Age) and frees those unused
// for g_evictAge epochs: their slot becomes a tombstone (kTomb, which lookups
// probe past and inserts reuse), and a rebuild in Apply drops the tombstones
// once there are many. Before, the table only filled: new objects beyond its
// 16-slot probe windows were never measured, and the dead objects' costs and
// weights stayed in UpdateScale's sums. Weights only move chunk boundaries,
// so a lookup racing an eviction can at worst misplace one boundary once.
constexpr size_t kTable = 1 << 15;
constexpr int kProbe = 16;
void* const kTomb = reinterpret_cast<void*>(uintptr_t{1});  // an evicted slot (no object is at address 1)
struct Slot {
  std::atomic<void*> obj{nullptr};
  std::atomic<float> cost{0};
  std::atomic<float> orig{0};  // DCS's own weight, captured before the first rewrite
  std::atomic<uint32_t> seen{0};  // the epoch of the last measure or getter call
};
Slot g_table[kTable];
// D2: one bit per slot holding an object (set at insert, cleared at eviction and rebuild), so UpdateScale visits the
// occupied slots (in table order: the same sums) instead of all 32768 at every collect call. A set bit over an
// empty or evicted slot is skipped as before.
constexpr size_t kOccWords = kTable / 64;
std::atomic<uint64_t> g_occ[kOccWords];
inline void OccSet(const Slot& s) {
  const size_t i = static_cast<size_t>(&s - g_table);
  g_occ[i >> 6].fetch_or(1ull << (i & 63), std::memory_order_relaxed);
}
inline void OccClear(const Slot& s) {
  const size_t i = static_cast<size_t>(&s - g_table);
  g_occ[i >> 6].fetch_and(~(1ull << (i & 63)), std::memory_order_relaxed);
}
constexpr uint32_t kEvictAge = 20000;  // Apply calls (several per frame: about 0.5-2 min)
constexpr uint32_t kSweep = kTable / 256;  // slots aged per Apply call (a full sweep every 256 calls)
std::atomic<uint32_t> g_evictAge{kEvictAge};  // the tests shorten it
std::atomic<uint32_t> g_epoch{1};
uint32_t g_cursor = 0;  // Apply only
std::atomic<uint32_t> g_live{0}, g_tombs{0};
std::atomic<uint64_t> g_evicted{0}, g_rebuilds{0}, g_noSlot{0};

// Scene.dll multiplies an entry's weight by its visible count (the sizes of
// the index vectors at +0x18, in 32-bit elements) [V Scene 0x180020618]. The
// measured cost already covers all views, so the weight is cost / count.
inline double VisibleCount(uint8_t* ent) {
  uint8_t* vb = *reinterpret_cast<uint8_t**>(ent + 0x18);
  uint8_t* ve = *reinterpret_cast<uint8_t**>(ent + 0x20);
  double n = (vb && ve > vb) ? static_cast<double>(ve - vb) / 4.0 : 1.0;
  return n < 1.0 ? 1.0 : n;
}

inline size_t Hash(void* p) { return ((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull) >> 49; }

inline void Seen(Slot& s) {
  const uint32_t e = g_epoch.load(std::memory_order_relaxed);
  if (s.seen.load(std::memory_order_relaxed) != e) s.seen.store(e, std::memory_order_relaxed);
}

// The object's slot; with insert, a new one (an empty slot or the window's
// first tombstone) when it has none. nullptr: not found, or the 16-slot
// window is full.
Slot* Find(void* obj, bool insert) {
  if (!obj || obj == kTomb) return nullptr;
  size_t h = Hash(obj) & (kTable - 1);
  Slot* tomb = nullptr;
  for (int i = 0; i < kProbe; ++i) {
    Slot& s = g_table[(h + i) & (kTable - 1)];
    void* cur = s.obj.load(std::memory_order_relaxed);
    if (cur == obj) return &s;
    if (cur == kTomb) {
      if (!tomb) tomb = &s;
      continue;
    }
    if (!cur) {
      if (!insert) return nullptr;
      Slot& d = tomb ? *tomb : s;
      void* expect = tomb ? kTomb : nullptr;
      if (d.obj.compare_exchange_strong(expect, obj)) {
        d.seen.store(g_epoch.load(std::memory_order_relaxed), std::memory_order_relaxed);
        OccSet(d);
        g_live.fetch_add(1, std::memory_order_relaxed);
        if (tomb) g_tombs.fetch_sub(1, std::memory_order_relaxed);
        return &d;
      }
      if (expect == obj) return &d;
      return nullptr;  // lost a race for the slot: measured next time
    }
  }
  if (insert && tomb) {
    void* expect = kTomb;
    if (tomb->obj.compare_exchange_strong(expect, obj)) {
      tomb->seen.store(g_epoch.load(std::memory_order_relaxed), std::memory_order_relaxed);
      OccSet(*tomb);
      g_live.fetch_add(1, std::memory_order_relaxed);
      g_tombs.fetch_sub(1, std::memory_order_relaxed);
      return tomb;
    }
    if (expect == obj) return tomb;
  }
  if (insert) g_noSlot.fetch_add(1, std::memory_order_relaxed);
  return nullptr;
}

// Off ([Scene] CostWeights 0, the kill switch, a contained fault): Hook and Getter pass straight through (no rdtsc,
// no table insert) and Apply is not called (main/wiring.inc), so epoch and aging hold. The table is kept: a live
// re-enable starts from the stored costs and measures again.
// g_faulted: Apply faulted (SafeApplyWeights); latched for the payload's life, so a later ini reload cannot restart
// the code that faulted (the hooks pass through: g_on is cleared with it).
std::atomic<bool> g_faulted{false};

template <int N>
void __fastcall Hook(void* self, uint32_t count, void* infos, void* flags, void* outs, void* probe) {
  if (!g_on.load(std::memory_order_relaxed) || g_faulted.load(std::memory_order_relaxed)) {
    g_targets[N].collect(self, count, infos, flags, outs, probe);
    return;
  }
  uint64_t t0 = __rdtsc();
  g_targets[N].collect(self, count, infos, flags, outs, probe);
  float c = static_cast<float>(__rdtsc() - t0);
  if (Slot* s = Find(self, true)) {
    float old = s->cost.load(std::memory_order_relaxed);
    s->cost.store(old == 0 ? c : old * 0.8f + c * 0.2f, std::memory_order_relaxed);
    Seen(*s);
  }
}

// Weight getter: GraphSceneObject vtable slot 2 (Visualizer 0x63110, 2.9.31 0x8f8a0:
// movss xmm0,[rcx+0x30]; ret). Scene.dll calls it when it inserts the object
// entries, every frame, and copies the result to entry+0x10, so weights
// written into the entries are overwritten. With cost weights on, calls coming
// from Scene.dll get the measured cost instead (scaled so the measured
// objects keep the same total weight); every other caller gets DCS's value.
uint8_t* g_sceneLo = nullptr;
uint8_t* g_sceneHi = nullptr;
std::atomic<float> g_scale{0.f};
std::atomic<uint64_t> g_getterCalls{0}, g_getterRewritten{0};

template <int N>
float __fastcall Getter(void* self) {
  if (!g_on.load(std::memory_order_relaxed) || g_faulted.load(std::memory_order_relaxed)) return g_targets[N].getter(self);
  float w = g_targets[N].getter(self);
  uint8_t* ret = static_cast<uint8_t*>(_ReturnAddress());
  if (ret < g_sceneLo || ret >= g_sceneHi) return w;
  g_getterCalls.fetch_add(1, std::memory_order_relaxed);
  Slot* s = Find(self, true);
  if (!s) return w;
  Seen(*s);
  if (s->orig.load(std::memory_order_relaxed) != w) s->orig.store(w, std::memory_order_relaxed);
  float c = s->cost.load(std::memory_order_relaxed);
  float k = g_scale.load(std::memory_order_relaxed);
  if (!g_on.load(std::memory_order_relaxed) || c <= 0 || k <= 0) return w;
  g_getterRewritten.fetch_add(1, std::memory_order_relaxed);
  return std::max(0.05f, c * k);
}

// Called before each collect: scale = sum of DCS weights / sum of costs over
// the measured objects, so the rewritten weights keep DCS's total.
inline void AddSlot(size_t i, double& w, double& c) {
  void* o = g_table[i].obj.load(std::memory_order_relaxed);
  if (!o || o == kTomb) return;
  float cc = g_table[i].cost.load(std::memory_order_relaxed);
  float oo = g_table[i].orig.load(std::memory_order_relaxed);
  if (cc > 0 && oo > 0) {
    w += oo;
    c += cc;
  }
}
// The whole table (the old walk; the tests compare it with UpdateScale's).
float ScaleFullScan() {
  double w = 0, c = 0;
  for (size_t i = 0; i < kTable; ++i) AddSlot(i, w, c);
  return c > 0 ? static_cast<float>(w / c) : 0.f;
}
float ScaleOccupied() {
  double w = 0, c = 0;
  for (size_t k = 0; k < kOccWords; ++k) {
    uint64_t m = g_occ[k].load(std::memory_order_relaxed);
    while (m) {
      unsigned long b;
      _BitScanForward64(&b, m);
      m &= m - 1;
      AddSlot(k * 64 + b, w, c);
    }
  }
  return c > 0 ? static_cast<float>(w / c) : 0.f;
}
void UpdateScale() { g_scale.store(ScaleOccupied(), std::memory_order_relaxed); }

// Scene's partition code in image `scene` through Engine `e` (production: the payload's; tests: a private one).
// nullptr: verified; else the resolver's line.
const char* SceneIn(resolve::Engine& e, const uint8_t* scene) {
  static std::string why;
  e.ResolveModule(resolve::gen::kScene, scene);
  const resolve::Engine::Decision d = e.Lever(resolve::gen::kLeverCostWeights);
  if (d.ready) return nullptr;
  why = d.line;
  return why.c_str();
}

bool Install() {
  if (g_orig) return true;
  auto* scene = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Scene.dll"));
  if (!scene) return false;
  static bool refused = false;
  if (refused) return false;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = SceneIn(resolve::payload::Get(), scene);
  }
  if (why) {
    Log("partition weights: %s; skipped", why);
    refused = true;
    return false;
  }
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(scene + reinterpret_cast<IMAGE_DOS_HEADER*>(scene)->e_lfanew);
  g_sceneLo = scene;
  g_sceneHi = scene + nt->OptionalHeader.SizeOfImage;
  void* const collects[kTargets] = {reinterpret_cast<void*>(&Hook<0>), reinterpret_cast<void*>(&Hook<1>)};
  void* const getters[kTargets] = {reinterpret_cast<void*>(&Getter<0>), reinterpret_cast<void*>(&Getter<1>)};
  int ok = 0;
  for (int i = 0; i < kTargets; ++i) {
    Target& t = g_targets[i];
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(t.module));
    if (!base) continue;
    uint32_t vtRva = 0;
    resolve::Grant slots[2];
    const char* why = nullptr;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      why = TargetIn(resolve::payload::Get(), i, base, &vtRva, slots);
    }
    if (why) {
      Log("%s; %s skipped", why, t.rtti);
      continue;
    }
    resolve::ledger::Register(slots[0]);
    resolve::ledger::Register(slots[1]);
    auto** vtbl = reinterpret_cast<void**>(base + vtRva);
    t.collect = reinterpret_cast<Fn>(SlotOriginal(&vtbl[1]));
    t.getter = reinterpret_cast<GetterFn>(SlotOriginal(&vtbl[2]));
    if (resolve::ledger::HookSlot(slots[0], collects[i], nullptr) &&
        resolve::ledger::HookSlot(slots[1], getters[i], nullptr))
      ++ok;
  }
  if (!ok) return false;
  g_orig = g_targets[0].collect ? g_targets[0].collect : g_targets[1].collect;
  Log("partition weights: timing %d object classes", ok);
  return true;
}

struct Stats {
  uint64_t entries = 0, matched = 0, rewritten = 0;
};
std::atomic<uint64_t> g_entries{0}, g_matched{0};

bool ClassName(void* obj, char* buf, size_t n) {
  __try {
    void** vt = *static_cast<void***>(obj);
    auto* col = static_cast<uint8_t*>(vt[-1]);
    if (*reinterpret_cast<uint32_t*>(col) != 1) return false;
    uint8_t* base = col - *reinterpret_cast<uint32_t*>(col + 0x14);
    const char* name = reinterpret_cast<const char*>(base + *reinterpret_cast<uint32_t*>(col + 0xC) + 0x10);
    strncpy_s(buf, n, name, _TRUNCATE);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

std::string ClassOf(void* obj) {
  char buf[96];
  return ClassName(obj, buf, sizeof(buf)) ? std::string(buf) : std::string("?");
}

std::atomic<bool> g_censusRequest{false};

// One-shot census of partition entries by object class and weight.
void Census(uint8_t* view) {
  std::map<std::string, std::pair<int, float>> byClass;
  for (int k = 0; k < kCollectionCount; ++k) {
    uint8_t* b = *reinterpret_cast<uint8_t**>(view + kCollections + k * 0x18);
    uint8_t* e = *reinterpret_cast<uint8_t**>(view + kCollections + k * 0x18 + 8);
    if (!b || e <= b) continue;
    for (uint8_t* ent = b; ent < e; ent += kEntryStride) {
      void* obj = *reinterpret_cast<void**>(ent + 8);
      std::string cls = std::to_string(k) + " " + (obj ? ClassOf(obj) : "null");
      if (Find(obj, false)) cls += " [measured]";
      auto& v = byClass[cls];
      v.first++;
      v.second = *reinterpret_cast<float*>(ent + 0x10);
    }
  }
  for (auto& kv : byClass) Log("  partition census: collection %s: %d entries, weight %.2f", kv.first.c_str(), kv.second.first, kv.second.second);
}

// Drops every tombstone: the live slots are inserted again from scratch
// (Apply only; a slot that no longer fits its window is measured again).
void Rebuild() {
  struct Kept {
    void* obj;
    float cost, orig;
    uint32_t seen;
  };
  static std::vector<Kept> live;
  if (live.capacity() < kTable) live.reserve(kTable);  // once: no allocation per rebuild
  live.clear();
  for (Slot& s : g_table) {
    void* o = s.obj.load(std::memory_order_relaxed);
    if (o && o != kTomb)
      live.push_back({o, s.cost.load(std::memory_order_relaxed), s.orig.load(std::memory_order_relaxed),
                      s.seen.load(std::memory_order_relaxed)});
    s.obj.store(nullptr, std::memory_order_relaxed);
    s.cost.store(0, std::memory_order_relaxed);
    s.orig.store(0, std::memory_order_relaxed);
  }
  for (std::atomic<uint64_t>& w : g_occ) w.store(0, std::memory_order_relaxed);
  g_live = 0;
  g_tombs = 0;
  for (const Kept& k : live)
    if (Slot* s = Find(k.obj, true)) {
      s->cost.store(k.cost, std::memory_order_relaxed);
      s->orig.store(k.orig, std::memory_order_relaxed);
      s->seen.store(k.seen, std::memory_order_relaxed);
    }
  g_rebuilds.fetch_add(1, std::memory_order_relaxed);
}

// One epoch: kSweep slots aged; those unused for g_evictAge epochs evicted
// (tombstones), a rebuild once tombstones are an eighth of the table.
void Age() {
  const uint32_t now = g_epoch.fetch_add(1, std::memory_order_relaxed) + 1;
  const uint32_t age = g_evictAge.load(std::memory_order_relaxed);
  for (uint32_t k = 0; k < kSweep; ++k) {
    Slot& s = g_table[g_cursor];
    g_cursor = (g_cursor + 1) & (kTable - 1);
    void* o = s.obj.load(std::memory_order_relaxed);
    if (!o || o == kTomb || now - s.seen.load(std::memory_order_relaxed) <= age) continue;
    s.obj.store(kTomb, std::memory_order_relaxed);
    s.cost.store(0, std::memory_order_relaxed);
    s.orig.store(0, std::memory_order_relaxed);
    OccClear(s);
    g_live.fetch_sub(1, std::memory_order_relaxed);
    g_tombs.fetch_add(1, std::memory_order_relaxed);
    g_evicted.fetch_add(1, std::memory_order_relaxed);
  }
  if (g_tombs.load(std::memory_order_relaxed) > kTable / 8) Rebuild();
}

// Before the collect call (render thread, pool idle).
void Apply(uint8_t* view) {
  Age();
  UpdateScale();
  if (g_censusRequest.exchange(false)) Census(view);
}

}  // namespace partw
