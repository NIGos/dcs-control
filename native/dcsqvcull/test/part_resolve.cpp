// DcsQvCullTests, part resolve: finding places in the DCS modules.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "gpu_pass_timing_test.h"
#include "resolve_test.h"  // update-robust wave 0: the resolver's mutation suite, F2 / F3 / F5
#include "resolve_report.h"  // the offline resolve report (QV_RESOLVE_REPORT); the refusal line names every dependency
#include "robust_s1_test.h"  // update-robust S1: NGModel by content
#include "robust_s2_test.h"  // update-robust S2: GPU pass timing, view profile pacer
#include "robust_s45_test.h"  // update-robust wave 1 S4/S5: Scene sort sites, split filter, srv calls by content
#include "dcs2933_test.h"  // DCS 2.9.33.31054: a stamp alone gives nothing; the installed modules resolve by content
#include "robust_s3_test.h"  // update-robust S3: GraphicsCore by content (cascade cache, g-buffer pass, collections)
#include "robust_w1b_test.h"  // update-robust wave 1 remainder: allocator, big pages, task-queue clock, dx levers
#include "robust_w2_test.h"  // update-robust wave 2: cascade pass, triangle counter, partition weights, dx levers
#include "robust_s6_test.h"  // update-robust S6: Scene structure layout, the cockpit overlay camera sites by content
#include "robust_s7_test.h"  // update-robust S7: the last fixed-address developer levers and counters by content
#include "srv_tail_trim_test.h"
#include "prefetch_fix_test.h"
#include "vert_items_test.h"  // [Diag] VertItems: the third class of terrain items (QV_VERT_ONLY=1)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"scene dll", 0}, {"d2933test", 97}, {"rstest", 3100}, {"rs1test", 540}, {"rs2test", 920}, {"s3test", 100},
    {"rs45test", 200}, {"rw1btest", 240}, {"rw2test", 260}, {"rs6test", 740}, {"rs7test", 1800}, {"rreport", 59},
    {"verttest", 3400},
};

int Early(int, char**) {
  // QV_RESOLVE_REPORT=1 (or a file path): the offline resolve report of the installed DCS (resolve_report.h); no test.
  const char* const out = getenv("QV_RESOLVE_REPORT");
  return out ? rreport::Main(out) : -1;
}
// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_RESOLVE_ONLY")) {  // only the resolver's mutation suites (wave 0, streams S1-S5) and the safety fixes
    d2933test::Run();
    rstest::Run();
    rs1test::Run();
    rs2test::Run();
    s3test::Run();
    rs45test::Run();
    rw1btest::Run();
    rw2test::Run();
    rs6test::Run();
    rs7test::Run();
    rreport::Run();
    return true;
  }
  if (getenv("QV_VERT_ONLY")) {  // [Diag] VertItems
    verttest::Run();
    return true;
  }
  // QV_SRVTRIM_ONLY=1: only the setShaderResources tail trim tests (R15 F2).
  if (getenv("QV_SRVTRIM_ONLY")) {
    strtest::Run();
    return true;
  }
  // QV_PFFIX_ONLY=1: only the terrain prefetch fix tests (prefetch_fix.h).
  if (getenv("QV_PFFIX_ONLY")) {
    pfxtest::Run();
    return true;
  }
  return false;
}

void Groups() {

  // Real Scene.dll: exports and vtable slot.
  if (QvGroup("scene dll")) {
  HMODULE scene = dcsinstall::LoadBinary(L"Scene.dll");
  if (!dcsinstall::Found())
    dcsinstall::Skip("map Scene.dll");
  else
    Check(scene != nullptr, "map Scene.dll");
  if (scene) {
    auto vt = reinterpret_cast<void**>(GetProcAddress(scene, kViewVtable));
    void* fn = reinterpret_cast<void*>(GetProcAddress(scene, kCollectExport));
    Check(vt && fn && vt[kCollectSlot] == fn, "vtable slot 3 == collectSceneObjectsRenderables");
  }
  }
  // DCS 2.9.33: a PE stamp alone gives no layout; the installed NGModel / GraphicsCore / Visualizer resolve by content.
  if (QvGroup("d2933test")) d2933test::Run();
  if (QvGroup("rstest")) rstest::Run();  // update-robust wave 0
  if (QvGroup("rs1test")) rs1test::Run();  // update-robust S1: NGModel by content
  if (QvGroup("rs2test")) rs2test::Run();  // update-robust S2 (Visualizer)
  if (QvGroup("s3test")) s3test::Run();  // update-robust S3: GraphicsCore mutation tests
  if (QvGroup("rs45test")) rs45test::Run();  // update-robust wave 1 S4/S5 (Scene + dx11backend levers by content)
  if (QvGroup("rw1btest")) rw1btest::Run();  // update-robust wave 1 remainder (integration round)
  if (QvGroup("rw2test")) rw2test::Run();  // update-robust wave 2 (the levers left on reloc.h)
  if (QvGroup("rs6test")) rs6test::Run();  // update-robust S6 (scene layout, overlay camera sites)
  if (QvGroup("rs7test")) rs7test::Run();  // update-robust S7 (task timing, direct upload, FX Apply, forward renderer, terrain, motion)
  if (QvGroup("rreport")) rreport::Run();  // the refusal line names every refusing dependency; the offline resolve report
  // setShaderResources identical-tail trim (R15 F2): fake caches vs the 0x1ac20 transcription, real device via fake sites.
  if (QvGpuGroup("strtest")) strtest::Run();
  // Terrain prefetch fix: modes, window, spin guard, unload/reload safety, old dxgi2 fix take-over, log line.
  if (QvTimingGroup("pfxtest")) pfxtest::Run();
  if (QvGroup("verttest")) verttest::Run();  // [Diag] VertItems
}

}  // namespace

int main(int argc, char** argv) {
  qvmain::Part p;
  p.Costs(kCosts);
  p.early = &Early;
  p.switches = &Switches;
  p.groups = &Groups;
  return qvmain::Run(argc, argv, p);
}
