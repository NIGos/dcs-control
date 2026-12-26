// DcsQvCullTests, part device: the device hooks: filters, chains, passes, gap analysis.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "split_filter_test.h"
#include "gpu_pass_timing_test.h"
#include "upload_capture.h"
#include "w1_water_test.h"  // W1: [Water] SkipHiddenWater (decision logic, recorded-frame replay, the device path)
#include "view_profile_test.h"
#include "frame_start_test.h"
#include "vram_count_test.h"
#include "cube_overlap_test.h"  // [D3D] CubeOverlap: the run, every refusal, the overlap never left open
#include "cascade_cache_test.h"  // R33: far shadow cascade cache (math on census matrices, decisions, WARP replica)
#include "chain_fast_test.h"  // R34: shorter culling chains (variants, creation hook, substitution, live check)
#include "chain_derive_test.h"  // audit A2/B4: focus chain = filtered periphery chain census (pure compare logic)
#include "shader_fast_test.h"  // R36: wider grids for single-SM kernels (variants, identification, Dispatch hook, live check)
#include "asub_grid_test.h"  // Faster object culling: addsubobjects live grid (pure parts, WARP exactness, hook path, verify latch)
#include "dlss_rig.h"  // the WARP rig the DLSS tests share
}  // namespace
// Global scope: it exports functions of its own.
#include "r146_test.h"  // R146: DCS's D3D11 context behind a device proxy (ReShade): detection, split filter guard
namespace {
#include "r61_test.h"  // GitHub #61: DLSS masks refused under a D3D wrapper, hook cycle guard, CreateFeature flags under SEH
#include "ctx_guard_test.h"  // research/ctx-table-guard: the split filter's context table guard with SplitFilter off (WARP)
#include "measure_kit_test.h"  // Perf audit 2026-11-10: the measurement kit's pure parts (measure_kit.h, bench.h)
#include "shcat_test.h"  // f7 [Diag] ShaderCatalog: pure parts; QV_SHCAT_ONLY=1 also the creation hooks on WARP
#include "cb_share_test.h"  // [Suite] CbShareCount: constant uploads repeated in a frame, their price (QV_CBSHARE_ONLY=1)
#include "gap_attrib_test.h"  // GPU map (G1): gap_attrib.h's analysis (calibration, gap = ops + starve + rest, causality)
#include "pass_ident_test.h"  // audit 2026-12-14 T1 / 1.6 A+B: pass identity at execute time, GPU pass timing timestamps mode (WARP)
#include "gap_test.h"  // GPU map (G1): gap_ablate.h / gap_run.h (specs, schedule, blocks, W2, WARP hook path); QV_GAP_W2_PERF=1: the W2 GPU bench

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"ctxguardtest", 520}, {"cctest", 1000}, {"cdtest", 9}, {"asubtest", 2900}, {"cbsharetest", 2}, {"gatest", 0},
    {"gaptest", 95}, {"shcattest", 9},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  // QV_R146_ONLY=1: only the R146 proxy tests (after the split filter's, which they build on).
  if (getenv("QV_R146_ONLY")) {
    sftest::Run();
    r146test::Run();
    r61test::Run();
    return true;
  }
  // QV_CTXGUARD_ONLY=1: only the context table guard and the tests it touches (split filter, proxy, chain / shader fast).
  if (getenv("QV_CTXGUARD_ONLY")) {
    sftest::Run();
    r146test::Run();
    ctxguardtest::Run();
    ctxguardtest::ForeignRearmTests();  // F1: no re-arm over another program's hook
    ctxguardtest::ForeignHookerTests();  // #62
    cftest::Run();
    shfasttest::Run();
    return true;
  }
  // QV_SF_STRESS=<n>: only the split-filter tests, n times (race hunting).
  if (const char* n = getenv("QV_SF_STRESS")) {
    for (int i = 0, k = atoi(n); i < k; ++i) sftest::Run();
    return true;
  }
  if (getenv("QV_GPT_ONLY")) {  // audit 2026-12-14: GPU / CPU pass timing, pass identity, gap analysis, measurement kit
    gpttest::Run();
    gatest::Run();
    mktest::Run();
    pidenttest::Run();
    return true;
  }
  if (getenv("QV_GAP_ONLY") || getenv("QV_GAP_W2_PERF")) {  // GPU map (G1): its tests; perf: the W2 GPU bench (quiet lock, no DCS)
    gatest::Run();
    gaptest::Run();
    if (getenv("QV_GAP_W2_PERF")) gaptest::Perf();
    return true;
  }
  if (getenv("QV_SHCAT_ONLY")) {  // f7 [Diag] ShaderCatalog: pure parts and the creation hooks on WARP
    shcattest::Run(true);
    return true;
  }
  if (getenv("QV_CBSHARE_ONLY")) {  // [Suite] CbShareCount
    cbsharetest::Run();
    return true;
  }
  // QV_VPROF_ONLY=1: only the synthetic pose and view profile tests.
  if (getenv("QV_VPROF_ONLY")) {
    vptest::Run();
    return true;
  }
  // QV_FSTART_ONLY=1: only the frame-start and runnable-threads counter tests (R22 E1, E3).
  if (getenv("QV_FSTART_ONLY")) {
    fsttest::Run();
    return true;
  }
  // QV_CUBE_ONLY=1: only the cube overlap tests ([D3D] CubeOverlap; QV_CUBE_HW=1: with NvAPI on the PC's GPU).
  if (getenv("QV_CUBE_ONLY")) {
    cubetest::Run();
    return true;
  }
  // QV_VRAM_ONLY=1: only the GPU pass timing and VRAM census tests.
  // QV_CC_ONLY=1: only the R33 cascade cache tests.
  if (getenv("QV_CC_ONLY")) {
    cctest::Run();
    return true;
  }
  // QV_ASUB_ONLY=1: only the addsubobjects live-grid tests (QV_ASUB_DXBC=<e24f7d0a .dxbc>: DCS's kernel too).
  if (getenv("QV_ASUB_ONLY")) {
    asubtest::Run();
    return true;
  }
  // QV_SHF_ONLY=1: only the R36 shader fast tests.
  if (getenv("QV_SHF_ONLY")) {
    shfasttest::Run();
    return true;
  }
  // QV_CF_ONLY=1: only the R34 chain fast tests.
  if (getenv("QV_CF_ONLY")) {
    cftest::Run();
    cdtest::Run();
    return true;
  }
  // QV_W1_ONLY=1: only the W1 water skip tests.
  if (getenv("QV_W1_ONLY")) {
    w1test::Run();
    return true;
  }
  if (getenv("QV_VRAM_ONLY")) {
    gpttest::Run();
    vctest::Run();
    return true;
  }
  return false;
}

void Groups() {
  // Split-path redundant-state filter (R15 F5) on a real device through fake dx11backend sites.
  if (QvGpuGroup("sftest")) sftest::Run();
  // R146: the split filter and table writes under a device proxy (ReShade, GitHub dcs-control#8).
  if (QvGpuGroup("r146test")) r146test::Run();
  // GitHub dcs-control#61: the DLSS masks refused under a D3D wrapper, the hook cycle guard, CreateFeature's flags.
  if (QvGpuGroup("r61test")) r61test::Run();
  // The context table guard: ChainFast / ShaderFast / the hot-air watch / fixation depth with SplitFilter off (WARP).
  if (QvGroup("ctxguardtest")) {
    ctxguardtest::Run();
    ctxguardtest::ForeignRearmTests();  // F1: no re-arm over another program's hook
    ctxguardtest::ForeignHookerTests();  // #62: a program that keeps hooking the same slot (WARP)
    ctxguardtest::InPassForeignTests();  // #62: the same over the hooks that go in for a pass
  }
  // GPU pass timing: analysis on synthetic ticks, then ring readback and op counts on a real device.
  if (QvTimingGroup("gpttest")) gpttest::Run();
  // W1 water skip: the gate, recorded live frames through it, the predicated block on a device with fake passes.
  if (QvGpuGroup("w1test")) w1test::Run();
  // Synthetic pose (sweep with hold/taxi) and the view profile (bounds, spikes, aggregation, GPU light mode).
  if (QvTimingGroup("vptest")) vptest::Run();
  // Frame-start bubble attribution and runnable threads (R22 E1, E3): classes, segments, snapshots, gate, live probes.
  if (QvTimingGroup("fsttest")) fsttest::Run();
  // VRAM census: format sizes, pinned-view rules, summary, device create hooks and refcounts.
  if (QvGpuGroup("vctest")) vctest::Run();
  if (QvGpuGroup("cubetest")) cubetest::Run();
  // R33 far shadow cascade cache: census-matrix math, refresh/reuse decisions, caster lists, WARP replica of the pass.
  if (QvGroup("cctest")) cctest::Run();
  // R34 shorter culling chains: variants vs CPU transcription and stock stand-ins, hook path, live check, shutdown.
  if (QvGpuGroup("cftest")) cftest::Run();
  // Audit A2/B4: the focus-chain census's compare logic (focus list = filtered periphery list).
  if (QvGroup("cdtest")) cdtest::Run();
  // R36 wider grids for single-SM kernels: variants vs stock stand-ins, identification by output, Dispatch hook.
  if (QvGpuGroup("shfasttest")) shfasttest::Run();
  // Faster object culling: addsubobjects live grid (pure parts, WARP exactness, identification, hook path, verify latch).
  if (QvGroup("asubtest")) asubtest::Run();
  if (QvGroup("cbsharetest")) cbsharetest::Run();  // [Suite] CbShareCount: repeats in a frame, the upload timer, lines
  if (QvGroup("xrhook")) fsttest::XrOut();  // our hooks on DCS's OpenXR dispatch table taken out (xr_hook.h)
  if (QvGroup("gatest")) gatest::Run();  // GPU map (G1): between-pass gap attribution analysis
  if (QvGpuGroup("pidenttest")) pidenttest::Run();  // audit 2026-12-14: pass identities, reports after the pass objects are freed or reused, timestamps mode
  if (QvGroup("gaptest")) gaptest::Run();  // GPU map (G1): draw classes, ablation schedule, block rows, W2 (WARP)
  if (QvGroup("shcattest")) shcattest::Run(false);  // f7 [Diag] ShaderCatalog pure parts (the hook path: QV_SHCAT_ONLY=1)
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
