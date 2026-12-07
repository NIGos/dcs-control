// G8b in-process side ([Diag] FrameMarks, default 0; diag_kit.h fmark): the ETW TraceLogging provider whose events an
// ETW / PMC reader (instructions retired per context switch on the render thread) aligns to DCS's frames and to the
// frame-block A/B's arms. Global scope (TraceLogging's provider storage is not meant for an anonymous namespace);
// included from main.cpp next to frame_ab.h. Nothing is registered until the key is set.
//
// Provider: "DcsControl.FrameMarks", GUID {240b7ddd-fe12-54c8-6a47-c62e9ff90c7f} (the EventSource name hash of that
// name, so `*DcsControl.FrameMarks` also names it in tracelog / WPR profiles). Level 4 (informational), keyword 0x1.
// Events (all written on DCS's render thread, so the event header's thread id is the render thread and its timestamp
// is the session clock, QPC by default):
//   "Frame"  at the first top-level render pass of every DCS frame (the same boundary the frame-block A/B uses:
//            perfgov's main-collect counter moved), fields:
//              Frame     UInt64  perfgov::g_frames (main collect count)
//              Quad      UInt64  g_quadFrame (quad-view collect count; the pass timeline's frame id)
//              Qpc       Int64   QueryPerformanceCounter at the boundary
//              Tsc       UInt64  __rdtsc at the boundary
//              Run       UInt64  frame-block A/B run id (0: no run)
//              Cycle     UInt64  the run's cycle (pair) index
//              Arm       Int32   0 ON, 1 OFF, -1 no run
//              Counted   Bool    the interval that starts here is counted by the A/B (false: guard frame)
//   "Block"  the same fields, written in addition to "Frame" when the A/B arm changes at this boundary (block start).
#pragma once

#include <TraceLoggingProvider.h>
#include <winmeta.h>

TRACELOGGING_DEFINE_PROVIDER(g_dcsqvFrameMarks, "DcsControl.FrameMarks",
                             (0x240b7ddd, 0xfe12, 0x54c8, 0x6a, 0x47, 0xc6, 0x2e, 0x9f, 0xf9, 0x0c, 0x7f));

namespace fmarkp {
inline bool Register() { return SUCCEEDED(TraceLoggingRegister(g_dcsqvFrameMarks)); }
inline void Unregister() { TraceLoggingUnregister(g_dcsqvFrameMarks); }
inline bool Listening() { return TraceLoggingProviderEnabled(g_dcsqvFrameMarks, WINEVENT_LEVEL_INFO, 0x1); }
inline void Write(bool block, uint64_t frame, uint64_t quad, int64_t qpc, uint64_t tsc, uint64_t run, uint64_t cycle,
                  int arm, bool counted) {
  if (block)
    TraceLoggingWrite(g_dcsqvFrameMarks, "Block", TraceLoggingLevel(WINEVENT_LEVEL_INFO), TraceLoggingKeyword(0x1),
                      TraceLoggingUInt64(frame, "Frame"), TraceLoggingUInt64(quad, "Quad"), TraceLoggingInt64(qpc, "Qpc"),
                      TraceLoggingUInt64(tsc, "Tsc"), TraceLoggingUInt64(run, "Run"), TraceLoggingUInt64(cycle, "Cycle"),
                      TraceLoggingInt32(arm, "Arm"), TraceLoggingBool(counted, "Counted"));
  else
    TraceLoggingWrite(g_dcsqvFrameMarks, "Frame", TraceLoggingLevel(WINEVENT_LEVEL_INFO), TraceLoggingKeyword(0x1),
                      TraceLoggingUInt64(frame, "Frame"), TraceLoggingUInt64(quad, "Quad"), TraceLoggingInt64(qpc, "Qpc"),
                      TraceLoggingUInt64(tsc, "Tsc"), TraceLoggingUInt64(run, "Run"), TraceLoggingUInt64(cycle, "Cycle"),
                      TraceLoggingInt32(arm, "Arm"), TraceLoggingBool(counted, "Counted"));
}
}  // namespace fmarkp
