// The evaluate and release hooks
// Part of dlss_views.h, included there in its place (inside its namespace); not a header of its own.


int __cdecl EvalHook(void* ctx, const void* h, const NgxParam* p, void* cb) {
  g_inFlight.fetch_add(1, std::memory_order_seq_cst);
  drep::g_lastEvalQpc.store(drep::NowQpc(), std::memory_order_relaxed);  // DCS evaluates DLSS: the masks are worth drawing (Tick)
  if (GuardAny()) {  // R132 guard after: a handle we released never reaches NGX
    bool hit = false;
    __try {
      hit = GuardHas(h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      hit = false;
    }
    if (hit) {
      g_inFlight.fetch_sub(1, std::memory_order_seq_cst);
      return RefuseEval(h);
    }
  }
  // The repair's state is shared with the worker's idle release (drep::IdleTick): held around our use of it, not
  // across NGX. (Counted in g_inFlight first: the worker frees only with none in flight.)
  AcquireSRWLockExclusive(&drep::g_evalLock);
  if (drep::g_releasePending.load(std::memory_order_acquire)) {
    drep::g_releasePending.store(false);
    __try {
      // The repair or the injection was turned off: what neither uses goes (render thread); both off, the shaders too.
      drep::ReleaseUnused(drep::g_on.load(std::memory_order_relaxed), drep::g_injOn.load(std::memory_order_relaxed));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
  if (g_diagLogs.load(std::memory_order_relaxed) && g_inputsLogged.load(std::memory_order_relaxed) < 4) {
    __try {
      LogInputs(p);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      g_inputsLogged.store(99);
    }
  }
  drep::Saved injSaved;
  // The injection (lights, alpha effects, glass) runs on its own switch, with or without the repair below.
  if (drep::g_injOn.load(std::memory_order_relaxed) && drep::g_tuning.Load()[::dkeys::kEdgeRepairInject] > 0 &&
      !drep::g_injDead.load(std::memory_order_relaxed)) {
    __try {
      drep::Before(ctx, h, const_cast<NgxParam*>(p), &injSaved);  // [DLSS] EdgeRepairInject: emitters' motion
    } __except (drep::CatchFault(GetExceptionCode())) {
      drep::ReleaseHeldSeh();  // what Before held, and DCS's compute state put back
      // A fault: injection off for the session (the tick honours it and logs the code); DCS's parameters are still put
      // back below when Before had recorded them.
      drep::InjFault();
    }
  }
  ReleaseSRWLockExclusive(&drep::g_evalLock);
  const int r = EvalOrig()(ctx, h, p, cb);
  __try {
    drep::RestoreParams(const_cast<NgxParam*>(p), injSaved);
  } __except (drep::CatchFault(GetExceptionCode())) {
  }
  if (r == kNgxSuccess && drep::g_on.load(std::memory_order_relaxed)) {
    AcquireSRWLockExclusive(&drep::g_evalLock);
    __try {
      drep::After(ctx, h, p);  // [DLSS] EdgeRepair
    } __except (drep::CatchFault(GetExceptionCode())) {
      drep::ReleaseHeldSeh();  // what After held, and DCS's compute state put back
      drep::RepairFault();     // off for the session (logged once, with the exception code)
    }
    ReleaseSRWLockExclusive(&drep::g_evalLock);
  }
  g_inFlight.fetch_sub(1, std::memory_order_seq_cst);
  if (g_on.load(std::memory_order_relaxed)) {
    const int i = CountEval(h, r);
    if (r == kNgxSuccess && g_relOn.load(std::memory_order_relaxed)) MaybeRelease(i);
  }
  return r;
}
int __cdecl ReleaseHook(void* h) {
  if (GuardAny() && GuardHas(h)) {  // R132: DCS releasing a handle we released: no double free
    const uint64_t k = g_swallowed.fetch_add(1) + 1;
    if (k <= 8) {
      try {
        const int i = FindAny(h);
        Log("dlss release: DCS released handle 0x%llx (id %u, set %u) that DcsQvCull had released: swallowed (success "
            "returned, NGX not called)",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), i >= 0 ? g_f[i].id : 0u,
            i >= 0 ? g_f[i].set : 0u);
      } catch (...) {
      }
    }
    return kNgxSuccess;
  }
  const bool on = g_on.load(std::memory_order_relaxed);
  const int i = on ? FindGuarded(h) : -1;
  const ReleaseFn o = g_releaseOrig.load(std::memory_order_acquire);
  const int r = (o ? o : reinterpret_cast<ReleaseFn>(g_release.tramp))(h);
  if (on) {
    try {
      NoteRelease(i, h, r);
    } catch (...) {
    }
  }
  return r;
}

// Worker: the two observation hooks (once the core is up; the CreateFeature hook is the R122 one).
void Install() {
  for (int k = 0; k < 2; ++k) {
    std::atomic<int>& st = k ? g_releaseState : g_evalState;
    if (st.load() != 0) continue;
    Detour* d = k ? &g_release : &g_eval;
    uint8_t* target = k ? g_testReleaseTarget : g_testEvalTarget;
    if (!target) {
      HMODULE core = GetModuleHandleW(kNgxCore);
      if (!core) return;  // retried by the next tick
      target = reinterpret_cast<uint8_t*>(GetProcAddress(core, d->name));
      if (!target) {
        st = -1;
        Log("dlss life: the NGX core has no %s export; not instrumented", d->name);
        continue;
      }
    }
    const int r = InstallDetour(target, k ? reinterpret_cast<void*>(&ReleaseHook) : reinterpret_cast<void*>(&EvalHook), d);
    if (r < 0) {
      st = -1;
      char code[200];
      DescribeCode(target, code, sizeof code);
      Log("dlss life: %s not hooked: %s (%s); not instrumented", d->name, DetourError(r), code);
      continue;
    }
    if (k)
      g_releaseOrig.store(reinterpret_cast<ReleaseFn>(d->tramp), std::memory_order_release);
    else
      g_evalOrig.store(reinterpret_cast<EvalFn>(d->tramp), std::memory_order_release);
    st = 1;
    Log("dlss life: %s hooked (%s; %s)", d->name,
        r == 2 ? "earlier payload's patch reused" : r == 3 || r == 4 ? "chained in front of another program's hook" : "patched",
        g_verbose || !g_relKey ? "observation only, pass-through" : "lifetime tracking for [DLSS] ReleaseIdleSets");
  }
}

// Worker tick: the keys, the kill switch, a closed load's totals, the 10 s summary (Instrument only). R132: release
// (ReleaseIdleSets) turns the tracking on too; releasing needs both observation hooks and the guard block.
void Tick(bool key, bool killed, bool release = false, int releaseAfter = static_cast<int>(kRuleMinEvals)) {
  g_key = key;
  g_verbose = key;
  g_relKey = release;
  g_relN = static_cast<uint64_t>(releaseAfter > 0 ? releaseAfter : static_cast<int>(kRuleMinEvals));
  const bool on = (key || release) && !killed;
  const bool was = g_on.exchange(on);
  if (on && key && !g_onLogged) {
    g_onLogged = true;
    Log("dlss life: on ([DLSS] Instrument=1, dev): DLSS creations, evaluations and releases are counted (read-only); "
        "a summary every %.0f s and at each mission load", kSummarySec);
  }
  // R132: releasing.
  const bool canRel = on && release && !g_relLatched.load() && !g_noMore.load() && g_evalState.load() == 1 &&
                      g_releaseState.load() == 1;
  bool relNow = false;
  if (canRel) {
    relNow = GuardEnsure();
    if (!relNow) Latch("no memory for the guard block");
  }
  const bool relWas = g_relOn.exchange(relNow);
  if (relNow && !relWas) {
    if (!g_relLogged)
      Log("dlss release: on ([DLSS] ReleaseIdleSets=1, ReleaseAfterEvals=%llu): DLSS feature sets DCS no longer "
          "evaluates are released on DCS's render thread once each handle of the newest set has %llu evaluations since "
          "the last mission event; one set per frame, never during a load; released handles are guarded",
          static_cast<unsigned long long>(g_relN.load()), static_cast<unsigned long long>(g_relN.load()));
    else
      Log("dlss release: resumed");
    g_relLogged = true;
  } else if (!relNow && relWas && !g_relLatched.load()) {
    Log("dlss release: paused (%s)", killed ? "kill switch" : !release ? "[DLSS] ReleaseIdleSets=0" : "stopping");
  }
  if (!on) {
    if (was) Log("dlss life: counting paused (%s)", killed ? "kill switch" : "[DLSS] Instrument=0");
    return;
  }
  std::lock_guard<std::mutex> lock(g_mx);
  const int64_t now = Now();
  if (g_loadOpen && now - g_lastCreate > Ticks(kLoadDoneSec)) {
    LoadTotalsLocked(now);
    g_loadOpen = false;
  }
  if (!key) return;  // summaries: Instrument only
  if (!g_lastSummary) g_lastSummary = now;
  if (now - g_lastSummary < Ticks(kSummarySec)) return;
  const bool nothing = g_evalTotal.load() == g_evalAtSummary && !g_changes;
  if (nothing && g_lastIdle) {
    g_lastSummary = now;  // nothing new since an idle summary: skipped
    return;
  }
  SummaryLocked("periodic", now);
}

// R132: a mission event (the Lua hook's onMissionLoadBegin / onSimulationStop / own slot change, through the loader):
// the release proof starts again (N new evaluations of the newest set after this point).
void NoteMissionEvent() {
  g_gateGen.fetch_add(1, std::memory_order_acq_rel);
  g_changeGen.fetch_add(1, std::memory_order_acq_rel);
  // [DLSS] EdgeRepair diagnostics: the summary line (worker tick) and each view's 'first view' line again.
  drep::g_missionGen.fetch_add(1, std::memory_order_acq_rel);
  drep::g_summaryReq.store(true, std::memory_order_release);
}
// R132: DCS is shutting down (quiesce) or the payload stops: never another release.
void NoteNoMore(const char* why) {
  const bool was = g_noMore.exchange(true);
  g_relOn = false;
  if (!was && g_relKey) {
    try {
      RelStatus(why);
    } catch (...) {
    }
  }
}
// R132, payload stop: the two observation hooks go to pass-through, or, when handles we released are still guarded,
// to the guard block's persistent filters (which then go on to the trampolines).
void StopHooks() {
  GuardData* d = Gd();
  if (d && d->count.load() && g_eval.slot && g_eval.tramp && g_release.slot && g_release.tramp) {
    d->evalTramp = g_eval.tramp;
    d->relTramp = g_release.tramp;
    InterlockedExchangePointer(g_eval.slot, g_guardBase + kEvalFilterOff);
    InterlockedExchangePointer(g_release.slot, g_guardBase + kRelFilterOff);
    return;
  }
  Release(&g_eval);
  Release(&g_release);
}

// Tests: a fresh table and clock state (the detours stay, as in DCS).
void ResetForTest() {
  std::lock_guard<std::mutex> lock(g_mx);
  for (auto& f : g_f) ResetEntry(f);
  g_n = 0, g_on = false, g_key = false;
  g_evalTotal = g_evalFail = g_untracked = g_evalFault = g_releases = g_dropped = 0;
  g_evalState = 0, g_releaseState = 0;
  g_eval = Detour{"NVSDK_NGX_D3D11_EvaluateFeature"};
  g_release = Detour{"NVSDK_NGX_D3D11_ReleaseFeature"};
  g_evalOrig = nullptr, g_releaseOrig = nullptr;
  g_load = g_set = g_setFirst = g_loadFirst = 0, g_prevW = g_prevH = 0;
  g_lastCreate = g_loadStart = 0, g_loadOpen = false, g_lastSummary = 0;
  g_evalAtSummary = g_untrackedAtSummary = g_failAtSummary = g_releasesAtSummary = 0, g_changes = 0;
  g_lastIdle = g_onLogged = g_pausedLogged = g_fullLogged = g_cheekyLogged = false;
  g_cap = nullptr, g_statsCb = nullptr, g_capTries = 0;
  g_testEvalTarget = g_testReleaseTarget = nullptr;
  g_testClock = nullptr, g_testVram = nullptr, g_testPriv = nullptr, g_testCapParams = nullptr;
  // R132 (the guard block is left allocated: a test may still call through its filters)
  g_verbose = false, g_relOn = false, g_relKey = false, g_relN = kRuleMinEvals, g_relLatched = false, g_noMore = false;
  g_gateGen = 0, g_changeGen = 0, g_checkedGen = ~0u, g_newestSetA = 0, g_lastCreateA = 0, g_inFlight = 0;
  g_lastRelEval = 0, g_creating = 0, g_releasing = 0;
  g_ourSets = g_ourFeats = g_refusedEvals = g_swallowed = g_refusedSets = g_relFaults = g_relFailed = g_relBusy = 0;
  g_latchWhy = "", g_relLogged = false;
  g_guardBase = nullptr;
  g_testFaultOn = nullptr;
  SetEnvironmentVariableW(kGuardEnv, nullptr);
}
