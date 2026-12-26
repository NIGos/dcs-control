// DcsQvCullTests, part terrain: terrain items and empty draws.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "gpu_pass_timing_test.h"
#include "upload_capture.h"
#include "terrain_rig.h"  // what the terrain item tests share: a WARP target with one triangle, DCS's renderer and constant buffer objects
#include "terrain_hold_test.h"  // [TerrainHold] On: the census of terrain item copies and its challenge tests
#include "empty_item_skip_test.h"  // [RtMeasure] EmptyItemsSkip: the list, each guard, the check and the read-back
#include "empty_item_vert_test.h"  // ... the third class of terrain items in the same lever
#include "empty_item_late_test.h"  // ... its images read back without a wait, and a new list checked beside the one in use
#include "empty_item_skip_bench_test.h"  // QV_EIF_BENCH
#include "terrain_hold_ride_test.h"  // [TerrainHold] WithSkip: the census beside [D3D] EmptyItemSkip (in QV_EMPTYSKIP_ONLY)
#include "cascade_cache_test.h"  // R33: far shadow cascade cache (math on census matrices, decisions, WARP replica)
#include "early_shaders_test.h"  // 0.7 early shaders (SSAO patch and build, identity by output on WARP, swap, census)
#include "vb_spread_test.h"  // billboard VB spread (identification, copy layout, the WARP draw path through the arm)
#include "empty_skip_test.h"  // empty terrain buckets: region proof soundness, Inside(), skip gate, live dumps (SKIP when absent)
#include "empty_skip_live_test.h"  // [RtMeasure] EmptySkip glue: hook decision on a fake manager, learning, arming, verify latches, DCS build check
#include "empty_skip2_test.h"  // [RtMeasure] EmptySkip2: caller gate, exact locations, signatures, write watch (WARP), read-back latches, R33
#include "shader_source_test.h"  // DCS's own compiled shaders for the tests: live cache, QV_META2_DIR, the shipped map caches
#include "empty_oracle_test.h"  // empty indirect draws (L2 step 1): the proof on DCS's Parse kernels, the read-only live check
#include "empty_item_cascade_test.h"  // [D3D] EmptyItemSkipCascade in the engine (QV_EICASC_ONLY)
#include "empty_item_joint_test.h"  // ... the parts of EmptyItemSkip together (in QV_EMPTYSKIP_ONLY; QV_EIJOINT_ONLY: alone)
#include "rt_measure_test.h"  // rt-audit 2026-12-05 measurement round: [RtMeasure] keys off = stock, the counters on the existing rigs
#include "scope_counters_test.h"  // [Diag] TerrainItemsScope: empty items that fill again, trees, draw order (QV_SCOPE_ONLY=1)
#include "terrain_slots_test.h"  // the one hook on the terrain item slots, its timer (QV_TSLOTS_ONLY=1)
#include "terrain_own_test.h"  // [OwnCensus] On: what our own terrain renderer would need, with planted changes (QV_TOWN_ONLY=1)
#include "zero_tiles_test.h"  // GPU map: what large resources really hold (WARP)
#include "clip_watch_test.h"  // E1: the ground arrays and their writes since creation (WARP)
#include "clip_tiles_test.h"  // E1: memory only for written tiles of a ground array (WARP; the lever is not wired)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"scopetest", 2300}, {"towntest", 6300}, {"tslotstest", 1400}, {"zerotiles", 1400}, {"clipwatch", 120},
    {"cliptiles", 520}, {"eskiptest", 150}, {"eskiplivetest", 8}, {"eotest", 32000}, {"tholdtest", 12000},
    {"eiskiptest", 19000},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_ESKIP_ONLY")) {  // only the empty terrain bucket tests
    eskiptest::Run();
    eskiplivetest::Run();
    eskip2test::Run();
    return true;
  }
  if (getenv("QV_EOR_ONLY")) {  // only the empty-draw proof tests (empty_oracle_test.h)
    eotest::Run();
    return true;
  }
  if (getenv("QV_RTM_ONLY")) {  // only the rt-audit 2026-12-05 measurement round's tests (rt_measure_test.h)
    eotest::Run();
    rtmtest::Run();
    return true;
  }
  if (getenv("QV_SCOPE_ONLY")) {  // [Diag] TerrainItemsScope
    scopetest::Run();
    return true;
  }
  if (getenv("QV_EIF_BENCH")) {  // [D3D] EmptyItemSkip: what a check costs a frame, on the GPU
    eiskiptest::perf::Run();
    return true;
  }
  if (getenv("QV_EICASC_ONLY")) {  // [D3D] EmptyItemSkipCascade
    eotest::RunCells(), eiskiptest::Run(true);
    return true;
  }
  if (getenv("QV_EIJOINT_ONLY")) {  // the parts of [D3D] EmptyItemSkip together
    eiskiptest::Run(false, true);
    return true;
  }
  if (getenv("QV_EMPTYSKIP_ONLY")) {  // [RtMeasure] EmptyItemsSkip
    eiskiptest::Run();
    return true;
  }
  if (getenv("QV_TSLOTS_ONLY")) {  // the terrain item slots' one hook
    tslotstest::Run();
    return true;
  }
  if (getenv("QV_TOWN_ONLY")) {  // [OwnCensus]
    towntest::Run();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("scopetest")) {
    scopetest::Run();  // [Diag] TerrainItemsScope
  }
  if (QvGroup("towntest")) towntest::Run();  // [OwnCensus]: the own terrain renderer census
  if (QvGroup("tslotstest")) tslotstest::Run();  // one hook with several readers
  if (QvGroup("zerotiles")) zerotilestest::Run();  // GPU map: tiles never used, Far depth's second copy (WARP)
  if (QvGroup("clipwatch")) clipwatchtest::Run();  // E1: the watch from creation on, against the tile scan (WARP)
  if (QvGroup("cliptiles")) cliptilestest::Run();  // E1: tiled ground array against a plain one, byte for byte (WARP)
  if (QvGroup("eskiptest")) eskiptest::Run();  // empty terrain buckets: region proof and skip gate
  if (QvGroup("eskiplivetest")) eskiplivetest::Run();  // [RtMeasure] EmptySkip glue (fake manager, learning, arming, verify latches, DCS build check)
  // [RtMeasure] EmptySkip2 (REVIEW-3 §4: one check group per weakness; WARP watch and read-back)
  if (QvTimingGroup("eskip2test")) {
    eskip2test::Run();
  }
  if (QvGroup("eotest")) {
    eotest::Run();
  }  // empty indirect draws, L2 step 1 (the proof on DCS's Parse kernels on WARP, the read-only live path)
  if (QvGroup("tholdtest")) tholdtest::Run();  // [TerrainHold] On: the census of terrain item copies
  if (QvGroup("eiskiptest")) eiskiptest::Run();  // [RtMeasure] EmptyItemsSkip
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
