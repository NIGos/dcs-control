// Content-gated resolution (update-robust plan §2.2): the manifest vocabulary.
//
// A lever declares what it relies on as dependencies. The resolver (resolver.h) finds each one by content and
// verifies it; a lever may write, hook or time only through dependencies that came out Verified. The kinds:
//   Function  found by a wildcard pattern (unique in the code sections), by its signature over the .pdata index
//             (extent + masked hash, unique), through a vtable slot, as the E8 / E9 target inside a verified parent,
//             or by export name; verified by its .pdata extent and masked hash (pe.h).
//   Vtable    found by RTTI type name + COL offset (unique), verified by its entry count. Never "RTTI at an address".
//   CallSite  a pattern searched inside a verified parent's extent (or module-wide when parent is -1), unique unless
//             kMulti; verified by its fixed bytes and, when it names a callee, by its E8 target == that callee.
//             kMulti: every match whose callee check passes is a site (at least minCount); fields read from all.
//   Global    the RIP target of named instructions inside verified parents: every use agrees, and the target lies in
//             a section with the required characteristics. Never a hard .data RVA.
//   Field     a displacement read from named instructions inside verified parents (or every site of a kMulti one):
//             every use agrees; optionally one of an allowed set. A layout value learnt from the code.
//   Import / Export  by name.
// Flags: kSoft (a measurement the lever can run without), kWrite (written, hooked or timed: the forbidden zones
// apply), kMulti (call sites). `hint` is the RVA (or value) on the build the manifest was generated from: an oracle
// for tests and the "moved" count in the log, never a permission.
#pragma once

#include <cstdint>

#include "pe.h"

namespace resolve {

enum class Kind : uint8_t { Function, Vtable, CallSite, Global, Field, Import, Export };
enum class Find : uint8_t { None, Pattern, Hash, Slot, CallTarget, Export };
enum Flag : uint16_t { kSoft = 1, kWrite = 2, kMulti = 4, kAnchor = 8 };

constexpr int16_t kNoDep = -1;

// One instruction a Global or Field is read from: in dependency `parent` (its RVA, or each site of a kMulti call
// site), the field at +at, `width` bytes (1: disp8, sign-extended; 4: disp32 / RIP disp32). Global: the RIP target
// (instruction ends `tail` bytes after the field) minus `addend`. modrmAt != 0: the ModRM byte at at + modrmAt must
// have mod == `mod` (the field really is a disp8 / disp32 of that instruction form).
struct Use {
  uint16_t parent;
  uint16_t at;
  uint8_t width;
  uint8_t tail;
  int16_t addend;
  int8_t modrmAt;
  uint8_t mod;
};

struct Dep {
  const char* id = nullptr;
  Kind kind = Kind::Function;
  uint8_t module = 0;
  Find find = Find::None;
  uint16_t flags = 0;
  const char* pattern = nullptr;  // Pattern / CallSite
  int16_t patOffset = 0;          // location = match + patOffset
  int16_t parent = kNoDep;        // Slot: the vtable; CallTarget: the function / call site; CallSite: the function
  int32_t at = 0;                 // Slot: index; CallTarget: offset of the E8 / E9 from the parent's RVA
  const char* name = nullptr;     // Vtable: RTTI type name; Import / Export: the name
  const char* dll = nullptr;      // Import: the DLL
  uint32_t colOffset = 0;         // Vtable
  uint16_t vtLen = 0;             // Vtable: entry count (0: not checked)
  FnSig sig;                      // Function
  int16_t callee = kNoDep;        // CallSite: its E8 at +calleeAt must reach this dependency
  uint8_t calleeAt = 0;
  uint8_t minCount = 1;           // kMulti call sites
  uint16_t useFirst = 0, useCount = 0;  // Global / Field: Manifest::uses[useFirst ..)
  uint32_t secNeed = 0, secNot = 0;     // Global: section characteristics required / refused
  uint32_t size = 0;                    // Global: extent bytes
  const uint32_t* allowed = nullptr;    // Field: allowed values (null: any value every use agrees on)
  uint8_t allowedCount = 0;
  uint32_t hint = 0;
};

struct ModuleDef {
  const wchar_t* name;
  uint32_t stamp, size;  // the build the manifest was generated from: log label and test oracle only
};
struct Lever {
  const char* name;
  const uint16_t* deps;
  uint16_t count;
};
// Zones of a module where no dependency flagged kWrite may land (the zone-check rule): hard RVA ranges (applied on
// every build, conservatively), plus the extents of anchor functions found by content (kAnchor dependencies of the
// module), each anchor's out-of-function callees, and the span [spanFrom's begin, spanTo's end). When an anchor is
// not found exactly as often as on the analysed builds (anchorCopies), every kWrite dependency of the module is
// Forbidden: the protection never depends on finding the helper.
struct Zone {
  uint32_t begin, end;
};
// A sig-less FunctionBySlot target without .pdata (a getter, a tail-jump thunk): its exact bytes, which the lever
// using it compares (LeavesOk in payload.h). The generator's facts; {kNoDep, nullptr, 0} ends the table.
struct LeafBytes {
  int16_t dep;
  const uint8_t* bytes;
  uint8_t len;
};
struct ForbidDef {
  uint8_t module;
  const Zone* hard;
  uint8_t hardCount;
  const uint16_t* anchors;
  const uint8_t* anchorCopies;  // how many identical functions each anchor matches: any other number refuses
  uint8_t anchorCount;
  int16_t spanFrom, spanTo;  // anchor dependencies (kNoDep: no span)
};
struct Manifest {
  const ModuleDef* modules;
  uint8_t moduleCount;
  const Dep* deps;
  uint16_t depCount;
  const Use* uses;
  uint16_t useCount;
  const Lever* levers;
  uint16_t leverCount;
  const ForbidDef* forbids;
  uint8_t forbidCount;
  uint64_t version;  // generator / manifest version: part of the cache's validity
};

// ---- Constructors (C++17: no designated initializers) --------------------------------------------------------

constexpr Dep FunctionByPattern(const char* id, uint8_t module, const char* pattern, int16_t patOffset, FnSig sig,
                                uint16_t flags, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Function, d.module = module, d.find = Find::Pattern, d.pattern = pattern;
  d.patOffset = patOffset, d.sig = sig, d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep FunctionByHash(const char* id, uint8_t module, FnSig sig, uint16_t flags, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Function, d.module = module, d.find = Find::Hash, d.sig = sig, d.flags = flags;
  d.hint = hint;
  return d;
}
constexpr Dep FunctionBySlot(const char* id, uint8_t module, int16_t vtable, int32_t slot, FnSig sig, uint16_t flags,
                             uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Function, d.module = module, d.find = Find::Slot, d.parent = vtable, d.at = slot;
  d.sig = sig, d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep FunctionByCall(const char* id, uint8_t module, int16_t parent, int32_t at, FnSig sig, uint16_t flags,
                             uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Function, d.module = module, d.find = Find::CallTarget, d.parent = parent, d.at = at;
  d.sig = sig, d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep FunctionByExport(const char* id, uint8_t module, const char* name, FnSig sig, uint16_t flags,
                               uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Function, d.module = module, d.find = Find::Export, d.name = name, d.sig = sig;
  d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep VtableByRtti(const char* id, uint8_t module, const char* rtti, uint32_t colOffset, uint16_t len,
                           uint16_t flags, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Vtable, d.module = module, d.name = rtti, d.colOffset = colOffset, d.vtLen = len;
  d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep CallSiteIn(const char* id, uint8_t module, int16_t parent, const char* pattern, int16_t patOffset,
                         int16_t callee, uint8_t calleeAt, uint16_t flags, uint8_t minCount, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::CallSite, d.module = module, d.find = Find::Pattern, d.parent = parent;
  d.pattern = pattern, d.patOffset = patOffset, d.callee = callee, d.calleeAt = calleeAt, d.flags = flags;
  d.minCount = minCount, d.hint = hint;
  return d;
}
constexpr Dep GlobalFrom(const char* id, uint8_t module, uint16_t useFirst, uint16_t useCount, uint32_t secNeed,
                         uint32_t secNot, uint32_t size, uint16_t flags, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Global, d.module = module, d.useFirst = useFirst, d.useCount = useCount;
  d.secNeed = secNeed, d.secNot = secNot, d.size = size, d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep FieldFrom(const char* id, uint8_t module, uint16_t useFirst, uint16_t useCount, const uint32_t* allowed,
                        uint8_t allowedCount, uint16_t flags, uint32_t hint) {
  Dep d{};
  d.id = id, d.kind = Kind::Field, d.module = module, d.useFirst = useFirst, d.useCount = useCount;
  d.allowed = allowed, d.allowedCount = allowedCount, d.flags = flags, d.hint = hint;
  return d;
}
constexpr Dep ImportOf(const char* id, uint8_t module, const char* dll, const char* name, uint16_t flags) {
  Dep d{};
  d.id = id, d.kind = Kind::Import, d.module = module, d.dll = dll, d.name = name, d.flags = flags;
  return d;
}
constexpr Dep ExportOf(const char* id, uint8_t module, const char* name, uint16_t flags) {
  Dep d{};
  d.id = id, d.kind = Kind::Export, d.module = module, d.name = name, d.flags = flags;
  return d;
}

}  // namespace resolve
