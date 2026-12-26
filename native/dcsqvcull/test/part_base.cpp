// DcsQvCullTests, part base: the small groups of the core: frustum, heap, allocator, log, ini, threads, governor.
// The parts and what they share: qv_test.h.
#include "qv_test.h"

// Unnamed: a function of a header this part only borrows from is left out when nothing here uses it.
namespace {
#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "status_word_test.h"
#include "pass_kind_test.h"
#include "gov_test.h"
#include "exit_guard_test.h"  // field report 0.5.5: exit and mission-restart crashes
#include "patch_writers_test.h"  // review 2026-12-22: code writers that suspend each other; the levers after the worker's death
#include "vrfx_test.h"  // R51 [VrFx] GazeDof / GVision (keys, physiology, state machines, the pass on WARP)
#include "thread_place_test.h"  // R39: [Threads] census and worker placement (mask rule, queries, round trip)
#include "frame_timeline_test.h"  // R52: per-frame timeline, pose probe, event log (keys default 0); placement re-check
#include "r59_stop_passthrough_test.h"  // R59 L1: old payload hooks pass through after Stop
#include "r59_prefault_test.h"  // R59: recycled job does not wait out kPreWaitUs
#include "r59_helmet_cache_test.h"  // R59: helmet material verdicts (reuse, mission reset, no spill)
#include "r59_tls_test.h"  // R59: no 128 KB static TLS table
#include "r59_xr_state_test.h"  // R59: XR session state from the log's new bytes
#include "r59_prefetch_log_test.h"  // R59: prefetch stats log rotated past 1 MB
#include "r62_dev_ini_test.h"  // R62 a1: [Dev] IniPath of 260+ characters
#include "r62_log_numbers_test.h"  // R62: log numbers keep '.' on comma-decimal regions
#include "r62_gbrec_lines_test.h"  // R62: recorder fallback lines vs the app's "turned itself off" scan
#include "r63_scene_check_test.h"  // R63 U2: partition boost only on a verified Scene.dll collect
#include "r63_srvtbl_test.h"  // R63 U5: ownship SceneRenderable vtable by RTTI
#include "r63_tex_tick_test.h"  // R63: the texture dedupe tick stays monotonic
#include "r63_big_pages_test.h"  // R63: big pages undone by a next payload that has them off
#include "r63_lua_hook_test.h"  // R63: the Lua hook loads the module by its exact path (';' in Saved Games)
#include "r63_env_layers_test.h"  // R63: API layers turned off by the environment are marked in the log
#include "r77_test.h"  // R77: uncovered-bugfix round (texture tables, suite kill switch, ...)
#include "r79_test.h"  // R79: one DCSVR_PERCEPTION_SHM_SUFFIX rule for every shared block (R77c N1-N3)
#include "altitude_test.h"  // Depth boost's low-altitude gate: the engine's height export
#include "r83_test.h"  // R83: R82 D1, no false MISSED tone-map swaps at VrFx transitions in Mode 0
#include "r90_test.h"  // R90: lossless hitch fixes (patching, placement, async log, readbacks, Lua, disk, shadow inst)
#include "r93_test.h"  // R93: R92's D1 (async log ring at DCS start) and D2 (FrameTimeline behind the cockpit mask)
#include "regress07_test.h"  // regress-07 offline fixes: recorder lines without frames, gbuffer inst check names
#include "r122_test.h"      // R122: the optional per-view DLSS preset (fake NGX / NvAPI)
#include "r130_test.h"       // R130: read-only DLSS feature lifetime instrumentation (fake NGX core)
#include "dxbc_container_test.h"  // DXBC containers: the checksum against the compiler's, take apart and build again
#include "log_phrases_test.h"  // R107: the log phrases DCS Control parses stay in the source byte-exact
#include "fnv_test.h"  // the shared FNV-1a 64 and its known answers per call site
#include "ini_keys_test.h"  // R107: every key the app writes is still read (live or retired)
#include "shader_cache_dir_test.h"  // [Model] ShaderCacheDir / ShaderCompileWorkers: the cache folder outside the module
#include "r142_test.h"  // R142: the ini reload diff, the engine key set, frame times around a reload
#include "measure_kit_test.h"  // Perf audit 2026-11-10: the measurement kit's pure parts (measure_kit.h, bench.h)
#include "bs_gating_test.h"  // blind-spot audit B3: bench / census hooks gated
#include "trees_by_limit_test.h"  // N4: distant trees by what limits (pure rule, perf_mon wiring; QV_TREES_ONLY=1: only these)
#include "ipd_learn_sparse_test.h"  // extended IPD dormancy: the learner frame decision ([D3D] CockpitIpdLearnSparse)
#include "invariants_test.h"  // engine parts: all off = stock, kill switch = stock, app ini round trip, defaults
#include "frame_ab_test.h"  // [Bench] FrameAb: frame-block A/B scheduler, statistics, worker run (QV_FRAMEAB_ONLY=1: only these)
#include "eye_layouts.h"  // the two eyes' views as headset settings make them (frustum, diagtest, contracttest)
#include "diag_test.h"  // [Diag] field instruments: black box, frame marks, terrain items / phases (QV_DIAG_ONLY=1; QV_BBOX_PERF=1 cost)
#include "frame_budget_test.h"  // [Log] FrameBudget: buckets, residual, line, guard (QV_DIAG_ONLY=1; QV_BUDGET_PERF=1 cost)
#include "contract_test.h"  // [Contract] frame contract: views, passes, content time, events, block (QV_CONTRACT_ONLY=1; QV_CONTRACT_PERF=1 cost)
#include "payload_hygiene_test.h"  // payload hygiene: RtLeanOff 16384 / 32768, recorder pool, log writer, audio ini, module scan (QV_PHYG_ONLY=1: only these)

// Wall time per group in ms (qv_shard.h: what it is for, how it was measured).
const qvshard::Cost kCosts[] = {
    {"lptest", 1500}, {"fnvtest", 0}, {"iktest", 2300}, {"scdtest", 29}, {"r142test", 1500}, {"frustum", 0},
    {"frame heap", 120}, {"allocator slabs", 39}, {"saccade", 0}, {"benchmark", 13000}, {"swtest", 240}, {"plodtest", 29},
    {"govtest", 630}, {"extest", 50}, {"writerstest", 6300}, {"treestest", 13}, {"ipdsparsetest", 0}, {"diagtest", 380},
    {"fbtest", 1}, {"contracttest", 1500}, {"tptest", 920}, {"ftltest", 230}, {"r59stop", 1}, {"r59helmet", 1}, {"r59tls", 0},
    {"r59xr", 480}, {"r59pflog", 7}, {"r62dev", 21}, {"r62log", 19}, {"r62gbl", 0}, {"r63scene", 4}, {"r63sr", 0},
    {"r63tick", 0}, {"r63big", 18}, {"r63lua", 81}, {"r63env", 1}, {"r77", 4800}, {"r79", 1}, {"agltest", 0}, {"r83", 3600},
    {"regress07test", 6}, {"mktest", 0}, {"bsgate", 0}, {"invtest", 880}, {"suite", 7900},
};

int Early(int argc, char** argv) {
  if (const int rc = writerstest::Child(argc, argv); rc >= 0) return rc;  // a process patch_writers_test.h started
  r90::NoteRingAtLoad();  // R115 (L2): the async log ring before any test (checked in r90::AsyncLog)
  return -1;
}
// Runs a part of the groups by hand (QV_*_ONLY and the like); true: it ran.
bool Switches() {
  if (getenv("QV_PC_ONLY")) {  // only the measurement kit tests
    mktest::Run();
    return true;
  }
  if (getenv("QV_DIAG_ONLY") || getenv("QV_BBOX_PERF") || getenv("QV_BUDGET_PERF")) {  // [Diag] field instruments and [Log] FrameBudget (QV_BBOX_PERF / QV_BUDGET_PERF: also their cost)
    diagtest::Run();
    fbtest::Run();
    return true;
  }
  if (getenv("QV_CONTRACT_ONLY") || getenv("QV_CONTRACT_PERF")) {  // [Contract] frame contract (QV_CONTRACT_PERF: its cost)
    contracttest::Run();
    return true;
  }
  if (getenv("QV_FRAMEAB_ONLY")) {  // [Bench] FrameAb: the frame-block A/B
    fabtest::Run();
    return true;
  }
  if (getenv("QV_TREES_ONLY")) {  // N4: distant trees by what limits (trees_by_limit.h)
    treestest::Run();
    return true;
  }
  if (getenv("QV_PHYG_ONLY")) {  // payload hygiene (P11 / P16) against the old code
    phygtest::Run();
    return true;
  }
  // QV_FTL_ONLY=1: only the frame_timeline.h tests (R52).
  if (getenv("QV_FTL_ONLY")) {
    ftltest::Run();
    return true;
  }
  // QV_PLOD_ONLY=1: only the pass_kind.h tests.
  if (getenv("QV_PLOD_ONLY")) {
    plodtest::Run();
    return true;
  }
  // QV_GOV_ONLY=1: only the R30 tests (perf sampler, detector, governor, status bits, log lines).
  if (getenv("QV_GOV_ONLY")) {
    govtest::Run();
    return true;
  }
  // QV_EXIT_ONLY=1: only the field-report 0.5.5 tests (DCS exit race, mission restart).
  if (getenv("QV_EXIT_ONLY")) {
    extest::Run();
    return true;
  }
  // QV_REGRESS07_ONLY=1: only the regress-07 log-line tests (and R130's DLSS load line).
  if (getenv("QV_REGRESS07_ONLY")) {
    regress07test::Run();
    r130test::Run();
    return true;
  }
  // QV_INVARIANTS_ONLY=1: only the engine-part invariants (invariants_test.h).
  if (getenv("QV_INVARIANTS_ONLY")) {
    invtest::Run();
    return true;
  }
  return false;
}

void Groups() {
  if (QvGroup("lptest")) lptest::Run();  // R107: app-parsed log phrases
  if (QvGroup("fnvtest")) fnvtest::Run();  // src/fnv.h: known answers for every call site that uses it
  if (QvGroup("iktest")) iktest::Run();  // R107: the app's ini keys, retired keys
  if (QvGroup("scdtest")) scdtest::Run();  // the shader cache's folder, worker count and disk caps
  if (QvGroup("r142test")) r142test::Run();  // R142: ini reload diff and engine key set (the LoadConfig kill-switch checks: "R142 reload")
  alignas(64) static uint8_t periph[0x700], focus[0x700];
  Vec3 eye{1000.0, 50.0, -2000.0}, fwd{0, 0, 1}, up{0, 1, 0};
  // The views and volumes the group "frustum" builds and the group "saccade" reads (they run in
  // its process: qvshard::GroupWith).
  alignas(64) static uint8_t vols[4][0x700];
  std::vector<ViewInfo> views;
  if (QvGroup("frustum")) {
  MakeFrustum(periph, eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);  // ~50 deg half
  MakeFrustum(focus, eye, fwd, up, -0.30, 0.30, -0.28, 0.30, 0.05, 20000);  // ~17 deg half

  Frustum fp = DecodeFrustum(periph), ff = DecodeFrustum(focus);
  Check(fp.valid && ff.valid, "decode both frusta");
  Check(Len(fp.apex - eye) < 1e-6 && Len(ff.apex - eye) < 1e-6, "apex recovered");
  Check(Dot(ff.forward, fwd) > 0.9999, "forward recovered");
  printf("     periph mean half=%.1f deg, focus mean half=%.1f deg\n", fp.meanHalfAngle * 57.2958,
         ff.meanHalfAngle * 57.2958);

  uint8_t block[kPlaneBlockSize];
  // keep 0.35 of a focus spanning tan -0.30..0.30 -> excluded |tan x| < 0.105.
  BuildExclusionBlock(block, ff, 0.35);
  Vec3 centre = eye + fwd * 100.0;
  Check(InsideBlock(block, centre, 1.0), "centre object excluded");
  Check(InsideBlock(block, eye + Vec3{0.09, 0, 1} * 100.0, 0.1), "object in opaque core excluded");
  Check(!InsideBlock(block, eye + Vec3{0.12, 0, 1} * 100.0, 0.1), "object in blend band kept");
  Check(!InsideBlock(block, eye + Vec3{0.29, 0, 1} * 100.0, 0.1), "object at focus border kept");
  Check(!InsideBlock(block, eye + Vec3{0.5, 0, 1} * 100.0, 0.1), "object outside focus kept");
  // Asymmetric focus (gaze off-centre): the core must follow the focus centre.
  // MakeFrustum's "right" is fwd x up = -x, so this focus spans x in [-0.8, -0.2].
  alignas(64) static uint8_t offc[0x700];
  MakeFrustum(offc, eye, fwd, up, 0.20, 0.80, -0.30, 0.30, 0.05, 20000);
  Frustum fo = DecodeFrustum(offc);
  BuildExclusionBlock(block, fo, 0.35);
  Check(InsideBlock(block, eye + Vec3{-0.50, 0, 1} * 100.0, 0.1), "off-centre core excluded");
  Check(!InsideBlock(block, eye + Vec3{-0.25, 0, 1} * 100.0, 0.1), "off-centre band kept");
  Check(!InsideBlock(block, centre, 0.1), "head-centre kept when gaze is off-centre");

  // Full block (debug hole) equals the focus frustum.
  BuildExclusionBlock(block, ff, 1.0);
  Check(InsideBlock(block, eye + Vec3{0.28, 0, 1} * 100.0, 0.1) &&
            !InsideBlock(block, eye + Vec3{0.32, 0, 1} * 100.0, 0.1),
        "keep=1 matches focus frustum");

  // QVFR log on this machine (may be held open for writing by a running DCS).
  double sm = ReadQvfrSmoothing();
  printf("     qvfr smoothing read: %.2f\n", sm);
  // -1 = no QVFR log with a quad views session yet (a fresh machine before the first VR run): nothing to parse.
  if (sm < 0.0) QvSkip("QVFR smoothing parsed: no Quad-Views-Foveated.log session on this machine\n");
  else Check(sm < 0.5, "QVFR smoothing parsed");
  sm = 0.30;
  g_qvSmoothing = sm;
  Check(std::fabs(EffectiveKeep() - 0.35) < 1e-9, "auto keep = 1 - 2*0.30 - 0.05");

  // Volume copy with exclusion.
  alignas(64) static uint8_t dst[0x700];
  Check(MakeVolumeWithExclusion(dst, periph, block), "volume copy");
  Check(*reinterpret_cast<uint64_t*>(dst + kVolExclSize) == 1 &&
            *reinterpret_cast<uint8_t**>(dst + kVolExclPtr) == dst + kVolExclInline &&
            memcmp(dst, periph, kVolExclPtr) == 0,
        "exclusion list layout");

  // Classification over a fake CollectionInfo array: L periph, R periph, L focus, R focus.
  Vec3 eyeR = eye + Vec3{0.064, 0, 0};
  MakeFrustum(vols[0], eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[1], eyeR, fwd, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[2], eye, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  MakeFrustum(vols[3], eyeR, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  static uint8_t infos[5 * kCollectionInfoStride];
  memset(infos, 0, sizeof(infos));
  for (int i = 0; i < 4; ++i)
    *reinterpret_cast<uint8_t**>(infos + i * kCollectionInfoStride + kCiClipVolume) = vols[i];
  *reinterpret_cast<uint16_t*>(infos + 4 * kCollectionInfoStride) = 8;  // non-main pass
  *reinterpret_cast<uint8_t**>(infos + 4 * kCollectionInfoStride + kCiClipVolume) = vols[0];
  Patch patches[16];
  int pairs = 0, patched = 0;
  g_enabled = true;
  Prepare(5, infos, patches, 16, &pairs, &patched, views);
  Check(pairs == 2 && patched == 3, "two pairs found, 3 infos patched (incl. shared pass)");
  Check(*reinterpret_cast<uint8_t**>(infos + 4 * kCollectionInfoStride + kCiClipVolume) ==
            *reinterpret_cast<uint8_t**>(infos + kCiClipVolume),
        "pass sharing the peripheral volume keeps sharing the replacement");
  Check(views.size() == 4 && views[0].partner == 2 && views[1].partner == 3, "same-eye pairing");
  uint8_t* v0 = *reinterpret_cast<uint8_t**>(infos + kCiClipVolume);
  Check(v0 != vols[0] && *reinterpret_cast<uint64_t*>(v0 + kVolExclSize) == 1, "periph volume swapped");
  for (int i = 0; i < patched; ++i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
  Check(*reinterpret_cast<uint8_t**>(infos + kCiClipVolume) == vols[0], "restore");

  // Eyes of different sizes, heights and cants (eye_layouts.h) with small to large focus views, the focus straight ahead
  // and off to a side: each periphery view pairs with its own eye's focus view.
  alignas(64) static uint8_t lay[5][0x700];
  static uint8_t li[5 * kCollectionInfoStride];
  auto collect = [&](int n) {
    memset(li, 0, sizeof(li));
    for (int i = 0; i < n; ++i) *reinterpret_cast<uint8_t**>(li + i * kCollectionInfoStride + kCiClipVolume) = lay[i];
    std::vector<ViewInfo> v;
    const int p = Classify(static_cast<uint32_t>(n), li, v);
    return std::pair<int, std::vector<ViewInfo>>(p, v);
  };
  const double gaze[3][2] = {{0, 0}, {0.35, 0.2}, {-0.45, -0.3}};
  for (const eyelay::Layout& y : eyelay::kLayouts) {
    int bad = 0, n = 0;
    for (const double section : {0.25, 0.35, 0.5, 0.6, 0.7, 0.8, 0.9})
      for (const auto& g : gaze) {
        for (int e = 0; e < 2; ++e) {
          const double a = (e ? -1 : 1) * y.cantDeg * 0.017453292519943295;  // the left eye turned to its left (+x)
          const Vec3 f{std::sin(a), 0, std::cos(a)}, at = eye + Vec3{e ? -0.032 : 0.032, 0, 0};
          // The head's straight ahead in the canted eye's own tangents: opposite the cant.
          const eyelay::Eye p = y.e[e], q = eyelay::Focus(p, section, g[0] + std::tan(a), g[1]);
          MakeFrustum(lay[e], at, f, up, p.l, p.r, p.d, p.u, 0.05, 20000);
          MakeFrustum(lay[2 + e], at, f, up, q.l, q.r, q.d, q.u, 0.05, 20000);
        }
        // A targeting pod's view elsewhere, as wide as a focus view: never one of the four.
        MakeFrustum(lay[4], eye + Vec3{3, -1, 2}, fwd, up, -0.2, 0.2, -0.2, 0.2, 0.05, 20000);
        const auto [p, v] = collect(5);
        ++n;
        if (!(p == 2 && v.size() == 5 && v[0].role == 1 && v[0].partner == 2 && v[1].role == 1 && v[1].partner == 3 &&
              v[2].role == 2 && v[3].role == 2 && v[4].partner == -1 && v[2].partner == -1 && v[3].partner == -1)) {
          if (!bad++) printf("     layout %s, focus %.2f: %d pairs\n", y.name, section, p);
        }
      }
    char t[160];
    snprintf(t, sizeof(t), "each eye's periphery and focus pair up, layout %s (%d of %d)", y.name, n - bad, n);
    Check(!bad, t);
  }
  // No Quad Views: two eyes, a targeting pod and a mirror give no pair, also with one eye much narrower.
  for (const eyelay::Layout& y : eyelay::kLayouts) {
    for (int e = 0; e < 2; ++e)
      MakeFrustum(lay[e], eye + Vec3{e ? -0.032 : 0.032, 0, 0}, fwd, up, y.e[e].l, y.e[e].r, y.e[e].d, y.e[e].u, 0.05, 20000);
    MakeFrustum(lay[2], eye + Vec3{3, -1, 2}, fwd, up, -0.2, 0.2, -0.2, 0.2, 0.05, 20000);
    MakeFrustum(lay[3], eye + Vec3{0.5, 0.4, 0.8}, Vec3{0, 0, -1}, up, -0.3, 0.3, -0.1, 0.1, 0.05, 20000);
    Check(collect(4).first == 0, "two eyes without Quad Views: no pair");
  }
  }

  // Frame heap slabs: a fake TFrameMemoryHeap<1> with the original's bump
  // semantics (aligned size, xadd on +0x18, null past +0x10).
  if (QvGroup("frame heap")) {
    struct FakeHeap {
      uint8_t* base;
      uint64_t pad;
      uint8_t* end;
      std::atomic<uint8_t*> cursor;
    };
    static_assert(offsetof(FakeHeap, end) == 0x10 && offsetof(FakeHeap, cursor) == 0x18, "heap layout");
    static std::vector<uint8_t> mem(64 << 20);
    static FakeHeap heap;
    struct F {
      static void* Get(void* h, size_t size) {
        auto* fh = static_cast<FakeHeap*>(h);
        size_t a = (size + 15) & ~static_cast<size_t>(15);
        uint8_t* p = fh->cursor.fetch_add(a);
        return p + a > fh->end ? nullptr : p;
      }
      static void Reset(void* h) {
        auto* fh = static_cast<FakeHeap*>(h);
        fh->cursor = fh->base;
      }
    };
    heap.base = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(mem.data()) + 15) & ~uintptr_t(15));
    heap.end = heap.base + (48 << 20);
    heap.cursor = heap.base;
    frameheap::g_orig = &F::Get;
    frameheap::g_origReset = &F::Reset;
    bool aligned = true, inside = true, noOverlap = true;
    for (int on = 0; on < 2; ++on) {
      g_frameHeapOn = on == 1;
      for (int frame = 0; frame < 3; ++frame) {
        std::vector<std::vector<std::pair<uint8_t*, size_t>>> recs(8);
        std::vector<std::thread> th;
        for (int t = 0; t < 8; ++t)
          th.emplace_back([&, t] {
            for (int i = 0; i < 20000; ++i) {
              size_t sz = 16 + ((i * 37 + t * 11) % 400);
              auto* p = static_cast<uint8_t*>(frameheap::HookGet(&heap, sz));
              if (p) recs[t].push_back({p, sz});
            }
          });
        for (auto& x : th) x.join();
        std::vector<std::pair<uint8_t*, size_t>> all;
        for (auto& v : recs) all.insert(all.end(), v.begin(), v.end());
        std::sort(all.begin(), all.end());
        for (size_t i = 0; i < all.size(); ++i) {
          if (reinterpret_cast<uintptr_t>(all[i].first) & 15) aligned = false;
          if (all[i].first < heap.base || all[i].first + all[i].second > heap.end) inside = false;
          if (i && all[i - 1].first + all[i - 1].second > all[i].first) noOverlap = false;
        }
        frameheap::HookReset<0>(&heap);
      }
    }
    // Near the end of the heap the original is used directly.
    g_frameHeapOn = true;
    heap.cursor = heap.end - 1000;
    void* last = frameheap::HookGet(&heap, 64);
    Check(last == heap.end - 1000, "frame heap: near the end the original allocator is used");
    // R3: a collect call starts a new slab generation (no slab outlives a culling call).
    {
      heap.cursor = heap.base;
      uint8_t* a = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // a new slab
      uint8_t* b = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // from it
      frameheap::OnCollect();
      uint8_t* c = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // a new slab after the collect
      Check(b == a + 64 && c >= a + frameheap::kSlab,
            "frame heap R3: a collect call starts a new slab generation (the next request takes a new slab)");
    }
    // R3: another module importing a function is found (the test process: some module imports GetCurrentProcess from
    // KERNEL32.dll); none imports edCore's reset_memory here; a module named as known is not reported.
    {
      const HMODULE other = frameheap::OtherImporter(nullptr, 0, "KERNEL32.dll", "GetCurrentProcess");
      const HMODULE none = frameheap::OtherImporter(nullptr, 0, "edCore.dll", "?reset_memory@?$TFrameMemoryHeap@$00@@QEAAXXZ");
      const HMODULE self = GetModuleHandleW(nullptr);
      const HMODULE notSelf = frameheap::OtherImporter(&self, 1, "KERNEL32.dll", "GetCurrentProcess");
      Check(other && !none && notSelf != self,
            "frame heap R3: the import scan finds another importer of a function and skips the known ones");
    }
    // D2: the cost-weight scale from the occupied slots equals the whole-table walk (random objects, costs and
    // weights, evictions and a rebuild in between).
    {
      auto clearTable = [] {
        for (partw::Slot& s : partw::g_table) s.obj = nullptr, s.cost = 0, s.orig = 0, s.seen = 0;
        for (auto& w : partw::g_occ) w = 0;
        partw::g_live = 0, partw::g_tombs = 0;
      };
      clearTable();
      const uint32_t age0 = partw::g_evictAge.load();
      uint64_t rng = 0x9E3779B97F4A7C15ull;
      auto next = [&rng] { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return rng; };
      bool same = true;
      int rounds = 0;
      for (int r = 0; r < 40; ++r) {
        for (int i = 0; i < 600; ++i) {
          void* obj = reinterpret_cast<void*>((next() & 0xFFFFFFFFF0ull) | 0x1000);
          if (partw::Slot* s = partw::Find(obj, true)) {
            const uint64_t v = next();
            s->cost = (v & 7) ? static_cast<float>(v % 100000) : 0.f;
            s->orig = (v & 0x30) ? static_cast<float>((v >> 20) % 1000) / 7.f : 0.f;
          }
        }
        partw::g_evictAge = (r % 5 == 4) ? 0u : 1000000u;  // every fifth round: aged slots evicted
        for (int a = 0; a < 64; ++a) partw::Age();
        if (r == 20) partw::Rebuild();
        same = same && partw::ScaleOccupied() == partw::ScaleFullScan();
        ++rounds;
      }
      const bool nonzero = partw::ScaleFullScan() > 0;
      partw::g_evictAge = age0;
      clearTable();
      Check(same && nonzero && rounds == 40 && partw::ScaleOccupied() == 0.f,
            "D2: cost weights' scale from the occupied-slot bitmap equals the whole-table walk (40 random rounds)");
    }
    g_frameHeapOn = false;
    Check(aligned && inside, "frame heap slabs: 16-byte aligned, inside the heap");
    Check(noOverlap, "frame heap slabs: no overlapping allocations, with and without slabs");
    frameheap::g_orig = nullptr;
  }

  // Pose sweep: yaw rotation of returned views keeps unit quaternions and
  // rotates positions about Y; nothing changes when off.
  if (QvTimingGroup("pose sweep")) {
    struct Fake {
      static int32_t Locate(void*, const void*, void*, uint32_t cap, uint32_t* count, uint8_t* views) {
        *count = 2;
        for (uint32_t i = 0; i < cap && i < 2; ++i) {
          float* q = reinterpret_cast<float*>(views + i * 64 + 16);
          q[0] = 0; q[1] = 0; q[2] = 0; q[3] = 1;            // identity orientation
          q[4] = i ? 0.032f : -0.032f; q[5] = 1.2f; q[6] = 0;  // eye positions
        }
        return 0;
      }
    };
    posesweep::g_tramp = &Fake::Locate;
    alignas(16) uint8_t views[2 * 64] = {};
    uint32_t count = 0;
    posesweep::g_on = false;
    posesweep::Hook(nullptr, nullptr, nullptr, 2, &count, views);
    float* q0 = reinterpret_cast<float*>(views + 16);
    Check(q0[3] == 1 && q0[1] == 0 && q0[4] == -0.032f, "pose sweep off: views unchanged");
    // t = 7 s into the recording: slow sweep, yaw = 60*sin(2*pi*2/8) = 60 deg
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
    posesweep::g_sweep = true;  // what Start() sets with g_on
    posesweep::g_on = true;
    // The hook reads the clock itself: yaw > 30 deg holds for ~0.67 s after
    // t = 7 s, so a test thread preempted that long retries with a fresh t0.
    for (int attempt = 0; attempt < 10; ++attempt) {
      QueryPerformanceCounter(&now);
      posesweep::g_t0 = now.QuadPart - static_cast<int64_t>(7.0 * f.QuadPart);
      posesweep::Hook(nullptr, nullptr, nullptr, 2, &count, views);
      if (std::fabs(posesweep::g_yawDeg.load()) > 30.0) break;
    }
    posesweep::g_on = false;
    posesweep::g_sweep = false;
    double yaw = posesweep::g_yawDeg.load() * 3.14159265358979 / 180.0;
    double len = std::sqrt(q0[0] * q0[0] + q0[1] * q0[1] + q0[2] * q0[2] + q0[3] * q0[3]);
    double expectY = std::sin(yaw / 2), expectW = std::cos(yaw / 2);
    double px = -0.032 * std::cos(yaw), pz = 0.032 * std::sin(yaw);
    printf("     pose sweep: yaw %.1f deg, q=(%.3f %.3f %.3f %.3f), left eye at (%.4f %.3f %.4f)\n",
           posesweep::g_yawDeg.load(), q0[0], q0[1], q0[2], q0[3], q0[4], q0[5], q0[6]);
    Check(std::fabs(posesweep::g_yawDeg.load()) > 30.0, "pose sweep applies a yaw in the slow phase");
    Check(std::fabs(len - 1.0) < 1e-5, "pose sweep keeps unit quaternions");
    Check(std::fabs(q0[1] - expectY) < 1e-5 && std::fabs(q0[3] - expectW) < 1e-5, "pose sweep orientation = yaw about Y");
    Check(std::fabs(q0[4] - px) < 1e-5 && std::fabs(q0[6] - pz) < 1e-5 && q0[5] == 1.2f, "pose sweep rotates positions about Y");
    posesweep::g_tramp = nullptr;
  }

  // Allocator slabs: a fake StructBufferManager with the original semantics
  // (page search 0xc1b0, locked bump 0xbf30, reset slot 7). Many threads
  // allocate; no two allocations may overlap within a generation, every
  // result must match its (page, index) out-parameters, and the reset must
  // invalidate every slab.
  if (QvGroup("allocator slabs")) {
    struct FakeMgr {
      void* vt;
      uint8_t* begin;
      uint8_t* end;
      uint8_t* cap;
      std::mutex m;  // stands in for the ed::mutex at +0x20
    };
    static_assert(offsetof(FakeMgr, m) == 0x20, "mutex offset");
    static FakeMgr mgr;
    static std::vector<uint8_t> pageMem(0x30 * 256);
    mgr.begin = mgr.end = pageMem.data();
    mgr.cap = pageMem.data() + pageMem.size();
    struct Fakes {
      static void Lock(void* mu) { static_cast<std::mutex*>(mu)->lock(); }
      static void Unlock(void* mu) { static_cast<std::mutex*>(mu)->unlock(); }
      static allocslab::Page* Scan(void* m, uint32_t size, uint32_t count) {
        auto* fm = static_cast<FakeMgr*>(m);
        for (uint8_t* p = fm->begin; p < fm->end; p += 0x30) {
          auto* pg = reinterpret_cast<allocslab::Page*>(p);
          if (pg->elemSize == size && pg->capBytes - pg->used >= size * count) return pg;
        }
        uint32_t n = std::max(count, 0xFE00u / size);
        auto* pg = reinterpret_cast<allocslab::Page*>(fm->end);
        *pg = {static_cast<uint32_t>((fm->end - fm->begin) / 0x30), size, n, n * size, 0, 0,
               static_cast<uint8_t*>(malloc(n * size)), nullptr};
        fm->end += 0x30;
        return pg;
      }
      static uint8_t* Alloc(void* m, uint32_t size, uint32_t count, uint32_t* page, uint32_t* index) {
        auto* fm = static_cast<FakeMgr*>(m);
        fm->m.lock();
        allocslab::Page* pg = Scan(m, size, count);
        uint32_t used = pg->used;
        pg->used += size * count;
        *page = pg->idx;
        *index = used / size;
        fm->m.unlock();
        return pg->data + used;
      }
      static void Reset(void* m) {
        auto* fm = static_cast<FakeMgr*>(m);
        for (uint8_t* p = fm->begin; p < fm->end; p += 0x30) {
          auto* pg = reinterpret_cast<allocslab::Page*>(p);
          pg->prevUsed = pg->used;
          pg->used = 0;
        }
      }
    };
    allocslab::g_lock = &Fakes::Lock;
    allocslab::g_unlock = &Fakes::Unlock;
    allocslab::g_scan = [](void* m, uint32_t size, uint32_t count) {  // allocslab::ScanFn: the record's bytes
      return reinterpret_cast<uint8_t*>(Fakes::Scan(m, size, count));
    };
    allocslab::g_tramp = &Fakes::Alloc;
    allocslab::g_origReset = &Fakes::Reset;
    g_allocSlabBytes = 4096;

    struct Rec {
      uint32_t page, off, len;
      uint8_t* ptr;
    };
    bool allMatch = true, noOverlap = true;
    uint64_t totalSlow = 0, totalCalls = 0;
    for (int mode = 0; mode < 2; ++mode) {
      g_allocSlabsOn = mode == 1;
      for (int frame = 0; frame < 3; ++frame) {
        std::vector<std::vector<Rec>> recs(8);
        std::vector<std::thread> th;
        for (int t = 0; t < 8; ++t)
          th.emplace_back([&, t] {
            uint32_t sizes[4] = {0x60, 0x70, 0xA0, 0xB0};
            for (int i = 0; i < 3000; ++i) {
              uint32_t size = sizes[(i * 7 + t) % 4], count = 1 + (i % 5), pg = 0, idx = 0;
              uint8_t* p = allocslab::HookAlloc(&mgr, size, count, &pg, &idx);
              recs[t].push_back({pg, idx * size, size * count, p});
            }
          });
        for (auto& x : th) x.join();
        std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> byPage;
        for (auto& v : recs)
          for (const Rec& r : v) {
            auto* pg = reinterpret_cast<allocslab::Page*>(mgr.begin + r.page * 0x30);
            if (r.ptr != pg->data + r.off || r.off + r.len > pg->used) allMatch = false;
            byPage[r.page].push_back({r.off, r.len});
          }
        for (auto& kv : byPage) {
          auto& v = kv.second;
          std::sort(v.begin(), v.end());
          for (size_t i = 1; i < v.size(); ++i)
            if (v[i - 1].first + v[i - 1].second > v[i].first) noOverlap = false;
        }
        allocslab::HookReset(&mgr);  // per-frame reset through the hooked slot
      }
    }
    allocslab::Totals tot = allocslab::Snapshot();
    totalSlow = tot.slow;
    totalCalls = tot.calls;
    printf("     allocator slabs: %llu calls, %llu slow-path reservations with slabs on\n",
           static_cast<unsigned long long>(totalCalls), static_cast<unsigned long long>(totalSlow));
    Check(allMatch, "every allocation matches its page and index, inside the used range");
    Check(noOverlap, "no two allocations overlap within a frame, with and without slabs");
    Check(totalSlow > 0 && totalSlow < totalCalls / 10, "slabs serve most requests without the lock");
    g_allocSlabsOn = false;
    allocslab::g_tramp = nullptr;
  }

  // Saccade detection: same views twice = no hold, moved focus = hold.
  if (QvGroupWith("saccade", "frustum")) {
    g_cfg.saccadeDeg = 1.0;
    g_cfg.saccadeHoldFrames = 6;
    Check(!UpdateGazeAndCheckHold(views), "first frame no hold");
    Check(!UpdateGazeAndCheckHold(views), "static gaze no hold");
    std::vector<ViewInfo> moved = views;
    MakeFrustum(vols[2], eye, fwd, up, -0.2, 0.4, -0.28, 0.3, 0.05, 20000);  // ~5.6 deg shift
    moved[2].fr = DecodeFrustum(vols[2]);
    Check(UpdateGazeAndCheckHold(moved), "gaze jump starts hold");
    for (int i = 0; i < 5; ++i) UpdateGazeAndCheckHold(moved);
    Check(!UpdateGazeAndCheckHold(moved), "hold ends after 6 frames");
  }
  // Benchmark: synthetic frames, ON is 10% cheaper. Its one check (the state before it comes back) reads no clock:
  // beside the other shards.
  if (QvGroup("benchmark")) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
    g_dir = L"./";
    g_cfg.benchBlocks = 6;
    g_cfg.benchBlockSec = 2;
    g_cfg.benchSettleSec = 0.2;
    std::atomic<bool> stop{false};
    std::thread frames([&] {
      while (!stop) {
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        double ms = g_enabled.load() ? 9.0 : 10.0;
        do QueryPerformanceCounter(&b);
        while ((b.QuadPart - a.QuadPart) * g_qpcToUs < ms * 1000);
        BenchOnFrame(b.QuadPart, g_enabled.load() ? 900 : 1000, 500, 1000);
      }
    });
    g_enabled = true;
    RunBenchmark(0, true);
    stop = true;
    frames.join();
    Check(g_enabled.load(), "bench restores previous state");
  }
  // Profiler: a busy thread must show up with a multi-frame stack (on a loaded machine it may get no sample: SKIP).
  if (QvTimingGroup("profiler")) {
    std::atomic<bool> stop{false};
    std::thread busy([&] {
      volatile double x = 1.0;
      while (!stop) x = std::sqrt(x + 1.0);
    });
    // Profiles left by earlier runs or other phases (same folder) must not be
    // mistaken for this one: note what exists before, then read only the new
    // file (names carry the second they were written, so the newest new one).
    auto listProfiles = [] {
      std::set<std::wstring> names;
      WIN32_FIND_DATAW fd;
      HANDLE h = FindFirstFileW(L"./profile_*.txt", &fd);
      if (h != INVALID_HANDLE_VALUE) {
        do names.insert(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
      }
      return names;
    };
    const std::set<std::wstring> before = listProfiles();
    prof::Run(2, 4, 1, "selftest");
    stop = true;
    busy.join();
    std::wstring mine;
    for (const std::wstring& n : listProfiles())
      if (!before.count(n) && n > mine) mine = n;
    const bool found = !mine.empty();
    bool hasExe = false, noSamples = false;
    if (found) {
      FILE* f = nullptr;
      _wfopen_s(&f, (L"./" + mine).c_str(), L"r");
      char line[512];
      int shown = 0;
      while (f && fgets(line, sizeof(line), f)) {
        if (strstr(line, ExeNameA().c_str())) hasExe = true;
        if (shown == 0 && strstr(line, " 0 samples")) noSamples = true;
        if (shown++ < 14) printf("     | %s", line);
      }
      if (f) fclose(f);
      DeleteFileW((L"./" + mine).c_str());
    }
    if (found && noSamples)
      QvSkip("profiler sampled the busy thread: the profiler got no stack samples (machine under load)\n");
    else
      Check(found && hasExe, "profiler sampled the busy thread");
  }
  // Timer cache: the hook only reads the cached value, refreshed by the updater.
  if (QvTimingGroup("timer cache")) {
    // Real-timer calls are counted per thread: the hook path (this thread)
    // must make none, whatever the updater does meanwhile. The updater's
    // progress is waited for with a deadline, never a fixed sleep (a loaded
    // machine can delay it).
    TestSpin spin("timer cache");
    static std::atomic<int> hookThreadCalls{0};
    static DWORD hookTid = 0;
    hookTid = GetCurrentThreadId();
    timercache::g_orig = [] {
      if (GetCurrentThreadId() == hookTid) ++hookThreadCalls;
      return ED_FakeTime();
    };
    timercache::g_periodUs = 1000;
    timercache::g_cached = timercache::g_orig.load()();
    const uint64_t refresh0 = timercache::g_refreshes.load();
    HANDLE t = CreateThread(nullptr, 0, timercache::Updater, nullptr, 0, nullptr);
    auto waitFor = [](auto cond) {
      const ULONGLONG end = GetTickCount64() + 30000;
      while (!cond() && GetTickCount64() < end) Sleep(1);
      return cond();
    };
    waitFor([&] { return timercache::g_refreshes.load() > refresh0; });
    timercache::g_on = true;
    const int before = hookThreadCalls.load();
    double first = timercache::Hook();
    for (int i = 0; i < 100000; ++i) timercache::Hook();
    const int during = hookThreadCalls.load() - before;
    const bool advanced = waitFor([&] { return timercache::Hook() > first; });
    double later = timercache::Hook();
    Check(during == 0, "hook path never calls the real timer (only the ~1 kHz updater does)");
    Check(advanced && later > first, "cached value advances");
    // Lag of the cached value behind the real clock: the updater runs every
    // ~1 ms, so the best of a few samples is far below 0.1 s even under load.
    double lag = 1e9;
    for (int i = 0; i < 50 && lag >= 0.1; ++i) {
      const double cached = timercache::Hook();
      lag = std::min(lag, ED_FakeTime() - cached);
      if (lag >= 0.1) Sleep(2);
    }
    Check(lag >= 0 && lag < 0.1, "cached value tracks real time");
    const bool refreshed = waitFor([&] { return timercache::g_refreshes.load() > refresh0 + 10; });
    const int refresh = static_cast<int>(timercache::g_refreshes.load() - refresh0);
    Check(refreshed && refresh > 10, "updater refreshes at ~1 kHz");
    timercache::g_on = false;
    int b2 = hookThreadCalls.load();
    timercache::Hook();
    Check(hookThreadCalls.load() >= b2 + 1, "disabled cache passes calls through");
    Check(timercache::FindImport(GetModuleHandleW(nullptr), "KERNEL32.dll", "QueryPerformanceCounter") != nullptr,
          "IAT lookup finds an import");

    // [Hotkeys] Toggle parser and the in-flight kill switch.
    {
      int vk = -1, mods = -1;
      Check(ParseHotkey(L"122:6", vk, mods) && vk == 122 && mods == 6, "hotkey 122:6 = Alt+Shift+F11");
      Check(ParseHotkey(L"0:0", vk, mods) && vk == 0 && mods == 0, "hotkey 0:0 = off");
      Check(!ParseHotkey(L"255:1", vk, mods) && vk == 0, "hotkey key 255 rejected");
      Check(!ParseHotkey(L"120:8", vk, mods), "hotkey modifiers 8 rejected");
      Check(!ParseHotkey(L"0:2", vk, mods), "hotkey key 0 with modifiers rejected");
      Check(!ParseHotkey(L"F11", vk, mods) && !ParseHotkey(L"122", vk, mods) && !ParseHotkey(L"122:", vk, mods) &&
                !ParseHotkey(L"122:6x", vk, mods) && !ParseHotkey(L"", vk, mods),
            "hotkey malformed values rejected");

      const Config saved = g_cfg;
      const wchar_t* iniPath = L"./DcsQvCull.ini";
      auto writeIni = [&](const char* extra) {
        FILE* f = nullptr;
        _wfopen_s(&f, iniPath, L"w");
        fprintf(f, "[Timing]\nShaderTimeCache=1\nCacheUs=1000\n[Scene]\nPartitionBoost=1\n[Hotkeys]\nToggle=122:6\n%s", extra);
        fclose(f);
      };
      // [Perception] FarDepthCoverageMode: absent -> hdr (1), "overlay" -> 0,
      // anything else -> hdr, logged once as invalid.
      {
        bool inv = true;
        Check(ParseFarCoverageMode(L"", &inv) == 1 && !inv && ParseFarCoverageMode(L"hdr", &inv) == 1 && !inv &&
                  ParseFarCoverageMode(L"HDR", &inv) == 1 && !inv && ParseFarCoverageMode(L"overlay", &inv) == 0 &&
                  !inv && ParseFarCoverageMode(L"Overlay", &inv) == 0 && !inv &&
                  ParseFarCoverageMode(L"ldr", &inv) == 1 && inv,
              "FarDepthCoverageMode parse: empty/hdr -> hdr, overlay (any case) -> overlay, other -> hdr + invalid");
        writeIni("");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 1, "ini: FarDepthCoverageMode absent -> hdr (the default)");
        // R107 (R106 F06): a key missing from the ini behaves as DCS Control ships it (the code default equals the
        // template's value), and a fresh Config agrees with the parse.
        {
          const Config fresh;
          Check(g_cfg.shadowRecorderScope == 0x30f && fresh.shadowRecorderScope == 0x30f,
                "R107 default: [Model] ShadowRecorderScope missing -> 0x30f (shipped)");
          Check(g_cfg.gbufferRecorderScope == 0x10055 && fresh.gbufferRecorderScope == 0x10055,
                "R107 default: [Model] GBufferRecorderScope missing -> 0x10055 (shipped)");
          Check(g_cfg.gbufferRecorderByOrdinal && fresh.gbufferRecorderByOrdinal,
                "R107 default: [Model] GBufferRecorderByOrdinal missing -> 1 (shipped)");
          Check(g_cfg.prefetchWindowMs == 5000 && fresh.prefetchWindowMs == 5000 && pffix::kDefaultWindowMs == 5000,
                "R107 default: [Prefetch] WindowMs missing -> 5000 (shipped; the module's own default too)");
          Check(g_cfg.cockpitTrueIpdLighting && fresh.cockpitTrueIpdLighting,
                "R107 default: [Perception] CockpitTrueIpdLighting missing -> 1 (shipped)");
          Check(g_cfg.cockpitTrueIpdToggleVk == 0 && g_cfg.cockpitTrueIpdToggleMods == 0 &&
                    fresh.cockpitTrueIpdToggleVk == 0 && fresh.cockpitTrueIpdToggleMods == 0,
                "R107 default: [Perception] CockpitTrueIpdToggle missing -> 0:0, no live hotkey (shipped)");
          Check(g_cfg.suiteBenchEngine && fresh.suiteBenchEngine,
                "R107 default: [Suite] BenchEngine missing -> 1 (shipped)");
          Check(g_cfg.suiteQuick && fresh.suiteQuick, "R107 default: [Suite] Quick missing -> 1 (shipped)");
        }
        writeIni("[Perception]\nFarDepthCoverageMode=overlay\n");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 0, "ini: FarDepthCoverageMode=overlay -> overlay");
        writeIni("[Perception]\nFarDepthCoverageMode=hdr\n");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 1, "ini: FarDepthCoverageMode=hdr -> hdr");
        const int il0 = g_farCovInvalidLogs;
        const bool was = g_farCovInvalidLogged;
        g_farCovInvalidLogged = false;
        writeIni("[Perception]\nFarDepthCoverageMode=bogus\n");
        LoadConfig(true);
        const bool firstRead = g_cfg.farDepthCoverageMode == 1 && g_farCovInvalidLogs == il0 + 1;
        LoadConfig(true);
        Check(firstRead && g_cfg.farDepthCoverageMode == 1 && g_farCovInvalidLogs == il0 + 1,
              "ini: FarDepthCoverageMode=bogus -> hdr, logged once as invalid (not again on the next read)");
        g_farCovInvalidLogged = was || g_farCovInvalidLogged;
      }
      // R49: [D3D] SplitFilter defaults to 1 (the shipped setting; ChainFast / ShaderFast rely on it); 0 still turns it off.
      writeIni("");
      LoadConfig(true);
      const bool sfDefault = g_cfg.splitFilter;
      writeIni("[D3D]\nSplitFilter=0\n");
      LoadConfig(true);
      const bool sfOff = !g_cfg.splitFilter;
      Check(sfDefault && sfOff, "ini: [D3D] SplitFilter absent -> 1 (the shipped default), SplitFilter=0 -> off");
      writeIni("");
      LoadConfig(true);
      Check(g_cfg.toggleVk == 122 && g_cfg.toggleMods == 6 && !g_cfg.developerKeys, "ini hotkey read, developer keys off");
      Check(timercache::g_on.load() && g_partitionBoost.load(), "ini state: cache and boost on");
      ToggleEngine();
      Check(!timercache::g_on.load() && !g_partitionBoost.load() && g_engineOff.load(), "toggle turns both off");
      ToggleEngine();
      Check(timercache::g_on.load() && g_partitionBoost.load() && !g_engineOff.load(), "second toggle restores ini state");
      ToggleEngine();
      g_benchRunningFlag = true;
      Check(!ToggleEngine() && g_engineOff.load(), "toggle refused while a suite runs");
      g_benchRunningFlag = false;
      Sleep(20);
      // R142: a reload resets the kill switch only when an engine key changed value (ini_diff.h). The ini's mtime
      // is moved forward by hand each time (+1 s, never equal to the old time).
      auto bumpIni = [&]() {
        HANDLE h = CreateFileW(iniPath, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               0, nullptr);
        FILETIME bumped = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped)->QuadPart += 10000000;
        SetFileTime(h, nullptr, nullptr, &bumped);
        CloseHandle(h);
      };
      {
        // 1. A comment-only rewrite (a new mtime, the same keys): nothing changed, the switch stays OFF.
        const uint64_t r0 = g_iniReloads.load();
        writeIni("; profile applied\n");
        bumpIni();
        LoadConfig(false);
        Check(g_iniReloads.load() == r0 + 1 && g_lastIniChanges.empty() && g_engineOff.load() &&
                  !timercache::g_on.load() && !g_partitionBoost.load(),
              "R142 reload: a new mtime with identical keys (a comment-only rewrite) changes no key and keeps the "
              "kill switch OFF (cache and boost stay off)");
        // 2. The same content again, only the mtime moved: still nothing.
        bumpIni();
        LoadConfig(false);
        Check(g_iniReloads.load() == r0 + 2 && g_lastIniChanges.empty() && g_engineOff.load(),
              "R142 reload: an mtime change with identical content resets nothing");
        // 3. A Live write of visual-only keys (DCS Control's Visual realism / perception pages): stays OFF.
        const char* visual =
            "[Color]\nMode=%d\nPanelGamut=1\n[ColorFix]\nExposureEV=0.5\n[ColorEnhanced]\nGlare=1\nGlareStrength=0.7\n"
            "[Night]\nNightTone=1\n[VrFx]\nGVisionStrength=0.6\n[DLSS]\nFocusPreset=K\n[Perception]\n"
            "CockpitTrueIpdOwnship=2\n[General]\nBeeps=0\n";
        char text[512];
        snprintf(text, sizeof(text), visual, 2);
        writeIni(text);
        bumpIni();
        LoadConfig(false);
        bool allVisual = g_lastIniChanges.size() == 10;
        for (const inidiff::Change& ch : g_lastIniChanges) allVisual = allVisual && !ch.engine && !ch.hadOld && ch.hasNew;
        Check(allVisual && !g_lastIniEngineChange && g_engineOff.load() && !timercache::g_on.load() &&
                  !g_partitionBoost.load() && g_colorCfg.mode == 2,
              "R142 reload: a visual-only change ([Color] [ColorFix] [ColorEnhanced] [Night] [VrFx] [DLSS] [Perception] "
              "[General] Beeps; 10 keys) is applied (colour mode 2) and keeps the kill switch OFF");
        // 4. A value change of a visual key the ini already had: still OFF.
        snprintf(text, sizeof(text), visual, 1);
        writeIni(text);
        bumpIni();
        LoadConfig(false);
        Check(g_lastIniChanges.size() == 1 && g_lastIniChanges[0].hadOld && g_lastIniChanges[0].oldVal == L"2" &&
                  g_lastIniChanges[0].newVal == L"1" && g_engineOff.load() && g_colorCfg.mode == 1,
              "R142 reload: [Color] Mode 2->1 is the only change, applied, and the kill switch stays OFF");
        // 5. An engine key's value changes ([Timing] CacheUs 1000 -> 900): the switch is reset to ON.
        {
          FILE* f = nullptr;
          _wfopen_s(&f, iniPath, L"w");
          fprintf(f, "[Timing]\nShaderTimeCache=1\nCacheUs=900\n[Scene]\nPartitionBoost=1\n[Hotkeys]\nToggle=122:6\n");
          fclose(f);
        }
        bumpIni();
        LoadConfig(false);
        int nEngine = 0;
        for (const inidiff::Change& ch : g_lastIniChanges) nEngine += ch.engine ? 1 : 0;
        const bool engineReset = g_lastIniEngineChange && nEngine == 1 && !g_engineOff.load() &&
                                 timercache::g_on.load() && g_partitionBoost.load();
        writeIni("");
        bumpIni();
        LoadConfig(false);
        Check(engineReset && !g_engineOff.load(),
              "R142 reload: an engine key's value change ([Timing] CacheUs 1000->900) resets the kill switch to ON");
        // 6. Switched OFF again, an engine key added ([Prefetch] Mode=off, absent before) also resets it.
        ToggleEngine();
        const bool offAgain = g_engineOff.load();
        writeIni("[Prefetch]\nMode=off\n");
        bumpIni();
        LoadConfig(false);
        Check(offAgain && g_lastIniEngineChange && !g_engineOff.load() && timercache::g_on.load() &&
                  g_partitionBoost.load(),
              "ini change resets the switch to ON (R142: only when an engine key changed: [Prefetch] Mode added)");
        // 7. D3: a reload while a writer holds the ini (unreadable) keeps the settings in effect (no module defaults
        // for a second) and reads it again at the next tick.
        writeIni("[Prefetch]\nMode=off\n[Color]\nMode=2\n");  // (writeIni's own [Hotkeys] wins over a second one)
        bumpIni();
        LoadConfig(false);
        const bool before = g_colorCfg.mode == 2;
        const uint64_t r7 = g_iniReloads.load();
        HANDLE lk = CreateFileW(iniPath, GENERIC_READ | FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME lt = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&lt)->QuadPart += 10000000;
        if (lk != INVALID_HANDLE_VALUE) SetFileTime(lk, nullptr, nullptr, &lt);
        LoadConfig(false);
        const bool kept = g_colorCfg.mode == 2 && g_iniReloads.load() == r7;
        if (lk != INVALID_HANDLE_VALUE) CloseHandle(lk);
        LoadConfig(false);  // readable again: read at once (the mtime was not taken)
        const bool reread = g_iniReloads.load() == r7 + 1 && g_colorCfg.mode == 2;
        Check(lk != INVALID_HANDLE_VALUE && before && kept && reread,
              "D3: an unreadable ini at a reload keeps the last settings; read again at the next tick");
        // 8. The same at the start: no engine optimization by the keys' defaults.
        const int tries = g_iniStartTries;
        g_iniStartTries = 2;
        lk = CreateFileW(iniPath, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        LoadConfig(true);
        const bool engineStaysOut = g_perceptionOnly.load() && !g_cfg.shadowInst;
        if (lk != INVALID_HANDLE_VALUE) CloseHandle(lk);
        LoadConfig(true);
        g_iniStartTries = tries;
        Check(lk != INVALID_HANDLE_VALUE && engineStaysOut && !g_perceptionOnly.load() && g_cfg.shadowInst,
              "an ini that cannot be read at the start: the engine's optimizations stay out; read as usual otherwise");
        // 9. During a benchmark nothing of the configuration moves; the change is read when it has ended.
        writeIni("[Prefetch]\nMode=off\n[Model]\nShadowInstancing=0\n");
        bumpIni();
        const uint64_t r9 = g_iniReloads.load();
        g_benchRunningFlag = true;
        LoadConfig(false);
        const bool held = g_cfg.shadowInst && g_iniReloads.load() == r9;
        g_benchRunningFlag = false;
        LoadConfig(false);
        Check(held && !g_cfg.shadowInst && g_iniReloads.load() == r9 + 1,
              "an ini change during a benchmark is read after it, the configuration unchanged until then");
      }
      // Dev mode: [Dev] IniPath replaces the deployed ini, and is watched too.
      {
        FILE* f = nullptr;
        _wfopen_s(&f, L"./dev_test.ini", L"w");
        fprintf(f, "[Hotkeys]\nToggle=120:3\nDeveloperKeys=1\n");
        fclose(f);
        writeIni("[Dev]\nIniPath=.\\dev_test.ini\n");
        HANDLE h2 = CreateFileW(iniPath, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
        FILETIME bumped2 = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped2)->QuadPart += 20000000;
        SetFileTime(h2, nullptr, nullptr, &bumped2);
        CloseHandle(h2);
        LoadConfig(false);
        Check(g_cfg.toggleVk == 120 && g_cfg.toggleMods == 3 && g_cfg.developerKeys && !g_devDir.empty(),
              "dev mode: settings come from [Dev] IniPath");
        Sleep(20);
        _wfopen_s(&f, L"./dev_test.ini", L"w");
        fprintf(f, "[Hotkeys]\nToggle=121:1\n");
        fclose(f);
        HANDLE h3 = CreateFileW(L"./dev_test.ini", FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME bumped3 = g_devIniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped3)->QuadPart += 10000000;
        SetFileTime(h3, nullptr, nullptr, &bumped3);
        CloseHandle(h3);
        LoadConfig(false);
        Check(g_cfg.toggleVk == 121 && !g_cfg.developerKeys, "dev mode: a change to the dev ini is picked up");
        DeleteFileW(L"./dev_test.ini");
        g_devDir.clear();
      }
      DeleteFileW(iniPath);
      g_cfg = saved;
      g_partitionBoost = false;
    }

    TerminateThread(t, 0);
    CloseHandle(t);
    timercache::g_orig = nullptr;
  }

  // D3D11 meter on a real device: redundancy and hazard invalidation.
  if (QvGpuGroup("d3d11 meter")) {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev,
                      nullptr, &ctx);
    Check(d3ds::LooksLikeContext(ctx, d3ds::ReferenceImpl()), "context recognised by implementation pointer");
    Check(d3ds::InstallFor(ctx), "d3d meter hooks a context vtable");
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 16;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* tex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &tex);
    ID3D11ShaderResourceView* srv = nullptr;
    dev->CreateShaderResourceView(tex, nullptr, &srv);
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateRenderTargetView(tex, nullptr, &rtv);

    // A complete pipeline for the draw below (without shaders it is not valid, also with no vertices; the driver logged a
    // GPU error, nvlddmkm 153, in this block: 2026-12-14).
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    {
      HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
      auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
      static const char kSrc[] =
          "float4 vs(uint id : SV_VertexID) : SV_Position { return float4((id << 1) & 2, id & 2, 0, 1); }\n"
          "float4 ps() : SV_Target { return 1; }\n";
      ID3DBlob *vb = nullptr, *pb = nullptr;
      if (compile) compile(kSrc, sizeof(kSrc) - 1, "meter", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, nullptr);
      if (compile) compile(kSrc, sizeof(kSrc) - 1, "meter", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &pb, nullptr);
      if (vb) dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs), vb->Release();
      if (pb) dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps), pb->Release();
    }

    d3ds::Totals a = d3ds::Snapshot();
    ctx->PSSetShaderResources(0, 1, &srv);  // new
    ctx->PSSetShaderResources(0, 1, &srv);  // redundant
    ctx->OMSetRenderTargets(1, &rtv, nullptr);  // runtime unbinds srv (hazard)
    ctx->PSSetShaderResources(0, 1, &srv);  // must NOT count as redundant
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);  // redundant
    ctx->ClearState();
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);  // after ClearState: not redundant
    const D3D11_VIEWPORT vp{0, 0, 16, 16, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    if (vs && ps) ctx->Draw(3, 0);  // no shaders: no draw, and "draw counted" fails
    d3ds::Totals b = d3ds::Snapshot();
    Check(b.calls[d3ds::kPSSRV] - a.calls[d3ds::kPSSRV] == 3 &&
              b.redundant[d3ds::kPSSRV] - a.redundant[d3ds::kPSSRV] == 1,
          "SRV: 1 redundant of 3, hazard unbind respected");
    Check(b.calls[d3ds::kTopo] - a.calls[d3ds::kTopo] == 3 &&
              b.redundant[d3ds::kTopo] - a.redundant[d3ds::kTopo] == 1,
          "topology: ClearState respected");
    Check(b.draws - a.draws == 1, "draw counted");
    d3ds::Uninstall();  // stop the refresher before the context goes away
    ctx->Flush();
    if (const HRESULT lost = dev->GetDeviceRemovedReason(); lost != S_OK) printf("     (d3d11 meter: the device was lost, 0x%08lx)\n", lost);
    if (vs) vs->Release();
    if (ps) ps->Release();
    srv->Release();
    rtv->Release();
    tex->Release();
    ctx->Release();
    dev->Release();
  }
  // DcsQvCull_Status word (status_word.h): bit layout, feature counting, loader/payload handover.
  if (QvGroup("swtest")) swtest::Run();
  if (QvGroup("plodtest")) plodtest::Run();
  // R30: frame sampler, CPU/GPU-bound detector, governor hysteresis and stages, pause/resume, status bits, log lines.
  if (QvGroup("govtest")) govtest::Run();
  // Field report 0.5.5: DCS exit race (loader freed under the payload), mission restart during a recorder job.
  if (QvGroup("extest")) extest::Run();
  if (QvGroup("writerstest")) writerstest::Run();
  if (QvTimingGroup("phygtest")) phygtest::Run();       // payload hygiene: RtLeanOff 16384 / 32768 and the off-thread levers each equal the old code
  if (QvGroup("treestest")) treestest::Run();      // N4: distant trees by what limits (pure rule on synthetic seconds, perf_mon wiring)
  if (QvGroup("ipdsparsetest")) ipdsparsetest::Run();  // extended IPD dormancy (CockpitIpdLearnSparse) and the R2 / sparse keys' defaults
  if (QvTimingGroup("fabtest")) fabtest::Run();        // [Bench] FrameAb: frame-block A/B (scheduler, statistics, render-thread entry, worker run)
  // [Diag] field instruments (G3 black box, G8b frame marks, B1 terrain items, G6 terrain phases)
  if (QvGroup("diagtest")) {
    diagtest::Run();
  }
  if (QvGroup("fbtest")) fbtest::Run();         // [Log] FrameBudget: buckets on synthetic TSC, residual, line v=1, guard, wiring
  if (QvGroup("contracttest")) contracttest::Run();   // [Contract] frame contract (views, passes, content time, events, self-checks, block)
  if (QvGroup("dxbctest")) dxbctest::Run();  // DXBC containers (dxbc_container.h)
  // R39 [Threads]: worker placement off DCS's exclusive render core (all keys default 0), census queries.
  if (QvGroup("tptest")) tptest::Run();
  // R52: per-frame timeline / pose probe / event log (measure only, keys default 0), placement re-check cadence.
  if (QvGroup("ftltest")) ftltest::Run();
  // R59 bug-fix sweep 2.
  if (QvGroup("r59stop")) r59stop::Run();
  if (QvTimingGroup("r59pre")) r59pre::Run();
  if (QvGroup("r59helmet")) r59helmet::Run();
  if (QvGroup("r59tls")) r59tls::Run();
  if (QvGroup("r59xr")) r59xr::Run();
  if (QvGroup("r59pflog")) r59pflog::Run();
  if (QvGroup("r62dev")) r62dev::Run();  // R62 contract bug-fix sweep (native side)
  if (QvGroup("r62log")) r62log::Run();
  if (QvGroup("r62gbl")) r62gbl::Run();
  if (QvGroup("r63scene")) r63scene::Run();  // R63 joint bug-fix sweep 2 (native side)
  if (QvGroup("r63sr")) r63sr::Run();
  if (QvGroup("r63tick")) r63tick::Run();
  if (QvGroup("r63big")) r63big::Run();
  if (QvGroup("r63lua")) r63lua::Run();
  if (QvGroup("r63env")) r63env::Run();
  if (QvGroup("r77")) r77::Run();  // R77 uncovered-bugfix round (native side)
  if (QvGroup("r79")) r79::Run();  // R79 suffix rule: a suffixed run opens every block under the suffixed names
  if (QvGroup("agltest")) agltest::Run();  // Depth boost's low-altitude gate: [Perception] AltitudeExport
  if (QvGroup("r83")) r83::Run();  // R83 (R82 D1): miss accounting decides "due" from the state the swap goes by
  if (QvTimingGroup("r90")) r90::Run();  // R90: lossless hitch fixes
  if (QvTimingGroup("r93")) r93::Run();  // R93: async log start burst and render-thread no-I/O; FrameTimeline with the cockpit mask export
  if (QvGroup("regress07test")) regress07test::Run();  // regress-07: recorder lines without frames, gbuffer inst selection check names
  if (QvGroup("mktest")) mktest::Run();  // the measurement kit's pure parts (perf audit 2026-11-10)
  if (QvGroup("bsgate")) bsgate::Run();  // blind-spot audit B3: bench / census gating
  if (QvGroup("invtest")) invtest::Run();  // engine parts: all off and the kill switch = stock, the app's ini read back, defaults (last: it reloads the config)

  // Suite: configuration check + short profile, report file written (after the invariants' config reload: in its process).
  if (QvGroupWith("suite", "invtest")) {
    g_cfg.suiteProfile = true;
    g_cfg.profileSeconds = 2;
    g_cfg.suiteBenchCull = false;
    SuiteThread(nullptr);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(L"./report_*.txt", &fd);
    bool hasConfig = false, hasProfile = false;
    if (h != INVALID_HANDLE_VALUE) {
      FILE* f = nullptr;
      _wfopen_s(&f, (std::wstring(L"./") + fd.cFileName).c_str(), L"r");
      char line[512];
      while (f && fgets(line, sizeof(line), f)) {
        if (strstr(line, "-- configuration --")) hasConfig = true;
        if (strstr(line, "profile: done")) hasProfile = true;
      }
      if (f) fclose(f);
      FindClose(h);
      DeleteFileW((std::wstring(L"./") + fd.cFileName).c_str());
    }
    WIN32_FIND_DATAW pd;
    HANDLE hp = FindFirstFileW(L"./profile_*.txt", &pd);
    if (hp != INVALID_HANDLE_VALUE) {
      DeleteFileW((std::wstring(L"./") + pd.cFileName).c_str());
      FindClose(hp);
    }
    Check(hasConfig && hasProfile, "suite writes report with configuration and profile");
  }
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
