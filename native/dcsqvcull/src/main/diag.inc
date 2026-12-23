// Field instruments of the Fable audit (2026-12-07): the worker's side. Once a second (worker.inc, next to TickFrameAb):
// start / stop each [Diag] instrument when its key changes, drain the render thread's records and log the summary lines.
//   G3  [Diag] BlackBox            diag_kit.h bbox   "blackbox:" line every BlackBoxSec
//   B1  [Diag] TerrainItems        terrain_items.h   "terrain items:" / "terrain items view:" / "terrain items B1:"
//   G6  [Diag] TerrainPhases       terrain_phases.h  "terrain phases:" / "terrain phases B:"
//   G8b [Diag] FrameMarks          diag_kit.h fmark  ETW provider DcsControl.FrameMarks (+ frame_marks_<time>.tsv at 2)
//   T2  [Log] FrameBudget          diag_kit.h fbud   "frame budget:" line after every "perf:" line (BudgetPerfTail)
// Parser: native\dcsqvcull\tools\diag_report.py. Nothing starts before 10 s after the first 3D frame, and nothing in
// PerceptionOnly. Every instrument is measure only; with every key at 0 nothing is installed.
namespace diagw {

constexpr ULONGLONG kStartDelayMs = 10000;

struct State {
  ULONGLONG firstFrameTick = 0;
  bool hooked = false;  // dpass::OnBoundary in pass_timing.h's chain
  // G3
  bool box = false, boxXr = false;
  ULONGLONG boxWinStart = 0;
  bbox::Window win;
  uint64_t dropped0 = 0, gdrop0 = 0, gtrunc0 = 0, gdisj0 = 0, gtog0 = 0, gtogl0 = 0;
  // B1
  bool items = false;
  std::string itemsWhy;
  ULONGLONG itemsLast = 0, itemsRetry = 0;
  // the observer of the distant trees' compute cull
  bool tree = false, treeIdle = false;
  ULONGLONG treeLast = 0, treeStart = 0;
  uint64_t treeFrames0 = 0, treeFramesStart = 0;
  tcull::Acc treeTotal;
  tcull::Gate treeGate;
  int treeMode = 0;
  std::string treeStatus;  // the last one logged
  uint32_t treeGapSeen = 0, treeMission = 0;
  bool treeNo41 = false;  // the shaders for speedtree4.1 did not build (logged)
  bool treeLever = false, treeNoLever = false;  // its objects made; why not was logged
  bool treeRefused = false;
  // the compute cull's observer
  bool cull = false;
  std::string cullWhy;
  ULONGLONG cullLast = 0, cullStart = 0, cullRetry = 0;
  ccull::Acc cullTotal;
  ULONGLONG stereoLast = 0;
  uint64_t stereoFrames = 0;
  std::string stereoWhy;
  int cullMode = 0;                // as started: 1 observer, 2 / 3 lever
  bool cullLever = false, cullLow = false, cullKilled = false, cullTotals = false, cullRecord = false;
  tcull::Gate cullGate;
  uint32_t cullGapSeen = 0, cullMission = 0;
  ULONGLONG cullFocusRest = 0;     // ComputeCullFocus: the focus views under theirs
  bool cullFocus = false;          // the key as last logged
  ULONGLONG cullRest = 0;          // under its floor: out until then
  std::string cullStatus, cullNo;  // the last ones logged
  ccull::TakenWatch cullTaken;
  // G6 (also the frame budget's terrain update read)
  bool phases = false;
  bool phasesLines = false;  // the "terrain phases:" lines are wanted (else the hook serves the frame budget only)
  std::string phasesWhy;
  ULONGLONG phasesLast = 0, phasesRetry = 0;
  // T2 frame budget
  bool budget = false, budgetXr = false, budgetCull = false;
  bool budgetTripped = false;  // the self-cost guard switched it off (until FrameBudget goes 0)
  int budgetOver = 0;          // lines in a row above FrameBudgetMaxUs
  int budgetLines = 0;         // lines since the start (the first is the guard's warm-up)
  ULONGLONG budgetWinStart = 0;
  fbud::Window budgetWin;
  uint64_t budgetDrop0 = 0;
  // G8b
  int marks = 0;
  bool contract = false;  // the frame contract (main/contract_tick.inc) keeps the boundary callback in
  FILE* tsv = nullptr;
  uint64_t marksDropped0 = 0;
};
State g_s;

void Hook(bool on) {
  State& s = g_s;
  if (on && !s.hooked) {
    if (!ptiming::g_orig) ptiming::Install();
    if (!ptiming::g_orig) return;
    ptiming::g_diagBoundary.store(&dpass::OnBoundary);
    s.hooked = true;
  } else if (!on && s.hooked) {
    ptiming::BoundaryFn b = &dpass::OnBoundary;
    ptiming::g_diagBoundary.compare_exchange_strong(b, nullptr);
    s.hooked = false;
  }
}

// ---------------------------------------------------------------------------
// G3 black box
// ---------------------------------------------------------------------------
void BoxStart(int gpuEvery) {
  State& s = g_s;
  bbox::g_gpuEvery = gpuEvery;
  if (gpuEvery > 0 && !bbox::g_dev) {
    bbox::g_dev = perfmon::DcsDevice();  // AddRef'd
    if (bbox::g_dev) {
      bbox::g_dev->GetImmediateContext(&bbox::g_ctx);
      bbox::g_createOnRt = shadowinst::g_deviceSingleThreaded;
      if (!bbox::g_createOnRt && !bbox::CreateQueries(-1)) Log("blackbox: GPU queries could not be made; CPU only");
    }
  }
  bbox::g_gpuWant = gpuEvery > 0 && bbox::g_ctx != nullptr;
  if (!gpt::g_xrSlot) {
    s.boxXr = gpt::InstallXr();
    if (s.boxXr) gpt::g_xrHold.fetch_add(1);
  } else {
    gpt::g_xrHold.fetch_add(1);
    s.boxXr = true;
  }
  s.dropped0 = bbox::g_frames.dropped.load();
  s.gdrop0 = bbox::g_gpuDropped.load();
  s.gtrunc0 = bbox::g_gpuTrunc.load();
  s.gdisj0 = bbox::g_gpuDisjoint.load();
  s.gtog0 = bbox::g_gpuToggled.load();
  s.gtogl0 = bbox::g_gpuToggleLeft.load();
  s.win = bbox::Window{};
  s.boxWinStart = GetTickCount64();
  dpass::g_users.fetch_or(dpass::kUserBox);
  bbox::g_on = true;
  s.box = true;
  Log("blackbox: on (every %d s; GPU stamps %s%s; xrEndFrame %s; tsc %.1f MHz). GPU ms per bucket run from the "
      "bucket's first stamp to the next bucket's: GPU idle and bubbles are charged to the bucket before the gap",
      g_cfg.diagBlackBoxSec,
      bbox::g_gpuWant.load() ? "every " : "off", bbox::g_gpuWant.load() ? std::to_string(gpuEvery).c_str() : "",
      s.boxXr ? "hooked" : "not hooked (xr bucket empty)", g_tscHz / 1e6);
}

// Queries released by the render thread (or here when it renders nothing), device reference dropped.
void BoxReleaseGpu(bool shutdown) {
  bbox::g_gpuWant = false;
  for (int i = 0; i < 200 && !bbox::g_gpuReleased.load(); ++i) Sleep(10);
  if (!bbox::g_gpuReleased.load() || shutdown) {
    if (shutdown) Sleep(20);
    bbox::ReleaseQueries();
    bbox::g_gpuReleased = true;
  }
  if (bbox::g_ctx) bbox::g_ctx->Release(), bbox::g_ctx = nullptr;
  if (bbox::g_dev) bbox::g_dev->Release(), bbox::g_dev = nullptr;
}

void BoxStop(const char* why, bool shutdown) {
  State& s = g_s;
  if (!s.box) return;
  bbox::g_on = false;
  dpass::g_users.fetch_and(~dpass::kUserBox);
  BoxReleaseGpu(shutdown);
  if (s.boxXr) {
    gpt::g_xrHold.fetch_sub(1);
    if (!gpt::g_sessDev && !shutdown) gpt::UninstallXr();
    s.boxXr = false;
  }
  s.box = false;
  Log("blackbox: off (%s)", why);
}

void BoxDrain(int sec) {
  State& s = g_s;
  bbox::FrameRec r;
  while (bbox::g_frames.Pop(&r)) bbox::AddFrame(s.win, r, g_tscHz);
  bbox::GpuRec g;
  while (bbox::g_gpu.Pop(&g)) bbox::AddGpu(s.win, g);
  const ULONGLONG now = GetTickCount64();
  if (now - s.boxWinStart < static_cast<ULONGLONG>(sec) * 1000) return;
  s.win.sec = (now - s.boxWinStart) / 1000.0;
  const uint64_t d = bbox::g_frames.dropped.load(), gd = bbox::g_gpuDropped.load(), gt = bbox::g_gpuTrunc.load(),
                 gj = bbox::g_gpuDisjoint.load(), gg = bbox::g_gpuToggled.load(),
                 gl = bbox::g_gpuToggleLeft.load();
  s.win.dropped = d - s.dropped0, s.win.gpuDropped = gd - s.gdrop0, s.win.gpuTrunc = gt - s.gtrunc0;
  s.win.gpuDisjoint = gj - s.gdisj0, s.win.gpuToggled = gg - s.gtog0, s.win.gpuToggleLeft = gl - s.gtogl0;
  s.dropped0 = d, s.gdrop0 = gd, s.gtrunc0 = gt, s.gdisj0 = gj, s.gtog0 = gg, s.gtogl0 = gl;
  if (s.win.frames) Log("%s", bbox::FormatLine(s.win).c_str());
  s.win = bbox::Window{};
  s.boxWinStart = now;
}

// ---------------------------------------------------------------------------
// B1 terrain items
// ---------------------------------------------------------------------------
void ItemsTick(bool want) {
  State& s = g_s;
  const ULONGLONG now = GetTickCount64();
  if (s.items && scopec::On() != g_cfg.diagTerrainItemsScope) want = false;  // TerrainItemsScope changed: out, and in again at the next tick
  if (g_cfg.diagTerrainItemsScope) scopec::g_treesOut = vbsp::g_stride.load(std::memory_order_relaxed) <= 0 && !vbsp::g_timing.load(std::memory_order_relaxed);
  if (!want) {
    if (s.items) {
      dpass::g_users.fetch_and(~dpass::kUserItems);
      Log(titem::Uninstall() ? "terrain items: off" : "terrain items: off; waiting for a hook to leave");
      s.items = false;
    } else if (titem::g_leaving) {
      if (titem::Uninstall(200)) Log("terrain items: off");
    }
    s.itemsWhy.clear();
    return;
  }
  if (!s.items) {
    if (now < s.itemsRetry) return;
    titem::g_emptyEvery = g_cfg.diagTerrainItemsEmptyEvery;
    dpass::g_users.fetch_or(dpass::kUserItems);
    const std::string why = titem::Install(g_tscHz, g_cfg.diagTerrainItemsScope);
    if (!why.empty()) {
      dpass::g_users.fetch_and(~dpass::kUserItems);
      if (why != s.itemsWhy) Log("terrain items: not installed: %s (retried every 10 s)", why.c_str());
      s.itemsWhy = why;
      s.itemsRetry = now + 10000;
      return;
    }
    s.items = true;
    s.itemsLast = now;
    Log("terrain items: on (every %d s; empty count every %d frames%s; timer floor %.1f ns; item overhead %.1f ns, "
        "taken off the focus loop for the B1 verdict; views by depth target identity)", g_cfg.diagTerrainItemsSec,
        g_cfg.diagTerrainItemsEmptyEvery, titem::g_indSlot ? "" : " (off: no D3D device yet)",
        g_tscHz > 0 ? titem::g_floorTicks * 1e9 / g_tscHz : 0.0,
        g_tscHz > 0 ? titem::g_itemOvhTicks * 1e9 / g_tscHz : 0.0);
    if (scopec::On()) Log("terrain scope: on, measure only (2 frames in 64 read, 1 in 4 timed)");
    return;
  }
  if (!titem::Held()) {  // another part's hook in a slot, or the terrain module gone: out, and in again once it can be
    Log("terrain items: a slot was taken by another part: out, tried again");
    dpass::g_users.fetch_and(~dpass::kUserItems);
    titem::Uninstall();
    s.items = false, s.itemsRetry = now + 10000;
    return;
  }
  if (titem::g_swapDone.load(std::memory_order_acquire)) {
    const double sec = (now - s.itemsLast) / 1000.0;
    for (const std::string& l : titem::FormatLines(titem::g_taken, sec, g_tscHz, titem::g_floorTicks,
                                                         titem::g_itemOvhTicks))
      Log("%s", l.c_str());
    if (scopec::On())
      for (const std::string& l : scopec::Lines(scopec::g_taken, sec, g_tscHz, titem::g_floorTicks, &eshd::CreatedHash)) Log("%s", l.c_str());
    titem::g_swapReq.store(false, std::memory_order_release);
    titem::g_swapDone.store(false, std::memory_order_release);
    s.itemsLast = now;
  } else if (!titem::g_swapReq.load() && now - s.itemsLast >= static_cast<ULONGLONG>(g_cfg.diagTerrainItemsSec) * 1000) {
    titem::g_swapReq.store(true, std::memory_order_release);
  }
}

// ---------------------------------------------------------------------------
// The distant trees' compute cull ([D3D] TreeCull: 1 observer, 2 and 3 lever)
// ---------------------------------------------------------------------------
void TreeLeverTick() {
  State& s = g_s;
  tcull::g_checkEvery = g_cfg.treeCullCheck;
  if (!s.treeLever && !s.treeNoLever) {
    const ULONGLONG t0 = GetTickCount64();
    const char* why = tcull::StartLever(eshd::g_dev);
    if (!why) {
      s.treeLever = true;
      Log("tree cull lever: ready after %llu ms", static_cast<unsigned long long>(GetTickCount64() - t0));
    } else if (*why) {
      s.treeNoLever = true;
      Log("tree cull lever: cannot run: %s", why);
    }
  }
  if (s.treeLever && !s.treeNo41 && vbsp::g_small.load(std::memory_order_relaxed)) s.treeNo41 = !tcull::StartLever41(eshd::g_dev);
  if (s.treeMode != 2) return;
  const uint32_t ev = perfmon::g_missionEvents.load(std::memory_order_acquire), seq = perfmon::g_gapSeq.load(std::memory_order_acquire);
  if (ev != s.treeMission) {
    s.treeMission = ev;
    if (s.treeGate.on) Log("tree cull gate: closed (mission event)");
    s.treeGate = tcull::Gate{};
  }
  if (seq != s.treeGapSeen) {
    s.treeGapSeen = seq;
    if (s.treeGate.Step(perfmon::g_gapMs.load())) s.cullGate.Settle(), Log("tree cull gate: %s (GPU minus render thread %.2f ms, mean of %d s)", s.treeGate.on ? "open" : "closed", s.treeGate.mean, tcull::Gate::kWindow);
  }
  tcull::g_gateOpen = s.treeGate.on;
}
void TreeTick(bool want) {
  State& s = g_s;
  const ULONGLONG now = GetTickCount64();
  const uint64_t frames = perfgov::g_frames.load(std::memory_order_relaxed);
  if (s.tree && tcull::g_fault.load()) {
    Log("tree cull: a fault: off for this session");
    tcull::Stop();
    s.tree = false;
  }
  const bool lever = g_cfg.treeCull >= 2;
  if (!want) s.treeRefused = s.treeNoLever = false;
  if (s.tree && s.treeMode != g_cfg.treeCull) tcull::Stop(), s.tree = false;  // started again below, its counts from zero
  if (!want || s.treeRefused || tcull::g_fault.load()) {
    if (s.tree) {
      tcull::Stop();
      s.tree = false;
      Log("tree cull: %s off", s.treeMode >= 2 ? "lever" : "observer");
    }
    return;
  }
  if (!s.tree) {
    if (const char* why = tcull::Start(g_cfg.treeCull)) {
      s.treeRefused = true;  // until the key is set again
      return Log("tree cull: not started: %s", why);
    }
    s.tree = true, s.treeIdle = false, s.treeMode = g_cfg.treeCull;
    s.treeGate = tcull::Gate{}, tcull::g_gateOpen = false;
    s.treeLast = s.treeStart = now, s.treeFrames0 = s.treeFramesStart = frames;
    s.treeTotal = tcull::Acc{}, s.treeStatus.clear();
    Log("tree cull: %s on (lines every %d s; %s; timer floor %.1f ns)", lever ? "lever" : "observer", g_cfg.treeCullLogSec,
        !lever ? "nothing is drawn differently" : s.treeMode == 2 ? "while the GPU limits" : "always", g_tscHz > 0 ? tcull::g_floorTicks * 1e9 / g_tscHz : 0.0);
    return;
  }
  if (lever) TreeLeverTick();
  if (tcull::g_swapDone.load(std::memory_order_acquire)) {
    tcull::Merge(s.treeTotal, tcull::g_taken);
    const auto lines = [&](const tcull::Acc& a, const char* what, ULONGLONG since, uint64_t first) {
      const double sec = (now - since) / 1000.0;
      if (lever) return Log("%s", tcull::LeverLine(a, what, s.treeMode, sec, frames - first, g_tscHz).c_str());
      for (const std::string& l : tcull::Format(a, what, sec, frames - first, g_tscHz)) Log("%s", l.c_str());
    };
    lines(tcull::g_taken, "window", s.treeLast, s.treeFrames0);
    lines(s.treeTotal, "total", s.treeStart, s.treeFramesStart);
    if (lever) {
      const std::string st = s.treeNoLever ? "OFF: the lever cannot run (see above)" : tcull::LeverStatus(tcull::g_taken, tcull::g_latch.load(), bbpk::g_psDepth.load() != 0, tcull::g_pairsProven.load(), tcull::g_pairsGiven.load());
      if (st != s.treeStatus) Log("tree cull status: %s", st.c_str()), s.treeStatus = st;
    }
    tcull::g_swapReq.store(false, std::memory_order_release);
    tcull::g_swapDone.store(false, std::memory_order_release);
    s.treeLast = now, s.treeFrames0 = frames, s.treeIdle = false;
  } else if (now - s.treeLast >= static_cast<ULONGLONG>(g_cfg.treeCullLogSec) * 1000) {
    if (!tcull::g_swapReq.load()) {
      tcull::g_swapReq.store(true, std::memory_order_release);
    } else if (!s.treeIdle && now - s.treeLast >= static_cast<ULONGLONG>(g_cfg.treeCullLogSec) * 1000 + 5000) {
      s.treeIdle = true;
      Log("tree cull: no pass reached the observer (the distant trees' own draw hook is out: TreesByLimit, a key or the kill switch)");
    }
  }
}

// ---------------------------------------------------------------------------
// The compute cull of the periphery terrain ([D3D] ComputeCull: 1 observer, 2 lever while the GPU limits, 3 lever always)
// ---------------------------------------------------------------------------
constexpr uint64_t kCullFreeLow = 1536ull << 20, kCullFreeOk = 2048ull << 20;  // free video memory: under it out, over it in
constexpr ULONGLONG kCullRestMs = 60000;
void CullLog(const ccull::Acc& a, const char* what, double sec) {
  for (const std::string& l : ccull::Format(a, what, sec, g_tscHz)) Log("%s", l.c_str());
  if (g_s.cullMode >= 2) Log("%s", ccull::LeverLine(a, what, g_s.cullMode, sec, g_tscHz).c_str());
  if (const std::string f = ccull::FocusLine(a, what, sec); !f.empty()) Log("%s", f.c_str());
}
// What the lever cannot run beside. SubmitThread, a D3D proxy, the command-list probe (GapAttrib, the VRS probe): Install refuses them.
const char* CullRefused(const Config& c) {
  if (c.submitThread) return "[D3D] SubmitThread is set";
  if (c.focusTwin) return "[Model] FocusTwin is set";
  if (c.rtmEmptySkip2) return "[RtMeasure] EmptySkip2 is set";
  if (c.gapDev) return "[GapDev] Enable is set";
  if (c.d3dMeter) return "[D3D] Meter is set";
  return nullptr;
}
// Free video memory as DXGI's budget sees it; ~0 = not known.
uint64_t CullFree() {
  if (!perfmon::g_ad.a3 && !perfmon::OpenDcsAdapter()) return ~0ull;
  const perfmon::Vram v = perfmon::ReadVram();
  return !v.ok ? ~0ull : v.budget > v.usage ? v.budget - v.usage : 0;
}
uint64_t (*g_cullFree)() = &CullFree;  // the tests put theirs in
void StereoStop(const char* why);  // below: rides on the observer
void CullStop(const char* why) {
  State& s = g_s;
  if (!s.cull) return;
  StereoStop("the observer goes");
  if (s.cullMode >= 2) ccull::LetGo();
  ccull::Uninstall();
  if (s.cullMode >= 2) ccull::StopLever();
  s.cull = s.cullLever = false;
  Log("compute cull: %s off%s%s", s.cullMode >= 2 ? "lever" : "observer", *why ? ": " : "", why);
}
// The GPU gate (tree_cull.h Gate), stepped also while the lever is out.
void CullGateTick() {
  State& s = g_s;
  const uint32_t ev = perfmon::g_missionEvents.load(std::memory_order_acquire), seq = perfmon::g_gapSeq.load(std::memory_order_acquire);
  if (ev != s.cullMission) {
    s.cullMission = ev;
    if (s.cullGate.on) Log("compute cull gate: closed (mission event)");
    s.cullGate = tcull::Gate{}, s.cullRest = s.cullFocusRest = 0;
  }
  if (seq == s.cullGapSeen) return;
  s.cullGapSeen = seq;
  if (s.cullGate.Step(perfmon::g_gapMs.load()))
    s.treeGate.Settle(), Log("compute cull gate: %s (GPU minus render thread %.2f ms, mean of %d s)", s.cullGate.on ? "open" : "closed", s.cullGate.mean, tcull::Gate::kWindow);
}
// The lever's own objects, video memory and device, once a second while the observer is in.
void CullLeverTick() {
  State& s = g_s;
  if (FAILED(ccull::g_dev->GetDeviceRemovedReason())) return CullStop("the device was removed");
  if (ID3D11Device* const d = perfmon::DcsDevice()) {
    const bool other = d != ccull::g_dev;
    d->Release();
    if (other) return CullStop("DCS has another device");
  }
  ccull::g_floorTris = static_cast<uint32_t>(g_cfg.computeCullFloor) * 1000u;
  ccull::g_checkEvery = g_cfg.computeCullCheck;
  ccull::g_focusFloorTris = static_cast<uint32_t>(g_cfg.computeCullFocusFloor) * 1000u;
  const bool focus = g_cfg.computeCullFocus != 0;
  if (!focus) s.cullFocusRest = 0;
  ccull::g_focusWant = focus && GetTickCount64() >= s.cullFocusRest;
  if (focus != s.cullFocus) {
    s.cullFocus = focus;
    Log("compute cull focus: ComputeCullFocus=%d (own floor %d thousand triangles a view)", focus ? 1 : 0, g_cfg.computeCullFocusFloor);
  }
  const uint64_t freeNow = g_cullFree();
  const bool low = freeNow == ~0ull || freeNow < (s.cullLow || !s.cullLever ? kCullFreeOk : kCullFreeLow);
  if (low || (s.cullLever && s.cullLow)) {  // a pause once begun is finished, whatever is free by now
    if (!s.cullLow) Log("compute cull lever: %s: its memory is given back", freeNow == ~0ull ? "free video memory not known" : "little video memory free");
    s.cullLow = true;
    if (s.cullLever && !ccull::PauseLever()) return;  // the render thread lets go at its next frame
    s.cullLever = false;
    return;
  }
  s.cullLow = false;
  if (s.cullLever) return;
  const ULONGLONG t0 = GetTickCount64();
  const uint64_t mem = static_cast<uint64_t>(g_cfg.computeCullMB) << 20;
  ccull::g_cap = mem > ccull::kLeverBytes ? mem / 4 * 5 : ccull::kCapBytes;
  const char* const why = ccull::StartLever(mem);
  if (!why) {
    s.cullLever = true;
    Log("compute cull lever: ready after %llu ms (%.0f MB of video memory)", static_cast<unsigned long long>(GetTickCount64() - t0), mem / 1048576.0);
  } else if (s.cullNo != why) {
    s.cullNo = why;
    Log("compute cull lever: cannot run: %s", why);
  }
}
void CullTick(bool want) {
  State& s = g_s;
  const ULONGLONG now = GetTickCount64();
  const int mode = g_cfg.computeCull;
  if (want && s.cull && ccull::g_fault.load()) {
    Log("compute cull: a fault in the observer: off for this session");
    StereoStop("the observer faulted");
    CullStop("");
  }
  if (ccull::g_dead.load(std::memory_order_acquire) && !s.cullKilled) {
    s.cullKilled = true;
    Log("compute cull: KILLED: %s; DCS's own draws for the rest of this session", ccull::g_deadWhy);
    if (s.cullMode >= 2) CullStop("");
  }
  if (!want) {
    CullStop("");
    s.cullWhy.clear(), s.cullNo.clear(), s.cullStatus.clear();
    s.cullGate = tcull::Gate{}, s.cullRest = s.cullFocusRest = 0, s.cullTotals = s.cullLow = false;
    return;
  }
  if (s.cull && s.cullMode != mode) CullStop("another ComputeCull"), s.cullTotals = false;
  if (mode >= 2) {
    if (!s.cullRecord && (s.cullRecord = ccull::RecordShaders())) Log("compute cull: shader record in (shaders DCS made before this are not known)");
    CullGateTick();
    const char* no = ccull::g_dead.load() ? "killed in this session" : CullRefused(g_cfg);
    if (no) {
      if (s.cullNo != no) s.cullNo = no, Log("compute cull lever: refused: %s", no);
      return CullStop(no);
    }
    // Out altogether while it could gain nothing: the notes and the write watch cost render-thread time too.
    if (mode == 2 && !s.cullGate.on) return CullStop("the GPU does not limit");
    if (now < s.cullRest) return;
  }
  if (!s.cull) {
    if (now < s.cullRetry) return;
    const std::string why = ccull::Install();
    if (!why.empty()) {
      if (why != s.cullWhy) Log("compute cull: observer not installed: %s (retried every 10 s)", why.c_str());
      s.cullWhy = why;
      s.cullRetry = now + 10000;
      return;
    }
    s.cull = true;
    s.cullMode = mode;
    s.cullLast = now, s.cullTaken.since = 0;
    if (!s.cullTotals) s.cullStart = now, s.cullTotal = ccull::Acc{}, s.cullTotals = true;
    Log("compute cull: observer on (lines every %d s; %s; timer floor %.1f ns, forwarded call %.1f "
        "ns; pool cap %.0f MB)", g_cfg.computeCullLogSec, mode >= 2 ? "the lever hangs on it" : "nothing is drawn differently", g_tscHz > 0 ? ccull::g_floorTicks * 1e9 / g_tscHz : 0.0,
        g_tscHz > 0 ? ccull::g_callTicks * 1e9 / g_tscHz : 0.0, (mode >= 2 ? static_cast<uint64_t>(g_cfg.computeCullMB) << 20 : ccull::kCapBytes) / 1048576.0);
    if (mode >= 2) CullLeverTick();
    return;
  }
  if (mode >= 2) {
    CullLeverTick();
    if (!s.cull) return;
  }
  ccull::WorkerHash();
  if (ccull::g_swapDone.load(std::memory_order_acquire)) {
    ccull::Merge(s.cullTotal, ccull::g_taken);
    CullLog(ccull::g_taken, "window", (now - s.cullLast) / 1000.0);
    CullLog(s.cullTotal, "total", (now - s.cullStart) / 1000.0);
    if (const void* const by = ccull::g_takenBy.load(); s.cullTaken.Step(s.cullLast, now, ccull::g_taken.windows, ccull::g_taken.taken, by))
      Log("compute cull: IDLE: no window opened for %llu s: the %s entry is held by %s", static_cast<unsigned long long>((now - s.cullTaken.since) / 1000),
          ccull::kSlotNames[ccull::g_takenAt.load()], ccull::Holder(by).c_str());
    bool rest = false;
    if (mode >= 2 && s.cullLever) {
      const std::string st = ccull::LeverStatus(ccull::g_taken);
      if (st != s.cullStatus) Log("compute cull status: %s", st.empty() ? "culling" : st.c_str()), s.cullStatus = st;
      rest = mode == 2 && ccull::g_taken.lev.floor && !ccull::g_taken.lev.culls;
      if (mode == 2 && ccull::g_taken.lev.fFloor && !ccull::g_taken.lev.fCulls) {  // the windows of the focus views alone cost too
        if (!rest) Log("compute cull focus: under ComputeCullFocusFloor: looked at again in 60 s");
        s.cullFocusRest = now + kCullRestMs, ccull::g_focusWant = false;
      }
    }
    ccull::g_swapReq.store(false, std::memory_order_release);
    ccull::g_swapDone.store(false, std::memory_order_release);
    s.cullLast = now;
    if (rest) s.cullRest = now + kCullRestMs, CullStop("under ComputeCullFloor: looked at again in 60 s");
  } else if (!ccull::g_swapReq.load() && now - s.cullLast >= static_cast<ULONGLONG>(g_cfg.computeCullLogSec) * 1000) {
    ccull::g_swapReq.store(true, std::memory_order_release);
  }
}

// ---------------------------------------------------------------------------
// Stereo terrain, timing only ([D3D] StereoTerrain=1, sps_terrain.h): rides on the observer above
// ---------------------------------------------------------------------------
void StereoStop(const char* why) {
  if (!spst::g_on.load()) return;
  spst::Stop();
  Log("%s", spst::Line(static_cast<double>(perfgov::g_frames.load() - g_s.stereoFrames)).c_str());
  Log("stereo terrain: off (%s): DCS draws both eyes itself", why);
}
void StereoTick(bool want) {
  State& s = g_s;
  const ULONGLONG now = GetTickCount64();
  const bool lever = g_cfg.computeCull >= 2;  // both act on the same draws: the compute cull lever has them
  if (!want || !s.cull || lever) {
    if (want && lever && s.stereoWhy != "lever") s.stereoWhy = "lever", Log("stereo terrain: NOT running: [D3D] ComputeCull=%d has its draws", g_cfg.computeCull);
    StereoStop(!want ? "key" : lever ? "the compute cull lever is on" : "the observer is not in");
    if (!want) s.stereoWhy.clear();
    return;
  }
  if (spst::g_on.load()) {
    if (spst::g_dead.load()) return StereoStop("a fault or a refused vendor call: off for this session");
    if (now - s.stereoLast < 10000) return;
    const uint64_t f = perfgov::g_frames.load();
    Log("%s", spst::Line(static_cast<double>(f - s.stereoFrames)).c_str());
    s.stereoLast = now, s.stereoFrames = f;
    return;
  }
  const std::string why = g_cfg.focusTwin || g_cfg.threeViews ? "FocusTwin or ThreeViews changes the periphery views" : spst::Start(ccull::g_dev);
  if (!why.empty()) {
    if (why != s.stereoWhy) Log("stereo terrain: NOT running: %s", why.c_str());
    s.stereoWhy = why;
    return;
  }
  s.stereoLast = now, s.stereoFrames = perfgov::g_frames.load(), s.stereoWhy.clear();
  Log("stereo terrain: ON, TIMING ONLY: the right eye's picture is WRONG while it runs ([D3D] StereoTerrain=0 ends it)");
}

// ---------------------------------------------------------------------------
// G6 terrain phases (want: the lines; forBudget: the frame budget's terrain update read, same hook)
// ---------------------------------------------------------------------------
void PhasesOnLine() {
  Log("terrain phases: on (every %d s; DCS's own ED_get_time phase fields read after ITerrainGraphicsImpl4 slot 2, not timed by us)",
      g_cfg.diagTerrainPhasesSec);
}
void PhasesTick(bool want, bool forBudget = false) {
  State& s = g_s;
  const ULONGLONG now = GetTickCount64();
  if (!want && !forBudget) {
    if (s.phases) {
      tphase::Uninstall();
      s.phases = false;
      Log(s.phasesLines ? "terrain phases: off" : "frame budget: terrain update read off");
    }
    s.phasesWhy.clear();
    return;
  }
  if (!s.phases) {
    if (now < s.phasesRetry) return;
    const std::string why = tphase::Install();
    if (!why.empty()) {
      if (why != s.phasesWhy)
        Log("%s: not installed: %s (retried every 10 s)", want ? "terrain phases" : "frame budget: terrain update read",
            why.c_str());
      s.phasesWhy = why;
      s.phasesRetry = now + 10000;
      return;
    }
    s.phases = true;
    s.phasesLines = want;
    s.phasesLast = now;
    if (want)
      PhasesOnLine();
    else
      Log("frame budget: terrain update read on (DCS's own total after ITerrainGraphicsImpl4 slot 2, the G6 hook; not "
          "timed by us)");
    return;
  }
  if (want != s.phasesLines) {  // the lines start (a fresh window) or stop; the hook stays for the other user
    std::vector<std::string> names;
    tphase::Take(&names);
    s.phasesLines = want;
    s.phasesLast = now;
    if (want)
      PhasesOnLine();
    else
      Log("terrain phases: off (the hook stays for the frame budget)");
    return;
  }
  if (!want) return;
  if (now - s.phasesLast < static_cast<ULONGLONG>(g_cfg.diagTerrainPhasesSec) * 1000) return;
  std::vector<std::string> names;
  const tphase::Acc a = tphase::Take(&names);
  for (const std::string& l : tphase::FormatLines(a, (now - s.phasesLast) / 1000.0, names)) Log("%s", l.c_str());
  s.phasesLast = now;
}

// ---------------------------------------------------------------------------
// T2 frame budget ([Log] FrameBudget; the line is written by BudgetPerfTail, after each perf line)
// ---------------------------------------------------------------------------
void BudgetStart() {
  State& s = g_s;
  // DCS's xrEndFrame wrapper: gpu_pass_timing.h's hook, held while the budget runs (as the black box holds it).
  if (!gpt::g_xrSlot) {
    s.budgetXr = gpt::InstallXr();
    if (s.budgetXr) gpt::g_xrHold.fetch_add(1);
  } else {
    gpt::g_xrHold.fetch_add(1);
    s.budgetXr = true;
  }
  // Culling: Visualizer's import of collectRenderablesAggregated (the suite's timeline hook), second observer.
  s.budgetCull = ctiming::HookAggregatedImport();
  if (s.budgetCull) ctiming::g_aggBudget.store(&fbud::OnCull);
  fbud::g_xrOk = s.budgetXr;
  fbud::g_cullOk = s.budgetCull;
  fbud::FrameRec r;
  while (fbud::g_frames.Pop(&r)) {
  }
  fbud::g_tupdNs = 0;
  fbud::g_tupdN = 0;
  s.budgetDrop0 = fbud::g_frames.dropped.load();
  s.budgetWin = fbud::Window{};
  s.budgetWinStart = GetTickCount64();
  s.budgetOver = 0;
  s.budgetLines = 0;
  fbud::g_gen.fetch_add(1);
  fbud::g_on = true;
  dpass::g_users.fetch_or(dpass::kUserBudget);
  s.budget = true;
  Log("frame budget: on (a line after each perf line; xrEndFrame %s, culling %s; terrain update from DCS's own timer "
      "once the G6 hook is in; self-cost guard %d us/frame%s; tsc %.1f MHz)",
      s.budgetXr ? "hooked" : "not hooked (its time and the time before culling: unattr)",
      s.budgetCull ? "hooked" : "not hooked (the time after xrEndFrame: unattr)", g_cfg.frameBudgetMaxUs,
      g_cfg.frameBudgetMaxUs > 0 ? "" : " (off)", g_tscHz / 1e6);
}

void BudgetStop(const char* why, bool shutdown) {
  State& s = g_s;
  if (!s.budget) return;
  fbud::g_on = false;
  dpass::g_users.fetch_and(~dpass::kUserBudget);
  ctiming::g_aggBudget.store(nullptr);
  if (s.budgetCull) {
    if (!shutdown) ctiming::UnhookAggregatedImport();  // kept when the suite's timeline installed it
    s.budgetCull = false;
  }
  if (s.budgetXr) {
    gpt::g_xrHold.fetch_sub(1);
    if (!gpt::g_sessDev && !shutdown) gpt::UninstallXr();
    s.budgetXr = false;
  }
  fbud::g_xrOk = false;
  fbud::g_cullOk = false;
  s.budget = false;
  Log("frame budget: off (%s)", why);
}

void BudgetDrain() {
  State& s = g_s;
  fbud::FrameRec r;
  while (fbud::g_frames.Pop(&r)) fbud::AddFrame(s.budgetWin, r, g_tscHz);
}

// Worker, once a second (TickDiag).
void BudgetTick(bool want) {
  State& s = g_s;
  if (!want) {
    s.budgetTripped = false;  // FrameBudget 0 re-arms the guard
    if (s.budget) BudgetStop("FrameBudget=0", false);
    return;
  }
  if (s.budgetTripped) return;
  if (!s.budget) {
    if (s.hooked) BudgetStart();
    return;
  }
  BudgetDrain();
}

}  // namespace diagw

// perf_mon.h's PerfLine, right after the perf line (worker): the window since the last line, its line, the guard.
void BudgetPerfTail(double dcsPct, double allPct, double fps) {
  using namespace diagw;
  State& s = g_s;
  if (!s.budget) return;
  BudgetDrain();
  const ULONGLONG now = GetTickCount64();
  s.budgetWin.sec = (now - s.budgetWinStart) / 1000.0;
  const uint64_t d = fbud::g_frames.dropped.load();
  s.budgetWin.dropped = d - s.budgetDrop0;
  s.budgetDrop0 = d;
  s.budgetWin.tupdMs = fbud::g_tupdNs.exchange(0) / 1e6;
  s.budgetWin.tupdN = fbud::g_tupdN.exchange(0);
  const fbud::Window w = s.budgetWin;
  s.budgetWin = fbud::Window{};
  s.budgetWinStart = now;
  if (!w.frames) return;
  fbud::Gpu g;
  g.dcsPct = dcsPct;
  g.allPct = allPct;
  g.fps = fps;
  fbud::Hooks h;
  h.xr = s.budgetXr;
  h.cull = s.budgetCull;
  h.tupd = s.phases;
  Log("%s", fbud::FormatLine(w, g, h).c_str());
  const double selfUs = w.selfUs / static_cast<double>(w.frames);
  if (fbud::GuardTrips(selfUs, g_cfg.frameBudgetMaxUs, &s.budgetOver, ++s.budgetLines == 1)) {
    char why[200];
    snprintf(why, sizeof(why),
             "self cost %.1f us/frame above [Log] FrameBudgetMaxUs=%d in two lines in a row; FrameBudget 0 then 1 turns "
             "it on again",
             selfUs, g_cfg.frameBudgetMaxUs);
    s.budgetTripped = true;
    BudgetStop(why, false);
  }
}

namespace diagw {

// ---------------------------------------------------------------------------
// G8b frame marks
// ---------------------------------------------------------------------------
void MarksDrain() {
  State& s = g_s;
  fmark::Mark m;
  while (fmark::g_ring.Pop(&m))
    if (s.tsv) fputs(fmark::TsvRow(m).c_str(), s.tsv);
  if (s.tsv) fflush(s.tsv);
}
void MarksTick(int mode) {
  State& s = g_s;
  if (mode == s.marks) {
    if (mode >= 2) MarksDrain();
    return;
  }
  if (mode && !fmark::g_registered) {
    fmark::g_registered = fmarkp::Register();
    if (!fmark::g_registered) {
      Log("frame marks: ETW provider registration failed; off");
      s.marks = mode;  // not retried until the key changes
      return;
    }
  }
  if (mode >= 2 && !s.tsv) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[80];
    swprintf_s(name, L"frame_marks_%04d%02d%02d_%02d%02d%02d.tsv", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
               st.wSecond);
    s.tsv = _wfsopen((g_dir + name).c_str(), L"w", _SH_DENYWR);
    if (s.tsv) {
      fprintf(s.tsv, "# frame marks tsc_mhz=%.3f qpc_hz=%.0f\n", g_tscHz / 1e6, 1e6 / g_qpcToUs);
      fputs(fmark::TsvHeader().c_str(), s.tsv);
    }
  }
  fmark::g_mode = mode;
  if (mode)
    dpass::g_users.fetch_or(dpass::kUserMarks);
  else
    dpass::g_users.fetch_and(~dpass::kUserMarks);
  if (mode < 2 && s.tsv) {
    MarksDrain();
    fclose(s.tsv), s.tsv = nullptr;
  }
  Log("frame marks: %s (ETW provider DcsControl.FrameMarks {240b7ddd-fe12-54c8-6a47-c62e9ff90c7f}%s)",
      mode ? "on" : "off", mode >= 2 ? ", frame_marks_<time>.tsv next to the log" : "");
  s.marks = mode;
}

}  // namespace diagw

// Worker, once a second.
void TickDiag(bool po) {
  using namespace diagw;
  State& s = g_s;
  if (!s.firstFrameTick && perfgov::g_frames.load() > 0) s.firstFrameTick = GetTickCount64();
  const bool ready = !po && s.firstFrameTick && GetTickCount64() - s.firstFrameTick >= kStartDelayMs;
  const bool wantBox = ready && g_cfg.diagBlackBox != 0;
  const bool wantItems = ready && g_cfg.diagTerrainItems != 0;
  const bool wantPhases = ready && g_cfg.diagTerrainPhases != 0;
  const int wantMarks = ready ? g_cfg.diagFrameMarks : 0;
  const bool wantBudget = ready && g_cfg.frameBudget != 0;
  const bool wantOwn = ready && g_cfg.ownCensusOn && !g_engineOff.load() && !g_benchRunningFlag.load();  // [OwnCensus] On (terrain_own.h)
  const bool wantHold = ready && g_cfg.tholdOn && !g_engineOff.load() && !g_benchRunningFlag.load();  // [TerrainHold] On (terrain_hold.h)
  if ((wantBox || wantItems || wantMarks || wantOwn || wantHold || (wantBudget && !s.budgetTripped)) && !s.hooked) Hook(true);
  if (wantBox && !s.box && s.hooked) BoxStart(g_cfg.diagBlackBoxGpuEvery);
  if (s.box && (!wantBox || bbox::g_gpuEvery.load() != g_cfg.diagBlackBoxGpuEvery))
    BoxStop(wantBox ? "BlackBoxGpuEvery changed" : "BlackBox=0", false);
  if (s.box) BoxDrain(g_cfg.diagBlackBoxSec);
  BudgetTick(wantBudget);  // its line comes with the perf line (BudgetPerfTail)
  if (s.hooked || !wantMarks) MarksTick(s.hooked ? wantMarks : 0);
  ItemsTick(wantItems && s.hooked);
  const bool wantVert = ready && g_cfg.diagVertItems && !g_engineOff.load();  // [Diag] VertItems (vert_items.h)
  if (wantVert && !s.hooked) Hook(true);
  vitem::Tick(wantVert && s.hooked, g_cfg.diagVertItemsSec, g_tscHz);
  TreeTick(ready && g_cfg.treeCull != 0 && !g_engineOff.load());
  const bool stereo = ready && g_cfg.stereoTerrain != 0 && !g_engineOff.load();
  if (!stereo) StereoTick(false);  // before the observer it rides on goes
  CullTick(ready && (g_cfg.computeCull != 0 || stereo) && !g_engineOff.load());
  if (stereo) StereoTick(true);
  PhasesTick(wantPhases, s.budget);
  town::Keys ok;
  ok.on = wantOwn && !s.items;
  ok.logSec = g_cfg.ownCensusLogSec, ok.block = g_cfg.ownCensusBlock;
  town::Tick(ok, s.hooked, g_tscHz);
  thold::Keys hk;
  hk.on = wantHold && !s.items;
  hk.sample = g_cfg.tholdSample, hk.logSec = g_cfg.tholdLogSec, hk.block = g_cfg.tholdBlock;
  thold::Tick(hk, s.hooked, g_tscHz);
  if (!s.box && !s.items && !s.marks && !s.contract && !s.budget && !wantOwn && !town::Wanted() && !wantHold && !thold::Wanted() && !wantVert && s.hooked) Hook(false);
}

// Payload stop (exports.inc, before gpt::Shutdown): every [Diag] hook out, render thread drained, objects released.
void ShutdownDiag() {
  using namespace diagw;
  State& s = g_s;
  dpass::g_users = 0;
  fmark::g_mode = 0;
  Hook(false);
  if ((s.items || titem::g_leaving) && !titem::Uninstall(2000)) Log("terrain items: a hook did not leave; its state is kept");
  s.items = false;
  vitem::Tick(false, 10, g_tscHz);
  if (vitem::g_leaving && !vitem::Uninstall(2000)) Log("vert items: a hook did not leave; its state is kept");
  if (s.tree) tcull::Stop(), s.tree = false;
  StereoStop("payload stop");
  diagw::CullStop("payload stop");
  if (s.phases) tphase::Uninstall(), s.phases = false;
  BoxStop("payload stop", true);
  BudgetStop("payload stop", true);
  Sleep(20);
  if (s.tsv) {
    MarksDrain();
    fclose(s.tsv), s.tsv = nullptr;
  }
  if (fmark::g_registered) fmarkp::Unregister(), fmark::g_registered = false;
  s.marks = 0;
}
