// Content-gated resolution: the payload's resolver (the generated manifest, the modules loaded in DCS).
//
// One Engine over resolve/manifest_gen.h, a module resolved the first time a lever asks for it (and again when its
// image changes). Levers ask Ready(lever) and write only through Grant(dep). TargetAllowed is the forbidden-zone
// check for code addresses learnt at run time (the dev counters' vtable slots, F4): an address in a module with
// forbidden zones is refused when its function overlaps one, or when the zone cannot be located on this build.
// Header-only, C++17.
#pragma once

#include <windows.h>

#include <mutex>
#include <string>

#include "manifest_gen.h"
#include "resolver.h"

namespace resolve {
namespace payload {

inline std::mutex& Mu() {
  static std::mutex m;
  return m;
}
inline Engine& Get() {
  static Engine e(gen::kManifest);
  return e;
}
inline const uint8_t* ModuleBase(uint8_t module) {
  const wchar_t* name = gen::kModules[module].name;
  return g_moduleBase ? g_moduleBase(name) : reinterpret_cast<const uint8_t*>(GetModuleHandleW(name));
}
// Caller holds Mu().
inline const ModuleRun& Ensure(uint8_t module) { return Get().ResolveModule(module, ModuleBase(module)); }

// Every module of the lever resolved; true when it is Ready. *line: the refusal (logged once per lever).
inline bool Ready(uint16_t lever, std::string* line = nullptr) {
  static bool logged[gen::kLeverCount] = {};
  std::lock_guard<std::mutex> lock(Mu());
  const Lever& l = gen::kLevers[lever];
  for (uint16_t k = 0; k < l.count; ++k) Ensure(gen::kDeps[l.deps[k]].module);
  const Engine::Decision d = Get().Lever(lever);
  if (!d.ready) {
    if (line) *line = d.line;
    if (!logged[lever] && g_log) g_log(d.line.c_str());
    logged[lever] = true;
  }
  return d.ready;
}
// The RVA of a Verified dependency (0 otherwise); its module resolved first.
inline uint32_t Rva(uint16_t dep) {
  std::lock_guard<std::mutex> lock(Mu());
  Ensure(gen::kDeps[dep].module);
  const Outcome& o = Get().Dep(dep);
  return o.state == State::Verified ? o.rva : 0;
}
inline Grant GrantFor(uint16_t dep, uint32_t off = 0, uint32_t len = 0) {
  std::lock_guard<std::mutex> lock(Mu());
  Ensure(gen::kDeps[dep].module);
  return Get().GrantFor(dep, off, len);
}

// The forbidden-zone check of `rva` (a hook or timing target) in module `module` already resolved at `base`.
inline bool AllowedIn(const ModuleRun& run, uint32_t rva, std::string* why) {
  if (!run.forbid.defined) return true;
  const pe::Fn* f = run.idx.Containing(rva);
  const uint32_t b = f ? f->begin : rva, e = f ? f->end : rva + 1;
  if (!run.forbid.Overlaps(b, e)) return true;
  if (why) *why = run.forbid.all ? run.forbid.why : "inside a forbidden zone (zone check)";
  return false;
}

// A code address found at run time may be hooked or timed: it lies in a loaded image, and not in (nor in a function
// overlapping) a forbidden zone of a module that has them. Refused when the zone cannot be located on this build.
inline bool TargetAllowed(const void* p, std::string* why) {
  HMODULE m = nullptr;
  if (!p || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(p), &m) || !m) {
    if (why) *why = "not in a loaded image";
    return false;
  }
  for (uint8_t f = 0; f < gen::kManifest.forbidCount; ++f) {
    const uint8_t module = gen::kManifest.forbids[f].module;
    if (reinterpret_cast<const uint8_t*>(m) != ModuleBase(module)) continue;
    std::lock_guard<std::mutex> lock(Mu());
    const ModuleRun& run = Ensure(module);
    return AllowedIn(run, static_cast<uint32_t>(static_cast<const uint8_t*>(p) - run.base), why);
  }
  return true;
}

}  // namespace payload

inline bool ReadSafe(const void* p, void* out, size_t n) {
  __try {
    memcpy(out, p, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Every leaf of `lever` in module image `base` (as `e` resolved it) has its generated exact bytes (gen::kLeaves):
// the content check of slot targets the resolver takes without a hash. nullptr, or the dependency that differs.
inline const char* LeavesOk(const Engine& e, const uint8_t* base, uint16_t lever) {
  const Lever& l = gen::kLevers[lever];
  for (uint16_t k = 0; k < l.count; ++k) {
    const uint16_t d = l.deps[k];
    for (const LeafBytes* f = gen::kLeaves; f->dep != kNoDep; ++f) {
      if (f->dep != static_cast<int16_t>(d)) continue;
      uint8_t buf[256];
      const Outcome& o = e.Dep(d);
      if (o.state != State::Verified || f->len > sizeof(buf) || !ReadSafe(base + o.rva, buf, f->len) ||
          memcmp(buf, f->bytes, f->len) != 0)
        return gen::kDeps[d].id;
    }
  }
  return nullptr;
}

}  // namespace resolve
