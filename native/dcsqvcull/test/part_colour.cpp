// DcsQvCullTests, part colour: colour and tone, stars, view fixes, the lean paths.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "split_filter_test.h"
#include "gpu_pass_timing_test.h"
#include "cascade_cache_test.h"  // R33: far shadow cascade cache (math on census matrices, decisions, WARP replica)
#include "night_tone_test.h"  // R37: [Night] opt-in night darkening through DCS's tone mapper (pure parts, hook, build checks)
#include "color_grade_test.h"  // [Color] pure parts: the R41 probes (R40 grading removed in R107)
#include "color_mode_test.h"  // R42 [Color] Mode: Fix / Enhanced (pure parts and the pass on WARP)
#include "adapt_restart_test.h"  // Enhanced's eye adaptation after a restart: DCS's value until it has settled (the shader on WARP)
#include "vrfx_test.h"  // R51 [VrFx] GazeDof / GVision (keys, physiology, state machines, the pass on WARP)
#include "r62_vrfx_gap_test.h"  // R62: VrFx state across an all-off gap
#include "r62_night_tone_test.h"  // R62: night tone writes only live modules
#include "r122_test.h"      // R122: the optional per-view DLSS preset (fake NGX / NvAPI)
#include "r130_test.h"       // R130: read-only DLSS feature lifetime instrumentation (fake NGX core)
#include "dlss_golden.h"  // golden hashes of the DLSS WARP outputs (refactors keep them)
#include "dlss_rig.h"  // the WARP rig the DLSS tests share
#include "dlss_shader_bench_test.h"  // the DLSS repair / injection shaders run on WARP through drep::After / Before
#include "r111_test.h"      // R111: [Color] PanelGamut (sRGB -> DCI-P3 compensation for a wide-gamut panel)
}  // namespace
// Global scope: it exports functions of its own.
#include "r146_test.h"  // R146: DCS's D3D11 context behind a device proxy (ReShade): detection, split filter guard
namespace {
#include "ctx_guard_test.h"  // research/ctx-table-guard: the split filter's context table guard with SplitFilter off (WARP)
#include "star_size_test.h"  // [Color] StarSize: the stars by angle
#include "early_shaders_test.h"  // 0.7 early shaders (SSAO patch and build, identity by output on WARP, swap, census)
#include "view_fix_test.h"  // what the periphery draws differently from the focus (WARP, CPU)
#include "vb_spread_test.h"  // billboard VB spread (identification, copy layout, the WARP draw path through the arm)
#include "rt_measure_test.h"  // rt-audit 2026-12-05 measurement round: [RtMeasure] keys off = stock, the counters on the existing rigs
#include "small_exact2_test.h"  // small exact 2: pass records = stock maps (seeded sequence), tone-map check cache = CheckBound (WARP)
#include "trees_by_limit_test.h"  // N4: distant trees by what limits (pure rule, perf_mon wiring; QV_TREES_ONLY=1: only these)
#include "ipd_learn_sparse_test.h"  // extended IPD dormancy: the learner frame decision ([D3D] CockpitIpdLearnSparse)
#include "invariants_test.h"  // engine parts: all off = stock, kill switch = stock, app ini round trip, defaults
#include "dlss_validate_test.h"  // the DLSS improvements offline: off path = 0.7.3, mask replays through the draw hooks, lifecycle (fake NGX)
#include "rt_lean_test.h"  // render-thread efficiency round: [D3D] RtLeanOff levers = the old code (QV_RT_LEAN_PERF=1: timings)
#include "small_rt2_test.h"  // small RT 2: RtLeanOff 512 / 1024 / 2048 / 4096 = the old code (QV_SRT2_ONLY=1: only these)
#include "hook_lean_test.h"  // [D3D] HookLean: the set against the old code (WARP; in QV_PLEAN_ONLY=1)
#include "payload_lean_test.h"  // [D3D] PayloadLean: each part = the old code, the uninstall's drain sees every thread (QV_PLEAN_ONLY=1; QV_PLEAN_PERF=1: costs)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"nttest", 2}, {"cgtest", 0}, {"cmtest", 21000}, {"adaptrestart", 4000}, {"rtlean", 6100}, {"srt2test", 1100}, {"pleantest", 6300},
    {"vfxtest", 4000}, {"r62fx", 31}, {"r62nt", 0}, {"startest", 3600}, {"sx2test", 1700}, {"vfixtest", 4500},
    {"rtmtest", 92},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_SX2_ONLY")) {  // only the small exact 2 tests
    sx2test::Run();
    return true;
  }
  if (getenv("QV_VFIX_ONLY")) {  // only the view fixes' tests
    vfixtest::Run();
    return true;
  }
  if (getenv("QV_STAR_ONLY")) {  // only the star size tests (QV_STAR_FX=<file>: another Star.fx than the installed one)
    startest::Run();
    return true;
  }
  if (getenv("QV_PLEAN_ONLY") || getenv("QV_PLEAN_PERF")) {  // [D3D] PayloadLean against the old code (perf: no DCS running)
    if (getenv("QV_PLEAN_PERF")) pleantest::Perf();
    pleantest::Run();
    hleantest::Run();
    return true;
  }
  if (getenv("QV_SRT2_ONLY") || getenv("QV_SRT2_PERF")) {  // small RT 2 (RtLeanOff 512..4096) against the old code (WARP)
    // CPU ns per call, old and new (no DCS running); first, so this thread still gets an observer lane
    if (getenv("QV_SRT2_PERF")) srt2test::Perf();
    srt2test::Run();
    return true;
  }
  if (getenv("QV_RT_LEAN_ONLY") || getenv("QV_RT_LEAN_PERF")) {  // render-thread efficiency round (perf: no DCS running)
    rtlean::Run();
    if (getenv("QV_RT_LEAN_PERF")) rtlean::Perf();
    return true;
  }
  if (getenv("QV_R111_ONLY")) {  // R111: only the PanelGamut tests (QV_R111_HW=1: the GPU cost judged)
    r111test::Run();
    return true;
  }
  // QV_NT_ONLY=1: only the R37 night tone tests.
  if (getenv("QV_NT_ONLY")) {
    nttest::Run();
    return true;
  }
  return false;
}

void Groups() {
  // R37 [Night]: opt-in night darkening through DCS's tone mapper (pure parts, hook on a fake module, build checks).
  if (QvGroup("nttest")) nttest::Run();
  // R40 [Color]: opt-in post-tonemap grading, pure parts (all keys default 0 = identity).
  if (QvGroup("cgtest")) cgtest::Run();
  // R42 [Color] Mode (Fix / Enhanced): parameters, CPU reference, the pixel shader swap on WARP (default off).
  if (QvTimingGroup("cmtest clock")) cmtest::Run(cmtest::kClock);
  if (QvGroup("cmtest")) {
    cmtest::Run(cmtest::kFunctional);
    r111test::Run();  // R111: PanelGamut (after the R42 tests: same WARP rig helpers)
  }
  if (QvGroup("adaptrestart")) adaptrestart::Run();
  if (QvGroup("rtlean")) rtlean::Run();         // render-thread efficiency round: each [D3D] RtLeanOff lever equals the old code
  if (QvGroup("srt2test")) srt2test::Run();       // small RT 2: RtLeanOff 512 / 1024 / 2048 / 4096 each equal the old code
  if (QvGroup("pleantest")) pleantest::Run(), hleantest::Run();     // [D3D] PayloadLean: each part equals the old code; no thread inside a hook is missed
  if (QvGroup("vfxtest")) vfxtest::Run();
  if (QvGroup("r62fx")) r62fx::Run();
  if (QvGroup("r62nt")) r62nt::Run();
  if (QvGroup("startest")) {  // [Color] StarSize: the stars by angle (WARP, the draw through the arm)
    startest::Run();
  }
  if (QvGroup("sx2test")) sx2test::Run();  // small exact 2: pass records and the tone-map check cache against the paths they replace
  if (QvGroup("vfixtest")) {
    vfixtest::Run();
  }
  if (QvGroup("rtmtest")) rtmtest::Run();  // rt-audit 2026-12-05 measurement round ([RtMeasure]: off = stock; counts on WARP, the fake parse, DCS's own walk)
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
