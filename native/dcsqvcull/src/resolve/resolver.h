// Content-gated resolution (update-robust plan §2.4): the resolver.
//
// Resolves every dependency of a module once, when a lever first asks for it (config thread / worker; read only),
// in manifest order (parents before children). Each dependency ends in one state:
//   Verified{rva, how}  found by content and every check passed;
//   Missing             nothing matches;
//   Ambiguous{n}        more than one candidate: refused, never "the first one";
//   Changed             found, but its bytes, extent, call target or extracted values disagree;
//   Forbidden           a kWrite dependency inside (or a module that cannot locate) a forbidden zone (forbid.h).
// A lever is Ready only when every non-soft dependency is Verified; otherwise it is refused with one log line that
// names every refusing dependency (Engine::Lever),
//   resolve: <Lever> off: <dep> <state>: <why> (<module> 0x<stamp>); <dep> ...; +N resting on them
// and each module gets a summary line. The PE stamp plays no part in any decision: it is part of the cache key
// (with SizeOfImage and the code digest) and a log label. A cache hit only says where to look; every check runs
// again there, and a failed one drops the entry and re-scans (cache.h).
//
// Writes go through ledger.h's Grant, which only this file makes from a Verified dependency. Header-only, C++17.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "../sigscan.h"
#include "cache.h"
#include "dep.h"
#include "forbid.h"
#include "ledger.h"
#include "pe.h"

namespace resolve {

enum class State : uint8_t { Unresolved, Verified, Missing, Ambiguous, Changed, Forbidden };
enum class How : uint8_t { None, Masked, Extracted, Name };

inline const char* StateName(State s) {
  switch (s) {
    case State::Verified: return "verified";
    case State::Missing: return "missing";
    case State::Ambiguous: return "ambiguous";
    case State::Changed: return "changed";
    case State::Forbidden: return "forbidden";
    default: return "unresolved";
  }
}

struct Outcome {
  State state = State::Unresolved;
  How how = How::None;
  uint32_t rva = 0, len = 0;
  int64_t value = 0;
  int count = 0;                // candidates (Ambiguous), sites (kMulti)
  std::vector<uint32_t> sites;  // kMulti call sites
  std::string why;
};

// Module unloads seen by the loader (LdrRegisterDllNotification). A resolution belongs to one image, not to an
// address: a freed image's address can come back for another image, so a loader-mapped module's resolution is
// dropped once the loader reports its base unloaded. The callback runs under the loader lock and only stores into a
// ring of atomics. Started by the first resolution; the payload calls Stop before it can be unloaded (the callback
// lives in its module), and it is never registered again after that.
namespace unload {

constexpr uint32_t kRing = 256;
struct NotifyData {
  ULONG Flags;
  const void* FullDllName;
  const void* BaseDllName;
  void* DllBase;
  ULONG SizeOfImage;
};
inline std::atomic<uint64_t> g_epoch{0};  // unloads seen; entry e lives in slot e % kRing
inline std::atomic<uintptr_t> g_base[kRing] = {};
inline std::atomic<uint64_t> g_at[kRing] = {};
inline std::atomic<void*> g_cookie{nullptr};
inline std::atomic<bool> g_tried{false}, g_stopped{false};

inline VOID CALLBACK OnNotify(ULONG reason, const NotifyData* d, PVOID) {
  if (reason != 2 || !d) return;  // 2 = unloaded
  const uint64_t e = g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
  g_base[e % kRing].store(reinterpret_cast<uintptr_t>(d->DllBase), std::memory_order_relaxed);
  g_at[e % kRing].store(e, std::memory_order_release);
}
inline void Unregister(void* cookie) {
  using UnregFn = LONG(NTAPI*)(PVOID);
  if (const auto f = reinterpret_cast<UnregFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnregisterDllNotification")))
    f(cookie);
}
inline bool Active() { return g_cookie.load() != nullptr; }
inline void Start() {
  if (g_tried.exchange(true) || g_stopped.load()) return;
  using RegFn = LONG(NTAPI*)(ULONG, VOID(CALLBACK*)(ULONG, const NotifyData*, PVOID), PVOID, PVOID*);
  const auto reg = reinterpret_cast<RegFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
  void* cookie = nullptr;
  if (!reg || reg(0, &OnNotify, nullptr, &cookie) != 0 || !cookie) return;
  g_cookie.store(cookie);
  if (g_stopped.load())  // a Stop that ran meanwhile found no cookie
    if (void* c = g_cookie.exchange(nullptr)) Unregister(c);
}
inline void Stop() {
  g_stopped.store(true);
  if (void* c = g_cookie.exchange(nullptr)) Unregister(c);
}
inline uint64_t Epoch() { return g_epoch.load(std::memory_order_acquire); }
// The loader unloaded an image at `base` after `since` (an Epoch()). More unloads than the ring holds: the entries
// in between are lost, so the answer is yes (the resolution is redone, never trusted blindly).
inline bool Since(const uint8_t* base, uint64_t since) {
  const uint64_t now = Epoch();
  if (now == since) return false;
  if (now - since > kRing) return true;
  for (uint64_t e = since + 1; e <= now; ++e)
    if (g_at[e % kRing].load(std::memory_order_acquire) == e &&
        g_base[e % kRing].load(std::memory_order_relaxed) == reinterpret_cast<uintptr_t>(base))
      return true;
  return false;
}

}  // namespace unload

struct ModuleRun {
  const uint8_t* base = nullptr;
  bool loaderMapped = false;  // the loader's image (identity by its unload notification); else a private mapping
  uint64_t unloadEpoch = 0;   // unload::Epoch() when resolved
  uint64_t headers = 0;       // FNV of the PE headers (stamp, size, section table)
  cache::Key key;
  pe::FnIndex idx;
  ForbidSet forbid;
  bool fromCache = false, staleCache = false, cacheWritten = false;
  int deps = 0, verified = 0, refused = 0, moved = 0;
};

// Set by the payload: its Log, and SlotOriginal (a slot one of our hooks replaced reads DCS's function).
inline void (*g_log)(const char* line) = nullptr;
inline void* (*g_slotRead)(void** slot) = nullptr;
// Tests: module name -> image (a private mapping). Null: GetModuleHandleW.
inline const uint8_t* (*g_moduleBase)(const wchar_t* name) = nullptr;

inline void Logf(const char* fmt, ...) {
  if (!g_log) return;
  char line[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  g_log(line);
}

class Engine {
 public:
  explicit Engine(const Manifest& m) : m_(m), out_(m.depCount), runs_(m.moduleCount) {}

  const Manifest& manifest() const { return m_; }
  const Outcome& Dep(uint16_t id) const { return out_[id]; }
  const ModuleRun& Run(uint8_t module) const { return runs_[module]; }
  std::vector<std::string> lines;  // every log line this engine wrote (tests read them)

  // Resolves every dependency of `module` in the image at `base`: again when it is another image than the one
  // resolved last (SameImage), or with `force`.
  const ModuleRun& ResolveModule(uint8_t module, const uint8_t* base, bool useCache = true, bool force = false) {
    unload::Start();
    ModuleRun& run = runs_[module];
    if (!force && base && SameImage(run, base)) return run;
    run = ModuleRun{};
    run.base = base;
    for (uint16_t i = 0; i < m_.depCount; ++i)
      if (m_.deps[i].module == module) out_[i] = Outcome{};
    if (!base || !pe::Nt(base)) return run;
    run.unloadEpoch = unload::Epoch();
    run.loaderMapped = LoaderImage(base);
    run.headers = HeaderDigest(base);
    run.idx.Build(base);
    run.key = {m_.modules[module].name, pe::Stamp(base), pe::SizeOfImage(base), pe::TextDigest(base)};
    cache::File file;
    const bool hit = useCache && cache::Read(run.key, m_.version, file);
    bool done = false;
    if (hit) {
      done = Attempt(module, &file);
      if (!done) {
        run.staleCache = true;
        Log("resolve: %ls: the cached resolution no longer verifies; resolved again by content", m_.modules[module].name);
      }
    }
    if (!done) Attempt(module, nullptr);
    run.fromCache = done;
    ApplyForbid(module);
    for (uint16_t i = 0; i < m_.depCount; ++i) {
      if (m_.deps[i].module != module || (m_.deps[i].flags & kAnchor)) continue;
      ++run.deps;
      if (out_[i].state == State::Verified) {
        ++run.verified;
        if (m_.deps[i].hint && m_.deps[i].kind != Kind::Field && out_[i].rva != m_.deps[i].hint) ++run.moved;
      } else {
        ++run.refused;
      }
    }
    if (useCache && !done) run.cacheWritten = WriteCache(module);
    Log("resolve: %ls 0x%08x: %d verified (%d moved%s), %d refused%s", m_.modules[module].name, run.key.stamp,
         run.verified, run.moved, run.fromCache ? ", from the cache, re-verified" : "", run.refused,
         run.forbid.all ? "; forbidden zone not located: every write in this module refused" : "");
    return run;
  }

  struct Decision {
    bool ready = false;
    int dep = -1;                    // the first refusing dependency
    std::vector<uint16_t> refusing;  // every refusing dependency, in the lever's order
    std::string line;
  };
  // Every non-soft dependency Verified (their modules must have been resolved). A refusal names every dependency
  // that refuses, in one line, so one log after a DCS update shows all that changed for the lever:
  //   resolve: <Lever> off: <dep> <state>: <why> (<module> 0x<stamp>); <dep> <state>: <why> (<module> 0x<stamp>);
  //   ...; +N resting on them
  // The first entry is the first refusing dependency, then the other causes. A dependency refused only because one
  // it rests on is refused ("needs <dep>", "no use") is counted at the end, not listed (the resolve report lists them all).
  Decision Lever(uint16_t lever) const {
    Decision d;
    const resolve::Lever& l = m_.levers[lever];
    int resting = 0, more = 0;
    for (uint16_t k = 0; k < l.count; ++k) {
      const uint16_t id = l.deps[k];
      if (out_[id].state == State::Verified || (m_.deps[id].flags & kSoft)) continue;
      const bool first = d.refusing.empty();
      d.refusing.push_back(id);
      if (first) {
        d.dep = id;
        d.line = std::string("resolve: ") + l.name + " off: ";
      } else if (RestsOnRefused(out_[id])) {
        ++resting;
        continue;
      } else if (d.line.size() > kLineRoom) {  // the payload's log line holds 2047 characters, prefixes included
        ++more;
        continue;
      } else {
        d.line += "; ";
      }
      d.line += Describe(id);
    }
    if (d.refusing.empty()) {
      d.ready = true;
      return d;
    }
    if (more) d.line += "; +" + std::to_string(more) + " more";
    if (resting) d.line += "; +" + std::to_string(resting) + " resting on them";
    return d;
  }
  static constexpr size_t kLineRoom = 1500;
  // "<dep> <state>: <why> (<module> 0x<stamp>)" of a dependency that is not Verified.
  std::string Describe(uint16_t id) const {
    const resolve::Dep& dep = m_.deps[id];
    const Outcome& o = out_[id];
    const ModuleRun& run = runs_[dep.module];
    char tail[160];
    snprintf(tail, sizeof(tail), " (%ls 0x%08x)", m_.modules[dep.module].name, run.key.stamp);
    return std::string(dep.id) + " " + (run.base ? StateName(o.state) : "not loaded") + (o.why.empty() ? "" : ": ") +
           o.why + tail;
  }
  // Refused only because a dependency it rests on did not verify: by ParentOk ("needs <dep>"), or a Global / Field
  // none of whose uses lies in a Verified dependency ("no use").
  static bool RestsOnRefused(const Outcome& o) { return o.why.compare(0, 6, "needs ") == 0 || o.why == "no use"; }

  // The extent of a Verified dependency (or [off, off + len) of it) as a write grant; empty otherwise.
  Grant GrantFor(uint16_t id, uint32_t off = 0, uint32_t len = 0) const {
    const Outcome& o = out_[id];
    const ModuleRun& run = runs_[m_.deps[id].module];
    const uint32_t extent = o.len ? o.len : 8;
    if (o.state != State::Verified || !run.base || off > extent) return Grant();
    if (!len) len = extent - off;
    if (len > extent - off) return Grant();
    return GrantMaker::Make(const_cast<uint8_t*>(run.base) + o.rva + off, len, m_.deps[id].id);
  }

 private:
  static bool LoaderImage(const uint8_t* base) {
    HMODULE m = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR>(base), &m) &&
           reinterpret_cast<const uint8_t*>(m) == base;
  }
  static uint64_t HeaderDigest(const uint8_t* base) {
    const auto* nt = pe::Nt(base);
    const uint32_t n = nt ? nt->OptionalHeader.SizeOfHeaders : 0;
    return n ? pe::Fnv(base, n < 0x1000 ? n : 0x1000) : 0;
  }
  // The image at `base` is the one `run` resolved: same address, stamp, size and headers, and
  //  - a loader image: the loader has not unloaded that base since (its notification; without it, headers only:
  //    DCS does not unload its modules);
  //  - a private mapping (tests): the same code-section digest (our own writes go to loader images only).
  // Never keyed on the address alone: a freed image's address can come back for another image.
  static bool SameImage(const ModuleRun& run, const uint8_t* base) {
    if (run.base != base || !pe::Nt(base)) return false;
    if (pe::Stamp(base) != run.key.stamp || pe::SizeOfImage(base) != run.key.size || HeaderDigest(base) != run.headers)
      return false;
    if (run.loaderMapped != LoaderImage(base)) return false;
    if (run.loaderMapped) return !unload::Active() || !unload::Since(base, run.unloadEpoch);
    return pe::TextDigest(base) == run.key.text;
  }

  void Log(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    lines.emplace_back(line);
    if (g_log) g_log(line);
  }

  // One pass over the module's dependencies; with a cache file, at its places only. False: a cached Verified
  // dependency did not verify again (the caller re-scans).
  bool Attempt(uint8_t module, const cache::File* file) {
    for (uint16_t i = 0; i < m_.depCount; ++i) {
      if (m_.deps[i].module != module) continue;
      const cache::DepEntry* e = nullptr;
      if (file)
        for (const cache::DepEntry& c : file->deps)
          if (c.id == m_.deps[i].id) e = &c;
      if (file && !(e && e->state == "verified")) {
        // The cache never vouches for a refusal: anything it did not hold as verified is resolved by content.
        out_[i] = Outcome{};
        ResolveDep(module, i, nullptr);
        continue;
      }
      out_[i] = Outcome{};
      ResolveDep(module, i, e);
      if (e && out_[i].state != State::Verified) return false;
    }
    return true;
  }

  bool WriteCache(uint8_t module) {
    cache::File f;
    f.manifest = m_.version;
    f.key = runs_[module].key;
    for (uint16_t i = 0; i < m_.depCount; ++i) {
      if (m_.deps[i].module != module) continue;
      const Outcome& o = out_[i];
      f.deps.push_back({m_.deps[i].id, StateName(o.state), o.rva, o.value, o.sites});
    }
    return cache::Write(f);
  }

  void Refuse(Outcome& o, State s, std::string why) {
    o.state = s;
    o.why = std::move(why);
  }
  // A parent that is not Verified refuses its child with the parent's state.
  bool ParentOk(uint16_t parent, Outcome& o) {
    const Outcome& p = out_[parent];
    if (p.state == State::Verified) return true;
    Refuse(o, p.state == State::Unresolved ? State::Missing : p.state,
           std::string("needs ") + m_.deps[parent].id + " (" + StateName(p.state) + ")");
    return false;
  }

  void ResolveDep(uint8_t module, uint16_t i, const cache::DepEntry* hint) {
    const resolve::Dep& d = m_.deps[i];
    Outcome& o = out_[i];
    const ModuleRun& run = runs_[module];
    const uint8_t* base = run.base;
    switch (d.kind) {
      case Kind::Function: ResolveFunction(d, o, base, run.idx, hint); break;
      case Kind::Vtable: ResolveVtable(d, o, base, hint); break;
      case Kind::CallSite: ResolveCallSite(d, o, base, hint); break;
      case Kind::Global:
      case Kind::Field: ResolveValue(d, o, base); break;
      case Kind::Import: {
        const uint32_t r = sigscan::ImportSlotRva(base, d.dll, d.name);
        if (!r) Refuse(o, State::Missing, "import not found");
        else o.state = State::Verified, o.how = How::Name, o.rva = r, o.len = 8;
        break;
      }
      case Kind::Export: {
        const uint32_t r = sigscan::ExportRva(base, d.name);
        if (!r) Refuse(o, State::Missing, "export not found");
        else o.state = State::Verified, o.how = How::Name, o.rva = r, o.len = 8;
        break;
      }
    }
    if (hint && o.state == State::Verified && hint->rva != o.rva) Refuse(o, State::Changed, "cached place differs");
  }

  static bool PatternAt(const uint8_t* base, uint32_t at, const sigscan::Pattern& pat) {
    return pe::In(base, at, pat.size()) && pe::InCode(base, at, static_cast<uint32_t>(pat.size())) &&
           sigscan::MatchAt(base + at, pat);
  }
  // Matches of pat in [begin, end) of code (count stops at `limit`).
  static std::vector<uint32_t> Matches(const uint8_t* base, const sigscan::Pattern& pat, uint32_t begin, uint32_t end,
                                       size_t limit) {
    std::vector<uint32_t> hits;
    for (const pe::Section& s : pe::Sections(base)) {
      if (!(s.chars & IMAGE_SCN_MEM_EXECUTE)) continue;
      const uint32_t b = std::max(begin, s.va), e = std::min(end, s.va + s.size);
      if (b >= e) continue;
      std::vector<const uint8_t*> found(limit);
      const size_t n = sigscan::FindAll({base + b, base + e}, pat, found.data(), limit, limit);
      for (size_t k = 0; k < n && k < limit; ++k) hits.push_back(static_cast<uint32_t>(found[k] - base));
      if (hits.size() >= limit) break;
    }
    return hits;
  }

  void ResolveFunction(const resolve::Dep& d, Outcome& o, const uint8_t* base, const pe::FnIndex& idx,
                       const cache::DepEntry* hint) {
    uint32_t rva = 0;
    switch (d.find) {
      case Find::Pattern: {
        sigscan::Pattern pat;
        if (!d.pattern || !sigscan::Parse(d.pattern, pat)) return Refuse(o, State::Missing, "bad pattern");
        if (hint) {
          if (!PatternAt(base, hint->rva - d.patOffset, pat)) return Refuse(o, State::Changed, "pattern not at the cached place");
          rva = hint->rva;
          break;
        }
        const std::vector<uint32_t> hits = Matches(base, pat, 0, 0xffffffffu, 2);
        if (hits.size() != 1) {
          o.count = static_cast<int>(hits.size());
          return Refuse(o, hits.empty() ? State::Missing : State::Ambiguous,
                        hits.empty() ? "pattern not found" : "pattern not unique");
        }
        rva = hits[0] + d.patOffset;
        break;
      }
      case Find::Hash: {
        if (hint) {
          rva = hint->rva;
          if ((d.flags & kAnchor) && hint->sites.size() > 1) {  // every cached place verified below / here
            for (size_t k = 1; k < hint->sites.size(); ++k)  // their number counts (forbid.h): none listed twice
              if (hint->sites[k] <= hint->sites[k - 1]) return Refuse(o, State::Changed, "cached places out of order");
            for (uint32_t r : hint->sites) {
              const char* why = nullptr;
              if (!pe::VerifyFunction(base, idx, r, d.sig, &why)) return Refuse(o, State::Changed, why);
            }
            o.sites = hint->sites;
            o.count = static_cast<int>(hint->sites.size());
          }
          break;
        }
        int n = 0;
        std::vector<uint32_t> all;
        for (const pe::Fn& f : idx.All()) {
          if (f.end - f.begin != d.sig.len || !pe::InCode(base, f.begin, d.sig.len)) continue;
          if (pe::MaskedFnv(base + f.begin, d.sig.len, d.sig.masks, d.sig.maskCount) == d.sig.hash) {
            if (!n) rva = f.begin;
            all.push_back(f.begin);
            ++n;
          }
        }
        // A forbidden-zone anchor may match several identical functions: all of them are forbidden, and forbid.h wants
        // exactly the analysed builds' number of them. Any other dependency found by its signature must be unique.
        if ((d.flags & kAnchor) && n > 1) {
          o.sites = all;
          o.count = n;
          break;
        }
        if (n != 1) {
          o.count = n;
          return Refuse(o, n ? State::Ambiguous : State::Missing,
                        n ? "signature not unique" : "no function has its signature");
        }
        break;
      }
      case Find::Slot: {
        if (!ParentOk(static_cast<uint16_t>(d.parent), o)) return;
        auto** slot = reinterpret_cast<void**>(const_cast<uint8_t*>(base) + out_[d.parent].rva) + d.at;
        if (!pe::In(base, out_[d.parent].rva + 8ull * d.at, 8)) return Refuse(o, State::Missing, "slot outside the image");
        void* p = g_slotRead ? g_slotRead(slot) : *slot;
        rva = pe::PtrToRva(base, reinterpret_cast<uint64_t>(p));
        if (!rva) return Refuse(o, State::Changed, "slot target outside the module");
        break;
      }
      case Find::CallTarget: {
        if (!ParentOk(static_cast<uint16_t>(d.parent), o)) return;
        rva = pe::Rel32Target(base, out_[d.parent].rva + d.at);
        if (!rva) return Refuse(o, State::Changed, "no E8 / E9 at the call");
        break;
      }
      case Find::Export:
        rva = sigscan::ExportRva(base, d.name);
        if (!rva) return Refuse(o, State::Missing, "export not found");
        break;
      default: return Refuse(o, State::Missing, "no way to find it");
    }
    const char* why = nullptr;
    if (d.sig.len && !pe::VerifyFunction(base, idx, rva, d.sig, &why)) return Refuse(o, State::Changed, why);
    if (!d.sig.len && !pe::InCode(base, rva)) return Refuse(o, State::Changed, "not code");
    o.state = State::Verified, o.how = How::Masked, o.rva = rva, o.len = d.sig.len;
  }

  static bool VtableIs(const uint8_t* base, uint32_t rva, const resolve::Dep& d) {
    if (!rva || !pe::In(base, rva - 8, 8)) return false;
    uint64_t colPtr;
    memcpy(&colPtr, base + rva - 8, 8);
    const uint32_t colRva = pe::PtrToRva(base, colPtr);
    if (!colRva || !pe::In(base, colRva, sizeof(sigscan::Col))) return false;
    auto* col = reinterpret_cast<const sigscan::Col*>(base + colRva);
    if (col->signature != 1 || col->offset != d.colOffset) return false;
    const char* name = sigscan::CStrAt(base, col->typeDescriptor + 16);
    return name && strcmp(name, d.name) == 0;
  }
  static uint32_t VtableLen(const uint8_t* base, uint32_t rva) {
    uint32_t n = 0;
    for (; n < 4096 && pe::In(base, rva + 8ull * n, 8); ++n) {
      void* const* e = reinterpret_cast<void* const*>(base + rva) + n;
      const uint32_t f = pe::PtrToRva(base, reinterpret_cast<uint64_t>(g_slotRead ? g_slotRead(const_cast<void**>(e)) : *e));
      if (!f || !pe::InCode(base, f)) break;
    }
    return n;
  }
  void ResolveVtable(const resolve::Dep& d, Outcome& o, const uint8_t* base, const cache::DepEntry* hint) {
    uint32_t rva = 0;
    if (hint) {
      if (!VtableIs(base, hint->rva, d)) return Refuse(o, State::Changed, "RTTI not at the cached place");
      rva = hint->rva;
    } else {
      int n = 0;
      void** vt = sigscan::FindVtable(base, d.name, d.colOffset, false, &n);
      if (!vt) {
        o.count = n;
        return Refuse(o, n ? State::Ambiguous : State::Missing, n ? "RTTI name not unique" : "RTTI name not found");
      }
      rva = static_cast<uint32_t>(reinterpret_cast<uint8_t*>(vt) - base);
    }
    if (d.vtLen && VtableLen(base, rva) != d.vtLen) return Refuse(o, State::Changed, "vtable length differs");
    o.state = State::Verified, o.how = How::Name, o.rva = rva, o.len = 8u * (d.vtLen ? d.vtLen : 1);
  }

  void ResolveCallSite(const resolve::Dep& d, Outcome& o, const uint8_t* base, const cache::DepEntry* hint) {
    sigscan::Pattern pat;
    if (!d.pattern || !sigscan::Parse(d.pattern, pat)) return Refuse(o, State::Missing, "bad pattern");
    uint32_t begin = 0, end = 0xffffffffu;
    if (d.parent != kNoDep) {
      if (!ParentOk(static_cast<uint16_t>(d.parent), o)) return;
      begin = out_[d.parent].rva, end = begin + out_[d.parent].len;
    }
    if (d.callee != kNoDep && !ParentOk(static_cast<uint16_t>(d.callee), o)) return;
    const bool multi = (d.flags & kMulti) != 0;
    auto calleeOk = [&](uint32_t match) {
      return d.callee == kNoDep || pe::Rel32Target(base, match + d.calleeAt) == out_[d.callee].rva;
    };
    std::vector<uint32_t> sites;
    if (hint) {
      const std::vector<uint32_t> cached = multi ? hint->sites : std::vector<uint32_t>{hint->rva};
      for (uint32_t s : cached) {
        const uint32_t m = s - d.patOffset;
        if (m < begin || m + pat.size() > end || !PatternAt(base, m, pat) || !calleeOk(m))
          return Refuse(o, State::Changed, "call site not at the cached place");
        sites.push_back(s);
      }
    } else {
      const std::vector<uint32_t> hits = Matches(base, pat, begin, end, multi ? 4096 : 2);
      if (!multi) {
        if (hits.size() != 1) {
          o.count = static_cast<int>(hits.size());
          return Refuse(o, hits.empty() ? State::Missing : State::Ambiguous,
                        hits.empty() ? "call site not found" : "call site not unique");
        }
        if (!calleeOk(hits[0])) return Refuse(o, State::Changed, "the call does not reach its callee");
        sites.push_back(hits[0] + d.patOffset);
      } else {
        for (uint32_t m : hits)
          if (calleeOk(m)) sites.push_back(m + d.patOffset);
      }
    }
    if (sites.size() < d.minCount) return Refuse(o, State::Missing, "fewer call sites than needed");
    o.state = State::Verified, o.how = How::Masked, o.rva = sites[0], o.len = static_cast<uint32_t>(pat.size());
    o.count = static_cast<int>(sites.size());
    if (multi) o.sites = sites;
  }

  // Global / Field: every use, every site of a kMulti parent, must give the same value.
  void ResolveValue(const resolve::Dep& d, Outcome& o, const uint8_t* base) {
    bool have = false;
    int64_t value = 0;
    int uses = 0;
    for (uint16_t k = 0; k < d.useCount; ++k) {
      const Use& u = m_.uses[d.useFirst + k];
      // A use in a dependency that did not verify is not read: a lever resting on that dependency is refused by it,
      // and the value comes from the uses that did verify (all of which must agree).
      if (out_[u.parent].state != State::Verified) continue;
      const Outcome& p = out_[u.parent];
      const std::vector<uint32_t> places = p.sites.empty() ? std::vector<uint32_t>{p.rva} : p.sites;
      for (uint32_t place : places) {
        const uint32_t at = place + u.at;
        if (!pe::In(base, at, u.width)) return Refuse(o, State::Changed, "use outside the image");
        if (u.modrmAt && ((base[at + u.modrmAt] >> 6) != u.mod))
          return Refuse(o, State::Changed, "instruction form differs at a use");
        int64_t v;
        if (d.kind == Kind::Global) v = static_cast<int64_t>(pe::RipTarget(base, at, u.tail)) - u.addend;
        else v = u.width == 1 ? static_cast<int8_t>(base[at]) : pe::ReadI32(base, at);
        if (have && v != value) return Refuse(o, State::Changed, "its uses disagree");
        have = true, value = v, ++uses;
      }
    }
    if (!have) return Refuse(o, State::Missing, "no use");
    if (d.kind == Kind::Global) {
      const uint32_t chars = value > 0 ? pe::SectionChars(base, static_cast<uint32_t>(value), d.size ? d.size : 1) : 0;
      if (!chars || (chars & d.secNeed) != d.secNeed || (chars & d.secNot))
        return Refuse(o, State::Changed, "not in the expected section");
      o.rva = static_cast<uint32_t>(value), o.len = d.size;
    } else if (d.allowed) {
      bool ok = false;
      for (uint8_t a = 0; a < d.allowedCount; ++a) ok = ok || d.allowed[a] == static_cast<uint32_t>(value);
      if (!ok) return Refuse(o, State::Changed, "value outside its allowed set");
    }
    o.state = State::Verified, o.how = How::Extracted, o.value = value, o.count = uses;
  }

  void ApplyForbid(uint8_t module) {
    ModuleRun& run = runs_[module];
    for (uint8_t f = 0; f < m_.forbidCount; ++f) {
      if (m_.forbids[f].module != module) continue;
      run.forbid = BuildForbid(run.base, run.idx, m_.forbids[f], m_.deps, [&](uint16_t a) {
        const Outcome& o = out_[a];
        if (o.state != State::Verified) return std::vector<uint32_t>{};
        return o.sites.empty() ? std::vector<uint32_t>{o.rva} : o.sites;
      });
    }
    if (!run.forbid.defined) return;
    for (uint16_t i = 0; i < m_.depCount; ++i) {
      const resolve::Dep& d = m_.deps[i];
      Outcome& o = out_[i];
      if (d.module != module || !(d.flags & kWrite) || o.state != State::Verified) continue;
      const std::vector<uint32_t> places = o.sites.empty() ? std::vector<uint32_t>{o.rva} : o.sites;
      for (uint32_t p : places)
        if (run.forbid.Overlaps(p, p + (o.len ? o.len : 1))) {
          Refuse(o, State::Forbidden, run.forbid.all ? run.forbid.why : "inside a forbidden zone (zone check)");
          break;
        }
    }
  }

  const Manifest& m_;
  std::vector<Outcome> out_;
  std::vector<ModuleRun> runs_;
};

}  // namespace resolve
