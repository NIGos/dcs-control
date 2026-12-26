// DcsQvCullTests, part cull: ComputeCull, StereoTerrain and every lever at once.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "gpu_pass_timing_test.h"
#include "upload_capture.h"
#include "w1_water_test.h"  // W1: [Water] SkipHiddenWater (decision logic, recorded-frame replay, the device path)
#include "terrain_rig.h"  // what the terrain item tests share: a WARP target with one triangle, DCS's renderer and constant buffer objects
#include "terrain_hold_test.h"  // [TerrainHold] On: the census of terrain item copies and its challenge tests
#include "empty_item_skip_test.h"  // [RtMeasure] EmptyItemsSkip: the list, each guard, the check and the read-back
#include "empty_item_vert_test.h"  // ... the third class of terrain items in the same lever
#include "empty_item_late_test.h"  // ... its images read back without a wait, and a new list checked beside the one in use
#include "empty_item_skip_bench_test.h"  // QV_EIF_BENCH
#include "terrain_hold_ride_test.h"  // [TerrainHold] WithSkip: the census beside [D3D] EmptyItemSkip (in QV_EMPTYSKIP_ONLY)
#include "cube_overlap_test.h"  // [D3D] CubeOverlap: the run, every refusal, the overlap never left open
#include "chain_fast_test.h"  // R34: shorter culling chains (variants, creation hook, substitution, live check)
#include "shader_fast_test.h"  // R36: wider grids for single-SM kernels (variants, identification, Dispatch hook, live check)
#include "early_shaders_test.h"  // 0.7 early shaders (SSAO patch and build, identity by output on WARP, swap, census)
#include "vb_spread_test.h"  // billboard VB spread (identification, copy layout, the WARP draw path through the arm)
#include "shader_source_test.h"  // DCS's own compiled shaders for the tests: live cache, QV_META2_DIR, the shipped map caches
#include "bb_pack_test.h"  // billboard packing (args, layout, VS patch, cache scan, status; WARP: identification + packed draw = stock, latches)
#include "empty_oracle_test.h"  // empty indirect draws (L2 step 1): the proof on DCS's Parse kernels, the read-only live check
#include "empty_item_cascade_test.h"  // [D3D] EmptyItemSkipCascade in the engine (QV_EICASC_ONLY)
#include "empty_item_joint_test.h"  // ... the parts of EmptyItemSkip together (in QV_EMPTYSKIP_ONLY; QV_EIJOINT_ONLY: alone)
#include "trees_by_limit_test.h"  // N4: distant trees by what limits (pure rule, perf_mon wiring; QV_TREES_ONLY=1: only these)
#include "ipd_learn_sparse_test.h"  // extended IPD dormancy: the learner frame decision ([D3D] CockpitIpdLearnSparse)
#include "invariants_test.h"  // engine parts: all off = stock, kill switch = stock, app ini round trip, defaults
#include "compute_cull_observe_test.h"  // [D3D] ComputeCull: the observer (QV_CCULL_ONLY=1: only these)
#include "compute_cull_test.h"  // ... the GPU core of its lever (QV_CCULL_ONLY=1)
#include "compute_cull_lever_test.h"  // ... and the lever, through the pass observer (QV_CCULL_ONLY=1)
#include "tree_cull_observe_test.h"  // [D3D] TreeCull: the observer of the distant trees' compute cull (QV_TCULL_ONLY=1: only these)
#include "tree_cull_test.h"  // ... and the lever on it (QV_TCULL_ONLY=1; QV_TCULL_GPU=1: on the GPU)
#include "all_levers_test.h"  // after every fixture it uses

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured). They keep the three alltest groups in
// shards of their own: each needs its process (all_levers_test.h OnScene).
const qvshard::Cost kCosts[] = {
    {"cculltest", 23000}, {"cculltest state", 24000}, {"ccoretest", 4800}, {"clevertest", 138000}, {"alltest", 41000},
    {"alltest planted", 73000}, {"alltest refused", 65000},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_CCULL_ONLY") || getenv("QV_CCULL_PERF")) {  // [D3D] ComputeCull: the observer (QV_CCULL_PERF: its cost, the PC's GPU)
    cculltest::Run();
    if (!getenv("QV_CCULL_PERF")) cculltest::WarpState(), ccoretest::Run(), clevertest::Run();
    return true;
  }
  if (getenv("QV_ALL080_ONLY")) {  // every lever of a new 0.8 user at once (WARP; 1: together, 2: planted, 3: refused; QV_ALL080_SEED, QV_ALL080_FRAMES)
    const int part = atoi(getenv("QV_ALL080_ONLY"));
    part == 2 ? alltest::RunPlanted() : part == 3 ? alltest::RunRefused() : alltest::Run();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("cculltest")) cculltest::Run();   // [D3D] ComputeCull: the compute cull's observer
  if (QvGroup("cculltest state")) cculltest::WarpState();   // ... the pipeline state it takes for granted
  if (QvGroup("ccoretest")) ccoretest::Run();   // ... its lever's GPU core
  if (QvGroup("clevertest")) clevertest::Run();   // ... and the lever as it runs in DCS
  if (QvGroup("alltest")) alltest::Run();   // every lever of a new 0.8 user at once: random scenes, random events, against DCS's plain drawing
  if (QvGroup("alltest planted")) alltest::RunPlanted();   // ... faults the comparison must see; what 48 missions leave behind
  if (QvGroup("alltest refused")) alltest::RunRefused();   // ... no video memory left, the card lost
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
