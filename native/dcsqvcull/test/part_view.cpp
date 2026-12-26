// DcsQvCullTests, part view: depth, masks, the cockpit, symbology.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "shadow_rec_test.h"
#include "gpu_pass_timing_test.h"
#include "resolve_test.h"  // update-robust wave 0: the resolver's mutation suite, F2 / F3 / F5
#include "robust_s45_test.h"  // update-robust wave 1 S4/S5: Scene sort sites, split filter, srv calls by content
#include "robust_w1b_test.h"  // update-robust wave 1 remainder: allocator, big pages, task-queue clock, dx levers
#include "robust_s6_test.h"  // update-robust S6: Scene structure layout, the cockpit overlay camera sites by content
#include "fixation_depth_test.h"
#include "r94_test.h"  // R94: [Perception] SymbologyTrace, the dev live HUD trace (its helpers are used by far_depth_test / ovl_cpu_test)
}  // namespace
// Global scope: it exports functions of its own.
#include "scene_cut_test.h"
// Global scope: it exports functions of its own.
#include "far_depth_test.h"  // Far depth engine export to Quad Views (layout, fake layer, WARP copy and push)
namespace {
#include "r84_test.h"  // R84 (R1b): live-object / handle / VRAM probe of the depth-export reinstall (used by the next)
#include "cockpit_mask_test.h"  // R65: cockpit mask export (contract, layout, WARP max filter, xrEndFrame commit, reader fence)
}  // namespace
// Global scope: its stand-in DCS classes are recognised by their RTTI names, which an unnamed namespace changes.
#include "cockpit_ipd_test.h"  // R31 option 3: cockpit at the true eye distance (patch, matcher, WARP pipeline, split)
namespace {
#include "eye_line_test.h"  // "Fast head-turn compensation": the cockpit's cameras with the line between the eyes from the layer
#include "perception_only_test.h"  // [General] PerceptionOnly: perception features only, no engine module
#include "color_mode_test.h"  // R42 [Color] Mode: Fix / Enhanced (pure parts and the pass on WARP)
#include "r59_helmet_cache_test.h"  // R59: helmet material verdicts (reuse, mission reset, no spill)
#include "r95_test.h"       // R95: the symbology emission export (contract, pure parts, ovl_cpu record point)
#include "r95_tone_test.h"  // R95: the tone map's second evaluation on WARP (every colour mode and effect)
#include "helmet_fixed_test.h"  // which helmet symbols stand still on the aircraft
#include "r95_pipe_test.h"  // R95: the whole path, the lifecycle (WARP; QV_R95_HW=1: also the GPU)
#include "r95_hw_test.h"    // R95: the GPU cost bench (QV_R95_HW=1) and r95test::Run
#include "r99_test.h"       // R99: the pose hook by displayTime; the symbology replay stage's cost
#include "r101_test.h"      // R101: the learnt HUD field recovers after a bank (aging, recent fallback)
#include "hud_place_test.h"  // the HUD anywhere around the pilot
#include "r64_test.h"       // GitHub #64: the helmet's symbology alone (cut windows) for frame generation
#include "r122_test.h"      // R122: the optional per-view DLSS preset (fake NGX / NvAPI)
#include "r126_test.h"       // R126: lossless overhead speed-ups (each against the code it replaced)
#include "overhead_audit_test.h"  // overhead audit 2026-12-08: measure-only costs off by default ([Log] CostTiming)
#include "r133_test.h"       // R133: the recorder's motion vectors (exec-time freshness rig, the verify's bracket, dump)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"fdtest", 1100}, {"sctest", 98}, {"fartest", 1600}, {"mask65test", 12000}, {"cktest", 18000}, {"cktest::r128t", 3900},
    {"potest", 380}, {"r94", 210}, {"r95test", 162000}, {"r97test", 12000}, {"r101test", 7900}, {"r64test", 0},
};

// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_R128_ONLY")) {  // R128: only the dormant-mode tests (QV_R128_HW=1: also the GPU; QV_R128_BENCH=1: cost)
    cktest::r128t::Run(getenv("QV_R128_HW") != nullptr);
    return true;
  }
  if (getenv("QV_R126_ONLY")) {  // R126: only the overhead speed-up tests
    r126test::Run();
    return true;
  }
  if (getenv("QV_R95_ONLY")) {  // R95: only the symbology export's tests
    r95test::Run();
    r97test::Run();  // R97
    r99test::Run();  // R99
    r101test::Run();  // R101
    hudplace::Run();
    r64test::Run();  // GitHub #64
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) cktest::r128t::Run(true);  // R128 (GPU too)
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) r133test::Run(true);  // R133 (driver command lists)
    return true;
  }
  // QV_COCKPITIPD_ONLY=1: only the cockpit-at-true-IPD tests (cockpit_ipd.h, R31 option 3).
  if (getenv("QV_COCKPITIPD_ONLY")) {
    cktest::Run();
    eyelinetest::Run();
    r59helmet::Run();
    return true;
  }
  // QV_EYELINE_ONLY=1: only the dual camera with the eye line of "Fast head-turn compensation" (eye_line_test.h).
  if (getenv("QV_EYELINE_ONLY")) {
    eyelinetest::Run();
    return true;
  }
  // R69: QV_MASK_ONLY=1: only the cockpit mask / depth companion tests.
  if (getenv("QV_MASK_ONLY")) {
    mask65test::Run();
    return true;
  }
  // QV_FIXDEPTH_ONLY=1: only the fixation depth tests (Depth boost).
  if (getenv("QV_FIXDEPTH_ONLY")) {
    fdtest::Run();
    sctest::Run();
    fartest::Run();
    mask65test::Run();
    cktest::Run();
    return true;
  }
  // QV_PO_ONLY=1: only the [General] PerceptionOnly tests.
  if (getenv("QV_PO_ONLY")) {
    potest::Run();
    return true;
  }
  return false;
}

void Groups() {
  potest::EarlyFixationTick();  // R107: before any test maps GraphicsCore.dll (perception_only_test.h)
  // Depth boost: fixation depth (layout, seq guard, projection, window, summary, WARP pipeline, state restore).
  if (QvGroup("fdtest")) fdtest::Run();
  // Scene-cut reset for the bundled Quad Views (detector sequences, export seam).
  if (QvGroup("sctest")) sctest::Run();
  // Far depth engine export (contract layout, CPU gProj capture, WARP copy/push, gating, ring, release, hot reload).
  if (QvGroup("fartest")) fartest::Run();
  // R65 cockpit mask export (contract, layout, WARP max filter vs CPU, sample points, xrEndFrame commit, reader fence).
  if (QvGroup("mask65test")) mask65test::Run();
  // Cockpit at the true eye distance (R31 option 3: patch math, matcher, upload filter, WARP pipeline, stencil split, off path).
  if (QvTimingGroup("cktest clock")) {
    cktest::Run(cktest::kClock);
  }
  if (QvGroup("cktest")) {
    cktest::Run(cktest::kFunctional);
    eyelinetest::Run();
  }
  if (QvGroup("cktest::r128t")) cktest::r128t::Run(false);  // R128: cockpit ipd's dormant mode (exactness against the full work, first boosted frame)
  // [General] PerceptionOnly: no engine module, the perception features, status 0, keys inert, dual camera status.
  if (QvGroup("potest")) potest::Run();
  if (QvTimingGroup("r126test")) r126test::Run();  // R126: lossless overhead speed-ups (cost scopes on the TSC, MatchWorld)
  if (QvTimingGroup("ohtest")) ohtest::Run();  // overhead audit 2026-12-08: [Log] CostTiming gates (default off)
  if (QvGroup("r94")) r94::Run();  // R94: SymbologyTrace (dev live HUD trace)
  if (QvGroup("r95test")) r95test::Run();  // R95: the symbology emission export (last: it installs and stops the cockpit mask export itself)
  if (QvTimingGroup("r97test clock")) r97test::Run(r97test::kClock);
  if (QvGroup("r97test")) r97test::Run(r97test::kFunctional);  // R97: its fixes after the first live run
  if (QvTimingGroup("r99test")) r99test::Run();  // R99: the pose hook by displayTime; the symbology replay stage's cost
  if (QvGroup("r101test")) r101test::Run();  // R101: the learnt HUD field recovers after a bank
  if (QvGroup("hudplace")) hudplace::Run();  // the HUD anywhere around the pilot
  if (QvGroup("r64test")) r64test::Run();  // GitHub #64: the helmet's symbology alone for frame generation (cut windows)
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.switches = &Switches;
  p.addOns = {"QV_MASK_HANDLES_PERF"};
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
