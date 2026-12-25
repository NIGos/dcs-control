// Compile-time flags. DCSQV_DEV_SRVTRIM is 1 in every build since 2026-12-13 (the trim ships on with State filter); 0 only
// in a hand-made build, which build-release refuses.
//   DCSQV_DEV_SRVTRIM:  the setShaderResources tail trim (srv_tail_trim.h, [Model] SrvTailTrim): shipped, 1.
//   DCSQV_DEV_TERRAIN_REC: the archived terrain recorder and its binder census may hook DCS (terrain_rec.h [TerrainRec],
//                       terrain_census.h [TerrainCensus]). 0 in every build: the recorder can skip DCS's item call, and the
//                       census hooks binders whose targets are not verified. Their comparators stay for the offline tests.
// What stays in every build, and why, is in the comments next to each gate.
#pragma once

#ifndef DCSQV_DEV_SRVTRIM
#define DCSQV_DEV_SRVTRIM 1   // shipped since 2026-12-13 (W-18 on by default with State filter)
#endif
#ifndef DCSQV_DEV_TERRAIN_REC
#define DCSQV_DEV_TERRAIN_REC 0
#endif
