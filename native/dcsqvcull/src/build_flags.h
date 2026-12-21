// Compile-time flags for the shelved research code (limits audit 2026-11-29, item (a)). The shipped build leaves
// DCSQV_DEV_RESEARCH at 0: the code below it is not compiled, its ini keys are still read, and a key set on is logged
// once as "not in this build". A developer build turns it on (scripts/build-dcsqvcull.ps1 -Research, or the CMake option
// of the same name), and the parts' own tests build and run again. DCSQV_DEV_SRVTRIM is 1 in every build since
// 2026-12-13 (the trim ships on with State filter); 0 only in a hand-made build, which build-release refuses.
//   DCSQV_DEV_RESEARCH: focus twin (focus_twin.h, [Model] FocusTwin), the per-eye pass live captures (per_eye_live.h,
//                       [Suite] PerEyeC2 / C4 / C5 / C7), the VRS probe (vrs_probe.h, [Suite] VrsProbe), the three
//                       views decision half (three_views.h, [Views] ThreeViews) and the periphery LOD prototype's
//                       table capture (periph_lod.h, [Model] PeripheralLodScale).
//   DCSQV_DEV_SRVTRIM:  the setShaderResources tail trim (srv_tail_trim.h, [Model] SrvTailTrim): shipped, 1.
//   DCSQV_DEV_TERRAIN_REC: the archived terrain recorder and its binder census may hook DCS (terrain_rec.h [TerrainRec],
//                       terrain_census.h [TerrainCensus]). 0 in every build: the recorder can skip DCS's item call, and the
//                       census hooks binders whose targets are not verified. Their comparators stay for the offline tests.
// What stays in every build, and why, is in the comments next to each gate.
#pragma once

#ifndef DCSQV_DEV_RESEARCH
#define DCSQV_DEV_RESEARCH 0
#endif
#ifndef DCSQV_DEV_SRVTRIM
#define DCSQV_DEV_SRVTRIM 1   // shipped since 2026-12-13 (W-18 on by default with State filter)
#endif
#ifndef DCSQV_DEV_TERRAIN_REC
#define DCSQV_DEV_TERRAIN_REC 0
#endif
