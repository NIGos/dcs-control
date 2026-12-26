// DcsQvCullTests, part trees: billboards and trees.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "gpu_pass_timing_test.h"
#include "terrain_rig.h"  // what the terrain item tests share: a WARP target with one triangle, DCS's renderer and constant buffer objects
#include "terrain_plan_test.h"  // terrain shader plan: the binder walk, DCS's own order, what has a plan and what has none
#include "terrain_hold_test.h"  // [TerrainHold] On: the census of terrain item copies and its challenge tests
#include "early_shaders_test.h"  // 0.7 early shaders (SSAO patch and build, identity by output on WARP, swap, census)
#include "vb_spread_test.h"  // billboard VB spread (identification, copy layout, the WARP draw path through the arm)
#include "vb_pin_test.h"     // billboard VB pinned at creation (pure parts, allocator model, WARP table path)
#include "vb_pin_hw_test.h"  // ... the k1ppin criterion on the GPU (QV_VBPIN_HW=1)
#include "shader_source_test.h"  // DCS's own compiled shaders for the tests: live cache, QV_META2_DIR, the shipped map caches
#include "bb_pack_test.h"  // billboard packing (args, layout, VS patch, cache scan, status; WARP: identification + packed draw = stock, latches)
#include "bb_pack_flat_test.h"  // k16flat: packing in the flat shadow pass with DCS's own flat VS / PS (WARP; QV_BBPK_FLAT_PERF=1: the GPU)
#include "tree_cull_observe_test.h"  // [D3D] TreeCull: the observer of the distant trees' compute cull (QV_TCULL_ONLY=1: only these)
#include "tree_cull_test.h"  // ... and the lever on it (QV_TCULL_ONLY=1; QV_TCULL_GPU=1: on the GPU)
#include "tree_cull_perf_test.h"  // the price of its checks on the GPU's driver (QV_TCULL_PERF=1, under the exclusive quiet lock)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"tculltest", 17000}, {"tculltest lever", 62000}, {"tculltest eight", 60000}, {"tculltest two", 60000},
    {"tculltest small", 67000}, {"tculltest small 2", 67000}, {"tculltest small 3", 67000}, {"estest", 2200},
    {"vbsptest", 610}, {"vbpintest", 4300}, {"vbpinhw", 0}, {"bbpktest", 10000}, {"bbflattest", 1600}, {"tplantest", 2},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_EARLY_ONLY")) {  // 0.7: only the early-shader tests (QV_EARLY_OUT=<folder>: the SSAO blobs too)
    estest::Run();
    return true;
  }
  if (getenv("QV_TCEN_ONLY")) {  // only the terrain shader plan and terrain census tests
    tplantest::Run();
    tholdtest::Run();
    return true;
  }
  if (getenv("QV_VBPIN_ONLY")) {  // only the billboard VB pin tests (QV_VBPIN_HW=1: the GPU criterion too)
    vbpintest::Run();
    vbpinhw::Run();
    return true;
  }
  if (getenv("QV_VBSP_ONLY")) {  // only the billboard VB spread tests
    vbsptest::Run();
    vbpintest::Run();
    bbpktest::Run();
    bbflattest::Run();
    return true;
  }
  if (getenv("QV_TCULL_PERF")) {
    tcullperf::Run();
    return true;
  }
  if (const char* real = getenv("QV_TCULL_REAL")) {
    tculltest::RunLeverReal(real, getenv("QV_TCULL_REAL_WARP") != nullptr);
    return true;
  }
  if (getenv("QV_TCULL_GPU")) {
    tculltest::RunLeverGpu();
    return true;
  }
  if (getenv("QV_TCULL_ONLY")) {  // [D3D] TreeCull: the observer and the lever
    tculltest::Run();
    tculltest::RunLever(), tculltest::RunLeverEight(), tculltest::RunLeverTwo();
    for (int part = 0; part < tculltest::kSmallParts; ++part) tculltest::Small(part);
    return true;
  }
  if (getenv("QV_BBPK_FLAT_ONLY") || getenv("QV_BBPK_FLAT_PERF")) {  // k16flat: the packing tests (WARP); perf: then the
    bbpktest::Run();                                                   // GPU byte compare and GPU time (quiet lock, no DCS)
    bbflattest::Run();
    if (getenv("QV_BBPK_FLAT_PERF")) bbflattest::Perf();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("tculltest")) tculltest::Run();   // [D3D] TreeCull: the distant trees' compute cull, the observer
  if (QvGroup("tculltest lever")) tculltest::RunLever();   // ... the lever
  if (QvGroup("tculltest eight")) tculltest::RunLeverEight();   // ... on trees of eight vertices
  if (QvGroup("tculltest two")) tculltest::RunLeverTwo();   // ... on speedtree4.1's two draws
  if (QvGroup("tculltest small")) tculltest::Small(0);   // ... and its small batches (packed draws of the distant trees)
  if (QvGroup("tculltest small 2")) tculltest::Small(1);
  if (QvGroup("tculltest small 3")) tculltest::Small(2);
  // 0.7 early shaders: SSAO patch, identity by output, swap, census parts
  if (QvGroup("estest")) {
    estest::Run();
  }
  if (QvGroup("vbsptest")) vbsptest::Run();  // billboard VB spread (pure parts, the WARP draw path through the arm)
  if (QvGroup("vbpintest")) {
    vbpintest::Run();  // billboard VB pinned at creation (pure parts, allocator model, WARP table path)
  }
  if (QvGroup("vbpinhw")) vbpinhw::Run();    // ... the GPU criterion (QV_VBPIN_HW=1; else one line)
  if (QvGroup("bbpktest")) bbpktest::Run();  // billboard packing (pure parts and the patch, packed draw = stock on WARP, the safety latches, rescan)
  if (QvGroup("bbflattest")) bbflattest::Run();  // k16flat: packing in the flat shadow pass with DCS's own flat VS / PS (this PC's cache; else SKIP)
  if (QvGroup("tplantest")) tplantest::Run();  // the plan of a terrain shader (terrain_plan.h)
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.addOns = {"QV_VBSP_FAST_PERF"};
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
