// The status line DCS Control's Engine page reads for a part that finds DCS's code or shaders by itself
// (EngineOptimizations.cs StatusParts): "<part> status: <value>", written when the value changes; the last one counts
// (a mission load can find what an earlier one missed). Values:
//   on                         everything the key asks for runs
//   partial (...)              some of it runs, the rest stays stock (no warning on the page)
//   disabled                   switched off: the key is 0 or the kill switch is on (no warning)
//   off (unknown build: ...)   this DCS build is not the one the part knows (the page's version warning)
//   off (safety: ...)          a safety check kept it off (the page's warning)
// One helper for chain fast, shader fast, early shaders and the water skip (review 2026-11-28, consolidation).
#pragma once

struct PartStatus {
  const char* part;
  std::string last;
  void Set(const char* text) {
    if (last == text) return;
    last = text;
    Log("%s status: %s", part, text);
  }
};
