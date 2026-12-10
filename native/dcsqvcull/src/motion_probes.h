// Streaming probes for the motion profile (measurement only, nothing is
// skipped or reordered). Each probe wraps one std::function _Do_call slot
// (known arity: this + up to 3 arguments in registers) and counts calls and
// TSC cycles. Origins: docs/research/R5_motion.md (DCS 2.9.30).
// Update-robust S7c: each lambda's vtable by its full RTTI name and its slot 2
// by its masked hash (resolve/manifest_gen.h kLeverMotion*), any build; the
// Visualizer one is a thunk without .pdata (`movsd xmm0, [rip + k]; jmp [rip +
// iat]`): its shape and its jump slot = edCore's make_render_thread_tasks
// import. Slots are written only through the resolver's grants. The
// edterrainGraphics41 probe is kWrite: forbid.h and the generator's zone_guard
// apply. Removed in S7c: "terrain build objects" (the parseSample lambda that
// calls RegularSquare::buildObjectsForRegularSquare2, whose own lambda calls the
// terrain zone check's decoder): timing it would time the zone check.
// "terrain build spatial" stays: it runs buildSpatial and pushes a pool task
// (a 6-byte state setter); nothing it calls reaches the zone check's code.
// Included once from main.cpp inside its anonymous namespace.
#pragma once

namespace mprobe {

using Fn = uint64_t(__fastcall*)(void*, void*, void*, void*);

struct Probe {
  const char* name;
  uint16_t lever;  // resolve::gen lever
  uint16_t dep;    // its FunctionBySlot dependency (slot 2)
  Fn orig = nullptr;
  std::atomic<uint64_t> calls{0}, cycles{0};
};

Probe g_probes[] = {
    {"frame-start task drain", resolve::gen::kLeverMotionDrain, resolve::gen::VIS_taskDrainCall},
    {"texture mip finalize", resolve::gen::kLeverMotionMip, resolve::gen::DX_mipFinalizeCall},
    {"terrain build spatial", resolve::gen::kLeverMotionSpatial, resolve::gen::ETG_spatialCall},
};
constexpr int kProbes = sizeof(g_probes) / sizeof(g_probes[0]);

template <int N>
uint64_t __fastcall Hook(void* a, void* b, void* c, void* d) {
  uint64_t t0 = __rdtsc();
  uint64_t r = g_probes[N].orig(a, b, c, d);
  g_probes[N].calls.fetch_add(1, std::memory_order_relaxed);
  g_probes[N].cycles.fetch_add(__rdtsc() - t0, std::memory_order_relaxed);
  return r;
}

template <int... I>
constexpr std::array<void*, sizeof...(I)> MakeHooks(std::integer_sequence<int, I...>) {
  return {reinterpret_cast<void*>(&Hook<I>)...};
}

// Probe p's slot in engine `e` for the module images `bases` (production: the payload's and DCS's modules; tests: a
// private engine and images). nullptr when found, else why not.
const char* ResolveIn(resolve::Engine& e, const Probe& p, const uint8_t* const* bases, slotres::Slot* out) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  if (const char* why = slotres::Lever(e, p.lever, bases, &line)) return why;
  if (p.lever == rg::kLeverMotionDrain) {
    if (e.Dep(rg::VIS_taskDrainSlot).rva != e.Dep(rg::VIS_impRtTasks).rva)
      return "the task drain lambda does not jump through make_render_thread_tasks' import";
    const uint8_t* f = bases[rg::kVisualizer] + e.Dep(rg::VIS_taskDrainCall).rva;
    static const uint8_t kMovsd[4] = {0xF2, 0x0F, 0x10, 0x05}, kJmp[3] = {0x48, 0xFF, 0x25};
    uint8_t b[11];
    if (!resolve::ReadSafe(f, b, sizeof b) || memcmp(b, kMovsd, 4) != 0 || memcmp(b + 8, kJmp, 3) != 0)
      return "the task drain lambda is not `movsd xmm0, [rip]; jmp [rip]`";
  }
  *out = slotres::At(e, bases[rg::kDeps[p.dep].module], p.dep);
  return out->ok() ? nullptr : "no write grant";
}

bool g_installed = false;

void Install() {
  if (g_installed) return;
  g_installed = true;
  static const auto hooks = MakeHooks(std::make_integer_sequence<int, kProbes>{});
  const uint8_t* bases[resolve::gen::kModuleCount] = {};
  for (uint8_t m = 0; m < resolve::gen::kModuleCount; ++m) bases[m] = resolve::payload::ModuleBase(m);
  int ok = 0;
  for (int i = 0; i < kProbes; ++i) {
    Probe& p = g_probes[i];
    slotres::Slot sl;
    const char* why = nullptr;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      why = ResolveIn(resolve::payload::Get(), p, bases, &sl);
    }
    if (why) {
      Log("motion probe %s: %s; skipped", p.name, why);
      continue;
    }
    p.orig = reinterpret_cast<Fn>(SlotOriginal(sl.slot));
    if (slotres::Hook(sl, hooks[i], nullptr)) {
      ++ok;
      Log("motion probe %s: %s", p.name, resolve::gen::kLevers[p.lever].name);
    } else {
      p.orig = nullptr;
    }
  }
  Log("motion probes: %d/%d installed", ok, kProbes);
}

struct Snap {
  uint64_t calls[kProbes];
  uint64_t cycles[kProbes];
};
Snap Take() {
  Snap s{};
  for (int i = 0; i < kProbes; ++i) {
    s.calls[i] = g_probes[i].calls.load(std::memory_order_relaxed);
    s.cycles[i] = g_probes[i].cycles.load(std::memory_order_relaxed);
  }
  return s;
}

}  // namespace mprobe
