// The status line DCS Control's Engine page reads for a part that finds DCS's code or shaders by itself
// (EngineOptimizations.cs StatusParts): "<part> status: <value>", written when the value changes; the last one counts
// (a mission load can find what an earlier one missed). Values:
//   on                         everything the key asks for runs
//   partial (...)              some of it runs, the rest stays stock (no warning on the page)
//   disabled                   switched off: the key is 0 or the kill switch is on (no warning)
//   off (unknown build: ...)   this DCS build is not the one the part knows (the page's version warning)
//   off (safety: ...)          a safety check kept it off (the page's warning)
// One helper for chain fast, shader fast, early shaders and the water skip (review 2026-11-28, consolidation).
// GitHub #73: each part's "off (...)" also sets its bit in g_partOffBits (status_word.h, bits 18-24), which the worker
// publishes for the in-headset panel; any other value clears it, as the Engine page warns only on "off".
#pragma once

inline std::atomic<uint64_t> g_partOffBits{0};

struct PartStatus {
  const char* part;
  std::string last;
  void Set(const char* text) {
    if (last == text) return;
    last = text;
    Log("%s status: %s", part, text);
    if (const int bit = qvstatus::OffPartBitOf(part); bit >= 0) {
      const uint64_t m = 1ull << bit;
      if (strncmp(text, "off", 3) == 0)
        g_partOffBits.fetch_or(m, std::memory_order_relaxed);
      else
        g_partOffBits.fetch_and(~m, std::memory_order_relaxed);
    }
  }
  // A part switched on again (kill switch off, or its key back from 0) while its identification window has not ended
  // with kinds missing: only the window's end writes a value then, so the line kept saying "disabled" while the part
  // ran (srvnight 2026-12-14: ShaderFast substituted the clear again at once, its line read "disabled" for 69 s).
  void Rearmed(unsigned active, unsigned mask) {
    if (last != "disabled") return;
    char b[160];
    snprintf(b, sizeof(b), "partial (kinds 0x%x of 0x%x on so far, identification not finished)", active, mask);
    Set(b);
  }
};
