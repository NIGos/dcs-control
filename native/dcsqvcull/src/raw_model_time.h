// DCS's raw model time, the world clock of one rendered frame, for the frame contract (contract_frame.h,
// [Contract] RawModelTime; frame contract revision 2, Frame::rawModelTime, frame_flags::raw_model_time). Measure only.
//
// What DCS does (recovered code of 2.9.32.30490, research dcs-recovery-2026-12-08; addresses are image addresses of
// Visualizer.dll, base 0x180000000, RVA = address - base): the per-frame function of Visualizer (FUN_18018fb50,
// RVA 0x18fb50) starts with wTime::GetModelTimeRaw() (World.dll, "?GetModelTimeRaw@wTime@@SANXZ", a static function
// returning a double; the value before ModelTimeQuantizer's antifreeze quantisation) and, before anything is drawn,
// keeps it: _DAT_1802e1748 = raw - DAT_1802e1738 (the frame's step), then DAT_1802e1738 = raw (the sample the frame
// is built from). So the double at Visualizer.dll + 0x2e1738 holds, from the start of a frame's function on, exactly the
// raw model time DCS sampled for that frame, and +0x2e1748 the step to the frame before. The quantized static
// ?modelTime@wTime@@0NA the contract reads for Frame::simTime / simAtBegin is a different clock (1 ms steps, scatter
// 2-4 ms against the pose clock, cockpit_time.h kSimProven).
//
// Which source, in this order:
//   Visualizer  the stored sample at Visualizer.dll + kStoredRva[build], only for a Visualizer build analysed for it
//               (fstart::VisBuildOf: PE timestamp and the getter's lea byte for byte; today 2.9.32 only). Read with
//               SEH, no call into DCS. Taken only when it agrees with one call of the export made now (within
//               kAgreeSeconds), where the export exists.
//   export      GetProcAddress(World.dll, kExport): a call per frame on the render thread, the thread DCS's own frame
//               function calls it on. Any DCS build that exports it; a value that is not a finite time is never used.
//   none        the field is 0 and the frame flag clear; one log line says why (Resolve's `why`).
// A reader reads Frame::rawModelTime only with frame_flags::raw_model_time set; older readers ignore the field (it was
// Frame::reserved, 8 bytes, always 0).
//
// Included from main/features.inc before contract_frame.h, inside the anonymous namespace; the pure parts need
// nothing but <cmath>, <cstdint>, <cstdio>.
#pragma once

namespace rawmt {

constexpr const char* kExport = "?GetModelTimeRaw@wTime@@SANXZ";
// DAT_1802e1738 - 0x180000000, per column of the former fstart::kVisBuilds PE-stamp table (2.9.30, 2.9.31, 2.9.32;
// 0 = not analysed: the export is used).
// r12 merge fix (perf/w18-srv-tail-trim, 2026-12-11): vis_xr.h replaced that table by content resolution, so no
// Visualizer build is identified by its stamp any more and VisBuildOf answers -1: the export is the source on every
// build (2.9.33's new stamps would have given -1 anyway). The stored-sample path stays for a content-found RVA later.
constexpr int kVisBuildCount = 3;
constexpr uint32_t kStoredRva[kVisBuildCount] = {0, 0, 0x2e1738};
inline int VisBuildOf(const uint8_t*) { return -1; }
// The stored sample and the export's value, read together, are the same clock: at most this far apart (the sample is
// the frame's, the call is later; a frame is tens of milliseconds, a pause none).
constexpr double kAgreeSeconds = 2.0;

using RawFn = double(__cdecl*)();

enum class Source : uint8_t { none = 0, visualizer = 1, exported = 2 };

struct Resolved {
  Source source = Source::none;
  const double* stored = nullptr;  // Source::visualizer
  RawFn fn = nullptr;              // Source::exported
};

// A time DCS could have: finite, and inside a few thousand years (a stale or foreign pointer reads as garbage).
inline bool Usable(double v) { return std::isfinite(v) && v > -1.0e9 && v < 1.0e12; }

inline bool Agree(double a, double b) { return Usable(a) && Usable(b) && std::fabs(a - b) <= kAgreeSeconds; }

// The source, from what was found (pure; offline tested). `build`: fstart::VisBuildOf's answer (-1 none); `stored`: the
// double at the analysed RVA, or null where there is none; `fn`: the export, or null; `storedNow` / `exportNow`: the two
// read together (Usable() tells whether they are values); why: the sentence for the log when the source is none, or the
// reason the export was preferred.
inline Resolved Choose(int build, const double* stored, bool storedReadable, double storedNow, RawFn fn, bool haveExportNow,
                       double exportNow, const char** why) {
  Resolved r;
  const char* w = "";
  const bool storedKnown = build >= 0 && build < kVisBuildCount && kStoredRva[build] != 0 && stored != nullptr;
  if (storedKnown && storedReadable && Usable(storedNow) && (!haveExportNow || Agree(storedNow, exportNow))) {
    r.source = Source::visualizer;
    r.stored = stored;
    w = "Visualizer's stored sample";
  } else if (fn != nullptr && haveExportNow && Usable(exportNow)) {
    r.source = Source::exported;
    r.fn = fn;
    w = storedKnown ? "the export (Visualizer's stored sample is not the raw clock here)"
                    : build >= 0 ? "the export (no stored sample analysed for this Visualizer build)"
                                 : "the export (Visualizer.dll is not an analysed build)";
  } else if (fn == nullptr) {
    w = "World.dll does not export wTime::GetModelTimeRaw and Visualizer's stored sample is not available";
  } else {
    w = "wTime::GetModelTimeRaw returned no usable time";
  }
  if (why) *why = w;
  return r;
}

// One read of the chosen source (render thread); false: not a usable time (the frame carries none).
inline bool Read(const Resolved& r, double& out) {
  __try {
    double v = 0;
    switch (r.source) {
      case Source::visualizer: v = *r.stored; break;
      case Source::exported: v = r.fn(); break;
      default: return false;
    }
    if (!Usable(v)) return false;  // the field stays as it was (0): never a garbage value
    out = v;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The stored sample, once, under SEH (the pointer is vis + RVA of an analysed build).
inline bool ReadOnce(const double* p, double& out) {
  __try {
    out = *p;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The export's value now, once, under SEH.
inline bool CallOnce(RawFn fn, double& out) {
  if (!fn) return false;
  __try {
    out = fn();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// At the contract's start (worker thread): finds the pieces in the loaded modules and chooses. `why` as Choose's.
inline Resolved Resolve(HMODULE visualizer, HMODULE world, const char** why) {
  uint8_t* vis = reinterpret_cast<uint8_t*>(visualizer);
  const int build = vis ? VisBuildOf(vis) : -1;
  const double* stored = build >= 0 && kStoredRva[build] ? reinterpret_cast<const double*>(vis + kStoredRva[build]) : nullptr;
  RawFn fn = world ? reinterpret_cast<RawFn>(GetProcAddress(world, kExport)) : nullptr;
  double storedNow = 0, exportNow = 0;
  const bool storedReadable = stored && ReadOnce(stored, storedNow);
  const bool haveExportNow = CallOnce(fn, exportNow);
  return Choose(build, stored, storedReadable, storedNow, fn, haveExportNow, exportNow, why);
}

}  // namespace rawmt
