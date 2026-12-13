// Per-thread slabs for edCore's frame heap (TFrameMemoryHeap<1>).
//
// quick_get_memory (edCore 0x20e40) bumps one shared cursor (this+0x18) with
// a locked xadd for every RenderData and renderable the culling tasks create,
// so that cache line bounces between all pool threads. With slabs on, a
// thread takes 4 KB at a time from the original and serves its next requests
// from it. Memory comes from the same heap, 16-byte aligned like the
// original; only addresses differ.
//
// Invalidation: reset_memory<1> is only ever called through the import tables
// of Scene.dll, GraphicsVista.dll and Visualizer.dll (no internal callers in
// edCore [V]); those three imports are hooked to start a new slab generation.
// Near the end of the heap (less than 1 MB left) slabs are not used, so the
// original's behaviour when it runs out is unchanged.
// Update-robust (wave 1, S5): what the slabs rely on is checked by content on
// any build (resolve/manifest_gen.h kLeverFrameHeap): quick_get_memory's whole
// position-free body (16-byte rounding, lock xadd on the cursor at +0x18, the
// limit at +0x10, null past it), reset_memory by its masked hash, and no call
// to reset_memory inside edCore itself (the hooked imports see every reset).
// Included once from main.cpp inside its anonymous namespace.
#pragma once

namespace frameheap {

using GetFn = void*(__fastcall*)(void* heap, size_t size);
using ResetFn = void(__fastcall*)(void* heap);
GetFn g_orig = nullptr;
ResetFn g_origReset = nullptr;
std::atomic<uint64_t>& g_gen = g_frameHeapGen;  // main.cpp: the recorders read it too
std::atomic<bool>& g_on = g_frameHeapOn;
constexpr size_t kSlab = 4096;
constexpr size_t kMinFree = 1 << 20;

// R3: a slab generation of its own, started at every collect call (as allocslab::OnCollect): a slab never outlives one
// culling call even if a reset came by a path the import hooks did not see. The recorders' g_frameHeapGen is left to
// the resets (its readers abort a job when it moves).
std::atomic<uint64_t> g_collectGen{1};
inline void OnCollect() { g_collectGen.fetch_add(1, std::memory_order_acq_rel); }

struct Slab {
  uint64_t gen = 0;
  uint64_t cgen = 0;
  void* heap = nullptr;
  uint8_t* cur = nullptr;
  uint8_t* end = nullptr;
};

void* __fastcall HookGet(void* heap, size_t size) {
  if (!g_on.load(std::memory_order_relaxed)) return g_orig(heap, size);
  const size_t need = (size + 15) & ~static_cast<size_t>(15);
  thread_local Slab s;
  const uint64_t gen = g_gen.load(std::memory_order_acquire);
  const uint64_t cgen = g_collectGen.load(std::memory_order_acquire);
  if (s.gen == gen && s.cgen == cgen && s.heap == heap && static_cast<size_t>(s.end - s.cur) >= need) {
    uint8_t* p = s.cur;
    s.cur += need;
    return p;
  }
  if (need > kSlab / 4) return g_orig(heap, size);
  const uint8_t* cursor = *reinterpret_cast<uint8_t* const volatile*>(static_cast<uint8_t*>(heap) + 0x18);
  const uint8_t* limit = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(heap) + 0x10);
  if (limit < cursor || static_cast<size_t>(limit - cursor) < kMinFree) return g_orig(heap, size);
  auto* block = static_cast<uint8_t*>(g_orig(heap, kSlab));
  if (!block) return g_orig(heap, size);
  s = {gen, cgen, heap, block + need, block + kSlab};
  return block;
}

template <int N>
void __fastcall HookReset(void* heap) {
  g_gen.fetch_add(1, std::memory_order_acq_rel);
  g_origReset(heap);
}

std::atomic<int> g_state{0};

// R3: every loaded module that imports reset_memory<1> from edCore must be one of the hooked three (a reset through
// another importer would not start a new generation). Returns the first other importer's base, or null.
inline HMODULE OtherImporter(const HMODULE* known, int nKnown, const char* dll, const char* func) {
  std::vector<HMODULE> mods(512);
  DWORD need = 0;
  if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)), &need))
    return nullptr;
  if (need > mods.size() * sizeof(HMODULE)) {
    mods.resize(need / sizeof(HMODULE) + 16);
    if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), static_cast<DWORD>(mods.size() * sizeof(HMODULE)),
                               &need))
      return nullptr;
  }
  mods.resize((std::min)(mods.size(), static_cast<size_t>(need / sizeof(HMODULE))));
  for (HMODULE m : mods) {
    bool isKnown = false;
    for (int i = 0; i < nKnown; ++i) isKnown = isKnown || m == known[i];
    if (!isKnown && timercache::FindImport(m, dll, func)) return m;
  }
  return nullptr;
}

// edCore image `ed` through Engine `e` (production: the payload's; tests: a private one). nullptr: verified.
const char* EdCoreIn(resolve::Engine& e, const uint8_t* ed) {
  namespace rg = resolve::gen;
  static std::string why;
  e.ResolveModule(rg::kedCore, ed);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverFrameHeap);
  if (!d.ready) {
    why = d.line;
    return why.c_str();
  }
  const uint32_t get = e.Dep(rg::ED_quickGetMemory).rva, reset = e.Dep(rg::ED_resetMemory).rva;
  if (!resolve::pe::InCode(ed, get, sizeof(rg::kQuickGetMemory)) ||
      memcmp(ed + get, rg::kQuickGetMemory, sizeof(rg::kQuickGetMemory)) != 0)
    return "quick_get_memory differs from the analysed code (cursor +0x18, limit +0x10, 16-byte rounding)";
  for (const resolve::pe::Section& sec : resolve::pe::Sections(ed)) {
    if (!(sec.chars & IMAGE_SCN_MEM_EXECUTE)) continue;
    for (uint32_t r = sec.va; r + 5 <= sec.va + sec.size; ++r)
      if ((ed[r] == 0xE8 || ed[r] == 0xE9) && resolve::pe::Rel32Target(ed, r) == reset)
        return "edCore calls reset_memory itself (a reset the import hooks would not see)";
  }
  return nullptr;
}

// State: 0 not installed (also "not yet": a module still missing, retried by the Apply paths and the recorders'
// once-a-second retry), 2 installing (guard against a concurrent install), 1 installed, -1 a real mismatch (an
// export or an import slot missing in a loaded module), latched for the session.
bool Install() {
  int s = g_state.load();
  if (s != 0) return s == 1;
  constexpr const char* kGet = "?quick_get_memory@?$TFrameMemoryHeap@$00@@QEAAPEAX_K@Z";
  constexpr const char* kReset = "?reset_memory@?$TFrameMemoryHeap@$00@@QEAAXXZ";
  const wchar_t* resetUsers[] = {L"Scene.dll", L"GraphicsVista.dll", L"Visualizer.dll"};
  // Every precondition first, nothing hooked: a module not loaded yet leaves the state at 0.
  auto* ed = GetModuleHandleW(L"edCore.dll");
  HMODULE users[3] = {};
  for (int i = 0; i < 3; ++i) users[i] = GetModuleHandleW(resetUsers[i]);
  if (!ed || !users[0] || !users[1] || !users[2]) return false;
  if (!g_state.compare_exchange_strong(s, 2)) return s == 1;
  {
    const char* why = nullptr;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      why = EdCoreIn(resolve::payload::Get(), reinterpret_cast<const uint8_t*>(ed));
    }
    if (why) {
      Log("frame heap: %s; not installed", why);
      g_state = -1;
      return false;
    }
  }
  auto get = reinterpret_cast<GetFn>(GetProcAddress(ed, kGet));
  auto reset = reinterpret_cast<ResetFn>(GetProcAddress(ed, kReset));
  void** resetSlots[3] = {};
  for (int i = 0; i < 3; ++i) resetSlots[i] = timercache::FindImport(users[i], "edCore.dll", kReset);
  if (!get || !reset || !resetSlots[0] || !resetSlots[1] || !resetSlots[2]) {
    Log("frame heap: edCore.dll exports or a reset_memory import not found (get %d, reset %d, imports %d/%d/%d); "
        "not installed",
        get ? 1 : 0, reset ? 1 : 0, resetSlots[0] ? 1 : 0, resetSlots[1] ? 1 : 0, resetSlots[2] ? 1 : 0);
    g_state = -1;
    return false;
  }
  if (const HMODULE other = OtherImporter(users, 3, "edCore.dll", kReset)) {
    wchar_t name[MAX_PATH] = L"?";
    GetModuleFileNameW(other, name, MAX_PATH);
    Log("frame heap: %ls also imports reset_memory (its resets would not start a new generation); not installed",
        name);
    g_state = -1;
    return false;
  }
  g_orig = get;
  g_origReset = reset;
  void* const resetHooks[] = {reinterpret_cast<void*>(&HookReset<0>), reinterpret_cast<void*>(&HookReset<1>),
                              reinterpret_cast<void*>(&HookReset<2>)};
  int resets = 0;
  for (int i = 0; i < 3; ++i) {
    if (!HookSlot(resetSlots[i], resetHooks[i], nullptr)) break;
    ++resets;
  }
  if (resets != 3) {
    // All three or none: the slots hooked so far go back (the generation would miss the other resets).
    for (int i = 0; i < resets; ++i) UnhookSlot(resetSlots[i], reinterpret_cast<void*>(reset));
    Log("frame heap: could not hook every reset_memory import (%d/3); not installed", resets);
    g_state = -1;
    return false;
  }
  const wchar_t* getUsers[] = {L"NGModel.dll", L"Scene.dll", L"GraphicsVista.dll", L"GraphicsCore.dll", L"Visualizer.dll"};
  int gets = 0;
  for (const wchar_t* u : getUsers) {
    HMODULE m = GetModuleHandleW(u);
    void** slot = m ? timercache::FindImport(m, "edCore.dll", "?quick_get_memory@?$TFrameMemoryHeap@$00@@QEAAPEAX_K@Z") : nullptr;
    if (slot && HookSlot(slot, reinterpret_cast<void*>(&HookGet), nullptr)) ++gets;
  }
  g_state = 1;
  Log("frame heap: quick_get_memory hooked in %d modules, reset_memory in 3", gets);
  return true;
}

}  // namespace frameheap
