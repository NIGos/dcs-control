// The xrEndFrame hook
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// The xrEndFrame hook (OpenXR dispatch slot 35, the table frame_start.h finds)
// ---------------------------------------------------------------------------

using XrEndFn = int32_t(__stdcall*)(void*, const void*);
constexpr int kXeSlot = 35;  // XrGeneratedDispatchTable: ... xrWaitFrame 33, xrBeginFrame 34, xrEndFrame 35
// Reached through Visualizer's xrEndFrame trampoline (mov r8, [rax+DISP]; mov rax, [r8+118h]), found and verified by
// content with the instance static (vis_xr.h, lever "cockpit mask xrEndFrame").
XrEndFn g_xeOrig = nullptr;  // kept after the unhook (a call in flight still forwards through it)
void** g_xeSlot = nullptr;
// R93: an observer chained behind this hook ([Perf] FrameTimeline's xrEndFrame hook, frame_timeline.h): when set, the
// hook forwards to it instead of g_xeOrig, and it calls g_xeOrig. The slot keeps one owner (this hook); the loader
// registry's one-true-original rule is untouched. Cleared by its owner (frame_timeline.h) and by UninstallXr.
std::atomic<XrEndFn> g_xeNext{nullptr};
std::atomic<bool> g_xeOn{false};

// XrFrameEndInfo: type (12) at 0, next at 8, displayTime at 16.
int64_t ReadDisplayTimeSeh(const void* info) {
  __try {
    if (!info || *static_cast<const int32_t*>(info) != 12) return 0;
    return *reinterpret_cast<const int64_t*>(static_cast<const uint8_t*>(info) + 16);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// R69: DCS's first XrCompositionLayerProjection (type 35) of the XrFrameEndInfo: its space and, per view (type 48,
// 96 bytes: pose at 16 = orientation x y z w, position x y z; fov at 44), the pose and FOV, views 0..3 in view order.
// XrFrameEndInfo: layerCount (u32) at 28, layers (pointer array) at 32. Projection layer: space at 24, viewCount
// (u32) at 32, views at 40. Never throws (SEH: nothing read).
bool ReadPosesSeh(const void* info, XrFrameInfo& o) {
  __try {
    const auto* b = static_cast<const uint8_t*>(info);
    if (!b || *reinterpret_cast<const int32_t*>(b) != 12) return false;
    const uint32_t n = *reinterpret_cast<const uint32_t*>(b + 28);
    const uint8_t* const* layers = *reinterpret_cast<const uint8_t* const* const*>(b + 32);
    if (!layers || n == 0 || n > 64) return false;
    for (uint32_t i = 0; i < n; ++i) {
      const uint8_t* l = layers[i];
      if (!l || *reinterpret_cast<const int32_t*>(l) != 35) continue;
      const uint32_t vc = *reinterpret_cast<const uint32_t*>(l + 32);
      const uint8_t* views = *reinterpret_cast<const uint8_t* const*>(l + 40);
      if (!views || vc == 0 || vc > 16) return false;
      o.space = *reinterpret_cast<const uint64_t*>(l + 24);
      o.viewCount = vc < 4 ? vc : 4;
      for (uint32_t v = 0; v < o.viewCount; ++v) {
        const uint8_t* pv = views + 96 * v;
        if (*reinterpret_cast<const int32_t*>(pv) != 48) {
          o.viewCount = v;
          break;
        }
        memcpy(o.q[v], pv + 16, 16);
        memcpy(o.p[v], pv + 32, 12);
        memcpy(o.fov[v], pv + 44, 16);
      }
      o.poses = o.viewCount > 0;
      return o.poses;
    }
    return false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    o = XrFrameInfo{};
    return false;
  }
}

void OnXrEndFrameSeh(int64_t dt, const XrFrameInfo* xr) {
  __try {
    OnXrEndFrame(dt, xr);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    LatchFault();  // R76 (HB-2)
  }
}

int32_t __stdcall H_EndFrame(void* session, const void* info) {
  qvalog::NoteFrameThread();  // R93: the render thread (main.cpp's async log: its lines never wait)
  g_xeBusy.fetch_add(1, std::memory_order_acq_rel);
  if (g_xeOn.load(std::memory_order_acquire)) {
    g_xeCalls++;
    if (GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed) && !fixdepth::g_fault.load()) {
      if (const fcttap::XrEndFn ct = fcttap::g_xrEnd.load(std::memory_order_relaxed)) ct(info);  // frame contract
      XrFrameInfo xr;
      xr.displayTime = ReadDisplayTimeSeh(info);
      if (g_f.depth || g_f.motion || g_f.sym || symtr::Helmet()) ReadPosesSeh(info, xr);
      OnXrEndFrameSeh(xr.displayTime, &xr);
    } else
      g_xeOffThread++;
  }
  const XrEndFn next = g_xeNext.load(std::memory_order_acquire);  // R93: FrameTimeline chained behind us
  const XrEndFn orig = next ? next : g_xeOrig;
  g_xeBusy.fetch_sub(1, std::memory_order_acq_rel);
  return orig(session, info);
}

// Config thread (install): DCS's OpenXR dispatch table through Visualizer's verified instance (vis_xr.h: the getter,
// the instance static and the xrEndFrame trampoline verified by content; the slot written only through its grant).
bool InstallXr() {
  if (g_xeSlot) return true;
  auto* vis = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Visualizer.dll"));
  if (!vis) {
    Log("cockpit mask: Visualizer.dll not loaded; frames committed late (no displayTime pairing)");
    return false;
  }
  std::string why;
  bool permanent = true;
  const resolve::Grant table = visxr::Dispatch(vis, visxr::kCockpitMask, &why, &permanent);
  if (!table.ok() && permanent) {
    Log("cockpit mask: Visualizer.dll is not an analysed build (%s); frames committed late (no displayTime pairing)",
        why.c_str());
    return false;
  }
  void** disp = reinterpret_cast<void**>(table.data());
  if (!table.ok() || !gpt::Readable(disp) || !gpt::Readable(&disp[kXeSlot])) {
    Log("cockpit mask: OpenXR dispatch table not found (no session yet?); retried");
    return false;
  }
  char where[200];
  void* orig = SlotOriginal(&disp[kXeSlot]);
  if (!orig || !gpt::ModRva(orig, where, sizeof(where))) {
    Log("cockpit mask: xrEndFrame dispatch entry is not in a loaded image; retried");
    return false;
  }
  g_xeOrig = reinterpret_cast<XrEndFn>(orig);
  const resolve::Grant slotGrant = visxr::Slot(table, kXeSlot);
  resolve::ledger::Register(slotGrant);
  // r11: written only through the slot's grant (update-robust)
  if (!resolve::ledger::HookSlot(slotGrant, reinterpret_cast<void*>(&H_EndFrame), nullptr)) {
    Log("cockpit mask: could not hook xrEndFrame");
    return false;
  }
  g_xeSlot = &disp[kXeSlot];
  g_xeOn = true;
  g_xrHooked = true;
  Log("cockpit mask: xrEndFrame hooked (-> %s): masks committed with DCS's displayTime", where);
  ctime::Install(vis, disp);  // R74a: xrLocateViews, the same table, its own trampoline verified (failure: no slotTime, logged)
  return true;
}

// R76: our hooks still in their dispatch slots. The loader registry keeps one true original per slot, so two hooks of
// one slot never chain: a feature that hooks it after us bypasses ours ([Perf] FrameTimeline did; it now waits while
// we own 35 / 36). Displaced: logged once, the stats say "not hooked", slot_time no longer advertised.
std::atomic<bool> g_xeLost{false};
void CheckXrSlots() {
  if (g_xeSlot && !g_xeLost.load() && !::xrhook::Holds(g_xeSlot, reinterpret_cast<void*>(&H_EndFrame))) {
    g_xeLost = true;
    g_xrHooked = false;
    Log("cockpit mask: the xrEndFrame dispatch slot was replaced by another hook: frames committed late (no "
        "displayTime pairing) until the export is reinstalled");
  }
  ctime::CheckSlot();
}

void UninstallXr() {
  ctime::Uninstall();  // R74a: first (drained, its slot back)
  g_xeOn = false;
  g_xeNext = nullptr;  // R93: a chained observer (FrameTimeline) re-arms on its own once the slot is free
  if (g_xeSlot) {
    // R76: put the original back only while the slot still holds our hook (else it is another feature's now).
    ::xrhook::Unhook(g_xeSlot, reinterpret_cast<void*>(&H_EndFrame), reinterpret_cast<void*>(g_xeOrig));
    g_xeSlot = nullptr;
  }
  g_xeLost = false;
  g_xrHooked = false;
  for (int i = 0; i < 200 && g_xeBusy.load(); ++i) Sleep(1);
}
