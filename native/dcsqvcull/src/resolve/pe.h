// Content-gated resolution (update-robust plan §2): the PE layer.
//
// What every dependency check stands on, for a module image that is either loaded by the Windows loader (relocated
// pointers) or a private mapping a test made from a copy of the file (pointers at the header's ImageBase):
//   - sections and their characteristics (code, writable data, read-only data);
//   - the .pdata function index: each RUNTIME_FUNCTION's unwind chain followed to its root, the root's parts merged
//     when they are contiguous, so a function's extent is [begin, end) as the compiler laid it out (no hard length);
//   - the masked function hash: FNV-1a 64 over the extent with the bytes of every declared mask zeroed (rel32 and RIP
//     displacements that point outside the function, and the displacements a lever extracts as layout values);
//   - the text digest, the cache key's content part: FNV over every executable section with the bytes the base
//     relocations touch zeroed (a loaded module's own relocation does not change it).
// Reads only inside the image (bounds-checked); header-only, C++17.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace resolve {

// A displacement inside a function, relative to the function's start.
//   kind kRip: a RIP-relative disp32 (its instruction ends `tail` bytes after the field);
//   kind kCall / kJump: an E8 / E9 / 0F 8x rel32 whose target lies outside the function (tail 0);
//   kind kExtract: a displacement a dependency reads as a layout value (len 1 or 4), not a relocation.
struct Mask {
  uint16_t at;
  uint8_t len;
  uint8_t kind;
  uint8_t tail;
};
enum MaskKind : uint8_t { kRip = 0, kCall = 1, kJump = 2, kExtract = 3 };

// A constant the function reads from read-only data through the kRip mask at +at (its instruction ends `tail` bytes
// after the field), `len` bytes: the mask leaves its address out of the hash, consts put its contents back in.
struct Const {
  uint16_t at;
  uint8_t tail;
  uint8_t len;
};

// A function's signature: its .pdata extent, its masked hash and the hash of its constants' bytes, one after the other.
struct FnSig {
  uint32_t len = 0;
  uint64_t hash = 0;
  const Mask* masks = nullptr;
  uint16_t maskCount = 0;
  const Const* consts = nullptr;
  uint16_t constCount = 0;
  uint64_t constHash = 0;
};

namespace pe {

constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull, kFnvPrime = 0x100000001b3ull;

inline const IMAGE_NT_HEADERS64* Nt(const uint8_t* base) {
  if (!base) return nullptr;
  auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return nullptr;
  auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
  return nt;
}
inline uint32_t SizeOfImage(const uint8_t* base) {
  const auto* nt = Nt(base);
  return nt ? nt->OptionalHeader.SizeOfImage : 0;
}
inline uint32_t Stamp(const uint8_t* base) {
  const auto* nt = Nt(base);
  return nt ? nt->FileHeader.TimeDateStamp : 0;
}
inline bool In(const uint8_t* base, uint64_t rva, uint64_t n) {
  const uint32_t size = SizeOfImage(base);
  return rva <= size && n <= size - rva;
}

struct Section {
  uint32_t va = 0, size = 0, chars = 0;
};
inline std::vector<Section> Sections(const uint8_t* base) {
  std::vector<Section> out;
  const auto* nt = Nt(base);
  if (!nt) return out;
  const uint32_t image = nt->OptionalHeader.SizeOfImage;
  const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
  for (WORD i = 0; i < nt->FileHeader.NumberOfSections && i < 96; ++i, ++s) {
    const uint32_t size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
    if (s->VirtualAddress < image && size) out.push_back({s->VirtualAddress, std::min<uint32_t>(size, image - s->VirtualAddress),
                                                          s->Characteristics});
  }
  return out;
}
// Characteristics of the section holding [rva, rva + n), 0 when none holds all of it.
inline uint32_t SectionChars(const uint8_t* base, uint32_t rva, uint32_t n = 1) {
  for (const Section& s : Sections(base))
    if (rva >= s.va && n <= s.size && rva - s.va <= s.size - n) return s.chars;
  return 0;
}
inline bool InCode(const uint8_t* base, uint32_t rva, uint32_t n = 1) {
  return (SectionChars(base, rva, n) & IMAGE_SCN_MEM_EXECUTE) != 0;
}

// A pointer value stored in the image (vtable entry, COL pointer) as an RVA: relocated (loaded) or at the header's
// ImageBase (a private mapping). 0 when it points outside the image.
inline uint32_t PtrToRva(const uint8_t* base, uint64_t v) {
  const uint32_t size = SizeOfImage(base);
  const uint64_t b = reinterpret_cast<uint64_t>(base);
  if (v >= b && v < b + size) return static_cast<uint32_t>(v - b);
  const auto* nt = Nt(base);
  const uint64_t pref = nt ? nt->OptionalHeader.ImageBase : 0;
  if (pref && v >= pref && v < pref + size) return static_cast<uint32_t>(v - pref);
  return 0;
}

inline int32_t ReadI32(const uint8_t* base, uint32_t rva) {
  int32_t d;
  memcpy(&d, base + rva, 4);
  return d;
}
// Target RVA of a disp32 at `at` whose instruction ends `tail` bytes after the field.
inline uint32_t RipTarget(const uint8_t* base, uint32_t at, uint8_t tail) {
  return static_cast<uint32_t>(static_cast<int64_t>(at) + 4 + tail + ReadI32(base, at));
}
// E8 / E9 rel32 target, 0 for anything else.
inline uint32_t Rel32Target(const uint8_t* base, uint32_t insn) {
  if (!In(base, insn, 5) || (base[insn] != 0xE8 && base[insn] != 0xE9)) return 0;
  return RipTarget(base, insn + 1, 0);
}

inline uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = kFnvBasis) {
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * kFnvPrime;
  return h;
}
// FNV-1a 64 of [p, p + n) with every mask's bytes as 0.
inline uint64_t MaskedFnv(const uint8_t* p, size_t n, const Mask* masks, size_t maskCount) {
  std::vector<uint8_t> buf(p, p + n);
  for (size_t i = 0; i < maskCount; ++i)
    for (size_t k = masks[i].at; k < static_cast<size_t>(masks[i].at) + masks[i].len && k < n; ++k) buf[k] = 0;
  return Fnv(buf.data(), buf.size());
}

// ---------------------------------------------------------------------------
// The .pdata function index
// ---------------------------------------------------------------------------

struct Fn {
  uint32_t begin, end;
};
// Every function root with its merged extent, sorted by begin. A root whose chained parts leave a gap is left out
// (its extent is not one range: no dependency may rest on it).
class FnIndex {
 public:
  void Build(const uint8_t* base) {
    fns_.clear();
    const auto* nt = Nt(base);
    if (!nt || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXCEPTION) return;
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (!d.VirtualAddress || !In(base, d.VirtualAddress, d.Size)) return;
    auto* rf = reinterpret_cast<const IMAGE_RUNTIME_FUNCTION_ENTRY*>(base + d.VirtualAddress);
    const size_t n = d.Size / sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY);
    struct Part {
      uint32_t root, begin, end;
    };
    std::vector<Part> parts;
    parts.reserve(n);
    for (size_t i = 0; i < n; ++i) {
      const uint32_t b = rf[i].BeginAddress, e = rf[i].EndAddress;
      if (e <= b || !In(base, b, e - b)) continue;
      const uint32_t root = Root(base, b, rf[i].UnwindData);
      if (root) parts.push_back({root, b, e});
    }
    std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) {
      return a.root != b.root ? a.root < b.root : a.begin < b.begin;
    });
    for (size_t i = 0; i < parts.size();) {
      size_t j = i;
      bool ok = parts[i].begin == parts[i].root;
      uint32_t end = parts[i].end;
      while (++j < parts.size() && parts[j].root == parts[i].root) {
        ok = ok && parts[j].begin == end;
        end = parts[j].end;
      }
      if (ok) fns_.push_back({parts[i].root, end});
      i = j;
    }
  }
  bool Empty() const { return fns_.empty(); }
  // The function starting exactly at rva (its extent), or nullptr.
  const Fn* At(uint32_t rva) const {
    auto it = std::lower_bound(fns_.begin(), fns_.end(), rva, [](const Fn& f, uint32_t r) { return f.begin < r; });
    return it != fns_.end() && it->begin == rva ? &*it : nullptr;
  }
  // The function whose extent holds rva, or nullptr.
  const Fn* Containing(uint32_t rva) const {
    auto it = std::upper_bound(fns_.begin(), fns_.end(), rva, [](uint32_t r, const Fn& f) { return r < f.begin; });
    if (it == fns_.begin()) return nullptr;
    --it;
    return rva < it->end ? &*it : nullptr;
  }
  const std::vector<Fn>& All() const { return fns_; }

 private:
  // The begin RVA at the root of an entry's unwind chain (UNW_FLAG_CHAININFO), 0 when unreadable.
  static uint32_t Root(const uint8_t* base, uint32_t begin, uint32_t unwind) {
    for (int depth = 0; depth < 16; ++depth) {
      if (!In(base, unwind, 4)) return 0;
      const uint8_t flags = base[unwind] >> 3, codes = base[unwind + 2];
      if (!(flags & UNW_FLAG_CHAININFO)) return begin;
      const uint32_t next = unwind + 4 + ((codes + 1u) & ~1u) * 2;
      if (!In(base, next, 12)) return 0;
      auto* chained = reinterpret_cast<const IMAGE_RUNTIME_FUNCTION_ENTRY*>(base + next);
      begin = chained->BeginAddress;
      unwind = chained->UnwindData;
    }
    return 0;
  }
  std::vector<Fn> fns_;
};

// The function signature check: the extent starting at rva (from .pdata, or sig.len when the index is empty for a
// leaf-only image) is sig.len long, its masked hash is sig.hash and the constants listed with it hold the same bytes.
// why: the first check that failed.
inline bool VerifyFunction(const uint8_t* base, const FnIndex& idx, uint32_t rva, const FnSig& sig, const char** why) {
  const Fn* f = idx.At(rva);
  if (!f) return *why = "no .pdata extent starts there", false;
  if (f->end - f->begin != sig.len) return *why = "its .pdata extent differs", false;
  if (!In(base, rva, sig.len) || !InCode(base, rva, sig.len)) return *why = "extent outside the code", false;
  if (MaskedFnv(base + rva, sig.len, sig.masks, sig.maskCount) != sig.hash)
    return *why = "code differs (masked hash of its function)", false;
  uint64_t h = kFnvBasis;
  for (uint16_t i = 0; i < sig.constCount; ++i) {
    const uint32_t t = RipTarget(base, rva + sig.consts[i].at, sig.consts[i].tail);
    if (!In(base, t, sig.consts[i].len)) return *why = "a constant it reads is outside the image", false;
    h = Fnv(base + t, sig.consts[i].len, h);
  }
  if (sig.constCount && h != sig.constHash) return *why = "a constant it reads differs", false;
  return true;
}

// The module key's content part: every executable section, base-relocated bytes as 0.
inline uint64_t TextDigest(const uint8_t* base) {
  const auto* nt = Nt(base);
  if (!nt) return 0;
  std::vector<uint32_t> relocs;
  if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC) {
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    uint32_t at = d.VirtualAddress;
    const uint32_t end = d.VirtualAddress + d.Size;
    while (d.VirtualAddress && at + 8 <= end && In(base, at, 8)) {
      auto* blk = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(base + at);
      if (blk->SizeOfBlock < 8 || !In(base, at, blk->SizeOfBlock)) break;
      auto* e = reinterpret_cast<const uint16_t*>(blk + 1);
      for (uint32_t i = 0; i < (blk->SizeOfBlock - 8) / 2; ++i)
        if ((e[i] >> 12) == IMAGE_REL_BASED_DIR64) relocs.push_back(blk->VirtualAddress + (e[i] & 0xfff));
      at += blk->SizeOfBlock;
    }
    std::sort(relocs.begin(), relocs.end());
  }
  uint64_t h = kFnvBasis;
  for (const Section& s : Sections(base)) {
    if (!(s.chars & IMAGE_SCN_MEM_EXECUTE)) continue;
    auto r = std::lower_bound(relocs.begin(), relocs.end(), s.va >= 7 ? s.va - 7 : 0);
    for (uint32_t i = 0; i < s.size; ++i) {
      const uint32_t rva = s.va + i;
      while (r != relocs.end() && *r + 8 <= rva) ++r;
      const bool relocated = r != relocs.end() && *r <= rva && rva < *r + 8;
      h = (h ^ (relocated ? 0 : base[rva])) * kFnvPrime;
    }
  }
  return h;
}

}  // namespace pe
}  // namespace resolve
