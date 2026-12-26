// research/ctx-table-guard: split_filter.h's context table guard on a real WARP immediate context, with d3d11's own
// table rewrites (a SwapDeviceContextState round trip, SetMultithreadProtected, the ClearState after them).
//  - [D3D] SplitFilter off: chain_fast.h's CSSetShader hook is back before the rewriting call returns (no worker
//    second), DCS's next bind reaches shader_fast.h's re-arm point, ExecuteCommandList goes through the split filter's
//    hook (the hot-air watch's count, fixation depth's listener), the status says "on";
//  - the filter on over the guard and off again with those levers on: its sites and setter hooks come and go, the
//    guard's three slots stay (an A/B of the filter measures the filter alone);
//  - a device proxy's wrapper (ProxyGuard 1 and 0): nothing hooked, the wrapper's table untouched; a wrapper's table
//    keeps an entry across d3d11's rewrite of the real context's table (why ChainFast runs fully there);
//  - the D3D meter: refused; no lever, or the kill switch: nothing written, d3d11's table byte for byte as it was.
// Included from the parts (part_*.cpp) after r146_test.h (its fake proxy class) and split_filter_test.h (the fake module).
#pragma once

#include <d3d11_4.h>  // ID3D11Multithread

namespace ctxguardtest {

namespace sf = sfilt;
using Ctx = sf::Ctx;

constexpr int kVtSlots = 149;  // ID3D11DeviceContext4: 0..148

bool AnyFilterHook(void** vt) {
  for (int i = 0; i < kVtSlots; ++i)
    for (int h = 0; h < sf::kHookCount; ++h)
      if (vt[i] == sf::kHooks[h]) return true;
  return false;
}
bool GuardIn(void** vt) {
  return vt[sf::g_slot[sf::kHClearState]] == sf::kHooks[sf::kHClearState] &&
         vt[sf::g_slot[sf::kHExecuteCommandList]] == sf::kHooks[sf::kHExecuteCommandList] &&
         vt[sf::g_slot[sf::kHSwap]] == sf::kHooks[sf::kHSwap];
}

// A fresh guard (no lever, nothing hooked, not refused).
void ResetGuard() {
  sf::UnhookAll();
  sf::g_guardUsers = 0;
  sf::g_guardState = 0;
  sf::g_guardWhy.clear();
  sf::g_guardWanted = false;
  sf::g_guardTable = nullptr;
  sf::g_guardRewrites = 0;
  sf::g_guardTickRearms = 0;
}

int g_onSetCalls = 0;
void STDMETHODCALLTYPE CountOnSet(ID3D11DeviceContext*, ID3D11ComputeShader*) { ++g_onSetCalls; }
void CountOnSetPlain(ID3D11DeviceContext* c, ID3D11ComputeShader* s) { CountOnSet(c, s); }
int g_afterEclCalls = 0;
void CountEcl(void*) { ++g_afterEclCalls; }

void Run() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ic = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ic))) {
    QvSkip("ctx guard: no WARP device\n");
    return;
  }
  Ctx* c = nullptr;
  ic->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c));
  ID3D11Multithread* mt = nullptr;
  ic->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  ID3DDeviceContextState* st = nullptr;
  {
    ID3D11Device1* d1 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1)))) {
      D3D_FEATURE_LEVEL f = dev->GetFeatureLevel();
      d1->CreateDeviceContextState(0, &f, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &st);
      d1->Release();
    }
  }
  ID3D11DeviceContext* def = nullptr;
  ID3D11CommandList* cl = nullptr;
  dev->CreateDeferredContext(0, &def);
  if (def) def->FinishCommandList(FALSE, &cl);
  ID3D11RasterizerState* rs = nullptr;
  {
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &rs);
  }
  if (!c || !mt || !st || !cl || !rs || static_cast<void*>(c) != static_cast<void*>(ic)) {
    Check(false, "ctx guard: test device objects (ID3D11DeviceContext1 at the context's own address, a context "
                 "state, a command list)");
    return;
  }

  // Leave other tests' ChainFast / ShaderFast behind; this test's "DCS device" is the WARP one.
  sfast::Shutdown();
  chainfast::Shutdown();
  ID3D11Device* const saveDev = shadowinst::g_device;
  sf::Ctx* const saveSf = sf::g_ctx.load();
  auto* const saveAfterEcl = sf::g_afterEcl.load();
  const bool saveMeter = g_cfg.d3dMeter, saveGuard = g_cfg.proxyGuard;
  shadowinst::g_device = dev;
  sf::g_ctx = nullptr;
  sf::g_disabled = false;
  sf::g_state = 0;
  ResetGuard();
  for (int i = 0; i < sf::kHookCount; ++i) sf::g_slot[i] = DcsQv_ContextSlot(sf::kSlotNames[i]);

  void** vt = *reinterpret_cast<void***>(c);
  auto swapRound = [&] {
    ID3DDeviceContextState* prev = nullptr;
    c->SwapDeviceContextState(st, &prev);
    c->SwapDeviceContextState(prev, nullptr);
    if (prev) prev->Release();
  };

  // ---- no lever / the kill switch: nothing written ----
  {
    void* snap[kVtSlots];
    memcpy(snap, vt, sizeof(snap));
    sf::GuardTick(false, c);
    const bool none = memcmp(snap, vt, sizeof(snap)) == 0 && !sf::g_anyHooked.load() && !sf::GuardActive();
    sf::GuardWant(sf::kGuardChainFast);
    sf::GuardTick(true, c);
    const bool killed = memcmp(snap, vt, sizeof(snap)) == 0 && !sf::g_anyHooked.load();
    Check(none && killed, "ctx guard: no lever wants it, or the kill switch: nothing written (d3d11's table byte for "
                          "byte)");
    sf::GuardTick(false, c);
    const int rsSlot = sf::g_slot[sf::kRS];
    Check(GuardIn(vt) && vt[rsSlot] == snap[rsSlot] && sf::GuardActive() && !sf::g_hooked.load() &&
              !sf::g_sitesPatched.load(),
          "ctx guard: a lever wants it: ClearState, ExecuteCommandList and SwapDeviceContextState hooked, no setter or "
          "site of the filter");
    sf::GuardDrop(sf::kGuardChainFast);
    sf::GuardTick(false, c);
    Check(memcmp(snap, vt, sizeof(snap)) == 0 && !sf::g_anyHooked.load() && !AnyFilterHook(vt),
          "ctx guard: out when no lever wants it: d3d11's table byte for byte as before");
  }

  // ---- [D3D] SplitFilter off: d3d11's rewrites re-arm ChainFast at once ----
  const bool installed = chainfast::InstallSet() && chainfast::g_setSlot &&
                         *chainfast::g_setSlot == reinterpret_cast<void*>(&chainfast::H_CSSetShader) &&
                         static_cast<void*>(chainfast::g_ctx) == static_cast<void*>(ic);
  Check(installed, "ctx guard: ChainFast's CSSetShader hook on the WARP immediate context");
  if (installed) {
    void* const hCs = reinterpret_cast<void*>(&chainfast::H_CSSetShader);
    void** const csSlot = chainfast::g_setSlot;
    swapRound();
    const bool lostAlone = *csSlot != hCs;
    Check(lostAlone, "ctx guard premise: a SwapDeviceContextState round trip rewrites d3d11's table (without a re-hook "
                     "ChainFast's CSSetShader hook is gone until the worker's second)");
    chainfast::RearmSet();  // the worker's second

    sf::GuardWant(sf::kGuardChainFast | sf::kGuardShaderFast);
    sf::GuardTick(false, c);
    const uint64_t r0 = chainfast::g_setRearms.load(), w0 = sf::g_guardRewrites.load();
    swapRound();
    Check(*csSlot == hCs && GuardIn(vt) && chainfast::g_setRearms.load() > r0 && sf::g_guardRewrites.load() > w0 &&
              !sf::Live(),
          "ctx guard: SplitFilter off, a SwapDeviceContextState round trip: ChainFast's hook and the guard's are back "
          "when the call returns (no worker second)");
    auto* const saveOnSet = chainfast::g_onSet.load();
    chainfast::g_onSet = &CountOnSetPlain;
    g_onSetCalls = 0;
    ic->CSSetShader(nullptr, nullptr, 0);
    chainfast::g_onSet = saveOnSet;
    Check(g_onSetCalls == 1, "ctx guard: DCS's next CSSetShader reaches ShaderFast's re-arm point (its Dispatch hook "
                             "goes back from there)");

    // SetMultithreadProtected is no context table entry: the next swap finds its rewrite, or the worker's second.
    mt->SetMultithreadProtected(TRUE);
    const bool lostMt = *csSlot != hCs;
    swapRound();
    const bool backAtSwap = *csSlot == hCs && GuardIn(vt);
    mt->SetMultithreadProtected(FALSE);
    const bool lostMt2 = *csSlot != hCs || !GuardIn(vt);
    const uint64_t t0 = sf::g_guardTickRearms.load();
    sf::GuardTick(false, c);
    const bool backAtTick = *csSlot == hCs && GuardIn(vt) && (!lostMt2 || sf::g_guardTickRearms.load() > t0);
    printf("  ctx guard: SetMultithreadProtected(TRUE) %s the hook, (FALSE) %s it\n", lostMt ? "took" : "left",
           lostMt2 ? "took" : "left");
    Check(backAtSwap && backAtTick, "ctx guard: after SetMultithreadProtected (seen by no hook) the next "
                                    "SwapDeviceContextState, or the worker's second, puts everything back");

    // d3d11's stand-in table after a swap: the next call (a getter too) puts the real one in. The guard settles it in
    // its swap hook, so DCS's first state call after a swap leaves ChainFast's hook in.
    {
      swapRound();
      const bool atSwap = *csSlot == hCs && GuardIn(vt);
      ic->RSSetState(rs);
      ic->RSSetState(nullptr);
      ic->Draw(0, 0);
      Check(atSwap && *csSlot == hCs && GuardIn(vt), "ctx guard: after a swap, DCS's next state calls and draw leave "
                                                     "ChainFast's hook and the guard's in (the table settled in the "
                                                     "swap hook)");
      // The premise, on d3d11 alone (our hooks out).
      sf::GuardDrop(sf::kGuardChainFast | sf::kGuardShaderFast);
      sf::GuardTick(false, c);
      chainfast::Shutdown();
      void* s0[kVtSlots];
      auto changed = [&] {
        int n = 0;
        for (int i = 0; i < kVtSlots; ++i) n += s0[i] != vt[i];
        memcpy(s0, vt, sizeof(s0));
        return n;
      };
      memcpy(s0, vt, sizeof(s0));
      swapRound();
      const int nSwap = changed();
      (void)c->GetType();
      const int nType = changed();
      D3D11_PRIMITIVE_TOPOLOGY t;
      ic->IAGetPrimitiveTopology(&t);
      const int nGet = changed();
      ic->RSSetState(rs);
      const int nSet = changed();
      swapRound();
      changed();
      ic->RSSetState(nullptr);
      const int nSet2 = changed();
      printf("  ctx guard: slots d3d11 changed: swap round trip %d, then GetType %d, IAGetPrimitiveTopology %d, "
             "RSSetState %d; another swap, then RSSetState %d\n",
             nSwap, nType, nGet, nSet, nSet2);
      Check(nSwap > 100 && nType == 0 && nGet > 100 && nSet == 0 && nSet2 > 100,
            "ctx guard premise: a swap leaves a stand-in table that d3d11's next call replaces (a getter settles it, "
            "GetType does not)");
      const bool again = chainfast::InstallSet() && chainfast::g_setSlot == csSlot;
      sf::GuardWant(sf::kGuardChainFast | sf::kGuardShaderFast);
      sf::GuardTick(false, c);
      Check(again && *csSlot == hCs && GuardIn(vt), "ctx guard: ChainFast and the guard back in");
    }
    // A ClearState after a swap (d3d11 would put its real table in there if the swap hook had not): ours stay in.
    swapRound();
    const uint64_t w1 = sf::g_guardRewrites.load();
    ic->ClearState();
    printf("  ctx guard: the ClearState after a swap %s the table\n", sf::g_guardRewrites.load() > w1 ? "rewrote" : "kept");
    Check(*csSlot == hCs && GuardIn(vt), "ctx guard: after the ClearState that follows a swap, ChainFast's hook and "
                                         "the guard's are in");

    // ExecuteCommandList through the split filter's hook with the filter off: the hot-air watch's count and fixation
    // depth's listener.
    sf::g_afterEcl = &CountEcl;
    g_afterEclCalls = 0;
    const uint64_t e0 = sf::g_eclCount.load();
    ic->ExecuteCommandList(cl, TRUE);
    sf::g_afterEcl = saveAfterEcl;
    Check(vt[DcsQv_ContextSlot("ExecuteCommandList")] == reinterpret_cast<void*>(&sf::H_ExecuteCommandList) &&
              sf::g_eclCount.load() == e0 + 1 && g_afterEclCalls == 1,
          "ctx guard: SplitFilter off, ExecuteCommandList goes through the split filter's hook (the hot-air watch "
          "counts it, fixation depth's listener runs)");

    Check(chainfast::RearmedAtOnce() && strcmp(chainfast::FullStatus(), "on") == 0,
          "ctx guard: ChainFast / ShaderFast status 'on' with SplitFilter off and the guard in");

    // ---- the filter on over the guard, then off, with the levers on ----
    uint8_t* m = sftest::MakeFake();
    uint8_t before[0x1000] = {};
    if (m) memcpy(before, m, sizeof(before));
    sf::g_sites = sftest::kSites;
    sf::g_siteCount = 5;
    sf::g_tables = sftest::kTables;
    sf::g_tableCount = 6;
    sf::g_opMask = sf::kDefaultOps;
    const bool fin = m && sf::InstallAt(m, false) && !sf::Attach();
    if (fin) reinterpret_cast<sftest::TopoFn>(m + sftest::kFn[3])(c, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    const bool live = fin && sf::Attach() && sf::Live();
    const int rsSlot = sf::g_slot[sf::kRS], cb1 = sf::g_slot[sf::kHVSSetCB1];
    Check(live && vt[rsSlot] == sf::kHooks[sf::kRS] && vt[cb1] == sf::kHooks[sf::kHVSSetCB1] && GuardIn(vt) &&
              sf::g_hooked.load(),
          "ctx guard: the filter on over the guard: its setter hooks added, the guard's three kept");
    if (live) {
      sf::GuardTick(false, c);  // nothing to do while the filter holds the slots
      swapRound();
      const bool csAtOnce = *csSlot == hCs;
      const bool rsWaits = vt[rsSlot] != sf::kHooks[sf::kRS];  // the filter's own: at its next site call
      reinterpret_cast<sftest::RsFn>(m + sftest::kFn[2])(c, rs);
      printf("  ctx guard: filter live, after a swap: ChainFast's hook %s, the filter's RSSetState hook %s; after its "
             "site call: %s, guard slots %s\n",
             csAtOnce ? "in" : "gone", rsWaits ? "gone" : "in", vt[rsSlot] == sf::kHooks[sf::kRS] ? "in" : "gone",
             GuardIn(vt) ? "in" : "gone");
      Check(csAtOnce && rsWaits && vt[rsSlot] == sf::kHooks[sf::kRS] && GuardIn(vt),
            "ctx guard: the filter live, a swap: ChainFast re-armed when it returns, the filter's own hooks at its "
            "next site call (the filtering thread)");
      sf::Detach();
      Check(m && memcmp(before, m, sizeof(before)) == 0 && vt[rsSlot] != sf::kHooks[sf::kRS] &&
                vt[cb1] != sf::kHooks[sf::kHVSSetCB1] && GuardIn(vt) && !sf::g_hooked.load() && sf::GuardActive() &&
                !sf::Live(),
            "ctx guard: the filter off with the levers on: its sites and setter hooks gone, the guard's three stay "
            "(an A/B of the filter measures the filter alone)");
      swapRound();
      Check(*csSlot == hCs && GuardIn(vt), "ctx guard: the filter off again: a swap re-arms ChainFast at once");
      // Filter on and off again with no lever: nothing of the split filter left.
      sf::GuardDrop(sf::kGuardChainFast | sf::kGuardShaderFast);
      sf::GuardTick(false, c);
      const bool guardOut = !sf::g_anyHooked.load() && !AnyFilterHook(vt);
      const bool again = sf::Attach() && sf::Live();
      sf::Detach();
      Check(guardOut && again && !AnyFilterHook(vt) && memcmp(before, m, sizeof(before)) == 0,
            "ctx guard: no lever, the filter on then off: no hook of the split filter left, every site byte restored");
      sf::GuardWant(sf::kGuardChainFast);
      sf::GuardTick(false, c);
      Check(GuardIn(vt) && sf::GuardActive(), "ctx guard: a lever again, the filter off: the guard back in");
      Check(!chainfast::IsWrapped(c), "ctx guard: d3d11's own context is not a wrapper");
      sf::GuardDrop(sf::kGuardChainFast);
      sf::GuardTick(false, c);
      Check(!chainfast::RearmedAtOnce() &&
                strstr(chainfast::FullStatus(), "partial (re-armed once per second only: the context table guard") ==
                    chainfast::FullStatus(),
            "ctx guard: neither the filter nor the guard: ChainFast / ShaderFast status partial, naming the guard");
    }
    sf::g_ctx = nullptr;
    sf::g_state = 0;
    sf::g_sites = sf::kSites;
    sf::g_siteCount = static_cast<int>(sizeof(sf::kSites) / sizeof(sf::kSites[0]));
    sf::g_tables = sf::kTables;
    sf::g_tableCount = static_cast<int>(sizeof(sf::kTables) / sizeof(sf::kTables[0]));
    sf::g_opMask = sf::kDefaultOps;
    sf::ResetCounters();
  }

  // ---- a device proxy's wrapper: nothing to guard ----
  {
    const bool built = r146test::BuildProxyClass();
    r146test::HeapClass hc;
    const bool heap = r146test::BuildHeapClass(hc);
    d3dproxy::g_testNoPayloadSkip = true;  // this image is the payload and the fake wrapper
    r146test::FakeProxy px{r146test::g_pxVt, c};
    r146test::FakeProxy hx{hc.vt, c};
    for (int guard = 1; guard >= 0; --guard) {
      ResetGuard();
      d3dproxy::ResetForTest();
      g_cfg.proxyGuard = guard != 0;
      sf::GuardWant(sf::kGuardChainFast);
      sf::GuardTick(false, &px);
      sf::GuardTick(false, &hx);  // latched: the second wrapper is not looked at either
      char what[200];
      snprintf(what, sizeof(what),
               "ctx guard under a device proxy (ProxyGuard=%d): nothing hooked, the wrapper's tables untouched, one "
               "'d3d proxy:' line",
               guard);
      std::string line;
      {
        std::lock_guard<std::mutex> lock(d3dproxy::g_lineMutex);
        line = d3dproxy::g_line;
      }
      Check(built && heap && !sf::g_anyHooked.load() && sf::g_guardState.load() == -1 &&
                sf::g_guardWhy.find("wrapper") != std::string::npos && r146test::TableIsStock() &&
                r146test::HeapTableIsStock(hc) && line.find("context table guard left out") != std::string::npos &&
                line.find("not installed") == std::string::npos && line.find("could not") == std::string::npos,
            what);
    }
    // Why: d3d11 rewrites the real context's table, never the wrapper's (a C++ class vtable in the proxy's image).
    if (heap) {
      const int cs = DcsQv_ContextSlot("CSSetShader");
      void* const mark = reinterpret_cast<void*>(&CountOnSetPlain);  // never called
      void* const was = hc.vt[cs];
      d3ds::WriteTablePointer(&hc.vt[cs], mark);
      ResetGuard();
      auto* wrapped = reinterpret_cast<Ctx*>(&hx);
      ID3DDeviceContextState* prev = nullptr;
      wrapped->SwapDeviceContextState(st, &prev);
      wrapped->SwapDeviceContextState(prev, nullptr);
      if (prev) prev->Release();
      mt->SetMultithreadProtected(TRUE);
      mt->SetMultithreadProtected(FALSE);
      Check(hc.vt[cs] == mark, "ctx guard: a wrapper's table keeps an entry across d3d11's rewrites of the real "
                               "context's table (ChainFast's hook there needs no re-arm)");
      d3ds::WriteTablePointer(&hc.vt[cs], was);
    }
    Check(chainfast::IsWrapped(&px), "ctx guard: the wrapper is classified as one (chainfast::IsWrapped)");
    const bool wasWrapped = chainfast::g_wrapped.load();
    chainfast::g_wrapped = true;
    Check(chainfast::RearmedAtOnce() && strcmp(chainfast::FullStatus(), "on") == 0,
          "ctx guard: under a wrapper, without the filter or the guard, ChainFast / ShaderFast status 'on'");
    chainfast::g_wrapped = wasWrapped;
    r146test::FreeHeapClass(hc);
    d3dproxy::g_testNoPayloadSkip = false;
    d3dproxy::ResetForTest();
    g_cfg.proxyGuard = saveGuard;
  }

  // ---- the D3D meter hooks the same slots: refused ----
  {
    ResetGuard();
    vt = *reinterpret_cast<void***>(c);
    void* snap[kVtSlots];
    memcpy(snap, vt, sizeof(snap));
    g_cfg.d3dMeter = true;
    sf::GuardWant(sf::kGuardHeat);
    sf::GuardTick(false, c);
    g_cfg.d3dMeter = saveMeter;
    Check(!sf::g_anyHooked.load() && sf::g_guardState.load() == -1 && memcmp(snap, vt, sizeof(snap)) == 0 &&
              sf::g_guardWhy.find("D3D meter") != std::string::npos,
          "ctx guard: the D3D meter on: refused, nothing written");
  }

  // ---- ChainFast's Shutdown racing a re-arm from RewriteSeen (the filter live, DCS's render thread) ----
  // The re-arm runs under the patch lock and Shutdown clears the callback and gives the slot back under it, so the
  // re-arm cannot read the slot before Shutdown and write our hook back after it: the slot ends at d3d11's entry.
  // The interleaving is forced by holding the lock here: the re-arm must wait for it (before the fix it wrote at
  // once), Shutdown too; released, they run in either order.
  {
    ResetGuard();
    const bool in = chainfast::InstallSet() && chainfast::g_setSlot &&
                    *chainfast::g_setSlot == reinterpret_cast<void*>(&chainfast::H_CSSetShader) &&
                    sf::g_afterRewrite.load() == &chainfast::RearmSet;
    Check(in, "ctx guard race: ChainFast's CSSetShader hook in, its re-arm callback set");
    if (in) {
      void** const slot = chainfast::g_setSlot;
      void* const d3dEntry = reinterpret_cast<void*>(chainfast::g_setOrig);
      Ctx* const saveLive = sf::g_live.load();
      sf::g_live = c;  // RewriteSeen's filter-live branch (the callback only)
      d3ds::WriteTablePointer(slot, d3dEntry);  // d3d11 rewrote the table
      AcquireSRWLockExclusive(&sf::g_patchLock);
      std::atomic<int> rearmStarted{0}, stopStarted{0}, stopDone{0};
      std::thread rearm([&] {
        rearmStarted = 1;
        sf::RewriteSeen();
      });
      while (!rearmStarted.load()) Sleep(1);
      Sleep(100);
      const bool rearmWaited = *slot == d3dEntry;
      std::thread stop([&] {
        stopStarted = 1;
        chainfast::Shutdown();
        stopDone = 1;
      });
      while (!stopStarted.load()) Sleep(1);
      Sleep(100);
      const bool stopWaited = !stopDone.load() && chainfast::g_setSlot == slot && *slot == d3dEntry;
      ReleaseSRWLockExclusive(&sf::g_patchLock);
      rearm.join();
      stop.join();
      sf::g_live = saveLive;
      Check(rearmWaited, "ctx guard race: RewriteSeen's re-arm (filter live) waits for the patch lock");
      Check(stopWaited, "ctx guard race: ChainFast's Shutdown waits for the patch lock before giving the slot back");
      Check(*slot == d3dEntry && !chainfast::g_setSlot && sf::g_afterRewrite.load() == nullptr,
            "ctx guard race: Shutdown racing a re-arm leaves the CSSetShader slot at d3d11's entry, the callback out");
      // After Shutdown a rewrite seen with the filter live writes nothing.
      sf::g_live = c;
      sf::RewriteSeen();
      sf::g_live = saveLive;
      Check(*slot == d3dEntry, "ctx guard race: a rewrite seen after Shutdown leaves the slot at d3d11's entry");
    }
  }

  // Leave everything as a fresh payload would find it.
  ResetGuard();
  chainfast::Shutdown();
  sf::g_afterEcl = saveAfterEcl;
  shadowinst::g_device = saveDev;
  sf::g_ctx = saveSf;
  rs->Release();
  cl->Release();
  def->Release();
  st->Release();
  mt->Release();
  c->Release();
  SettleGpu(dev, ic);
  ic->Release();
  dev->Release();
}

// F1: a re-arm takes as d3d11's original only d3d11's own entry or the one seen at install; another program's hook
// that went in after ours (holding ours as its original) is left on top, never adopted (endless forwarding). Fake
// one-slot tables; the entries are never called.
void ForeignRearmTests() {
  const HMODULE d3d = d3ds::SystemD3d11();
  void* const d3dA = d3d ? reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDevice")) : nullptr;
  void* const d3dB = d3d ? reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain")) : nullptr;
  if (!d3dA || !d3dB) {
    QvSkip("F1 foreign re-arm: d3d11.dll entries not found\n");
    return;
  }
  // Stand-ins outside this image and d3d11's: another program's hook, a device proxy's entry.
  static uint8_t* const heapCode = new uint8_t[32];
  void* const foreign = heapCode;
  void* const proxy = heapCode + 16;
  const uint64_t refused0 = d3ds::g_foreignRearmRefused.load();
  Check(d3ds::AdoptableOrig(d3dA, nullptr) && d3ds::AdoptableOrig(proxy, proxy) && !d3ds::AdoptableOrig(foreign, proxy) &&
            !d3ds::AdoptableOrig(foreign, nullptr),
        "F1: adoptable = d3d11's own entry or the one seen at install");
  // chain_fast.h RearmSet.
  {
    void* table[1] = {d3dA};
    void** const saveSlot = chainfast::g_setSlot;
    void* const saveSeen = chainfast::g_setSeen;
    const chainfast::SetCsFn saveOrig = chainfast::g_setOrig;
    chainfast::g_setSlot = table;
    chainfast::g_setSeen = d3dA;
    chainfast::g_setOrig = reinterpret_cast<chainfast::SetCsFn>(d3dA);
    table[0] = foreign;  // another program hooked after us
    chainfast::RearmSet();
    const bool leftOnTop = table[0] == foreign && chainfast::g_setOrig == reinterpret_cast<chainfast::SetCsFn>(d3dA);
    table[0] = d3dB;  // d3d11 rewrote the slot
    chainfast::RearmSet();
    const bool adopted = table[0] == reinterpret_cast<void*>(&chainfast::H_CSSetShader) &&
                         chainfast::g_setOrig == reinterpret_cast<chainfast::SetCsFn>(d3dB);
    chainfast::g_setSeen = proxy;  // under a device proxy: its entry back in the slot is adopted
    table[0] = proxy;
    chainfast::RearmSet();
    const bool proxyOk = table[0] == reinterpret_cast<void*>(&chainfast::H_CSSetShader);
    chainfast::g_setSlot = saveSlot;
    chainfast::g_setSeen = saveSeen;
    chainfast::g_setOrig = saveOrig;
    Check(leftOnTop && adopted && proxyOk,
          "F1 ChainFast: CSSetShader re-arm refuses a foreign hook, adopts d3d11's entry or the proxy's seen at install");
  }
  // shader_fast.h Rearm (the first arm's entry is the one seen at install).
  {
    void* table[1] = {d3dA};
    void** const saveVt = sfast::g_vt;
    const int saveSlot = sfast::g_slot;
    void* const saveOrig = sfast::g_orig;
    void* const saveSeen = sfast::g_seen;
    auto* ctx = reinterpret_cast<ID3D11DeviceContext*>(&sfast::g_vt);  // *ctx == the fake table
    sfast::g_vt = table;
    sfast::g_slot = 0;
    sfast::g_seen = nullptr;
    sfast::Rearm(ctx);
    const bool first = table[0] == reinterpret_cast<void*>(&sfast::H_Dispatch) && sfast::g_orig == d3dA;
    table[0] = foreign;
    sfast::Rearm(ctx);
    const bool leftOnTop = table[0] == foreign && sfast::g_orig == d3dA;
    table[0] = d3dB;
    sfast::Rearm(ctx);
    const bool again = table[0] == reinterpret_cast<void*>(&sfast::H_Dispatch) && sfast::g_orig == d3dB;
    sfast::g_vt = saveVt;
    sfast::g_slot = saveSlot;
    sfast::g_orig = saveOrig;
    sfast::g_seen = saveSeen;
    Check(first && leftOnTop && again, "F1 ShaderFast: Dispatch re-arm refuses a foreign hook after ours");
  }
  Check(d3ds::g_foreignRearmRefused.load() == refused0 + 2, "F1: refused re-arms are counted");
  // #62: another program hooked before us, d3d11 rewrote the slot, that program hooks again (over ours).
  {
    void* table[1] = {foreign};
    void** const saveSlot = chainfast::g_setSlot;
    void* const saveSeen = chainfast::g_setSeen;
    const chainfast::SetCsFn saveOrig = chainfast::g_setOrig;
    chainfast::g_setSlot = table;
    chainfast::g_setSeen = foreign;
    chainfast::RearmSet();
    const bool first = table[0] == reinterpret_cast<void*>(&chainfast::H_CSSetShader);
    table[0] = d3dB;
    chainfast::RearmSet();
    table[0] = foreign;
    chainfast::RearmSet();
    const bool left = table[0] == foreign && chainfast::g_setOrig == reinterpret_cast<chainfast::SetCsFn>(d3dB);
    chainfast::g_setSlot = saveSlot;
    chainfast::g_setSeen = saveSeen;
    chainfast::g_setOrig = saveOrig;
    void* seen = nullptr;
    bool arm = d3ds::AdoptOnArm(foreign, seen, table) && !d3ds::AdoptOnArm(foreign, seen, table);
    seen = foreign;  // ours went out and put it back itself
    arm = arm && d3ds::AdoptOnArm(foreign, seen, table) && d3ds::AdoptOnArm(d3dB, seen, table) &&
          !d3ds::AdoptOnArm(foreign, seen, table);
    // A device proxy's class vtable (d3d_proxy.h) and its functions lie in one module: its entry may be taken again and again.
    static void* const ownTable[1] = {nullptr};
    void* const own = reinterpret_cast<void*>(&ForeignRearmTests);
    seen = nullptr;
    arm = arm && d3ds::AdoptOnArm(own, seen, ownTable) && d3ds::AdoptOnArm(own, seen, ownTable) &&
          !d3ds::OfTableModule(table, own) && !d3ds::OfTableModule(ownTable, foreign);
    Check(first && left && arm, "#62: a foreign hook seen at install is not adopted again after d3d11's own entry");
  }
  // #62: the same program finds its hook gone and puts it back at once, with no rewrite of d3d11's in between: the slot
  // shows the very entry ours went over, but that one now holds ours. What ours gave back itself is taken again.
  {
    void* table[1] = {foreign};
    void** const saveSlot = chainfast::g_setSlot;
    void* const saveSeen = chainfast::g_setSeen;
    const chainfast::SetCsFn saveOrig = chainfast::g_setOrig;
    chainfast::g_setSlot = table;
    chainfast::g_setSeen = foreign;
    chainfast::RearmSet();
    const bool over = table[0] == reinterpret_cast<void*>(&chainfast::H_CSSetShader);
    table[0] = foreign;
    chainfast::RearmSet();
    Check(over && table[0] == foreign, "#62 ChainFast: a foreign hook back over ours at once is left on top");
    chainfast::g_setSlot = saveSlot;
    chainfast::g_setSeen = saveSeen;
    chainfast::g_setOrig = saveOrig;
  }
  {
    void* table[1] = {foreign};
    void** const saveVt = sfast::g_vt;
    const int saveSlot = sfast::g_slot;
    void* const saveOrig = sfast::g_orig;
    void* const saveSeen = sfast::g_seen;
    void* const hook = reinterpret_cast<void*>(&sfast::H_Dispatch);
    auto* ctx = reinterpret_cast<ID3D11DeviceContext*>(&sfast::g_vt);
    sfast::g_vt = table;
    sfast::g_slot = 0;
    sfast::g_seen = nullptr;
    sfast::Rearm(ctx);
    bool ok = table[0] == hook;
    sfast::Withdraw();
    ok = ok && table[0] == foreign;
    sfast::Rearm(ctx);
    ok = ok && table[0] == hook && sfast::g_orig == foreign;
    Check(ok, "#62 ShaderFast: out and in again over a foreign hook that was there first");
    table[0] = foreign;
    sfast::Rearm(ctx);
    const bool left = table[0] == foreign;
    sfast::Withdraw();
    sfast::Rearm(ctx);
    Check(left && table[0] == foreign, "#62 ShaderFast: a foreign hook back over ours at once is left on top");
    sfast::g_vt = saveVt;
    sfast::g_slot = saveSlot;
    sfast::g_orig = saveOrig;
    sfast::g_seen = saveSeen;
  }
  {
    namespace ag = asubg;
    void* table[ag::kTps] = {foreign, d3dA, d3dA, d3dA};
    void** const saveVt = ag::g_tpVt;
    const bool saveIn = ag::g_tpIn, saveUp = ag::g_upWanted;
    int saveSlot[ag::kTps];
    void *saveOrig[ag::kTps], *saveSeen[ag::kTps];
    for (int i = 0; i < ag::kTps; ++i) {
      saveSlot[i] = ag::g_tpSlot[i], saveOrig[i] = ag::g_tpOrig[i], saveSeen[i] = ag::g_tpSeen[i];
      ag::g_tpSlot[i] = i, ag::g_tpSeen[i] = nullptr;
    }
    ag::g_tpVt = table;
    ag::g_upWanted = false;
    auto* ctx = reinterpret_cast<ag::Ctx*>(&ag::g_tpVt);
    ag::ArmTp(ctx);
    ag::WithdrawTp();
    ag::ArmTp(ctx);
    const bool again = table[0] == ag::kTpHooks[0] && ag::g_tpOrig[0] == foreign && table[1] == ag::kTpHooks[1];
    table[0] = foreign;
    ag::ArmTp(ctx);
    const bool left = table[0] == foreign;
    ag::WithdrawTp();
    ag::ArmTp(ctx);
    Check(again && left && table[0] == foreign && table[1] == ag::kTpHooks[1],
          "#62 AsubGpuGrid: a foreign hook back over ours is left on top, in this arm and the next");
    ag::WithdrawTp();
    ag::g_tpVt = saveVt;
    ag::g_tpIn = saveIn, ag::g_upWanted = saveUp;
    for (int i = 0; i < ag::kTps; ++i) ag::g_tpSlot[i] = saveSlot[i], ag::g_tpOrig[i] = saveOrig[i], ag::g_tpSeen[i] = saveSeen[i];
  }
  {
    namespace es = eshd;
    struct { void** vt; void* table[1]; } fake = {fake.table, {foreign}};
    auto* const saveCtx = es::g_ctx;
    void** const saveVt = es::g_vt;
    const int saveSlot = es::g_slot[0];
    void* const saveOrig = es::g_orig[0];
    const bool saveArmed = es::g_armed[0];
    es::g_ctx = reinterpret_cast<decltype(es::g_ctx)>(&fake);
    es::g_slot[0] = 0, es::g_armed[0] = false;
    es::Arm(0, 1);
    es::Disarm();
    es::Arm(0, 1);
    const bool again = fake.table[0] == es::kHooks[0] && es::g_orig[0] == foreign;
    fake.table[0] = foreign;
    es::Disarm();
    es::Arm(0, 1);
    const bool left = fake.table[0] == foreign;
    es::Disarm();
    fake.table[0] = d3dB;
    es::Arm(0, 1);
    es::Disarm();
    fake.table[0] = foreign;  // gone and come again, over d3d11's entry this time
    es::Arm(0, 1);
    Check(again && left && fake.table[0] == es::kHooks[0],
          "#62 early shaders: a foreign hook that went in over ours is not chained over until d3d11 rewrote the slot");
    es::Disarm();
    es::g_ctx = saveCtx;
    es::g_vt = saveVt;
    es::g_slot[0] = saveSlot, es::g_orig[0] = saveOrig, es::g_armed[0] = saveArmed;
  }
}

// #62: a program that keeps its own hook in a slot of DCS's context table (a stub outside this image that forwards to
// whatever it found there) beside the split filter's hooks, on a real WARP context with d3d11's own rewrites. Wherever
// it goes in, every chain must end in d3d11: a cycle runs the stack out.
void ForeignHookerTests() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ic = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ic))) {
    QvSkip("#62: no WARP device\n");
    return;
  }
  Ctx* c = nullptr;
  ic->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c));
  ID3D11Device1* d1 = nullptr;
  dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1));
  ID3DDeviceContextState* st = nullptr;
  if (d1) d1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &st);
  ID3D11RasterizerState* rs = nullptr;
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  dev->CreateRasterizerState(&rd, &rs);
  // jmp [rip+0]; the original's address
  auto* const code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!c || !st || !rs || !code) {
    Check(false, "#62: test device objects");
    return;
  }
  const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
  memcpy(code, jmp, sizeof(jmp));
  void* const foreign = code;
  auto foreignOrig = [&] { void* p; memcpy(&p, code + 6, 8); return p; };

  sf::Ctx* const saveCtx = sf::g_ctx.load();
  const uint32_t saveActive = sf::g_active;
  ResetGuard();
  for (int i = 0; i < sf::kHookCount; ++i) sf::g_slot[i] = DcsQv_ContextSlot(sf::kSlotNames[i]);
  sf::g_ctx = c;
  sf::g_active = sf::kDefaultOps;
  void** const vt = *reinterpret_cast<void***>(c);
  void** const slot = &vt[sf::g_slot[sf::kRS]];
  void* const ours = sf::kHooks[sf::kRS];
  auto foreignIn = [&] {  // as such a program does: whatever is there is its original
    if (*slot == foreign) return;
    void* const cur = *slot;
    memcpy(code + 6, &cur, 8);
    d3ds::WriteTablePointer(slot, foreign);
  };
  auto swapRound = [&] {
    ID3DDeviceContextState* prev = nullptr;
    c->SwapDeviceContextState(st, &prev);
    c->SwapDeviceContextState(prev, nullptr);
    if (prev) prev->Release();
  };
  auto ends = [&] {  // the slot's chain ends in d3d11 (followed by address: a cycle must not be run)
    void* p = *slot;
    for (int n = 0; n < 8; ++n) {
      if (p == foreign) p = foreignOrig();
      else if (p == ours) p = sf::g_orig[sf::kRS];
      else return d3ds::AdoptableOrig(p, nullptr);
    }
    return false;
  };
  auto works = [&] {
    if (!ends()) return false;
    ID3D11RasterizerState* got = nullptr;
    c->RSSetState(nullptr);
    c->RSSetState(rs);
    c->RSGetState(&got);
    if (got) got->Release();
    return got == rs;
  };

  foreignIn();
  const bool under = sf::HookTable() && *slot == ours && works();
  swapRound();
  const bool rewritten = *slot == ours && works();
  Check(under && rewritten, "#62: a foreign hook that was there first: ours over it, then over d3d11's entry");
  foreignIn();
  sf::Lost();  // a site call finds the slot not ours
  Check(works(), "#62: the foreign hook goes back in over ours: no cycle at the next site call");
  sf::UnhookTable();
  sf::HookTable();
  Check(works(), "#62: the filter off and on again under a foreign hook: no cycle");
  swapRound();
  Check(*slot == ours && works(), "#62: d3d11's next rewrite puts ours back in");
  sf::UnhookTable();
  Check(!AnyFilterHook(vt) && d3ds::AdoptableOrig(*slot, nullptr), "#62: d3d11's table after the filter is off");
  foreignIn();
  sf::HookTable();
  const bool over = *slot == ours && works();
  sf::UnhookTable();
  sf::HookTable();
  Check(over && *slot == ours && works(), "#62: the filter off and on again over a foreign hook that was there first");
  // It finds its hook gone and puts it back at once, with no rewrite of d3d11's in between: it forwards to ours now, and ours
  // still to it. The calls are made for real, on a thread with a small stack.
  struct Call {
    Ctx* c;
    ID3D11RasterizerState* rs;
    ID3D11Buffer* b;
    bool mapped;
  } call{c, rs, nullptr, false};
  const uint64_t opened = d3ds::g_loopsOpened.load();
  foreignIn();
  bool runsOut = sftest::R48Cycles([](void* p) { auto* x = static_cast<Call*>(p); x->c->RSSetState(x->rs); }, &call);
  ID3D11RasterizerState* set = nullptr;
  c->RSGetState(&set);
  if (set) set->Release();
  Check(!runsOut && set == rs && d3ds::g_loopsOpened.load() == opened + 1,
        "#62: the foreign hook goes back in over ours at once: the next call reaches d3d11");
  if (runsOut) return;
  Check(works(), "#62: ... and the slot's chain ends in d3d11 again");
  foreignIn();
  sf::Lost();
  Check(works(), "#62: ... also when it goes in over ours once more");
  sf::UnhookTable();
  sf::HookTable();
  Check(works(), "#62: ... and the filter off and on again after that: no cycle");
  swapRound();
  Check(*slot == ours && works(), "#62: ... until d3d11's next rewrite puts ours back in");
  sf::UnhookTable();

  // The same for the module's other hooks that go in over whatever holds the slot.
  {
    namespace ag = asubg;
    namespace es = eshd;
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    dev->CreateBuffer(&bd, nullptr, &call.b);
    const auto saveSet = chainfast::g_setOrig;
    void** const saveSetSlot = chainfast::g_setSlot;
    void *const saveDisp = sfast::g_orig, *const saveMap = ag::g_tpOrig[ag::kTpMap], *const saveCb = ag::g_setOrig[ag::kSetCb], *const saveDraw = es::g_orig[es::kDDraw];
    void **const saveSfVt = sfast::g_vt, **const saveTpVt = ag::g_tpVt, **const saveAgVt = ag::g_setVt, **const saveEsVt = es::g_vt;
    const int saveDispSlot = sfast::g_slot, saveMapSlot = ag::g_tpSlot[ag::kTpMap], saveCbSlot = ag::g_setSlot[ag::kSetCb], saveDrawSlot = es::g_slot[es::kDDraw];
    sfast::g_vt = ag::g_tpVt = ag::g_setVt = es::g_vt = vt;
    sfast::g_slot = DcsQv_ContextSlot("Dispatch");
    ag::g_tpSlot[ag::kTpMap] = DcsQv_ContextSlot("Map");
    ag::g_setSlot[ag::kSetCb] = DcsQv_ContextSlot("CSSetConstantBuffers");
    es::g_slot[es::kDDraw] = DcsQv_ContextSlot("Draw");
    chainfast::g_setSlot = &vt[DcsQv_ContextSlot("CSSetShader")];
    const struct {
      const char* name;
      void** slot;
      void* ours;
      void* volatile* orig;
      void (*fn)(void*);
    } hooks[] = {
        {"ChainFast", chainfast::g_setSlot, reinterpret_cast<void*>(&chainfast::H_CSSetShader), reinterpret_cast<void* volatile*>(&chainfast::g_setOrig),
         [](void* p) { static_cast<Call*>(p)->c->CSSetShader(nullptr, nullptr, 0); }},
        {"ShaderFast", &vt[sfast::g_slot], reinterpret_cast<void*>(&sfast::H_Dispatch), &sfast::g_orig,
         [](void* p) { static_cast<Call*>(p)->c->Dispatch(0, 0, 0); }},
        {"AsubGpuGrid's toggle points", &vt[ag::g_tpSlot[ag::kTpMap]], ag::kTpHooks[ag::kTpMap], &ag::g_tpOrig[ag::kTpMap],
         [](void* p) {
           auto* x = static_cast<Call*>(p);
           D3D11_MAPPED_SUBRESOURCE m{};
           x->mapped = SUCCEEDED(x->c->Map(x->b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)) && m.pData;
           if (x->mapped) x->c->Unmap(x->b, 0);
         }},
        {"AsubGpuGrid's setters", &vt[ag::g_setSlot[ag::kSetCb]], ag::kSetHooks[ag::kSetCb], &ag::g_setOrig[ag::kSetCb],
         [](void* p) { auto* x = static_cast<Call*>(p); x->c->CSSetConstantBuffers(0, 1, &x->b); }},
        {"early shaders", &vt[es::g_slot[es::kDDraw]], es::kHooks[es::kDDraw], &es::g_orig[es::kDDraw],
         [](void* p) { static_cast<Call*>(p)->c->Draw(0, 0); }},
    };
    int k = 0;
    for (const auto& h : hooks) {
      uint8_t* const stub = code + 64 * ++k;
      memcpy(stub, jmp, sizeof(jmp));
      void* const own = *h.slot;
      memcpy(stub + 6, &own, 8);
      *h.orig = stub;                        // it was there first, ours went over it
      memcpy(stub + 6, &h.ours, 8);          // and it over ours
      d3ds::WriteTablePointer(h.slot, stub);
      const bool over = d3ds::AdoptableOrig(own, nullptr);
      runsOut = sftest::R48Cycles(h.fn, &call);
      Check(over && !runsOut && d3ds::AdoptableOrig(*h.slot, nullptr) && d3ds::AdoptableOrig(*h.orig, nullptr),
            (std::string("#62 ") + h.name + ": a foreign hook back in over ours at once: the call goes on to d3d11").c_str());
      if (runsOut) return;
    }
    ID3D11Buffer* bound = nullptr;
    c->CSGetConstantBuffers(0, 1, &bound);
    Check(call.mapped && bound == call.b && call.b, "#62: ... and d3d11 did what was asked");
    if (bound) bound->Release();
    ID3D11Buffer* none = nullptr;
    c->CSSetConstantBuffers(0, 1, &none);
    if (call.b) call.b->Release();
    // Flush and the swap itself d3d11 never writes again: the loops are opened all the same, and with the swap in one the others' too.
    {
      void* const saveFlush = ag::g_tpOrig[ag::kTpFlush];
      const int saveFlushSlot = ag::g_tpSlot[ag::kTpFlush];
      void* const saveSwap = sf::g_orig[sf::kHSwap];
      ag::g_tpSlot[ag::kTpFlush] = DcsQv_ContextSlot("Flush");
      void** const flush = &vt[ag::g_tpSlot[ag::kTpFlush]];
      void** const swap = &vt[DcsQv_ContextSlot("SwapDeviceContextState")];
      void *const d3dFlush = *flush, *const d3dSwap = *swap;
      const auto loop = [&](int at, void** in, void* hook, void* volatile* orig) {
        uint8_t* const stub = code + 64 * at;
        memcpy(stub, jmp, sizeof(jmp)), memcpy(stub + 6, &hook, 8);
        *orig = stub;
        d3ds::WriteTablePointer(in, stub);
      };
      const bool fixed = d3ds::FixedEntry(ag::g_tpSlot[ag::kTpFlush]) == d3dFlush && d3ds::FixedEntry(static_cast<int>(swap - vt)) == d3dSwap && !d3ds::FixedEntry(DcsQv_ContextSlot("Draw"));
      Check(fixed, "#62: d3d11's own Flush and SwapDeviceContextState are had from a device of our own");
      uint64_t n = d3ds::g_loopsOpened.load();
      loop(1, flush, ag::kTpHooks[ag::kTpFlush], &ag::g_tpOrig[ag::kTpFlush]);
      const auto flushes = [](void* p) { static_cast<Call*>(p)->c->Flush(), static_cast<Call*>(p)->c->Flush(); };
      runsOut = sftest::R48Cycles(flushes, &call);
      Check(!runsOut && ag::g_tpOrig[ag::kTpFlush] == d3dFlush && d3ds::g_loopsOpened.load() == n + 1, "#62: a loop on Flush is opened once, for good");
      if (runsOut) return;
      d3ds::WriteTablePointer(flush, d3dFlush);

      n = d3ds::g_loopsOpened.load();
      loop(2, swap, sf::kHooks[sf::kHSwap], &sf::g_orig[sf::kHSwap]);
      loop(3, &vt[es::g_slot[es::kDDraw]], es::kHooks[es::kDDraw], &es::g_orig[es::kDDraw]);
      runsOut = sftest::R48Cycles([](void* p) { static_cast<Call*>(p)->c->Draw(0, 0), static_cast<Call*>(p)->c->Draw(0, 0); }, &call);
      Check(!runsOut && d3ds::AdoptableOrig(es::g_orig[es::kDDraw], nullptr) && sf::g_orig[sf::kHSwap] == d3dSwap && d3ds::g_loopsOpened.load() == n + 2,
            "#62: a loop beside one on the swap: both opened, once");
      if (runsOut) return;
      loop(2, swap, sf::kHooks[sf::kHSwap], &sf::g_orig[sf::kHSwap]);
      n = d3ds::g_loopsOpened.load();
      runsOut = sftest::R48Cycles([](void* p) { static_cast<Call*>(p)->mapped = d3ds::HaveTableWritten(static_cast<Call*>(p)->c, false); }, &call);
      Check(!runsOut && call.mapped && sf::g_orig[sf::kHSwap] == d3dSwap && d3ds::g_loopsOpened.load() == n + 1, "#62: a loop on the swap alone: another context state goes in and back");
      if (runsOut) return;

      // The other program puts its Draw hook back whenever the swap ran: call [next]; mov rax,[hook]; mov rcx,[slot]; mov [rcx],rax
      static const uint8_t again[] = {0x48, 0x83, 0xEC, 0x28, 0xFF, 0x15, 0x1E, 0, 0, 0, 0x48, 0x8B, 0x05, 0x1F, 0, 0, 0, 0x48, 0x8B, 0x0D, 0x20, 0, 0, 0, 0x48, 0x89, 0x01, 0x48, 0x83, 0xC4, 0x28, 0xC3};
      uint8_t* const stub = code + 64 * 2;
      void* const theirs = code + 64 * 3;
      void** const draw = &vt[es::g_slot[es::kDDraw]];
      memset(stub, 0xCC, 64), memcpy(stub, again, sizeof(again));
      memcpy(stub + 40, &d3dSwap, 8), memcpy(stub + 48, &theirs, 8), memcpy(stub + 56, &draw, 8);
      d3ds::WriteTablePointer(swap, stub);
      loop(3, draw, es::kHooks[es::kDDraw], &es::g_orig[es::kDDraw]);
      n = d3ds::g_loopsOpened.load();
      const int missed = d3ds::g_entryMissed.load();
      runsOut = sftest::R48Cycles([](void* p) { static_cast<Call*>(p)->c->Draw(0, 0), static_cast<Call*>(p)->c->Draw(0, 0); }, &call);
      Check(!runsOut && d3ds::AdoptableOrig(es::g_orig[es::kDDraw], nullptr) && d3ds::g_loopsOpened.load() == n + 1 && d3ds::g_entryMissed.load() == missed,
            "#62: a program that puts its hooks back within the swap: opened once");
      if (runsOut) return;
      d3ds::WriteTablePointer(swap, d3dSwap), d3ds::HaveTableWritten(c, false);
      sf::g_orig[sf::kHSwap] = saveSwap;
      ag::g_tpOrig[ag::kTpFlush] = saveFlush, ag::g_tpSlot[ag::kTpFlush] = saveFlushSlot;
    }
    chainfast::g_setOrig = saveSet, chainfast::g_setSlot = saveSetSlot;
    sfast::g_orig = saveDisp, sfast::g_vt = saveSfVt, sfast::g_slot = saveDispSlot;
    ag::g_tpOrig[ag::kTpMap] = saveMap, ag::g_tpVt = saveTpVt, ag::g_tpSlot[ag::kTpMap] = saveMapSlot;
    ag::g_setOrig[ag::kSetCb] = saveCb, ag::g_setVt = saveAgVt, ag::g_setSlot[ag::kSetCb] = saveCbSlot;
    es::g_orig[es::kDDraw] = saveDraw, es::g_vt = saveEsVt, es::g_slot[es::kDDraw] = saveDrawSlot;
  }

  ResetGuard();
  sf::g_ctx = saveCtx;
  sf::g_active = saveActive;
  rs->Release();
  st->Release();
  d1->Release();
  c->Release();
  SettleGpu(dev, ic);
  ic->Release();
  dev->Release();
  VirtualFree(code, 0, MEM_RELEASE);
}

// #62 in the hooks that go in for a part of the frame and out again (fixation_depth.h's in-pass arms, w1_water.h's blocks), over whatever is in the
// slot: a program that hooks once more while one of them is in has our hook as its original, and stays in the table behind it. On a real WARP context,
// the calls made for real, on a thread of its own with a small stack: before the mend each of these ran it out.
struct Stub {  // the other program's hook: counts and goes on to what it found: lock inc qword [rip+8]; jmp [rip+10]
  uint8_t* code = nullptr;
  int slot = -1;
  void* At() const { return code; }
  int64_t Calls() const { int64_t n; memcpy(&n, code + 16, 8); return n; }
  void Make(uint8_t* at, int s) {
    static const uint8_t k[14] = {0xF0, 0x48, 0xFF, 0x05, 8, 0, 0, 0, 0xFF, 0x25, 10, 0, 0, 0};
    memset(at, 0, 32), memcpy(at, k, sizeof(k)), code = at, slot = s;
  }
  void In(void** vt) const {
    if (vt[slot] == code) return;
    memcpy(code + 24, &vt[slot], 8);
    d3ds::WriteTablePointer(&vt[slot], code);
  }
  void Out(void** vt) const {
    void* was;
    memcpy(&was, code + 24, 8);
    if (vt[slot] == code) d3ds::WriteTablePointer(&vt[slot], was);
  }
};
constexpr int kStubs = 8;
const char* const kStubNames[kStubs] = {"OMSetRenderTargets", "RSSetViewports", "Map", "Flush", "UpdateSubresource", "Draw", "OMSetDepthStencilState", "OMSetBlendState"};
struct PassRig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Buffer *def = nullptr, *read = nullptr, *dyn = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11Query* stats = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  ID3D11BlendState* bs = nullptr;
  ID3D11Predicate* drawn = nullptr;  // something was drawn: a block under it runs
  Stub s[kStubs];
  uint32_t tag = 1;
  bool ok = false, goOn = false, ends = false;
  std::string bad;
  void** Vt() const { return *reinterpret_cast<void***>(c); }
  void Is(bool good, const char* what, int k) {
    if (!good) ok = false, bad += std::string(bad.empty() ? "" : "; ") + what + " (" + kStubNames[k] + ")";
  }
};
// One call of each hooked entry, and whether d3d11 did it.
void PassCalls(PassRig& r, const char* what, int k, int most) {  // most: runs of the other program's hook for one call, 0 not asked
  int64_t was[kStubs];
  for (int i = 0; i < kStubs; ++i) was[i] = r.s[i].Calls();
  ID3D11DeviceContext* const c = r.c;
  c->OMSetRenderTargets(1, &r.rtv, nullptr);
  ID3D11RenderTargetView* got = nullptr;
  c->OMGetRenderTargets(1, &got, nullptr);
  if (got) got->Release();
  const D3D11_VIEWPORT vp{0, 0, static_cast<float>(1 + r.tag % 8), 4, 0, 1};
  c->RSSetViewports(1, &vp);
  D3D11_VIEWPORT is{};
  UINT n = 1;
  c->RSGetViewports(&n, &is);
  const uint32_t bytes[4] = {++r.tag, 0, 0, 0};
  c->UpdateSubresource(r.def, 0, nullptr, bytes, 0, 0);
  c->VSSetShader(r.vs, nullptr, 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->Begin(r.stats);
  c->Draw(3, 0);
  c->End(r.stats);
  c->Flush();
  c->CopyResource(r.read, r.def);
  D3D11_MAPPED_SUBRESOURCE m{};
  uint32_t held = 0;
  const bool mapped = SUCCEEDED(c->Map(r.read, 0, D3D11_MAP_READ, 0, &m));
  if (mapped) held = *static_cast<const uint32_t*>(m.pData), c->Unmap(r.read, 0);
  D3D11_QUERY_DATA_PIPELINE_STATISTICS st{};
  for (int i = 0; i < 30000 && c->GetData(r.stats, &st, sizeof(st), 0) == S_FALSE; ++i) Sleep(1);
  const bool did = got == r.rtv && is.Width == vp.Width && mapped && held == r.tag && st.IAVertices == 3;
  if (!did) printf("     %s (%s): target %d viewport %d map %d content %u/%u vertices %llu\n", what, kStubNames[k], got == r.rtv, is.Width == vp.Width, mapped, held, r.tag, static_cast<unsigned long long>(st.IAVertices));
  r.Is(did, what, k);
  if (most)
    for (int i = 0; i < 6; ++i) r.Is(r.s[i].Calls() - was[i] <= most, "the other program's hook ran too often for a call", i);
}
void PassForget() {
  for (auto& u : fixdepth::g_under) u = d3ds::Under{};
  for (auto& u : w1::g_under) u = d3ds::Under{};
}
bool PassArm(PassRig& r) {
  namespace fd = fixdepth;
  if (!fd::ArmOm()) return false;
  const bool us = fd::UsSlots() && fd::ArmUsEntries(fd::g_armTable);
  fd::ArmDraws();
  return us && fd::g_drawArmed && r.Vt()[r.s[0].slot] == reinterpret_cast<void*>(&fd::OmHook);
}
void InPassArms(void* p) {
  auto& r = *static_cast<PassRig*>(p);
  namespace fd = fixdepth;
  ptiming::g_topTid = GetCurrentThreadId();
  void** const vt = r.Vt();
  r.ok = true;
  void* const flush = vt[r.s[3].slot];  // the one of these entries that d3d11 does not write again (FixedEntry)
  const uint64_t breaks = fd::g_cycleBreaks.load();
  // The other program came after our first passes: d3d11's entries were seen. It hooks again in each pass, over ours and its own below: twice in the
  // chain then, and run twice.
  PassForget();
  for (int round = 0; round < 3; ++round) {
    r.Is(PassArm(r), "not armed", 0);
    PassCalls(r, round ? "a pass over the other program's hooks" : "a pass on d3d11's table", 0, 1);
    for (int k = 0; k < 6; ++k) r.s[k].In(vt);
    PassCalls(r, "the rest of the pass", 0, round ? 2 : 1);
    fd::DisarmOm();
    PassCalls(r, "between two passes", 0, 1);
  }
  for (int k = 0; k < 6; ++k) r.s[k].Out(vt);
  d3ds::WriteTablePointer(&vt[r.s[3].slot], flush);
  // The pass may also have left an entry of ours below: what the other program found when it hooked.
  fd::DisarmOm();
  for (int k = 0; k < 6; ++k)
    if (!d3ds::AdoptableOrig(vt[r.s[k].slot], nullptr)) d3ds::EntryFromD3d11(r.c, r.s[k].slot);
  // It was there before our first pass, and it alone knew d3d11's entry until it took ours for it.
  for (int k : {0, 1, 2, 3, 4, 5, -1}) {
    const bool none = k < 0;  // the last time nobody has d3d11's Flush
    if (none) k = 3, r.goOn = fd::g_cycleBreaks.load() == breaks && !fd::g_cycleLatched.load() && !fd::g_fault.load();
    if (none) d3ds::g_entryMissed = d3ds::kEntryTries;
    PassForget();
    r.s[k].In(vt);
    r.Is(PassArm(r), "not armed over a hook that was there first", k);
    PassCalls(r, "over a hook that was there first", k, 1);
    r.s[k].In(vt);
    PassCalls(r, "the first hook in once more, over ours", k, 0);
    fd::DisarmOm();
    PassCalls(r, "after that pass", k, 0);
    if (none) r.ends = fd::g_cycleLatched.load() && !fd::ArmOm() && fd::g_armTable == nullptr, d3ds::g_entryMissed = 0;
    if (k == 3) d3ds::WriteTablePointer(&vt[r.s[3].slot], flush);
    if (vt[r.s[k].slot] == r.s[k].At()) d3ds::EntryFromD3d11(r.c, r.s[k].slot);
    r.Is(d3ds::AdoptableOrig(vt[r.s[k].slot], nullptr), "the table is not d3d11's again", k);
  }
}
void WaterBlocks(void* p) {
  auto& r = *static_cast<PassRig*>(p);
  ptiming::g_topTid = GetCurrentThreadId();
  void** const vt = r.Vt();
  r.ok = true;
  auto test = [&](const char* what, const Stub* in) {
    r.Is(w1::BeginTest(), what, 6);
    if (in) in[6].In(vt), in[7].In(vt);
    const UINT want = 7 + r.tag++ % 50;  // not what is bound already
    r.c->OMSetDepthStencilState(r.dss, want);
    const float f[4] = {1, 2, 3, 4};
    r.c->OMSetBlendState(r.bs, f, want);
    w1::EndTest();
    ID3D11DepthStencilState* d = nullptr;
    ID3D11BlendState* b = nullptr;
    UINT ref = 0, mask = 0;
    float g[4] = {};
    r.c->OMGetDepthStencilState(&d, &ref);
    r.c->OMGetBlendState(&b, g, &mask);
    r.Is(d == r.dss && ref == want, what, 6), r.Is(b == r.bs && g[1] == 2 && mask == want, what, 7);
    if (d) d->Release();
    if (b) b->Release();
  };
  auto block = [&](const char* what, const Stub* in) {
    r.Is(w1::BeginUnpred(r.drawn), what, 4);
    if (in) in[4].In(vt);
    const uint32_t bytes[4] = {++r.tag, 0, 0, 0};
    r.c->UpdateSubresource(r.def, 0, nullptr, bytes, 0, 0);
    w1::EndUnpred();
    r.c->CopyResource(r.read, r.def);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(r.c->Map(r.read, 0, D3D11_MAP_READ, 0, &m))) r.Is(*static_cast<const uint32_t*>(m.pData) == r.tag, what, 4), r.c->Unmap(r.read, 0);
  };
  for (int first = 0; first < 2; ++first) {
    PassForget();
    if (first)
      for (int k : {4, 6, 7}) r.s[k].In(vt);
    else test("the sea test on d3d11's table", nullptr), block("a block on d3d11's table", nullptr);
    test("hooked over in the sea test", r.s), test("the next sea test", nullptr);
    if (first) r.s[4].In(vt);
    block("hooked over in a block", r.s), block("the next block", nullptr);
    d3ds::EntryFromD3d11(r.c, r.s[4].slot);
  }
}
// A mod that keeps its hooks in DCS's context table: from inside its own hook of OMSetRenderTargets, so at every target change, and at every present it
// hooks each of its slots again that does not show its hook, and takes what it finds there as the original. Ours over it is such a find: from then on each
// has the other as its original. Its functions are C++ in this image, but the table gets jumps to them from outside it: another program's to the module.
struct Rehooker {
  static constexpr int kN = 3;
  inline static const char* const kNames[kN] = {"OMSetRenderTargets", "PSSetShaderResources", "PSSetShader"};
  inline static void** vt = nullptr;
  inline static int slot[kN] = {}, runs[kN] = {}, taken = 0;  // taken: hooks of the module's taken as an original
  inline static void *entry[kN] = {}, *orig[kN] = {};
  inline static bool early = false;       // hooks again before its call goes on, not after
  inline static uintptr_t deepest = 0;    // the lowest stack address any of its hooks ran at
  static void Install() {
    for (int k = 0; k < kN; ++k) {
      if (vt[slot[k]] == entry[k]) continue;
      orig[k] = vt[slot[k]];
      taken += d3ds::InPayload(orig[k]);
      d3ds::WriteTablePointer(&vt[slot[k]], entry[k]);
    }
  }
  static void Ran(int k) {
    ++runs[k];
    const uintptr_t here = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
    if (here < deepest) deepest = here;
  }
  static void STDMETHODCALLTYPE Om(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
    Ran(0);
    if (early) Install();
    reinterpret_cast<decltype(&Om)>(orig[0])(c, n, r, d);
    if (!early) Install();
  }
  static void STDMETHODCALLTYPE Srv(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) {
    Ran(1);
    reinterpret_cast<decltype(&Srv)>(orig[1])(c, s, n, v);
  }
  static void STDMETHODCALLTYPE Ps(ID3D11DeviceContext* c, ID3D11PixelShader* s, ID3D11ClassInstance* const* i, UINT n) {
    Ran(2);
    reinterpret_cast<decltype(&Ps)>(orig[2])(c, s, i, n);
  }
  static void Make(uint8_t* at) {  // jmp [rip+0]; the function's address
    static const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};
    void* const to[kN] = {reinterpret_cast<void*>(&Om), reinterpret_cast<void*>(&Srv), reinterpret_cast<void*>(&Ps)};
    for (int k = 0; k < kN; ++k, at += 16) memcpy(at, jmp, sizeof(jmp)), memcpy(at + 6, &to[k], 8), entry[k] = at, slot[k] = DcsQv_ContextSlot(kNames[k]);
  }
};
struct RehookRig {
  PassRig* r = nullptr;
  ID3D11RenderTargetView* rtv[2] = {};
  ID3D11ShaderResourceView* srv[2] = {};
  ID3D11PixelShader* ps[2] = {};
  sf::Ctx* c1 = nullptr;
  ID3DDeviceContextState* st = nullptr;
  bool first = false;  // the mod was there before our first pass
  bool ok = false;     // every pass armed, every binding the one just set
  int frames = 0, most = 0;
  uint64_t draws = 0, drawn = 0;
  size_t stack = 0;
};
// Frames as DCS makes them with the overlay arm: four views, each a pass of two targets with their shader, texture and draw, a target change between two
// passes; now and then d3d11 writes its table again (a middleware's state swap) before the mod's present.
void RehookFrames(void* p) {
  auto& x = *static_cast<RehookRig*>(p);
  namespace fd = fixdepth;
  ID3D11DeviceContext* const c = x.r->c;
  void** const vt = x.r->Vt();
  ptiming::g_topTid = GetCurrentThreadId();
  Rehooker::vt = vt, Rehooker::taken = 0;
  x.ok = true;
  const auto target = [&](int k) {
    memset(Rehooker::runs, 0, sizeof(Rehooker::runs));
    const uintptr_t here = Rehooker::deepest = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
    c->OMSetRenderTargets(1, &x.rtv[k], nullptr);
    ID3D11RenderTargetView* t = nullptr;
    c->OMGetRenderTargets(1, &t, nullptr);
    if (t) t->Release();
    if (vt[sf::g_slot[sf::kPS]] != sf::kHooks[sf::kPS]) sf::Lost();  // the filter's next site finds it so
    c->PSSetShader(x.ps[k], nullptr, 0);
    ID3D11PixelShader* s = nullptr;
    c->PSGetShader(&s, nullptr, nullptr);
    if (s) s->Release();
    c->PSSetShaderResources(0, 1, &x.srv[k]);
    ID3D11ShaderResourceView* v = nullptr;
    c->PSGetShaderResources(0, 1, &v);
    if (v) v->Release();
    c->Draw(3, 0);
    ++x.draws;
    if (t != x.rtv[k] || s != x.ps[k] || v != x.srv[k]) {
      if (x.ok) printf("     frame %d target %d: target %d shader %d texture %d\n", x.frames, k, t == x.rtv[k], s == x.ps[k], v == x.srv[k]);
      x.ok = false;
    }
    for (int n : Rehooker::runs) x.most = (std::max)(x.most, n);
    x.stack = (std::max)(x.stack, static_cast<size_t>(here - Rehooker::deepest));
  };
  const auto frame = [&](bool swap) {
    c->ClearState();
    c->VSSetShader(x.r->vs, nullptr, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D11_VIEWPORT vp{0, 0, 8, 8, 0, 1};
    c->RSSetViewports(1, &vp);
    c->Begin(x.r->stats);
    for (int view = 0; view < 4; ++view) {
      if (!fd::ArmOm(true)) x.ok = false;
      fd::ArmDraws();
      if (!fd::g_drawArmed) x.ok = false;
      if (view & 1) fd::ArmTpExtendedD3d11Only(vt);  // as the colour pass's arm
      target(0), target(1);
      fd::DisarmOm();
      target(view & 1);
    }
    c->End(x.r->stats);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS n{};
    for (int i = 0; i < 30000 && c->GetData(x.r->stats, &n, sizeof(n), 0) == S_FALSE; ++i) Sleep(1);
    x.drawn += n.IAVertices;
    if (swap) {
      ID3DDeviceContextState* was = nullptr;
      x.c1->SwapDeviceContextState(x.st, &was);
      x.c1->SwapDeviceContextState(was, nullptr);
      if (was) was->Release();
    }
    ++x.frames;
  };
  PassForget();
  if (x.first) Rehooker::Install();
  if (!sf::HookTable()) x.ok = false;
  if (!x.first) frame(false);
  for (int f = 0; f < 40; ++f) Rehooker::Install(), frame(f % 4 == 3);
  sf::UnhookTable();
  d3ds::HaveTableWritten(c, true);  // d3d11's table again, the mod is gone
}
void InPassForeignTests() {
  namespace fd = fixdepth;
  PassRig r;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr, &r.c))) {
    QvSkip("#62 in-pass: no WARP device\n");
    return;
  }
  D3D11_TEXTURE2D_DESC td{8, 8, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  ID3D11Texture2D* t = nullptr;
  if (SUCCEEDED(r.dev->CreateTexture2D(&td, nullptr, &t))) r.dev->CreateRenderTargetView(t, nullptr, &r.rtv), t->Release();
  D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  r.dev->CreateBuffer(&bd, nullptr, &r.def);
  bd = {16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  r.dev->CreateBuffer(&bd, nullptr, &r.read);
  ID3DBlob* code = nullptr;
  const HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  static const char src[] = "float4 main(uint i : SV_VertexID) : SV_Position { return float4(i, i, 0, 1); }";
  if (compile && SUCCEEDED(compile(src, sizeof(src) - 1, nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &code, nullptr)))
    r.dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &r.vs), code->Release();
  const D3D11_QUERY_DESC qs{D3D11_QUERY_PIPELINE_STATISTICS, 0}, qp{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
  r.dev->CreateQuery(&qs, &r.stats);
  r.dev->CreatePredicate(&qp, &r.drawn);
  D3D11_DEPTH_STENCIL_DESC dd{};
  dd.DepthEnable = TRUE, dd.DepthFunc = D3D11_COMPARISON_GREATER, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  r.dev->CreateDepthStencilState(&dd, &r.dss);
  D3D11_BLEND_DESC bl{};
  bl.RenderTarget[0].RenderTargetWriteMask = 3;
  r.dev->CreateBlendState(&bl, &r.bs);
  auto* const stubs = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!r.rtv || !r.def || !r.read || !r.vs || !r.stats || !r.drawn || !r.dss || !r.bs || !stubs || r.c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) {
    Check(false, "#62 in-pass: test device objects");
    return;
  }
  for (int k = 0; k < kStubs; ++k) r.s[k].Make(stubs + 64 * k, DcsQv_ContextSlot(kStubNames[k]));
  r.c->Begin(r.drawn), r.c->End(r.drawn);

  ID3D11Device* const devWas = fd::g_s.dev;
  ID3D11DeviceContext* const ctxWas = fd::g_s.ctx;
  ID3D11DeviceContext1* const ctx1Was = fd::g_s.ctx1;
  const auto tidWas = ptiming::g_topTid.load();
  const bool faultWas = fd::g_fault.load(), otherWas = w1::g_sawOther;
  const uint64_t lostWas = fd::fdexport::g_drawLost.load();
  fd::g_s.dev = r.dev, fd::g_s.ctx = r.c, fd::g_s.ctx1 = nullptr, fd::g_fault = false;
  bool cyc = sftest::R48Cycles(&InPassArms, &r);
  if (!r.bad.empty()) printf("     %s\n", r.bad.c_str());
  Check(!cyc && r.ok, "#62: another program's hook goes in over the in-pass arms' and stays: every call reaches d3d11 once, in and between the passes");
  Check(r.goOn, "#62: ... and the in-pass hooks go on");
  Check(r.ends, "#62: ... but where d3d11's own entry is nowhere to be had: the calls end, the in-pass hooks stay out");
  fd::g_cycleLatched = false;
  if (cyc) return;  // the thread and what it held are lost

  RehookRig x;
  x.r = &r;
  for (int k = 0; k < 2; ++k) {
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex[2] = {};
    if (SUCCEEDED(r.dev->CreateTexture2D(&td, nullptr, &tex[0]))) r.dev->CreateRenderTargetView(tex[0], nullptr, &x.rtv[k]), tex[0]->Release();
    if (SUCCEEDED(r.dev->CreateTexture2D(&td, nullptr, &tex[1]))) r.dev->CreateShaderResourceView(tex[1], nullptr, &x.srv[k]), tex[1]->Release();
    const char* const psrc = k ? "float4 main() : SV_Target { return 1; }" : "float4 main() : SV_Target { return 0; }";
    if (compile && SUCCEEDED(compile(psrc, strlen(psrc), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, nullptr)))
      r.dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &x.ps[k]), code->Release();
  }
  r.c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&x.c1));
  ID3D11Device1* d1 = nullptr;
  if (SUCCEEDED(r.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&d1))))
    d1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &x.st), d1->Release();
  const bool made = x.rtv[0] && x.rtv[1] && x.srv[0] && x.srv[1] && x.ps[0] && x.ps[1] && x.c1 && x.st;
  Check(made, "#62 a mod that hooks again at every target change: test objects");
  if (made) {
    sf::Ctx* const sfCtxWas = sf::g_ctx.load();
    const uint32_t activeWas = sf::g_active;
    const uint64_t omLostWas = fd::fdexport::g_omLost.load(), breaksWas = fd::g_cycleBreaks.load();
    ResetGuard();
    for (int i = 0; i < sf::kHookCount; ++i) sf::g_slot[i] = DcsQv_ContextSlot(sf::kSlotNames[i]);
    sf::g_ctx = x.c1, sf::g_active = sf::kDefaultOps;
    Rehooker::Make(stubs + 64 * kStubs);
    for (int run = 0; run < 4 && !cyc; ++run) {
      x.first = run & 1, Rehooker::early = run >= 2;
      x.ok = false, x.frames = x.most = 0, x.draws = x.drawn = 0, x.stack = 0;
      cyc = sftest::R48Cycles(&RehookFrames, &x);
      const std::string who = std::string("#62 a mod that hooks again at every target change, ") + (Rehooker::early ? "before" : "after") +
                              " its own call, there " + (x.first ? "first" : "after our first passes") + ": ";
      printf("     %d frames, %d of our hooks taken as its original, at most %d runs of a hook of its own for a call, %zu bytes of stack\n", x.frames, Rehooker::taken, x.most, x.stack);
      Check(!cyc && x.ok && Rehooker::taken > 0 && x.frames == (x.first ? 40 : 41), (who + "every pass armed, every binding right").c_str());
      Check(!cyc && x.draws && x.drawn == 3 * x.draws, (who + "every draw reached d3d11 once").c_str());
      Check(!cyc && x.stack < 16 * 1024 && !fd::g_cycleLatched.load() && fd::g_cycleBreaks.load() == breaksWas, (who + "little stack used, no call cut off").c_str());
    }
    if (!cyc) ResetGuard();
    sf::g_ctx = sfCtxWas, sf::g_active = activeWas;
    fd::fdexport::g_omLost = omLostWas;
  }
  fd::g_s.dev = devWas, fd::g_s.ctx = ctxWas, fd::g_s.ctx1 = ctx1Was;
  fd::g_cycleLatched = false, fd::g_fault = faultWas;
  if (cyc) return;
  r.c->ClearState();
  IUnknown* const own[] = {x.rtv[0], x.rtv[1], x.srv[0], x.srv[1], x.ps[0], x.ps[1], x.c1, x.st};
  for (IUnknown* o : own)
    if (o) o->Release();

  ID3D11Device* const instWas = shadowinst::g_device;
  bool (*const standsWas)() = ptiming::g_classStands;
  const uint32_t opsWas = sfilt::g_opMask.load();
  shadowinst::g_device = r.dev, ptiming::g_classStands = [] { return true; }, sfilt::g_opMask = 0;
  r.bad.clear(), r.ok = false;
  cyc = !w1::g_ctx && w1::EnsureDevice() && sftest::R48Cycles(&WaterBlocks, &r);
  if (!r.bad.empty()) printf("     %s\n", r.bad.c_str());
  Check(!cyc && r.ok, "#62: the same over [Water] SkipHiddenWater's hooks: DCS's states and uploads are what they are without");
  shadowinst::g_device = instWas, ptiming::g_classStands = standsWas, sfilt::g_opMask = opsWas, ptiming::g_topTid = tidWas;
  PassForget();
  fd::fdexport::g_drawLost = lostWas, w1::g_sawOther = otherWas;  // what the other program did here, not to the groups after this one
  if (cyc) return;
  ptiming::g_intercept = &w1::Intercept;
  w1::Shutdown();
  r.c->ClearState();
  ID3D11DeviceChild* const all[] = {r.rtv, r.def, r.read, r.vs, r.stats, r.dss, r.bs, r.drawn};
  for (ID3D11DeviceChild* o : all) o->Release();
  SettleGpu(r.dev, r.c);
  r.c->Release();
  r.dev->Release();
  VirtualFree(stubs, 0, MEM_RELEASE);
}

}  // namespace ctxguardtest
