// [D3D] SubmitThread (default 0: nothing installed): the payload's side of the d3d11 submission thread
// (d3d11_submit.h; design and rig plan: artifacts/fable-audit-2026-12-07/D3D11-SUBMIT-DESIGN.md).
//
// Install (render thread, DCS's first DX11Renderer::draw, before anything of this payload hooks the context table):
// d3d11's shared IUnknown::Release detoured (deferred final releases), the OpenXR frame and swapchain calls wrapped as
// sections (Visualizer's dispatch table: 13 DestroySession, 24..31, 33..35), DXGI Present / Present1 / ResizeBuffers /
// ResizeBuffers1 sections, then the context's private table. Any step refused: the line says which, nothing is opened.
// The window opens at the return of an xrEndFrame on the thread that drew (the render thread), once NGX's evaluate is
// a section too (dlss_views.h EvalHook; the NGX core not loaded counts as ready, its later arrival unhooked kills).
// Kill (latched for the session; calls go straight to d3d11 through the same table): the key at 0, the engine kill
// switch, an OpenXR dispatch entry no longer ours, NGX's evaluate unhooked, or d3d11_submit.h's own doubts.
// Log: one line per [D3D] SubmitThreadLogSec (default 10 s): render-thread and worker CPU ms per frame, recorded calls,
// waits per frame by reason (drained slots by name), getters answered, read-backs, hazards, deferred releases; one
// line per kill. r10: after each period line a "d3d submit: handoffs:" line (LogHandoffs: drains and worker wakes per
// frame, the shadow groups read back most, why input binds went unknown, the kinds of Map that drained).
// Live (hot-reloaded, both default 0, measure only; both need SubmitThread=1):
//   [D3D] SubmitThreadPause=1: the window is closed at the render thread's next xrEndFrame return (ring drained, calls
//     go straight to d3d11 through the private table, nothing killed); =0 opens it again at the next one. Log lines:
//     "PAUSE REQUEST a -> b at qpc=<ticks>" (worker, when the key changed) and "SWITCH seq=<n> state=PAUSED|ENGAGED
//     qpc=<ticks> qpc_hz=<hz> frame=<n>" (the render thread's QPC taken right after the window changed state).
//   [D3D] MtLockBench=1: with the window closed the render thread times ID3D11Multithread Enter+Leave pairs at its frame
//     boundary (d3d11_submit.h MtProbe); one "mtlock probe:" line per log period.
namespace d3dsubw {

std::atomic<int> g_state{0};   // 0 idle, 1 capture armed, 2 installed, -1 refused (latched)
void** g_drawSlot = nullptr;
using DrawFn = void(__fastcall*)(void*, int, void*, int, int, int, int, const char*);
DrawFn g_drawOrig = nullptr;
std::atomic<bool> g_taken{false};
std::atomic<DWORD> g_renderTid{0};
dlssv::Detour g_relDetour{"d3d11 IUnknown::Release"};
std::atomic<bool> g_ready{false}, g_engagedLogged{false}, g_killLogged{false};
const char* g_refusal = nullptr;   // the install's refusal (logged by the worker)

// ---- OpenXR: Visualizer's dispatch table (frame_start.h's build table), entries chained in front of what is there.
// The wrapper's state (kXrIdx, g_xrDisp, g_xrNext, g_xrMine) and the chain helpers our own OpenXR hooks use (HookXr,
// ChainBehind, Reaches, UnhookXr) are in d3d11_submit_xr.h (r10, 2026-12-10): one chain whatever the install order.
using XrFn = int32_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);   // every wrapped call: <= 4 integer arguments

void AfterEndFrame();
template <int I>
int32_t __cdecl XrWrap(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
  d3dsub::SectionEnter(d3dsub::wXr);
  const int32_t r = reinterpret_cast<XrFn>(g_xrNext[I].load(std::memory_order_acquire))(a, b, c, d);
  d3dsub::SectionLeave();
  if (I == 35) AfterEndFrame();
  return r;
}
template <int... Is>
void* WrapFor(int i, std::integer_sequence<int, Is...>) {
  void* r = nullptr;
  ((i == Is ? (r = reinterpret_cast<void*>(&XrWrap<Is>), 0) : 0), ...);
  return r;
}
void* XrWrapper(int i) { return WrapFor(i, std::make_integer_sequence<int, 36>{}); }

// The wrapper's entries on disp (the caller proved the table). Entries that already hold one of our own hooks keep it
// behind the wrapper (its next); the install-order line says which (logged by the worker, Tick).
void InstallXrOn(void** disp) {
  XrLockGuard l;
  size_t n = 0;
  int own = 0;
  n += static_cast<size_t>(snprintf(g_orderLine + n, sizeof(g_orderLine) - n,
                                    "d3d submit: OpenXR install order: section wrapper on %d dispatch entries", kXrN));
  for (int k = 0; k < kXrN; ++k) {
    const int i = kXrIdx[k];
    g_xrNext[i].store(disp[i], std::memory_order_release);
    g_xrMine[i] = XrWrapper(i);
    for (int m = 0; m < g_ownN; ++m)
      if (g_own[m].slot == &disp[i] && g_own[m].hook == disp[i] && n < sizeof(g_orderLine)) {
        n += static_cast<size_t>(snprintf(g_orderLine + n, sizeof(g_orderLine) - n, "%s entry %d %s <- %s",
                                          own++ ? "," : "; installed after our own hooks (kept behind the wrapper):", i,
                                          XrEntryName(i), g_own[m].who));
        break;
      }
  }
  if (!own && n < sizeof(g_orderLine))
    snprintf(g_orderLine + n, sizeof(g_orderLine) - n,
             "; none of its entries held our own hooks (installed first: our later hooks chain behind it)");
  g_xrDisp = disp;  // before the entries: an unlocked Reaches() never sees the wrapper in an entry without its table
  for (int k = 0; k < kXrN; ++k) {
    const int i = kXrIdx[k];
    d3ds::WriteTablePointer(&disp[i], g_xrMine[i]);
  }
  g_orderPending = true;
}

bool InstallXr(const char** why) {
  auto* vis = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Visualizer.dll"));
  if (!vis) { *why = "Visualizer.dll not loaded (no OpenXR sections)"; return false; }
  // r11 (update-robust merge): the dispatch table through the content-gated resolver with frame start's proof (vis_xr.h
  // lever kFrameStart: the instance getter and static verified by content; the four OpenXR trampolines frame_start.h
  // hooks through - xrWaitFrame, xrBeginFrame, xrAcquire/WaitSwapchainImage - found and checked to reach the getter;
  // the dispatch field learnt from every trampoline). Before: fstart::VisBuildOf's PE-stamp column and kTramp's bytes,
  // the same four trampolines. The table and its layout are proven before any entry of it is written.
  std::string rwhy;
  bool permanent = true;
  const resolve::Grant table = visxr::Dispatch(vis, visxr::kFrameStart, &rwhy, &permanent);
  if (!table.ok()) {
    *why = permanent ? "Visualizer.dll is not an analysed build (no OpenXR sections; the resolver's line says why)"
                     : "OpenXR dispatch table not found";
    return false;
  }
  resolve::ledger::Register(table);  // the wrapper's entries (kXrIdx) lie inside it (visxr::kTableSlots)
  void** disp = reinterpret_cast<void**>(table.data());
  if (!disp || !gpt::Readable(disp) || !gpt::Readable(&disp[40])) { *why = "OpenXR dispatch table not found"; return false; }
  for (int k = 0; k < kXrN; ++k) {
    const int i = kXrIdx[k];
    if (!disp[i]) { *why = "an OpenXR dispatch entry is empty"; return false; }
  }
  InstallXrOn(disp);
  return true;
}

// Every wrapped entry still starts with the wrapper. r10: our own OpenXR hooks chain behind it (d3d11_submit_xr.h HookXr),
// so they never take an entry; what does is another module (or a hook of ours that skipped HookXr: named as such).
// *what: which entry and by whom (static text, the first loss).
char g_lostText[200] = {};
bool XrStillOurs(const char** what = nullptr) {
  void** const d = g_xrDisp;
  if (!d) return false;
  __try {
    for (int k = 0; k < kXrN; ++k) {
      const int i = kXrIdx[k];
      void* const cur = d[i];
      if (cur == g_xrMine[i]) continue;
      HMODULE m = nullptr, self = nullptr;
      GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(cur), &m);
      GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&XrWrapper), &self);
      char mod[MAX_PATH] = "no module";
      if (m) {
        char full[MAX_PATH] = {};
        if (GetModuleFileNameA(m, full, MAX_PATH)) {
          const char* b = strrchr(full, '\\');
          snprintf(mod, sizeof(mod), "%s", b ? b + 1 : full);
        }
      }
      if (!g_lostText[0])   // the first loss only: d3dsub::Kill keeps the first reason's pointer
        snprintf(g_lostText, sizeof(g_lostText),
               "an OpenXR dispatch entry is no longer the section wrapper (entry %d %s: %s %s)", i, XrEntryName(i),
               m && m == self ? "taken by this payload's own hook (it skipped HookXr) in" : "replaced by",
               mod);
      if (what) *what = g_lostText;
      return false;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    if (what) *what = "an OpenXR dispatch entry is no longer the section wrapper (the table is not readable)";
    return false;
  }
}
void UninstallXrLocked() {
  void** const d = g_xrDisp;
  if (!d) return;
  __try {
    for (int k = 0; k < kXrN; ++k) {
      const int i = kXrIdx[k];
      if (d[i] == g_xrMine[i]) d3ds::WriteTablePointer(&d[i], g_xrNext[i].load(std::memory_order_acquire));
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  g_xrDisp = nullptr;
}
void UninstallXr() {
  AcquireSRWLockExclusive(&g_xrLock);   // not a guard object: UninstallXrLocked uses __try
  UninstallXrLocked();
  ReleaseSRWLockExclusive(&g_xrLock);
}

// ---- DXGI swapchain (DX11Renderer+0x40)
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
PresentFn g_present = nullptr; Present1Fn g_present1 = nullptr; ResizeFn g_resize = nullptr; Resize1Fn g_resize1 = nullptr;
void** g_scSlots[4] = {};
HRESULT STDMETHODCALLTYPE H_Present(IDXGISwapChain* s, UINT a, UINT b) { d3dsub::Section sec(d3dsub::wPresent); return g_present(s, a, b); }
HRESULT STDMETHODCALLTYPE H_Present1(IDXGISwapChain1* s, UINT a, UINT b, const DXGI_PRESENT_PARAMETERS* p) {
  d3dsub::Section sec(d3dsub::wPresent); return g_present1(s, a, b, p);
}
HRESULT STDMETHODCALLTYPE H_Resize(IDXGISwapChain* s, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) {
  d3dsub::Section sec(d3dsub::wPresent); return g_resize(s, n, w, h, f, fl);
}
HRESULT STDMETHODCALLTYPE H_Resize1(IDXGISwapChain3* s, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* m, IUnknown* const* q) {
  d3dsub::Section sec(d3dsub::wPresent); return g_resize1(s, n, w, h, f, fl, m, q);
}
bool InstallPresent(void* renderer, const char** why) {
  void* sc = pdev::ReadPtrSeh(static_cast<uint8_t*>(renderer) + 0x40);
  if (!sc) return true;   // no swapchain: nothing presents
  IDXGISwapChain* s = nullptr;
  __try {
    if (FAILED(static_cast<IUnknown*>(sc)->QueryInterface(__uuidof(IDXGISwapChain), reinterpret_cast<void**>(&s))) || !s) s = nullptr;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    s = nullptr;
  }
  if (!s) { *why = "DX11Renderer+0x40 is not a DXGI swapchain"; return false; }
  void** vt = *reinterpret_cast<void***>(s);
  IDXGISwapChain3* s3 = nullptr;
  s->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&s3));
  void** vt3 = s3 ? *reinterpret_cast<void***>(s3) : nullptr;
  if (s3) s3->Release();
  s->Release();
  if (vt3 && vt3 != vt) { *why = "the swapchain's interfaces use different tables"; return false; }
  g_present = reinterpret_cast<PresentFn>(SlotOriginal(&vt[8]));
  g_resize = reinterpret_cast<ResizeFn>(SlotOriginal(&vt[13]));
  if (!HookSlot(&vt[8], reinterpret_cast<void*>(&H_Present), nullptr) || !HookSlot(&vt[13], reinterpret_cast<void*>(&H_Resize), nullptr)) {
    *why = "Present / ResizeBuffers not hooked";
    return false;
  }
  g_scSlots[0] = &vt[8]; g_scSlots[1] = &vt[13];
  if (vt3) {
    g_present1 = reinterpret_cast<Present1Fn>(SlotOriginal(&vt[22]));
    g_resize1 = reinterpret_cast<Resize1Fn>(SlotOriginal(&vt[39]));
    if (!HookSlot(&vt[22], reinterpret_cast<void*>(&H_Present1), nullptr) || !HookSlot(&vt[39], reinterpret_cast<void*>(&H_Resize1), nullptr)) {
      *why = "Present1 / ResizeBuffers1 not hooked";
      return false;
    }
    g_scSlots[2] = &vt[22]; g_scSlots[3] = &vt[39];
  }
  return true;
}
void UninstallPresent() {
  void* orig[4] = {reinterpret_cast<void*>(g_present), reinterpret_cast<void*>(g_resize), reinterpret_cast<void*>(g_present1), reinterpret_cast<void*>(g_resize1)};
  for (int i = 0; i < 4; ++i)
    if (g_scSlots[i]) { UnhookSlot(g_scSlots[i], orig[i]); g_scSlots[i] = nullptr; }
}

// ---- d3d11's shared Release
bool InstallRelease(ID3D11Device* dev, const char** why) {
  if (d3dsub::g_relOrig) return true;
  if (!d3dsub::FindRelease(dev, why)) return false;
  const int r = dlssv::InstallDetour(static_cast<uint8_t*>(d3dsub::g_relTarget), reinterpret_cast<void*>(&d3dsub::RelHook), &g_relDetour);
  if (r < 0) { *why = dlssv::DetourError(r); return false; }
  d3dsub::g_relOrig = reinterpret_cast<d3dsub::RefFn>(g_relDetour.tramp);
  return true;
}

// ---- capture (render thread, first DX11Renderer::draw)
void InstallAll(void* renderer, ID3D11DeviceContext* ctx) {
  const char* why = nullptr;
  ID3D11Device* dev = nullptr;
  ctx->GetDevice(&dev);
  bool ok = dev && InstallRelease(dev, &why);
  if (dev) dev->Release();
  if (ok) ok = InstallXr(&why);
  if (ok) ok = InstallPresent(renderer, &why);
  if (ok) ok = d3dsub::Install(ctx, &why);
  if (!ok) {
    UninstallXr();
    UninstallPresent();
    g_refusal = why ? why : "?";
    g_state = -1;
    return;
  }
  g_renderTid = GetCurrentThreadId();
  g_state = 2;
}

void __fastcall CaptureDraw(void* self, int a, void* b, int c, int d, int e, int f, const char* g) {
  if (!g_taken.exchange(true)) {
    ID3D11DeviceContext* ctx = pdev::CheckContextSeh(pdev::ReadPtrSeh(static_cast<uint8_t*>(self) + pdev::kRendererContext));
    if (ctx) InstallAll(self, ctx);
    else { g_refusal = "DX11Renderer+0x30 is not d3d11's immediate context"; g_state = -1; }
    if (g_drawSlot) UnhookSlot(g_drawSlot, reinterpret_cast<void*>(g_drawOrig));
  }
  g_drawOrig(self, a, b, c, d, e, f, g);
}

// Worker, at start (before any other install): the capture on DX11Renderer::draw. dx11backend not there yet: false
// (the worker retries each second while g_state is 0).
bool Arm(bool perceptionOnly, bool meter) {
  if (g_state.load() != 0) return g_state.load() > 0;
  if (perceptionOnly || meter) {
    g_refusal = perceptionOnly ? "PerceptionOnly (its device capture owns DX11Renderer::draw)" : "[D3D] Meter (its capture owns DX11Renderer::draw)";
    g_state = -1;
    return false;
  }
  HMODULE dx = GetModuleHandleW(L"dx11backend.dll");
  if (!dx) return false;
  auto** vtbl = reinterpret_cast<void**>(GetProcAddress(dx, pdev::kRendererVtbl));
  void* draw = reinterpret_cast<void*>(GetProcAddress(dx, pdev::kRendererDraw));
  if (!vtbl || !draw) { g_refusal = "DX11Renderer exports not found"; g_state = -1; return false; }
  void** slot = nullptr;
  for (int i = 0; i < 256 && !slot; ++i)
    if (SlotOriginal(&vtbl[i]) == draw) slot = &vtbl[i];
  if (!slot) { g_refusal = "draw not found in DX11Renderer's table"; g_state = -1; return false; }
  g_drawOrig = reinterpret_cast<DrawFn>(draw);
  g_drawSlot = slot;
  if (!HookSlot(slot, reinterpret_cast<void*>(&CaptureDraw), nullptr)) { g_refusal = "DX11Renderer::draw not hooked"; g_state = -1; return false; }
  g_state = 1;
  Log("d3d submit: [D3D] SubmitThread 1: waiting for DCS's first draw to take the context");
  return true;
}

// xrEndFrame's return on the render thread: open the window once everything is in place.
void AfterEndFrame() {
  d3dsub::Bump(d3dsub::g_stats.frames);
  if (d3dsub::Killed() || !d3dsub::Installed()) return;
  if (GetCurrentThreadId() != g_renderTid.load()) return;
  // The live pause ([D3D] SubmitThreadPause) and the lock probe ([D3D] MtLockBench) act here, on the render thread,
  // outside every section: End() drains the ring and closes the window, Begin() opens it again (once ready).
  d3dsub::TrySwitch(g_ready.load(std::memory_order_relaxed), d3dsub::g_stats.frames.load(std::memory_order_relaxed));
  if (d3dsub::g_mtBench.load(std::memory_order_relaxed) && !d3dsub::Active() &&
      (d3dsub::g_stats.frames.load(std::memory_order_relaxed) % d3dsub::kProbeEvery) == 0)
    d3dsub::MtProbe();
}

// ---- worker tick: key, kill inputs, readiness, log
const char* SlotName(int s, char* buf, size_t n) {
  switch (s) {
    case d3dsub::sMap: return "Map";
    case 15: return "Unmap";
    case d3dsub::sGetData: return "GetData";
    case d3dsub::sFlush: return "Flush";
    case 38: return "DrawAuto";
    case 49: return "CopyStructureCount";
    case 54: return "GenerateMips";
    case 55: return "SetResourceMinLOD";
    case 56: return "GetResourceMinLOD";
    case 57: return "ResolveSubresource";
    case 114: return "FinishCommandList";
    case 115: return "CopySubresourceRegion1";
    case 117: return "DiscardResource";
    case 118: return "DiscardView";
    case d3dsub::sSwapState: return "SwapDeviceContextState";
    case 132: return "ClearView";
    case 133: return "DiscardView1";
    case 147: return "Signal";
    case 148: return "Wait";
    case d3dsub::sUpdateSub: return "UpdateSubresource";
    case d3dsub::sUpdateSub1: return "UpdateSubresource1";
    default: snprintf(buf, n, "slot %d", s); return buf;
  }
}

uint64_t g_lastLog = 0;
d3dsub::Snap g_prev{};
uint64_t g_prevSlot[d3dsub::kSlots] = {};
uint32_t g_probePrev = 0;

// [D3D] MtLockBench: the probes taken since the last line (d3d11_submit.h MtProbe: cold = one Enter+Leave pair timed on
// its own at the render thread's frame boundary, hot = 1024 back to back; both minus the empty-timer cost). Probes
// run only while the window is closed (paused / not yet engaged), so the line says how many there were.
void LogProbe(uint64_t spanMs, double tscHz) {
  const uint32_t n = d3dsub::g_probeN.load(std::memory_order_acquire);
  const uint32_t fresh = n - g_probePrev;
  g_probePrev = n;
  if (!fresh || tscHz <= 0) {
    Log("d3d submit: mtlock probe: no probes in %.1f s (the window must be closed: SubmitThreadPause=1, or not yet engaged)",
        spanMs / 1000.0);
    return;
  }
  const uint32_t take = fresh < static_cast<uint32_t>(d3dsub::kProbeRing) ? fresh : static_cast<uint32_t>(d3dsub::kProbeRing);
  std::vector<uint32_t> med, mx, hot;
  for (uint32_t i = 0; i < take; ++i) {
    const uint32_t k = (n - 1 - i) % d3dsub::kProbeRing;
    med.push_back(d3dsub::g_probeMedian[k].load(std::memory_order_relaxed));
    mx.push_back(d3dsub::g_probeMax[k].load(std::memory_order_relaxed));
    hot.push_back(d3dsub::g_probeHot[k].load(std::memory_order_relaxed));
  }
  const double base = d3dsub::g_probeBase.load(std::memory_order_relaxed);
  auto pct = [&](std::vector<uint32_t>& v, int p) {
    std::sort(v.begin(), v.end());
    const double c = v[(v.size() - 1) * static_cast<size_t>(p) / 100];
    return (c > base ? c - base : 0.0) * 1e9 / tscHz;
  };
  const double coldMed = pct(med, 50), coldP90 = pct(med, 90), worst = pct(mx, 100), hotMed = pct(hot, 50);
  Log("d3d submit: mtlock probe: %u probes in %.1f s (window closed, d3d11's protection on): enter+leave pair, cold median %.1f ns "
      "(p90 of probe medians %.1f, slowest single pair %.1f), hot (1024 back to back) median %.1f ns; timer overhead %.1f ns removed; "
      "per protected call the lock costs about one pair",
      take, spanMs / 1000.0, coldMed, coldP90, worst, hotMed, base * 1e9 / tscHz);
}

// r10: the render thread's handoffs to the worker in the period, one line after the period line (only while the window
// was open for some of it): drains per frame (every producer wait but ring-full; target under 100), worker wakes (each
// a SetEvent, a kernel call), the four shadow groups read back most, why input binds went unknown, and the kinds of the
// Map calls that drained.
void LogHandoffs(const d3dsub::Snap& s, const d3dsub::Snap& p, double fr) {
  if (fr < 1 || s.recorded == p.recorded) return;
  uint64_t drains = 0;
  for (int i = 0; i < d3dsub::kWaitReasons; ++i)
    if (i != d3dsub::wForeign && i != d3dsub::wRingFull) drains += s.waits[i] - p.waits[i];
  char groups[260]; size_t gn = 0;
  bool used[d3dsub::kGroupN] = {};
  for (int k = 0; k < 4; ++k) {
    int best = -1; uint64_t bv = 0;
    for (int i = 0; i < d3dsub::kGroupN; ++i)
      if (!used[i] && s.resyncGroup[i] - p.resyncGroup[i] > bv) { bv = s.resyncGroup[i] - p.resyncGroup[i]; best = i; }
    if (best < 0) break;
    used[best] = true;
    char nb[40];
    gn += static_cast<size_t>(snprintf(groups + gn, sizeof(groups) - gn, "%s%s %.1f", gn ? ", " : "", d3dsub::GroupName(best, nb, sizeof nb), bv / fr));
    if (gn >= sizeof(groups)) gn = sizeof(groups) - 1;
  }
  if (!gn) snprintf(groups, sizeof(groups), "none");
  char maps[300]; size_t mn = 0;
  for (int i = 0; i < d3dsub::kMapKinds; ++i) {
    const uint64_t d = s.mapKind[i] - p.mapKind[i];
    if (!d) continue;
    mn += static_cast<size_t>(snprintf(maps + mn, sizeof(maps) - mn, "%s%s %.1f", mn ? ", " : "", d3dsub::kMapKindName[i], d / fr));
    if (mn >= sizeof(maps)) mn = sizeof(maps) - 1;
  }
  if (!mn) snprintf(maps, sizeof(maps), "none");
  Log("d3d submit: handoffs: drains %.1f/frame, worker wakes %.1f/frame; read back most: %s /frame; input binds made "
      "unknown: outputs unknown %.1f, tainted %.1f, overlap %.1f /frame; Map kinds drained: %s /frame",
      drains / fr, (s.wakes - p.wakes) / fr, groups, (s.inBlind - p.inBlind) / fr, (s.inTainted - p.inTainted) / fr,
      (s.inOverlap - p.inOverlap) / fr, maps);
}

void Tick(bool key, bool engineOff, int logSec, double tscHz, bool pause = false, bool mtBench = false) {
  const int st = g_state.load();
  if (st == -1 && g_refusal) {
    Log("d3d submit: not installed: %s; DCS runs as without it", g_refusal);
    g_refusal = nullptr;
  }
  if (st != 2) return;
  if (!key) d3dsub::Kill("[D3D] SubmitThread 0");
  if (engineOff) d3dsub::Kill("engine kill switch");
  if (g_orderPending.exchange(false)) Log("%s", g_orderLine);   // r10: the wrapper's install order (render thread wrote it)
  {
    const char* lost = nullptr;
    if (!XrStillOurs(&lost)) d3dsub::Kill(lost ? lost : "an OpenXR dispatch entry is no longer the section wrapper");
  }
  bool ngxOk = true;
  if (GetModuleHandleW(dlssv::kNgxCore)) {
    if (dlssv::life::g_evalState.load() == 0) dlssv::life::Install();
    ngxOk = dlssv::life::g_evalState.load() == 1;
    if (!ngxOk && d3dsub::Active()) d3dsub::Kill("NGX's evaluate is not hooked (no section around DLSS)");
  }
  g_ready = ngxOk && !d3dsub::Killed();
  // Live pause ([D3D] SubmitThreadPause): the request is the key's value, applied by the render thread at its next
  // xrEndFrame return (AfterEndFrame). A request line here (worker's QPC), one SWITCH line per applied change.
  if (d3dsub::PauseRequested() != pause) {
    d3dsub::SetPause(pause);
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    Log("d3d submit: PAUSE REQUEST %d -> %d at qpc=%lld (the render thread applies it at its next xrEndFrame return)",
        pause ? 0 : 1, pause ? 1 : 0, static_cast<long long>(q.QuadPart));
  }
  d3dsub::g_mtBench.store(mtBench, std::memory_order_relaxed);
  for (d3dsub::SwitchRec r; d3dsub::PopSwitch(&r);) {
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    Log("d3d submit: SWITCH seq=%u state=%s qpc=%lld qpc_hz=%lld frame=%llu (the render thread, at an xrEndFrame return)",
        r.seq, r.open ? "ENGAGED" : "PAUSED", static_cast<long long>(r.qpc), static_cast<long long>(qf.QuadPart),
        static_cast<unsigned long long>(r.frame));
  }
  if (const uint32_t dropped = d3dsub::g_swDropped.exchange(0)) Log("d3d submit: %u SWITCH records dropped (ring full)", dropped);
  if (d3dsub::Active() && !g_engagedLogged.exchange(true))
    Log("d3d submit: ENGAGED on the render thread (tid %lu): DCS's context calls are replayed by the submit worker (tid %lu)",
        static_cast<unsigned long>(d3dsub::g_producer.load()), static_cast<unsigned long>(d3dsub::g_workerTid));
  if ((d3dsub::Killed() || (d3dsub::KillRequested() && !d3dsub::Active())) && !g_killLogged.exchange(true)) {
    const char* w = d3dsub::g_killWhy.load();
    Log("d3d submit: KILLED: %s; every call goes straight to d3d11 for the rest of the session", w ? w : "?");
  }
  const uint64_t now = GetTickCount64();
  if (!logSec || now - g_lastLog < static_cast<uint64_t>(logSec) * 1000) return;
  const uint64_t span = g_lastLog ? now - g_lastLog : 0;
  g_lastLog = now;
  if (mtBench) LogProbe(span, tscHz);
  const d3dsub::Snap s = d3dsub::TakeSnap();
  const d3dsub::Snap p = g_prev;
  g_prev = s;
  uint64_t slot[d3dsub::kSlots];
  for (int i = 0; i < d3dsub::kSlots; ++i) slot[i] = d3dsub::g_stats.perSlotDrained[i].load();
  if (!span) { memcpy(g_prevSlot, slot, sizeof(slot)); return; }
  const double fr = static_cast<double>(s.frames - p.frames);
  if (fr < 1) { memcpy(g_prevSlot, slot, sizeof(slot)); return; }
  LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
  const double cyc2ms = tscHz > 0 ? 1000.0 / tscHz : 0;
  char waits[700]; size_t n = 0;
  double waitMs = 0;
  for (int i = 0; i < d3dsub::kWaitReasons; ++i) {
    const uint64_t dw = s.waits[i] - p.waits[i];
    waitMs += static_cast<double>(s.waitTicks[i] - p.waitTicks[i]) * 1000.0 / static_cast<double>(qf.QuadPart);
    if (dw) n += static_cast<size_t>(snprintf(waits + n, sizeof(waits) - n, "%s%s %.1f", n ? ", " : "", d3dsub::kWaitName[i], dw / fr));
    if (n >= sizeof(waits)) n = sizeof(waits) - 1;
  }
  if (!n) snprintf(waits, sizeof(waits), "none");
  // the four slots drained most (names from d3d_vtbl.c)
  char top[300]; size_t tn = 0;
  bool used[d3dsub::kSlots] = {};
  for (int k = 0; k < 4; ++k) {
    int best = -1; uint64_t bv = 0;
    for (int i = 0; i < d3dsub::kSlots; ++i)
      if (!used[i] && slot[i] - g_prevSlot[i] > bv) { bv = slot[i] - g_prevSlot[i]; best = i; }
    if (best < 0) break;
    used[best] = true;
    char nb[24];
    tn += static_cast<size_t>(snprintf(top + tn, sizeof(top) - tn, "%s%s %.1f", tn ? ", " : "", SlotName(best, nb, sizeof nb), bv / fr));
    if (tn >= sizeof(top)) tn = sizeof(top) - 1;
  }
  if (!tn) snprintf(top, sizeof(top), "none");
  memcpy(g_prevSlot, slot, sizeof(slot));
  Log("d3d submit: %.1f s, %.0f frames: render thread %.2f ms/frame (cpu), worker %.2f ms/frame (cpu); recorded %.0f/frame, "
      "replayed %.0f/frame; waits/frame: %s (%.3f ms/frame waiting); drained slots/frame: %s; getters from the shadow "
      "%.0f/frame, read-backs %.2f/frame; hazards exact %.1f, unknown %.2f /frame; releases deferred %.1f/frame (other "
      "threads %.1f); kills %llu; window %s",
      span / 1000.0, fr, (s.producerCycles - p.producerCycles) * cyc2ms / fr, (s.workerCycles - p.workerCycles) * cyc2ms / fr,
      (s.recorded - p.recorded) / fr, (s.replayed - p.replayed) / fr, waits, waitMs / fr, top, (s.getterHits - p.getterHits) / fr,
      (s.resyncs - p.resyncs) / fr, (s.hazardExact - p.hazardExact) / fr, (s.hazardUnknown - p.hazardUnknown) / fr,
      (s.deferred - p.deferred) / fr, (s.foreignDeferred - p.foreignDeferred) / fr, static_cast<unsigned long long>(s.kills),
      d3dsub::Active() ? "open" : "closed");
  LogHandoffs(s, p, fr);
}

// Payload stop: killed and closed (the render thread's next call drains; bounded wait), the worker ended, the
// sections and the Release detour out. The private tables stay under the context (pass-through from here on; a
// payload loaded after this one finds no d3d11 table in the context and logs its refusal: restart DCS to use it).
void Stop() {
  if (g_state.load() == 1 && g_drawSlot && !g_taken.exchange(true)) UnhookSlot(g_drawSlot, reinterpret_cast<void*>(g_drawOrig));
  if (g_state.load() != 2) return;
  d3dsub::Kill("payload stop");
  for (int i = 0; i < 200 && d3dsub::Active(); ++i) Sleep(5);
  if (d3dsub::Active()) {
    // Closing it from here could race a call the render thread is recording: left installed and latched killed (its
    // next call drains and closes it; this image is never unloaded, the sections stay in place until then).
    Log("d3d submit: the render thread did not close the window within 1 s at stop; left installed, killed (its next "
        "call closes it)");
    return;
  }
  // Closed and latched: every call goes through the private table straight to d3d11 (no queue, no shadow). The
  // table stays (see StopWorker); the worker ends, the sections and the Release detour go.
  d3dsub::StopWorker();
  UninstallXr();
  UninstallPresent();
  dlssv::Release(&g_relDetour);
  g_state = 0;
}

}  // namespace d3dsubw
