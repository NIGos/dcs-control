// Compile-time flags for the shelved research code (limits audit 2026-11-29, item (a)). The shipped build leaves both
// at 0: the code below each flag is not compiled, its ini keys are still read, and a key set on is logged once as
// "not in this build". A developer build turns them on (scripts/build-dcsqvcull.ps1 -Research / -SrvTrim, or the
// CMake options of the same names), and the parts' own tests build and run again.
//   DCSQV_DEV_RESEARCH: focus twin (focus_twin.h, [Model] FocusTwin), the per-eye pass live captures (per_eye_live.h,
//                       [Suite] PerEyeC2 / C4 / C5 / C7), the VRS probe (vrs_probe.h, [Suite] VrsProbe), the three
//                       views decision half (three_views.h, [Views] ThreeViews) and the periphery LOD prototype's
//                       table capture (periph_lod.h, [Model] PeripheralLodScale).
//   DCSQV_DEV_SRVTRIM:  the setShaderResources tail trim (srv_tail_trim.h, [Model] SrvTailTrim).
// What stays in every build, and why, is in the comments next to each gate.
#pragma once

#ifndef DCSQV_DEV_RESEARCH
#define DCSQV_DEV_RESEARCH 0
#endif
#ifndef DCSQV_DEV_SRVTRIM
#define DCSQV_DEV_SRVTRIM 1   // shipped since 2026-12-13 (W-18 on by default with State filter)
#endif
