// Compile-time flags.
//   DCSQV_DEV_TERRAIN_REC: the archived terrain recorder and its binder census may hook DCS (terrain_rec.h [TerrainRec],
//                       terrain_census.h [TerrainCensus]). 0 in every build: the recorder can skip DCS's item call, and the
//                       census hooks binders whose targets are not verified. Their comparators stay for the offline tests.
// What stays in every build, and why, is in the comments next to each gate.
#pragma once

#ifndef DCSQV_DEV_TERRAIN_REC
#define DCSQV_DEV_TERRAIN_REC 0
#endif
