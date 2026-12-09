// Offline tests for xr_chain.h and the submission thread's XrStillOurs (d3d11_submit_wire.h): our own hooks in front of the
// section wrapper on an OpenXR dispatch entry are not a loss of the wrapper.
//
// The live bug (trial-r9): the submit install wrapped Visualizer's xrEndFrame entry (35); later the cockpit mask export
// hooked the same entry in front of it (its original is the wrapper, so every call still reaches the wrapper). The tick
// asked "is entry 35 the wrapper?", got no, and killed the thread for the session ("an OpenXR dispatch entry is no
// longer the section wrapper"): with the export on (every FG profile) SubmitThread never ran. These tests build that
// order on a fake dispatch table (submit installed first, then the export, then FrameTimeline behind it / on 33..36
// directly) and ask XrStillOurs; the old equality test fails the first of them.
#pragma once

namespace xrchaintest {

namespace cmask = fixdepth::cmask;

int32_t __cdecl DummyXr(uint64_t, uint64_t, uint64_t, uint64_t) { return 0; }
int32_t __cdecl ForeignXr(uint64_t, uint64_t, uint64_t, uint64_t) { return 0; }

// What d3dsubw::InstallXr does on Visualizer's table, on a fake one.
void InstallWrapper(void** disp) {
  for (int k = 0; k < d3dsubw::kXrN; ++k) {
    const int i = d3dsubw::kXrIdx[k];
    if (!disp[i]) disp[i] = reinterpret_cast<void*>(&DummyXr);
    d3dsubw::g_xrNext[i] = disp[i];
    d3dsubw::g_xrMine[i] = d3dsubw::XrWrapper(i);
    disp[i] = d3dsubw::g_xrMine[i];
  }
  d3dsubw::g_xrDisp = disp;
}
void RemoveWrapper() {
  d3dsubw::g_xrDisp = nullptr;
  for (int i = 0; i < 64; ++i) d3dsubw::g_xrNext[i] = d3dsubw::g_xrMine[i] = nullptr;
}
// What the cockpit mask export's InstallXr leaves on entry 35 (its original is the entry's value: the wrapper).
void MaskInstall(void** disp) {
  cmask::g_xeOrig = reinterpret_cast<cmask::XrEndFn>(disp[35]);
  disp[35] = reinterpret_cast<void*>(&cmask::H_EndFrame);
  cmask::g_xeSlot = &disp[35];
  cmask::g_xeOn = false;   // its hook forwards without committing a frame
  cmask::ChainRegister();
}
void MaskRemove(void** disp) {
  xrchain::Unregister(reinterpret_cast<const void*>(&cmask::H_EndFrame));
  if (disp[35] == reinterpret_cast<void*>(&cmask::H_EndFrame)) disp[35] = reinterpret_cast<void*>(cmask::g_xeOrig);
  cmask::g_xeNext = nullptr;
  cmask::g_xeSlot = nullptr;
  cmask::g_xeOrig = nullptr;
}

void Pure() {
  void* a = nullptr;
  void* b = nullptr;
  void* target = reinterpret_cast<void*>(&DummyXr);
  void* h1 = reinterpret_cast<void*>(0x1000);
  void* h2 = reinterpret_cast<void*>(0x2000);
  void* h3 = reinterpret_cast<void*>(0x3000);
  b = target;
  a = h2;
  Check(xrchain::Reaches(target, target) && !xrchain::Reaches(h1, target) && !xrchain::Reaches(nullptr, target) &&
            !xrchain::Reaches(h1, nullptr),
        "xr chain: an entry is the target or it is not; an unregistered hook stops the walk");
  xrchain::Register(h1, &a);   // h1 -> h2 (not registered) -> ...
  Check(!xrchain::Reaches(h1, target), "xr chain: a hook behind an unregistered one is not reached");
  xrchain::Register(h2, &b);   // h2 -> target
  Check(xrchain::Reaches(h1, target) && xrchain::Reaches(h2, target), "xr chain: registered hooks lead to the target");
  b = h3;
  xrchain::Register(h3, &b);   // h3 -> h3 (a cycle): bounded
  Check(!xrchain::Reaches(h1, target), "xr chain: the next target is read on every walk; a cycle ends false");
  b = target;
  xrchain::Unregister(h2);
  Check(!xrchain::Reaches(h1, target), "xr chain: an unregistered hook no longer leads anywhere");
  // The depth bound: kMaxSteps registered hooks lead; one more does not.
  void* chain[xrchain::kMaxSteps + 3] = {};
  const void* hooks[xrchain::kMaxSteps + 3] = {};
  for (int i = 0; i < xrchain::kMaxSteps + 3; ++i) hooks[i] = reinterpret_cast<void*>(0x9000 + 16 * i);
  for (int i = 0; i < xrchain::kMaxSteps + 3; ++i) chain[i] = i + 1 < xrchain::kMaxSteps + 3 ? const_cast<void*>(hooks[i + 1]) : target;
  for (int i = 0; i < xrchain::kMaxSteps + 3; ++i) xrchain::Register(hooks[i], &chain[i]);
  Check(xrchain::Reaches(hooks[xrchain::kMaxSteps + 2], target) && !xrchain::Reaches(hooks[0], target),
        "xr chain: at most kMaxSteps hooks are followed");
  for (int i = 0; i < xrchain::kMaxSteps + 3; ++i) xrchain::Unregister(hooks[i]);
  xrchain::Unregister(h1);
  xrchain::Unregister(h3);
}

void Order() {
  using namespace ftltest;
  ResetFake();
  ftl::Stop(nullptr);
  void** const disp = g_fakeDisp;
  InstallWrapper(disp);
  void* const mine35 = d3dsubw::g_xrMine[35];
  Check(d3dsubw::XrStillOurs(), "xr chain: the wrapper alone on every entry is ours");

  // 1. The trial-r9 order: the export hooks entry 35 in front of the wrapper.
  MaskInstall(disp);
  const bool oldTestWouldKill = disp[35] != mine35;   // what the old equality test saw
  const uint64_t f0 = d3dsub::g_stats.frames.load();
  const int ends0 = g_rt.ends;
  CallEnd(1000);
  Check(oldTestWouldKill && d3dsubw::XrStillOurs() && g_rt.ends == ends0 + 1 && d3dsub::g_stats.frames.load() == f0 + 1,
        "xr chain: the cockpit mask's xrEndFrame hook in front of the wrapper is ours (the old equality test killed "
        "the thread here); the call still runs the wrapper and reaches the runtime");

  // 2. A foreign hook in front (nothing registered): the wrapper may be bypassed: not ours.
  void* const maskEnd = disp[35];
  disp[35] = reinterpret_cast<void*>(&ForeignXr);
  const bool foreign = !d3dsubw::XrStillOurs();
  disp[35] = maskEnd;
  Check(foreign && d3dsubw::XrStillOurs(), "xr chain: a hook that is not ours in front of the wrapper is still a loss");

  // 3. The export's hook gone (unregistered, slot not given back): its slot value is no longer a known hook.
  xrchain::Unregister(reinterpret_cast<const void*>(&cmask::H_EndFrame));
  const bool unreg = !d3dsubw::XrStillOurs();
  cmask::ChainRegister();
  Check(unreg && d3dsubw::XrStillOurs(), "xr chain: the export's registration is what makes its hook known");

  // 4. FrameTimeline behind the export (the export's chained observer), and on 33 / 34 over the wrapper.
  const bool installed = ftl::InstallOn(disp);
  const bool chained = installed && ftl::g_chained[2] && cmask::g_xeNext.load() != nullptr;
  const uint64_t f1 = d3dsub::g_stats.frames.load();
  const int ends1 = g_rt.ends;
  CallEnd(2000);
  Check(chained && ftl::g_armed[0] && ftl::g_armed[1] && disp[33] != d3dsubw::g_xrMine[33] &&
            disp[34] != d3dsubw::g_xrMine[34] && d3dsubw::XrStillOurs() && g_rt.ends == ends1 + 1 &&
            d3dsub::g_stats.frames.load() == f1 + 1,
        "xr chain: FrameTimeline's hooks on 33 / 34 and behind the export on 35 keep the wrapper at the end of every chain");
  ftl::Stop(nullptr);
  Check(d3dsubw::XrStillOurs() && disp[33] == d3dsubw::g_xrMine[33] && disp[34] == d3dsubw::g_xrMine[34],
        "xr chain: FrameTimeline stopped: its entries are the wrapper again");

  // 5. FrameTimeline on 35 directly (the export not there).
  MaskRemove(disp);
  const bool direct = ftl::InstallOn(disp) && ftl::g_armed[2] && disp[35] != mine35;
  const bool directOurs = d3dsubw::XrStillOurs();
  ftl::Stop(nullptr);
  Check(direct && directOurs && disp[35] == mine35 && d3dsubw::XrStillOurs(),
        "xr chain: FrameTimeline's own hook on 35 in front of the wrapper is ours; stopped, the wrapper is back");

  // 6. The export installed after FrameTimeline is not a case of this chain (it takes the entry's original through the
  //    loader registry); nothing to check offline beyond the above. Clean up.
  RemoveWrapper();
  cmask::UninstallXr();
  cmask::g_xeOrig = nullptr;
  ResetFake();
}

void Run() {
  Pure();
  Order();
}

}  // namespace xrchaintest
