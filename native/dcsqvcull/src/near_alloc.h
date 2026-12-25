// Two pages (code, data) within rel32 reach of a target: the stub pages of the levers that patch a call site in
// Scene, Visualizer or dx11backend (task-queue clock, shadow recorder, split filter, srv tail trim, their counters).
// Written for the module's own pacer (removed 2026-12-25), whose namespace it keeps (the callers say pacer::AllocNear).
// Included once from main.cpp inside its anonymous namespace.
#pragma once

#include <intrin.h>
#include <tlhelp32.h>

namespace pacer {

constexpr size_t kPage = 4096;

// Allocates the code+data pages within +-2 GB of `target` (rel32 reach).
uint8_t* AllocNear(uint8_t* target) {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  const uintptr_t gran = si.dwAllocationGranularity;
  uintptr_t start = reinterpret_cast<uintptr_t>(target);
  for (uintptr_t off = gran; off < (1ull << 30); off += gran) {
    for (int dir = -1; dir <= 1; dir += 2) {
      uintptr_t a = (dir < 0 ? start - off : start + off) & ~(gran - 1);
      void* p = VirtualAlloc(reinterpret_cast<void*>(a), 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
      if (p) return static_cast<uint8_t*>(p);
    }
  }
  return nullptr;
}

}  // namespace pacer
