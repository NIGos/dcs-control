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
// Included from test_main.cpp after r146_test.h (its fake proxy class) and split_filter_test.h (the fake module).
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
  subvar::NoWrap noWrap;  // d3d11's own table: the submit variant's private table is never rewritten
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
  subvar::NoWrap noWrap;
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

}  // namespace ctxguardtest
