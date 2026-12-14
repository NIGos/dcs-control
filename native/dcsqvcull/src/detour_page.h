// The persistent detour page of the slab allocator (alloc_slab.h), alone in a header so that test/detour_test.cpp runs the
// shipped layout. Included inside main.cpp's anonymous namespace: no includes here (it needs windows.h and string.h).
#pragma once

namespace allocslab {

// Two pages, never freed, found again after payload reloads from the patched
// bytes. The first page holds code (stub and trampoline) and stays
// execute-read. The second page holds the target pointer: the loader changes
// that page's protection to write it, which must never touch a page other
// threads are executing (a hot reload while culling tasks ran through the stub
// crashed DCS on 2026-10-08).
struct DetourPage {
  uint8_t stub[16];   // jmp [rip -> slot in the data page]
  uint8_t tramp[32];  // original 14 bytes + jmp back
  uint32_t magic;
  uint32_t pad2;
  uint8_t* target;
};
constexpr uint32_t kMagic = 0x32515644;  // "DVQ2": code page + separate data page
constexpr size_t kPage = 4096;
inline void** SlotOf(DetourPage* pg) { return reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(pg) + kPage); }

// A new page for `target`, whose first 14 bytes are `prologue`; its slot holds the trampoline (pass-through). Null: no memory.
inline DetourPage* NewDetourPage(uint8_t* target, const uint8_t (&prologue)[14]) {
  auto* pg = static_cast<DetourPage*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!pg) return nullptr;
  memset(pg, 0xCC, sizeof(DetourPage));
  // stub: jmp qword ptr [rip + (slot - (stub + 6))], slot at the start of the data page
  int32_t rel = static_cast<int32_t>(kPage - 6);
  pg->stub[0] = 0xFF;
  pg->stub[1] = 0x25;
  memcpy(pg->stub + 2, &rel, 4);
  memcpy(pg->tramp, prologue, 14);
  uint8_t* back = target + 14;
  const uint8_t jmpAbs[6] = {0xFF, 0x25, 0, 0, 0, 0};
  memcpy(pg->tramp + 14, jmpAbs, 6);
  memcpy(pg->tramp + 20, &back, 8);
  *SlotOf(pg) = pg->tramp;
  pg->magic = kMagic;
  pg->target = target;
  DWORD oldProt;
  if (!VirtualProtect(pg, kPage, PAGE_EXECUTE_READ, &oldProt)) return nullptr;
  FlushInstructionCache(GetCurrentProcess(), pg, kPage);
  return pg;
}

}  // namespace allocslab