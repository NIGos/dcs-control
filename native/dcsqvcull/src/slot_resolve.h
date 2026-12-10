// Update-robust S7c: the vtable slots the developer counters hook (terrain_count.h, terrain_items.h, terrain_phases.h,
// empty_live.h, empty_skip_live.h, motion_probes.h), found and verified by the resolver (resolve/manifest_gen.h): the
// vtable by its RTTI name, the slot's function by its masked hash (or its exact leaf bytes), never a recorded RVA or a
// PE stamp. A slot is written only through the grant of its verified vtable dependency (ledger.h).
//
// Each lever resolves in an Engine the caller gives (production: the payload's, under resolve::payload::Mu(); the
// tests: a private one on a private image). Lever() gives nullptr when Ready, else the resolver's refusal line; At()
// gives the slot of a FunctionBySlot dependency, its grant and the verified function. Hook() registers the grant and
// writes through ledger::HookSlot.
// Included once from main.cpp (main/features.inc) after resolve/payload.h and alloc_slab.h.
#pragma once

#include <string>

namespace slotres {

namespace rg = resolve::gen;

// The lever in engine `e`: every module of it resolved (bases[m]: that module's image, nullptr = not loaded), then
// the decision. nullptr when Ready; else why not (the resolver's line, kept in *keep).
inline const char* Lever(resolve::Engine& e, uint16_t lever, const uint8_t* const* bases, std::string* keep) {
  const resolve::Lever& l = rg::kLevers[lever];
  for (uint16_t k = 0; k < l.count; ++k) {
    const uint8_t m = rg::kDeps[l.deps[k]].module;
    if (!bases[m]) {
      *keep = std::string(l.name) + ": its module is not loaded";
      return keep->c_str();
    }
    e.ResolveModule(m, bases[m]);
  }
  const resolve::Engine::Decision d = e.Lever(lever);
  if (d.ready) return nullptr;
  *keep = d.line;
  return keep->c_str();
}

struct Slot {
  void** slot = nullptr;  // the vtable entry
  void* fn = nullptr;     // DCS's verified function there
  resolve::Grant grant;   // the 8 bytes of the entry (empty: not verified)
  bool ok() const { return slot && fn && grant.ok(); }
};
// The slot of Verified FunctionBySlot dependency `dep` in image `base` (the module `e` resolved there).
inline Slot At(const resolve::Engine& e, const uint8_t* base, uint16_t dep) {
  Slot s;
  const resolve::Dep& d = rg::kDeps[dep];
  if (d.kind != resolve::Kind::Function || d.find != resolve::Find::Slot || d.parent < 0 || !base) return s;
  const resolve::Outcome& vt = e.Dep(static_cast<uint16_t>(d.parent));
  const resolve::Outcome& fn = e.Dep(dep);
  if (vt.state != resolve::State::Verified || fn.state != resolve::State::Verified) return s;
  s.grant = e.GrantFor(static_cast<uint16_t>(d.parent), static_cast<uint32_t>(d.at) * 8, 8);
  s.slot = reinterpret_cast<void**>(const_cast<uint8_t*>(base) + vt.rva + static_cast<uint32_t>(d.at) * 8);
  s.fn = const_cast<uint8_t*>(base) + fn.rva;
  if (!s.grant.Covers(s.slot, sizeof(void*))) s = Slot{};
  return s;
}

// The payload's engine, under its lock: `lever` with the modules loaded in DCS. nullptr when Ready.
inline const char* PayloadLever(uint16_t lever, std::string* keep) {
  const uint8_t* bases[rg::kModuleCount] = {};
  for (uint8_t m = 0; m < rg::kModuleCount; ++m) bases[m] = resolve::payload::ModuleBase(m);
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  return Lever(resolve::payload::Get(), lever, bases, keep);
}
inline Slot PayloadAt(uint16_t dep) {
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  return At(resolve::payload::Get(), resolve::payload::ModuleBase(rg::kDeps[dep].module), dep);
}

// Writes `hook` into the slot through its grant (registered with the ledger first). *orig: what the slot called
// (DCS's function, or an earlier hook's target through the loader's chain).
inline bool Hook(const Slot& s, void* hook, void** orig) {
  if (!s.ok()) return false;
  resolve::ledger::Register(s.grant);
  return resolve::ledger::HookSlot(s.grant, hook, orig);
}

}  // namespace slotres
