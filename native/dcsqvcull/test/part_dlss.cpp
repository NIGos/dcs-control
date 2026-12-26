// DcsQvCullTests, part dlss: DLSS and the per-eye passes.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "split_filter_test.h"
#include "gpu_pass_timing_test.h"
#include "r122_test.h"      // R122: the optional per-view DLSS preset (fake NGX / NvAPI)
#include "r130_test.h"       // R130: read-only DLSS feature lifetime instrumentation (fake NGX core)
#include "r132_test.h"       // R132: opt-in release of idle DLSS sets (fake NGX core)
#include "dlss_golden.h"  // golden hashes of the DLSS WARP outputs (refactors keep them)
#include "dlss_rig.h"  // the WARP rig the DLSS tests share
#include "dlss_parts_test.h"  // the DLSS parts on their own: repair / injection decisions, flags, release order (pure)
#include "dlss_shader_bench_test.h"  // the DLSS repair / injection shaders run on WARP through drep::After / Before
#include "dlss_repair_quality_test.h"  // the DLSS repair's quality fixes (C1 thin occluders, C5 weight, C7 cuts / border / emitter age; CPU reference)
#include "dlss_cost_test.h"  // the DLSS repair's cost round: tiles, in-place read, depth precision, shaders on WARP
#include "dlss_lifecycle_test.h"  // the DLSS repair's idle release (B1) and DLSS 5 colour transfer (A2, WARP)
}  // namespace
// Global scope: it exports functions of its own.
#include "r146_test.h"  // R146: DCS's D3D11 context behind a device proxy (ReShade): detection, split filter guard
namespace {
#include "ctx_guard_test.h"  // research/ctx-table-guard: the split filter's context table guard with SplitFilter off (WARP)
#include "trees_by_limit_test.h"  // N4: distant trees by what limits (pure rule, perf_mon wiring; QV_TREES_ONLY=1: only these)
#include "ipd_learn_sparse_test.h"  // extended IPD dormancy: the learner frame decision ([D3D] CockpitIpdLearnSparse)
#include "invariants_test.h"  // engine parts: all off = stock, kill switch = stock, app ini round trip, defaults
#include "dlss_validate_test.h"  // the DLSS improvements offline: off path = 0.7.3, mask replays through the draw hooks, lifecycle (fake NGX)
#include "dlss_repair_perf_test.h"  // the DLSS repair's passes: the tone pass's tile skip is exact (WARP); QV_DLSS_REPAIR_PERF=1: GPU cost per pass
#include "dlss_inject_perf_test.h"  // QV_DLSS_INJECT_PERF=1: the DLSS injection = its 2026-12-05 reference (WARP, GPU) and its GPU cost

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"r122test", 45}, {"r130test", 9}, {"r132test", 29}, {"dlsspartstest", 0}, {"dlssbench", 10000}, {"drqtest", 5300},
    {"dlsscosttest", 4400}, {"dlsslifetest", 9600}, {"dlssval", 39000}, {"dlssperf", 34000},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_R122_ONLY")) {  // R122: only the per-view DLSS preset tests
    r122test::Run();
    return true;
  }
  if (getenv("QV_R130_ONLY")) {  // R130: only the DLSS lifetime instrumentation tests
    r130test::Run();
    return true;
  }
  if (getenv("QV_DLSS_PARTS_ONLY")) {  // only the DLSS parts decision tests (pure) and the repair's CPU reference
    dlsspartstest::Run();
    drqtest::Run();
    dlsscosttest::Run();
    dlsslifetest::Run();
    return true;
  }
  if (getenv("QV_DLSS_BENCH_ONLY")) {  // only the DLSS shader bench (WARP; QV_DLSS_BENCH_STRICT=1: the sub-pixel line too)
    dlssbench::Run();
    dlsslifetest::Run();
    return true;
  }
  if (getenv("QV_DLSS_REPAIR_PERF")) {  // only the DLSS repair's cost per pass: WARP exactness, then the GPU (never with DCS running)
    dlssperf::Run();
    dlssperf::Perf();
    return true;
  }
  if (getenv("QV_DLSS_INJECT_PERF")) {  // only the DLSS injection: WARP exactness, then the GPU cost (never with DCS running)
    dlssinjperf::Run();
    dlssinjperf::Perf();
    return true;
  }
  if (getenv("QV_DLSS_INJECT_CAND")) {  // only the shared glass loads candidates on the GPU (never with DCS running)
    dlssinjperf::Candidates();
    return true;
  }
  if (getenv("QV_DLSS_VALIDATE_ONLY")) {  // only the DLSS validation (off path, replay harness, lifecycle with the fake NGX core)
    dlssval::Run();
    return true;
  }
  if (getenv("QV_R132_ONLY")) {  // R132: only the DLSS idle-set release tests (with R130's, which share the fakes)
    r130test::Run();
    r132test::Run();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("r122test")) r122test::Run();  // R122: per-view DLSS preset ([DLSS] keys; fake NGX core and NvAPI, no driver call)
  if (QvGroup("r130test")) r130test::Run();  // R130: DLSS feature lifetime instrumentation ([DLSS] Instrument; fake NGX core, read-only)
  if (QvGroup("r132test")) r132test::Run();  // R132: opt-in release of idle DLSS sets ([DLSS] ReleaseIdleSets; fake NGX core)
  if (QvGroup("dlsspartstest")) dlsspartstest::Run();  // the DLSS parts on their own ([DLSS] EdgeRepair vs the injection; pure, no GPU)
  // The repair's 100 ms history and mask ages off for the two WARP groups: on a loaded PC two frames are further apart and a
  // frame lost its repair (2026-12-14: 6 of 7 blends, with builds and an ETW export running). dlssval sets its own.
  dlssv::life::drep::g_testHistoryGap = INT64_MAX;
  if (QvGroup("dlssbench")) dlssbench::Run();  // the DLSS repair / injection shaders on WARP (synthetic frames through drep::After / Before)
  if (QvGroup("drqtest")) drqtest::Run();  // the DLSS repair's quality fixes on a CPU reference of its age pass and weight (+ the shaders compile)
  if (QvGroup("dlsscosttest")) dlsscosttest::Run();   // the DLSS repair's cost round (tiles, in-place read, R16F depth, shaders on WARP)
  if (QvGroup("dlsslifetest")) dlsslifetest::Run();   // the DLSS repair's idle release (B1) and DLSS 5 colour transfer (A2, WARP)
  dlssv::life::drep::g_testHistoryGap = 0;
  if (QvGroup("dlssval")) dlssval::Run();        // the DLSS improvements offline: off path = 0.7.3, mask replays through the draw hooks, lifecycle (fake NGX)
  if (QvGroup("dlssperf")) dlssperf::Run();       // the DLSS repair's tone pass skips only tiles no blend reads (shipped vs every tile, WARP, bit for bit)
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
