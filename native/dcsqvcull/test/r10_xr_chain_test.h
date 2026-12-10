// r10 (2026-12-10): the d3d11 submission thread's OpenXR section wrapper and our own OpenXR dispatch hooks give one
// chain in either install order (d3d11_submit_xr.h). Flight 20261210-0810 cum_ramp (and smoke 20261209-0932): the
// cockpit mask hooked xrEndFrame after the wrapper, in front of it, and XrStillOurs killed the submission thread.
// On ftltest's fake dispatch table (a fake runtime behind it), for each order (hook then wrapper, wrapper then hook):
//   chain     the entry holds the wrapper, the wrapper calls our hook, our hook calls the runtime; one call through the
//             entry passes each once; XrStillOurs holds; the two orders leave the same chain
//   mask      the cockpit mask's xrEndFrame hook: CheckXrSlots does not see its slot as lost; UninstallXr takes it out
//             (from behind the wrapper or from the slot) and the wrapper calls the runtime again
//   timeline  FrameTimeline's four hooks (33..35 wrapped, 36 not), and FrameTimeline behind the cockpit mask behind the
//             wrapper (R93 in both orders): HooksIntact, every call reaches the runtime once, Stop unlinks
//   unhook    either side leaving first leaves a working chain (the wrapper's uninstall writes our hook back; our
//             unhook then writes the runtime back)
//   kill      what still kills: a foreign module in the entry (the reason names it); the pre-r10 install (a plain
//             HookSlot after the wrapper) is caught as before
//   order     the install-order lines: the wrapper's names our hook it found (order A), HookXr's says it chained
//             behind the wrapper (order B)
#pragma once

namespace r10xr {

using namespace ftltest;
namespace cmask = fixdepth::cmask;

std::atomic<int> g_aCalls{0};
void* g_aOrig = nullptr;
int32_t __stdcall HookA(uint64_t s, const ftl::FrameEndInfo* i) {
  ++g_aCalls;
  return reinterpret_cast<ftl::EndFn>(g_aOrig)(s, i);
}

uint64_t WrapCalls() { return d3dsub::g_stats.frames.load(); }   // XrWrap<35> counts each pass (AfterEndFrame)

void ResetWrap() {
  d3dsubw::UninstallXr();
  for (auto& n : d3dsubw::g_xrNext) n.store(nullptr);
  for (auto& m : d3dsubw::g_xrMine) m = nullptr;
  d3dsubw::g_ownN = 0;
  d3dsubw::g_lostText[0] = 0;
  d3dsubw::g_orderLine[0] = 0;
  d3dsubw::g_orderPending = false;
}

// One xrEndFrame through the entry: wrapper / hook / runtime passes.
struct Pass {
  uint64_t wrap;
  int hook, rt;
};
Pass EndOnce(std::atomic<int>& hookCalls) {
  const uint64_t w0 = WrapCalls();
  const int h0 = hookCalls.load(), r0 = g_rt.ends;
  CallEnd(1);
  return Pass{WrapCalls() - w0, hookCalls.load() - h0, g_rt.ends - r0};
}

void Chain() {
  void** const t = g_fakeDisp;
  void** const slot = &t[ftl::kSlotEnd];
  void* const hook = reinterpret_cast<void*>(&HookA);
  void* const wrap = d3dsubw::XrWrapper(ftl::kSlotEnd);
  void* chainA[3] = {}, *chainB[3] = {};
  for (int order = 0; order < 2; ++order) {
    ResetFake();
    ResetWrap();
    void* const rt = t[ftl::kSlotEnd];
    bool via = false;
    bool hooked = false;
    if (order == 0) {  // A: our hook first (as the cockpit mask before DCS's first draw), then the wrapper
      g_aOrig = d3dsubw::OriginalFor(slot);
      hooked = d3dsubw::HookXr(slot, hook, &g_aOrig, &via, "test hook");
      d3dsubw::InstallXrOn(t);
    } else {           // B: the wrapper first, then our hook (the flight's order)
      d3dsubw::InstallXrOn(t);
      g_aOrig = d3dsubw::OriginalFor(slot);
      hooked = d3dsubw::HookXr(slot, hook, &g_aOrig, &via, "test hook");
    }
    const Pass p = EndOnce(g_aCalls);
    const char* lost = nullptr;
    const bool ours = d3dsubw::XrStillOurs(&lost);
    void** c = order == 0 ? chainA : chainB;
    c[0] = *slot;
    c[1] = d3dsubw::g_xrNext[ftl::kSlotEnd].load();
    c[2] = g_aOrig;
    const std::string line = d3dsubw::g_orderLine;
    printf("     (r10 order %c: entry %s, wrapper next %s, hook orig %s; one xrEndFrame: wrapper %llu, hook %d, runtime %d; "
           "hook via wrapper %d)\n",
           order == 0 ? 'A' : 'B', c[0] == wrap ? "wrapper" : "?", c[1] == hook ? "our hook" : "?",
           c[2] == rt ? "runtime" : "?", static_cast<unsigned long long>(p.wrap), p.hook, p.rt, via ? 1 : 0);
    Check(hooked && c[0] == wrap && c[1] == hook && c[2] == rt && p.wrap == 1 && p.hook == 1 && p.rt == 1 && ours &&
              d3dsubw::Reaches(slot, hook) && via == (order == 1),
          order == 0 ? "r10 order A (our hook, then the wrapper): wrapper -> our hook -> runtime, each passed once, the "
                       "wrapper still ours"
                     : "r10 order B (the wrapper, then our hook): our hook chains behind the wrapper (not in front): "
                       "wrapper -> our hook -> runtime, each passed once, XrStillOurs holds (the flight's kill gone)");
    Check(order == 1 || (line.find("entry 35 xrEndFrame <- test hook") != std::string::npos &&
                         d3dsubw::g_orderPending.load()),
          "r10 order A: the wrapper's install-order line names our hook it found in the entry (kept behind it)");
    Check(order == 0 || line.find("none of its entries held our own hooks") != std::string::npos,
          "r10 order B: the wrapper's install-order line says it came first");
    // Unhook in each order: our hook first (the wrapper then calls the runtime), or the wrapper first (it writes our
    // hook back into the entry; our unhook then writes the runtime back).
    if (order == 0) {
      d3dsubw::UnhookXr(slot, hook, g_aOrig, via);
      const Pass q = EndOnce(g_aCalls);
      const bool ok = *slot == wrap && d3dsubw::g_xrNext[ftl::kSlotEnd].load() == rt && q.wrap == 1 && q.hook == 0 &&
                      q.rt == 1 && d3dsubw::XrStillOurs();
      d3dsubw::UninstallXr();
      Check(ok && *slot == rt, "r10 unhook: our hook leaves from behind the wrapper (the wrapper calls the runtime, "
                               "still ours); the wrapper's uninstall puts the runtime back");
    } else {
      d3dsubw::UninstallXr();
      const bool back = *slot == hook;
      const Pass q = EndOnce(g_aCalls);
      d3dsubw::UnhookXr(slot, hook, g_aOrig, via);
      Check(back && q.wrap == 0 && q.hook == 1 && q.rt == 1 && *slot == rt,
            "r10 unhook: the wrapper leaving first writes our hook back (it still works); our unhook then writes the "
            "runtime back");
    }
  }
  Check(chainA[0] == chainB[0] && chainA[1] == chainB[1] && chainA[2] == chainB[2],
        "r10: both install orders give the same chain (entry, the wrapper's next, our hook's original)");

  // What still kills: another module in the entry (named), and the pre-r10 install (a plain HookSlot in front).
  ResetFake();
  ResetWrap();
  d3dsubw::InstallXrOn(t);
  void* const foreign = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Sleep"));
  void* const saved = *slot;
  *slot = foreign;  // never called: XrStillOurs only reads the entry
  const char* why = nullptr;
  const bool keptForeign = d3dsubw::XrStillOurs(&why);
  const std::string whyS = why ? why : "";
  std::string lower = whyS;
  for (char& ch : lower) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
  *slot = saved;
  printf("     (r10 foreign entry: \"%s\")\n", whyS.c_str());
  Check(!keptForeign && whyS.find("no longer the section wrapper (entry 35 xrEndFrame: replaced by") != std::string::npos &&
            lower.find("kernel") != std::string::npos,
        "r10 kill: a foreign module in a wrapped entry still kills; the reason names the entry and the module");
  d3dsubw::g_lostText[0] = 0;
  g_aOrig = SlotOriginal(slot);  // pre-r10: the mask's SlotOriginal + HookSlot, blind to the wrapper
  HookSlot(slot, hook, nullptr);
  const bool keptLegacy = d3dsubw::XrStillOurs(&why);
  const std::string legacy = why ? why : "";
  *slot = saved;
  Check(!keptLegacy && legacy.find("taken by this payload's own hook (it skipped HookXr)") != std::string::npos,
        "r10 kill: the pre-r10 install (a plain HookSlot in front of the wrapper, the flight's race) is still caught, "
        "named as our own hook that skipped HookXr");
  ResetWrap();
  ResetFake();
}

// The cockpit mask's xrEndFrame hook in both orders: HookXr as its InstallXr does, CheckXrSlots, UninstallXr.
void Mask() {
  void** const t = g_fakeDisp;
  void** const slot = &t[ftl::kSlotEnd];
  void* const maskEnd = reinterpret_cast<void*>(&cmask::H_EndFrame);
  for (int order = 0; order < 2; ++order) {
    ResetFake();
    ResetWrap();
    void* const rt = t[ftl::kSlotEnd];
    auto maskInstall = [&] {
      void* orig = d3dsubw::OriginalFor(slot);
      cmask::g_xeOrig = reinterpret_cast<cmask::XrEndFn>(orig);
      const bool ok = d3dsubw::HookXr(slot, maskEnd, &orig, &cmask::g_xeViaWrap, "cockpit mask xrEndFrame");
      cmask::g_xeOrig = reinterpret_cast<cmask::XrEndFn>(orig);
      cmask::g_xeSlot = slot;
      cmask::g_xeOn = true;
      cmask::g_xrHooked = true;
      return ok;
    };
    bool ok = false;
    if (order == 0) {
      ok = maskInstall();
      d3dsubw::InstallXrOn(t);
    } else {
      d3dsubw::InstallXrOn(t);
      ok = maskInstall();
    }
    const uint64_t xe0 = cmask::g_xeCalls.load(), w0 = WrapCalls();
    const int r0 = g_rt.ends;
    std::thread([] { CallEnd(1); }).join();  // off this thread: H_EndFrame marks its caller as a frame thread (R93)
    const uint64_t xe = cmask::g_xeCalls.load() - xe0, w = WrapCalls() - w0;
    const int r = g_rt.ends - r0;
    cmask::CheckXrSlots();
    const bool kept = !cmask::g_xeLost.load() && cmask::g_xrHooked.load();
    const bool ours = d3dsubw::XrStillOurs();
    cmask::UninstallXr();
    const bool out = *slot == d3dsubw::XrWrapper(ftl::kSlotEnd) && d3dsubw::g_xrNext[ftl::kSlotEnd].load() == rt &&
                     !cmask::g_xeSlot && d3dsubw::XrStillOurs();
    Check(ok && xe == 1 && w == 1 && r == 1 && kept && ours && out,
          order == 0 ? "r10 mask, order A: the wrapper over the cockpit mask's xrEndFrame hook: one pass each, "
                       "CheckXrSlots keeps the slot (no 'replaced by another hook'), XrStillOurs holds, UninstallXr "
                       "unchains it"
                     : "r10 mask, order B (the flight's): the cockpit mask's hook chains behind the wrapper: one pass "
                       "each, CheckXrSlots keeps the slot, XrStillOurs holds (no kill), UninstallXr unchains it");
    cmask::g_xeOrig = nullptr;
  }
  ResetWrap();
  ResetFake();
}

// FrameTimeline's hooks (33..36) in both orders, alone and behind the cockpit mask behind the wrapper.
void Timeline() {
  void** const t = g_fakeDisp;
  for (int withMask = 0; withMask < 2; ++withMask)
    for (int order = 0; order < 2; ++order) {
      ResetFake();
      ResetWrap();
      ftl::Stop(nullptr);
      void* const fWait = t[ftl::kSlotWait];
      void* const fBegin = t[ftl::kSlotBegin];
      void* const fEnd = t[ftl::kSlotEnd];
      void* const fLoc = t[ftl::kSlotLocate];
      void** const endSlot = &t[ftl::kSlotEnd];
      auto maskInstall = [&] {
        void* orig = d3dsubw::OriginalFor(endSlot);
        cmask::g_xeOrig = reinterpret_cast<cmask::XrEndFn>(orig);
        d3dsubw::HookXr(endSlot, reinterpret_cast<void*>(&cmask::H_EndFrame), &orig, &cmask::g_xeViaWrap, "cockpit mask");
        cmask::g_xeOrig = reinterpret_cast<cmask::XrEndFn>(orig);
        cmask::g_xeSlot = endSlot;
        cmask::g_xeOn = true;
        cmask::g_xrHooked = true;
      };
      bool installed = false;
      if (order == 0) {
        if (withMask) maskInstall();
        installed = ftl::InstallOn(t);
        d3dsubw::InstallXrOn(t);
      } else {
        d3dsubw::InstallXrOn(t);
        if (withMask) maskInstall();
        installed = ftl::InstallOn(t);
      }
      ftl::g_on = false;  // forward only (the recording is ftltest's)
      const bool intact = ftl::HooksIntact();
      const bool ours = d3dsubw::XrStillOurs();
      const bool chainedEnd = withMask ? ftl::g_chained[2] : ftl::g_armed[2];
      const int w0 = g_rt.waits, b0 = g_rt.begins, e0 = g_rt.ends, l0 = g_rt.locates;
      const uint64_t xe0 = cmask::g_xeCalls.load();
      std::thread([] {  // off this thread (R93: H_EndFrame marks its caller as a frame thread)
        FrameState s{};
        CallWait(&s);
        CallBegin();
        CallLocate(1);
        CallEnd(1);
      }).join();
      const bool once = g_rt.waits - w0 == 1 && g_rt.begins - b0 == 1 && g_rt.ends - e0 == 1 && g_rt.locates - l0 == 1 &&
                        cmask::g_xeCalls.load() - xe0 == (withMask ? 1u : 0u);
      cmask::CheckXrSlots();
      const bool maskKept = !withMask || !cmask::g_xeLost.load();
      ftl::Stop(nullptr);
      if (withMask) cmask::UninstallXr();
      const bool restored = d3dsubw::g_xrNext[ftl::kSlotWait].load() == fWait &&
                            d3dsubw::g_xrNext[ftl::kSlotBegin].load() == fBegin &&
                            d3dsubw::g_xrNext[ftl::kSlotEnd].load() == fEnd && t[ftl::kSlotLocate] == fLoc &&
                            d3dsubw::XrStillOurs();
      char what[260];
      snprintf(what, sizeof(what),
               "r10 timeline%s, order %c: FrameTimeline's hooks %s the section wrapper: intact, every call reaches the "
               "runtime once, XrStillOurs holds; Stop%s leaves the wrapper calling the runtime",
               withMask ? " behind the cockpit mask" : "", order == 0 ? 'A' : 'B',
               order == 0 ? "installed before" : "installed after (chained behind)",
               withMask ? " and the mask's uninstall" : "");
      Check(installed && intact && ours && chainedEnd && once && maskKept && restored, what);
      cmask::g_xeOrig = nullptr;
    }
  ResetWrap();
  ResetFake();
}

void Run() {
  Chain();
  Mask();
  Timeline();
}

}  // namespace r10xr
