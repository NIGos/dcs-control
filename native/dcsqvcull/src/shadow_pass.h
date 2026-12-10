// Cascade shadow pass instrumentation (GraphicsCore.dll). The execute callback
// of each cascade's rendering pass draws its caster list in order:
//   vtable 0x1800d9b68 slot 19 -> thunk 0x1800a6ec0 (rcx = pass, rdx = ctx)
//   -> 0x1800a5500 (pass+0x60 data, pass+0x48 resources, ctx)
// The caster list is ctx[0]+0x438 + word[[pass+0x48+0x10]+0x38] * 24, an
// ed::vector<ISceneRenderable*>. We measure time per cascade and how often
// consecutive casters switch model (renderable vtable + [r+0x10]), versus the
// minimum if they were grouped. Depth-only output does not depend on order.
// Update-robust wave 2: found by content on any build (ResolveIn below; the RVAs above are the analysed build's),
// vt[19] written only through the resolver's grant.
// Included once from main.cpp after the globals it uses (Log, g_qpcToUs).
#pragma once

namespace shadowpass {

constexpr uint32_t kVtableRva = 0xd9b68;
constexpr int kExecSlot = 19;
constexpr uint32_t kThunkRva = 0xa6ec0;

using ExecFn = void(__fastcall*)(void* pass, void* ctx);
ExecFn g_orig = nullptr;
std::atomic<bool> g_recording{false};

struct Stat {
  uint64_t calls = 0, casters = 0, switches = 0, distinct = 0;
  double us = 0;
};
std::mutex g_mutex;
Stat g_stat;

// The pass's resources (thunk `lea rdx, [rcx+RES]`) and the context's caster vectors (the body's [[ctx]+VECTORS]),
// learnt from GraphicsCore's code at Install (update-robust wave 2); the analysed values until then.
uint32_t g_resOff = 0x48, g_vectorsOff = 0x438;

// Returns the caster vector {begin, end, cap} or nullptr. SEH guarded.
void** CasterVector(void* pass, void* ctx) {
  __try {
    auto res = static_cast<uint8_t*>(pass) + g_resOff;
    auto node = *reinterpret_cast<uint8_t**>(res + 0x10);
    if (!node) return nullptr;
    int16_t idx = *reinterpret_cast<int16_t*>(node + 0x38);
    if (idx == -1) return nullptr;
    auto ctx0 = *reinterpret_cast<uint8_t**>(ctx);
    auto base = *reinterpret_cast<uint8_t**>(ctx0 + g_vectorsOff);
    if (!base) return nullptr;
    return reinterpret_cast<void**>(base + idx * 24);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

struct Key {
  void* vt;
  void* model;
  bool operator==(const Key& o) const { return vt == o.vt && model == o.model; }
};

bool ReadKey(void* r, Key* k) {
  __try {
    k->vt = *reinterpret_cast<void**>(r);
    k->model = *reinterpret_cast<void**>(static_cast<uint8_t*>(r) + 0x10);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void Analyse(void** vec, Stat& s) {
  auto b = static_cast<void**>(vec[0]);
  auto e = static_cast<void**>(vec[1]);
  if (!b || e < b || e - b > 200000) return;
  size_t n = static_cast<size_t>(e - b);
  s.casters += n;
  std::vector<Key> keys;
  keys.reserve(n);
  Key prev{}, k{};
  for (size_t i = 0; i < n; ++i) {
    if (!ReadKey(b[i], &k)) return;
    if (i == 0 || !(k == prev)) s.switches++;
    prev = k;
    keys.push_back(k);
  }
  std::sort(keys.begin(), keys.end(), [](const Key& x, const Key& y) {
    return x.vt != y.vt ? x.vt < y.vt : x.model < y.model;
  });
  s.distinct += static_cast<uint64_t>(std::unique(keys.begin(), keys.end()) - keys.begin());
}

// Optional wrapper around the cascade execute (shadow_batch.h): it calls
// `orig` itself (possibly twice in its verification mode); nullptr when unused.
using WrapFn = void (*)(void* pass, void* ctx, ExecFn orig);
std::atomic<WrapFn> g_wrap{nullptr};

// Optional innermost stand-in for DCS's execute (cascade_cache.h, R33): when
// set, every wrapper's `orig` is this function, which calls g_orig itself
// (so it sees the caster list the wrappers handed to DCS's loop). nullptr
// when unused: the chain is exactly as before.
std::atomic<ExecFn> g_inner{nullptr};

ExecFn Innermost() {
  const ExecFn i = g_inner.load(std::memory_order_relaxed);
  return i ? i : g_orig;
}

void CallOrig(void* pass, void* ctx) {
  const ExecFn o = Innermost();
  if (WrapFn w = g_wrap.load(std::memory_order_relaxed)) return w(pass, ctx, o);
  o(pass, ctx);
}

void __fastcall Hook(void* pass, void* ctx) {
  if (!g_recording.load(std::memory_order_relaxed)) return CallOrig(pass, ctx);
  Stat local;
  if (void** vec = CasterVector(pass, ctx)) Analyse(vec, local);
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  CallOrig(pass, ctx);
  QueryPerformanceCounter(&b);
  local.calls = 1;
  local.us = (b.QuadPart - a.QuadPart) * g_qpcToUs;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_stat.calls += local.calls;
  g_stat.casters += local.casters;
  g_stat.switches += local.switches;
  g_stat.distinct += local.distinct;
  g_stat.us += local.us;
}

struct Resolved {
  uint32_t vt = 0, thunk = 0, res = 0, vectors = 0;
  resolve::Grant slot;  // vt[19]
};

// GraphicsCore image `gc` through Engine `e` (update-robust wave 2: resolve/manifest_gen.h kLeverCascadeShadowExec):
// the pass vtable by its RTTI class, the body by its masked hash, vt[19] one of the verified thunks reaching it, the
// resources and caster-vector offsets learnt from their instructions. nullptr, or the refusal.
const char* ResolveIn(resolve::Engine& e, const uint8_t* gc, Resolved* r) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  e.ResolveModule(rg::kGraphicsCore, gc);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverCascadeShadowExec);
  if (!d.ready) {
    line = "shadow pass: " + d.line;
    return line.c_str();
  }
  r->vt = e.Dep(rg::GC_cspVtbl).rva;
  auto** vt = reinterpret_cast<void**>(const_cast<uint8_t*>(gc) + r->vt);
  void* target = resolve::g_slotRead ? resolve::g_slotRead(&vt[kExecSlot]) : vt[kExecSlot];
  const uint32_t t = resolve::pe::PtrToRva(gc, reinterpret_cast<uint64_t>(target));
  bool atThunk = false;
  for (uint32_t s : e.Dep(rg::GC_cspThunk).sites) atThunk = atThunk || (t && s == t);
  if (!atThunk) return "shadow pass: the cascade pass vt[19] is not a verified thunk to its execute body";
  const int64_t res = e.Dep(rg::GC_cspResources).value, vec = e.Dep(rg::GC_cspVectors).value;
  if (res < 0 || res >= 0x1000 || vec < 0 || vec >= 0x10000) return "shadow pass: a learnt offset is out of range";
  r->thunk = t;
  r->res = static_cast<uint32_t>(res);
  r->vectors = static_cast<uint32_t>(vec);
  r->slot = e.GrantFor(rg::GC_cspVtbl, kExecSlot * sizeof(void*), sizeof(void*));
  if (!r->slot.ok()) return "shadow pass: no write grant for vt[19]";
  return nullptr;
}

void Install() {
  if (g_orig) return;
  HMODULE gc = GetModuleHandleW(L"GraphicsCore.dll");
  if (!gc) return;
  auto base = reinterpret_cast<uint8_t*>(gc);
  Resolved r;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), base, &r);
  }
  if (why) {
    Log("%s; skipped", why);
    return;
  }
  g_resOff = r.res;
  g_vectorsOff = r.vectors;
  resolve::ledger::Register(r.slot);
  if (!resolve::ledger::HookSlot(r.slot, reinterpret_cast<void*>(&Hook), reinterpret_cast<void**>(&g_orig))) return;
  Log("shadow pass: hooked cascade execute");
}

void Measure(int ms, std::atomic<uint64_t>& frameCounter) {
  if (!g_orig) {
    Log("  shadow pass not hooked");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stat = Stat{};
  }
  uint64_t f0 = frameCounter.load();
  g_recording = true;
  Sleep(ms);
  g_recording = false;
  Sleep(50);
  uint64_t frames = frameCounter.load() - f0;
  Stat s;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    s = g_stat;
  }
  if (!frames || !s.calls) {
    Log("  no cascade passes recorded");
    return;
  }
  double f = static_cast<double>(frames);
  Log("  cascades/frame %.2f, shadow pass %.2f ms/frame, casters/frame %.0f", s.calls / f, s.us / 1000.0 / f,
      s.casters / f);
  Log("  model switches/frame %.0f vs minimum %.0f (distinct models per cascade, summed)", s.switches / f,
      s.distinct / f);
}

}  // namespace shadowpass
