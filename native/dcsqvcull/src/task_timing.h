// Per-task timing of Scene.dll's culling tasks. collectSceneObjectsRenderables
// runs one std::function task per (object collection, unique frustum group);
// their lambdas are forEachCollection<6>::collectSceneObjectsInFrustum2<N>.
// The std::function implementation vtables are not exported. Update-robust
// S7a: each one is found by its RTTI name and its _Do_call (slot 2) by its
// masked hash (resolve/manifest_gen.h lever TaskTiming); the task's group
// pointer (self + 0x10) is learnt from every _Do_call's loads of it. Each
// slot is written only through its grant. Each task's wall time is attributed
// to its collection and to the viewport tag / shading model of the group's
// representative CollectionInfo.
// Included once from main.cpp after the globals it uses (Log, g_qpcToUs).
#pragma once

namespace ttiming {

constexpr int kSiteCount = 7;  // collectSceneObjectsInFrustum2<0..6>: the collection index
constexpr uint32_t kGroupOff = 0x10;  // _Func_impl + 0x10: the task's group (learnt: scene.cullTask.group)
// The analysed build's places (Scene.dll 2.9.30 .. 2.9.33): test oracles only.
const uint32_t kHintVt[kSiteCount] = {0x2af68, 0x2b050, 0x2b118, 0x2b198, 0x2b2e8, 0x2b418, 0x2b488};

struct Resolved {
  uint32_t vt[kSiteCount] = {}, call[kSiteCount] = {};
  resolve::Grant slot[kSiteCount];
};
// nullptr when every task type verified (r filled), else the refusal.
inline const char* ResolveIn(resolve::Engine& e, const uint8_t* scene, Resolved* r) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  static const uint16_t kVt[kSiteCount] = {rg::SC_cullTaskVtbl0, rg::SC_cullTaskVtbl1, rg::SC_cullTaskVtbl2,
                                           rg::SC_cullTaskVtbl3, rg::SC_cullTaskVtbl4, rg::SC_cullTaskVtbl5,
                                           rg::SC_cullTaskVtbl6};
  static const uint16_t kCall[kSiteCount] = {rg::SC_cullTaskCall0, rg::SC_cullTaskCall1, rg::SC_cullTaskCall2,
                                             rg::SC_cullTaskCall3, rg::SC_cullTaskCall4, rg::SC_cullTaskCall5,
                                             rg::SC_cullTaskCall6};
  e.ResolveModule(rg::kScene, scene);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverTaskTiming);
  if (!d.ready) {
    line = d.line;
    return line.c_str();
  }
  if (e.Dep(rg::SC_cullTaskGroup).value != kGroupOff) return "task timing: the task's group pointer moved";
  for (int i = 0; i < kSiteCount; ++i) {
    r->vt[i] = e.Dep(kVt[i]).rva;
    r->call[i] = e.Dep(kCall[i]).rva;
    r->slot[i] = e.GrantFor(kVt[i], 2 * sizeof(void*), sizeof(void*));
    if (!r->slot[i].ok()) return "task timing: no write grant";
  }
  return nullptr;
}

using DoCall = void(__fastcall*)(void*);
DoCall g_orig[kSiteCount];

struct Key {
  int collection;
  uint32_t tag;
  uint16_t shading;
  bool operator<(const Key& o) const {
    return std::tie(collection, tag, shading) < std::tie(o.collection, o.tag, o.shading);
  }
};
struct Stat {
  uint64_t calls = 0;
  double totalUs = 0, maxUs = 0;
};
std::mutex g_mutex;
std::map<Key, Stat> g_stats;
std::atomic<bool> g_recording{false};

// Reads the representative CollectionInfo of a task (self+0x10 -> group,
// group[0] -> info). Kept separate: __try cannot share a frame with objects
// that need unwinding.
void ReadGroup(void* self, uint32_t* tag, uint16_t* shading) {
  if (!layout::Verified()) return;  // S6: CollectionInfo not verified in this Scene.dll (the key stays unknown)
  __try {
    auto group = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(self) + kGroupOff);
    auto info = group ? *reinterpret_cast<uint8_t**>(group) : nullptr;
    if (info) {
      *tag = *reinterpret_cast<uint32_t*>(info + layout::kCiViewportTag);
      *shading = *reinterpret_cast<uint16_t*>(info + layout::kCiShadingModel);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

void Record(int collection, void* self, double us) {
  Key k{collection, 0xffffffffu, 0xffff};
  ReadGroup(self, &k.tag, &k.shading);
  std::lock_guard<std::mutex> lock(g_mutex);
  Stat& s = g_stats[k];
  s.calls++;
  s.totalUs += us;
  if (us > s.maxUs) s.maxUs = us;
}

template <int I>
void __fastcall Hook(void* self) {
  if (!g_recording.load(std::memory_order_relaxed)) return g_orig[I](self);
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  g_orig[I](self);
  QueryPerformanceCounter(&b);
  Record(I, self, (b.QuadPart - a.QuadPart) * g_qpcToUs);
}

void* const kHooks[kSiteCount] = {&Hook<0>, &Hook<1>, &Hook<2>, &Hook<3>, &Hook<4>, &Hook<5>, &Hook<6>};

void Install(HMODULE scene) {
  if (!scene) return;
  Resolved r;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), reinterpret_cast<const uint8_t*>(scene), &r);
  }
  if (why) {
    Log("task timing: %s; not installed", why);
    return;
  }
  int ok = 0;
  for (int i = 0; i < kSiteCount; ++i) {
    resolve::ledger::Register(r.slot[i]);
    if (!resolve::ledger::HookSlot(r.slot[i], kHooks[i], reinterpret_cast<void**>(&g_orig[i]))) {
      Log("task timing: collection %d slot could not be written; skipped", i);
      continue;
    }
    ++ok;
  }
  Log("task timing: %d/%d culling task types hooked", ok, kSiteCount);
}

// Records for `ms` milliseconds and logs the tasks sorted by time per frame.
void Measure(int ms, std::atomic<uint64_t>& frameCounter) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stats.clear();
  }
  uint64_t f0 = frameCounter.load();
  g_recording = true;
  Sleep(ms);
  g_recording = false;
  uint64_t frames = frameCounter.load() - f0;
  std::map<Key, Stat> snap;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    snap.swap(g_stats);
  }
  if (!frames) {
    Log("  no frames");
    return;
  }
  double f = static_cast<double>(frames);
  std::vector<std::pair<Key, Stat>> v(snap.begin(), snap.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.totalUs > b.second.totalUs; });
  double sum = 0;
  double perCollection[8] = {};
  for (auto& kv : v) {
    sum += kv.second.totalUs;
    if (kv.first.collection >= 0 && kv.first.collection < 8) perCollection[kv.first.collection] += kv.second.totalUs;
  }
  Log("  task CPU %.2f ms/frame over %llu frames (sum of all culling tasks)", sum / 1000.0 / f,
      static_cast<unsigned long long>(frames));
  for (int c = 0; c < 7; ++c) Log("    collection %d: %.2f ms/frame", c, perCollection[c] / 1000.0 / f);
  Log("  longest tasks (collection, viewport tag, shading model):");
  for (size_t i = 0; i < v.size() && i < 20; ++i) {
    const Key& k = v[i].first;
    const Stat& s = v[i].second;
    Log("    col %d tag %5d shading %3d: %.3f ms/frame, %.2f calls/frame, max %.3f ms", k.collection,
        static_cast<int>(k.tag), k.shading, s.totalUs / 1000.0 / f, s.calls / f, s.maxUs / 1000.0);
  }
}

}  // namespace ttiming
