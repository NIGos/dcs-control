// Config thread: mappings, install and uninstall, statistics lines, Tick
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Control (config thread)
// ---------------------------------------------------------------------------

bool g_faultLogged = false;
ULONGLONG g_lastLog = 0, g_lastOpen = 0;

void OpenMappings() {
  if (!g_gridMap && g_gridOn.load()) {
    g_gridMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 16384, GridName().c_str());
    if (g_gridMap) {
      void* v = MapViewOfFile(g_gridMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DepthGrid));
      if (!v) {
        CloseHandle(g_gridMap);
        g_gridMap = nullptr;
      } else {
        g_gridView = v;
      }
    }
  }
  if (!g_depthMap && g_coneOn.load()) {
    g_depthMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, DepthName().c_str());
    if (g_depthMap) {
      void* v = MapViewOfFile(g_depthMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DepthIn));
      if (!v) {
        CloseHandle(g_depthMap);
        g_depthMap = nullptr;
      } else {
        g_depthView = v;
      }
    }
  }
  if (!g_gazeMap) {
    const std::wstring gazeName = GazeName();
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, gazeName.c_str());
    bool owned = false;
    if (!h && g_testGaze.load()) {
      h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, gazeName.c_str());
      owned = h != nullptr;
    }
    if (h) {
      void* v = MapViewOfFile(h, owned ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0, sizeof(GazeOut));
      if (v) {
        g_gazeMap = h;
        g_gazeOwned = owned;
        g_gazeView = v;
        Log("fixation depth: %ls %s", gazeName.c_str(),
            owned ? "created by the test gaze writer (no pupil shift layer)" : "opened (pupil shift layer)");
      } else {
        CloseHandle(h);
      }
    }
  }
}

// The last records say "not valid" (the views stay mapped).
void InvalidateRecords() {
  if (void* v = g_gridView.load()) SeqWrite(v, DepthGrid{});
  if (void* v = g_depthView.load()) SeqWrite(v, DepthIn{});
}
void CloseMappings() {
  if (void* v = g_gridView.exchange(nullptr)) {
    DepthGrid g{};  // a last record: not valid
    SeqWrite(v, g);
    UnmapViewOfFile(v);
  }
  if (g_gridMap) CloseHandle(g_gridMap);
  g_gridMap = nullptr;
  if (void* v = g_depthView.exchange(nullptr)) {
    DepthIn d{};  // a last record: not valid
    SeqWrite(v, d);
    UnmapViewOfFile(v);
  }
  if (g_depthMap) CloseHandle(g_depthMap);
  g_depthMap = nullptr;
  if (void* v = g_gazeView.exchange(nullptr)) UnmapViewOfFile(v);
  if (g_gazeMap) CloseHandle(g_gazeMap);
  g_gazeMap = nullptr;
  if (void* v = g_eyeBoostView.exchange(nullptr)) UnmapViewOfFile(v);
  if (g_eyeBoostMap) CloseHandle(g_eyeBoostMap);
  g_eyeBoostMap = nullptr;
  g_lastEyeBoostOpen = 0;
  g_gazeOwned = false;
  g_testWriterSeq = 0;
  g_testWriterYielded = false;
}

bool g_ckWith = false;  // installed with the cockpit ipd option wanted
bool g_maskWith = false;  // R65: installed with the cockpit mask export wanted
bool g_depthWith = false;  // R69: installed with the cockpit depth companion wanted
bool g_motionWith = false;  // R70: installed with the motion-vector companion wanted
bool g_symWith = false;  // R95: installed with the symbology companion wanted
bool FinishUninstall(bool keepExports);  // below
bool Install() {
  if (g_installed.load()) return true;
  if (!FinishUninstall(true)) return false;  // a call of DCS's is still inside since the last uninstall: tried again
  if (!CompileShaders()) {
    static bool logged = false;
    if (!logged) {
      Log("fixation depth: compute shader not compiled (%s); not retried this session", g_compileError.c_str());
      static PartStatus status{"fixation depth"};  // C5: the latched failure as a part status
      status.Set("off (safety: compute shader not compiled)");
    }
    logged = true;
    return false;
  }
  ptiming::Install();
  if (!ptiming::g_orig) return false;
  g_fault = false;
  g_seqN = 0;          // R69: nothing recorded by a previous install is used (no references held on them)
  if (g_passMv) g_passMv->Release();  // R70
  g_passMv = nullptr;
  if (g_runMv) g_runMv->Release();
  g_runMv = nullptr;
  g_traceDsvN = 0;
  g_gbBegun = false;
  g_faultSite = 0;  // R69: the next fault of this install is reported
  g_faultLogged = false;
  g_workerStop = false;
  fdexport::g_stopping = false;
  fdexport::g_releaseReq = false;
  fdexport::SeedGeneration();
  fdexport::ResetFrameState();
  if (g_worker) {  // a stop always joins first; a leftover object here is finished
    if (g_worker->joinable()) g_worker->join();
    delete g_worker;
  }
  g_worker = new std::thread([] { qvexit::RunVoid(&WorkerLoop); });
  OpenMappings();
  // D3D objects created here when DCS's device is known (CreateComputeShader
  // can take milliseconds in the driver: not on the render thread); else the
  // render thread creates them at the first GBufferPass.
  {
    ID3D11Device* dev = shadowinst::g_device;
    if (dev)
      dev->AddRef();
    else if (sfilt::Ctx* c = sfilt::g_ctx.load())
      c->GetDevice(&dev);
    else
      dev = pdev::Device();  // [General] PerceptionOnly: neither of them is installed
    if (dev) {
      if (!EnsureDevice(dev)) ReleaseD3D();
      dev->Release();
    }
  }
  UnsyncViewCount();  // R46 / R48: the render thread may be mid-frame (before the boundary callback goes in)
  cpass::g_tp.open = false;
  ptiming::g_depthBoundary = &OnBoundary;
  g_fault.SetStop(false);
  sfilt::g_afterEcl = &AfterEclEntry;
  // Called from split_filter.h's ExecuteCommandList hook: its context table guard keeps that hook in with
  // [D3D] SplitFilter off (an engine part: the worker's engine tick installs it, never in PerceptionOnly).
  sfilt::GuardWant(sfilt::kGuardFixDepth);
  g_maskWith = cmask::Wanted();
  g_depthWith = cmask::DepthWanted();
  g_motionWith = cmask::MotionWanted();
  g_symWith = cmask::SymWanted();  // R95
  cmask::Install();  // R65: block mapped, xrEndFrame hooked (before the callback goes in: nothing to commit yet)
  g_installed = true;
  g_ckWith = ckipd::Wanted();
  if (g_ckWith) ckipd::Start();
  Log("fixation depth: on (%ls%ls%ls, reads %ls)%s", g_coneOn.load() ? DepthName().c_str() : L"",
      g_coneOn.load() && g_gridOn.load() ? L" and " : L"", g_gridOn.load() ? GridName().c_str() : L"",
      GazeName().c_str(),
      fdexport::g_on.load() ? "; far depth export on (focus views to Quad Views' DcsVr_QuadViewsDepth)" : "");
  return true;
}

// Far depth export at uninstall: the render thread releases the layer's
// references and our copies at its next pass boundary (bounded wait). When it
// does not come (DCS not rendering), ReleaseD3D does it on this thread.
void FarReleaseOnRenderThread() {
  fdexport::g_stopping = true;  // no new copy or push from now on
  if (!fdexport::g_on.load()) return;
  fdexport::g_releaseDone = false;
  fdexport::g_releaseReq = true;
  const ULONGLONG deadline = GetTickCount64() + 300;
  while (!fdexport::g_releaseDone.load() && GetTickCount64() < deadline) Sleep(1);
  fdexport::g_releaseReq = false;
  if (!fdexport::g_releaseDone.load())
    Log("far depth: the render thread did not reach a pass boundary within 300 ms; Quad Views' references are "
        "released from the uninstall");
}

// Callback out and drained, worker joined, D3D objects released, mappings
// closed. Safe to call when not installed. R85: keepExports (an export key
// switched, Tick) keeps the cockpit exports' shared set held (cockpit_mask.h
// top, 11.); false (Shutdown: the payload stop or reload) releases it.
// The last uninstall left a call of DCS's inside a hook or the boundary callback: everything it uses stays as it is
// (the colour pass's objects too) and the hooks keep forwarding only, until FinishUninstall finds it gone (the next
// Install or Uninstall, once a second from Tick; at a payload stop never: a leak, never a use after free).
std::atomic<bool> g_keptInside{false};
// The uninstall's last step: everything the hooks and the boundary callback use. Only with none of them inside, our
// entries out of the table and the stop bit set; the stop bit goes last (g_s.ctx is null then: a call later still
// only forwards too).
void ReleaseAfterUninstall(bool keepExports) {
  // Slots never mapped: nothing outstanding on our side (queries and copies
  // complete on their own). Unmap is never pending: we unmap at once.
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    g_jobs.clear();
  }
  g_trOpen = false;
  g_hdrArmOwn = false;
  g_cpView = g_cpLearnView = -1;  // R42
  g_cpTpAdded = false;  // R47 (the entries went with the arm)
  g_cpSynced = false;  // R46
  cpass::g_tp.open = false;
  g_cpArmOwn = g_cpLearnArmOwn = false;
  g_cpDrawView = -1;  // R58: a draw between its ToneDrawPre and DrawPost restores by it
  g_cpAct = 0;
  g_stTmView = -1;  // R94
  g_stArmOwn = false;
  g_mkArmOwn = false;   // [DLSS] EdgeRepairLightMask
  g_szView = -1, g_szArmOwn = false, g_szPass = nullptr, g_tpAddedGs = 0;  // [Color] StarSize
  starsz::DropHeld();
  g_etrArmOwn = false;  // the effects trace
  MaskKeepDrop();
  auto drop = [](auto*& p) {
    if (p) p->Release();
    p = nullptr;
  };
  drop(g_cmp.rtv);  // DCS's RTV, AddRef'd by DrawPre and released by DrawPost's CmpFinish
  g_cmp = Cmp{};
  g_cmpPassView = -1;
  drop(g_tinyCb);
  g_tinyDev = nullptr;
  g_usNormal = g_us1Normal = nullptr;
  HdrRelease();
  g_overlayArm = false;
  drop(g_passDsv);
  cmask::Uninstall(keepExports);  // R65: the block inactive; R85: the shared set held or released
  fdexport::DropFrameModule();  // R91: a frame's Quad Views module reference whose frame end did not come
  drop(g_passMv);  // R70: the MV targets of DCS held for the motion export
  drop(g_runMv);
  g_maskWith = false;
  g_depthWith = false;
  g_motionWith = false;
  g_symWith = false;  // R95
  g_mkPass = false;  // [DLSS] EdgeRepairLightMask: the masks, their views and the pixel shader (registry cleared first)
  g_mkReplay = false;
  g_mkDepthNext = false;
  g_mkView = -1;
  g_mkCockpit = g_mkDecal = false;
  for (auto& fr : g_mkFrame) fr = ~0ull;
  MaskTargetDrop(), MaskCarryDrop(), g_mkPsCheck.Drop(), CensusDrop();  // the replays' held colour target
  EffectsTraceCloseClass();  // the effects trace: its open class's target reference
  g_etrPass = false;
  MaskRelease();
  symtr::Reset();  // R94: its copies and the targets it holds (before the device reference goes)
  ReleaseD3D();
  CloseMappings();
  g_fault.SetStop(false);
  Log("fixation depth: off");
}
// The latched fault, once per install.
void LogFaultOnce() {
  if (!g_fault.load() || g_faultLogged) return;
  // R69: where (the site by number and name; the address as module + offset).
  const uintptr_t at = g_faultAddr.load();
  HMODULE mod = nullptr;
  wchar_t name[MAX_PATH] = L"?";
  if (at && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(at), &mod) && mod) {
    wchar_t full[MAX_PATH] = {};
    if (GetModuleFileNameW(mod, full, MAX_PATH)) {
      const wchar_t* sl = wcsrchr(full, L'\\');
      wcsncpy_s(name, sl ? sl + 1 : full, _TRUNCATE);
    }
  }
  Log("fixation depth: fault latched (SEH at site %d, %s; code 0x%08x, address %ls+0x%llx); "
      "publishing stopped until the payload reloads",
      g_faultSite.load(), FaultSiteName(g_faultSite.load()), g_faultCode.load(), name,
      static_cast<unsigned long long>(mod ? at - reinterpret_cast<uintptr_t>(mod) : at));
  g_faultLogged = true;
}
// What an uninstall kept for a call still inside goes once that call has left. True: nothing is kept.
bool FinishUninstall(bool keepExports) {
  if (!g_keptInside.load()) return true;
  if (g_busy.Count() || cmask::XrInside() || !ckipd::NoneInside() || !StopRearmsAndWait(0)) return false;
  // Again: the first one kept what the call may have been using, and its open pass.
  if (!ckipd::Stop(true)) return false;
  // A callback that was inside may have armed since (it had read the stop bit before it was set).
  if (!EntriesOutAndWait(0) || g_busy.Count()) return false;
  SweepEntries();
  LogFaultOnce();  // one latched since the uninstall: the next install clears it
  Log("fixation depth: the call still running at the uninstall has ended: its objects released");
  ReleaseAfterUninstall(keepExports);
  g_keptInside = false;
  return true;
}
void Uninstall(bool keepExports = true) {
  if (!g_installed.load()) {
    FinishUninstall(keepExports);
    return;
  }
  cmask::UninstallHook();  // R65: xrEndFrame hook out and drained; no new capture or commit
  FarReleaseOnRenderThread();  // while the callback is still in
  if (ckipd::g_on.load()) {
    // A cockpit ipd pass still open is closed on the render thread (restore, arm), bounded like far depth's.
    g_ckCloseDone = false;
    g_ckCloseReq = true;
    const ULONGLONG deadline = GetTickCount64() + 300;
    while (!g_ckCloseDone.load() && GetTickCount64() < deadline) Sleep(1);
    g_ckCloseReq = false;
  }
  if (!g_installed.exchange(false)) return;
  sfilt::g_afterEcl = nullptr;
  sfilt::GuardDrop(sfilt::kGuardFixDepth);
  ckipd::g_on = false;  // the upload hooks forward DCS's bytes from now on
  ptiming::BoundaryFn me = &OnBoundary;
  ptiming::g_depthBoundary.compare_exchange_strong(me, nullptr);
  for (int i = 0; i < 200 && g_busy.Count(); ++i) Sleep(5);
  const bool cbDrained = !g_busy.Count();
  if (!cbDrained) Log("fixation depth: the boundary callback was still running at the uninstall (1 s)");
  Sleep(50);  // a callback that loaded the pointer but had not entered yet (one later still finds g_installed false)
  const bool ckOut = ckipd::Stop(cbDrained);  // gbpass observer out and drained, BoostOut unmapped, phase-2 objects released (C4: if drained)
  g_ckWith = false;
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    g_workerStop = true;
  }
  g_jobCv.notify_all();
  if (g_worker) {
    if (g_worker->joinable()) g_worker->join();
    delete g_worker;
    g_worker = nullptr;
  }
  // The stop bit: a hook entered from here on only forwards, nothing arms or re-arms. A hook running now is waited for
  // (bounded); then our entries go (draw entries too), also when one is still inside.
  bool drained = StopRearmsAndWait(200);
  if (!drained) {
    Log("fixation depth: a context hook was still running at the uninstall (200 ms); waiting up to 2 s");
    drained = StopRearmsAndWait(1800);
  }
  if (!EntriesOutAndWait(drained ? 2000 : 0)) drained = false;
  // The boundary callback uses the same objects and is not counted in g_hookBusy. One that outlasted its wait may have
  // armed until it left, so it takes this way too when it has ended since. Nor are cockpit ipd's observer and overlay
  // replays, and the xrEndFrame commit of the cockpit exports (its hook is out since the first line above).
  const bool xrInside = cmask::XrInside();
  if (!drained || !cbDrained || !ckOut || xrInside) {
    // Nothing is cleared or released under the call that is still inside: a draw of DCS's in the middle of a mask
    // replay or a tone-map swap still puts DCS's targets and shaders back.
    g_keptInside = true;
    AcquireSRWLockExclusive(&::dmask::g_masksLock);
    for (auto& vm : ::dmask::g_viewMasks) vm = ::dmask::ViewMasks{};  // no DLSS evaluation takes them any more
    ReleaseSRWLockExclusive(&::dmask::g_masksLock);
    if (cbDrained) InvalidateRecords();
    Log("fixation depth: %s still running at the uninstall: its objects are kept until it has ended",
        !cbDrained ? "the boundary callback was"
        : !drained ? "a context hook was"
        : xrInside ? "the xrEndFrame commit was"
                   : "a cockpit ipd hook was");
    FinishUninstall(keepExports);
    return;
  }
  ReleaseAfterUninstall(keepExports);
}

void FarLogStats() {
  double avg = 0, mx = 0;
  {
    std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
    avg = fdexport::g_cpuN ? fdexport::g_cpuUsSum / fdexport::g_cpuN : 0.0;
    mx = fdexport::g_cpuUsMax;
    fdexport::g_cpuUsSum = fdexport::g_cpuUsMax = 0;
    fdexport::g_cpuN = 0;
  }
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  Log("far depth: frames %llu (wanted %llu, mask 0x%x), copies %llu (after WaterSeaPass %llu, fallback %llu), pushes "
      "%llu accepted %llu, rejected null/size %llu device %llu format %llu MSAA %llu not wanted %llu thread %llu "
      "layout %llu; layer missing %llu, export missing %llu, API version %llu",
      u(fdexport::g_frames), u(fdexport::g_wantedFrames), fdexport::g_lastMask.load(), u(fdexport::g_copies), u(fdexport::g_afterWater), u(fdexport::g_fallback),
      u(fdexport::g_pushes), u(fdexport::g_accepted), u(fdexport::g_rejected[0]), u(fdexport::g_rejected[2]), u(fdexport::g_rejected[3]), u(fdexport::g_rejected[4]),
      u(fdexport::g_rejected[5]), u(fdexport::g_rejected[6]), u(fdexport::g_rejected[7]), u(fdexport::g_noLayer), u(fdexport::g_noExport), u(fdexport::g_badApi));
  Log("far depth: skipped: no CPU projection %llu, arm missed %llu, identity %llu, FOV mismatch %llu, MSAA %llu "
      "(notices pushed %llu), format %llu; cPerView uploads seen %llu; textures created %llu, released %llu (layer release calls %llu), "
      "generation %u, %d slot(s); state checks %llu, differences %llu; render thread %.1f us avg / %.1f max per view",
      u(fdexport::g_skipNoProj), u(fdexport::g_skipArm), u(fdexport::g_skipIdentity), u(fdexport::g_skipMismatch), u(fdexport::g_skipMsaa), u(fdexport::g_msaaNotices), u(fdexport::g_skipFormat),
      u(fdexport::g_uploadsSeen), u(fdexport::g_texCreates), u(fdexport::g_releases), u(fdexport::g_releaseCalls), fdexport::g_gen, fdexport::g_slots.load(), u(fdexport::g_stateChecks),
      u(fdexport::g_stateDiffs), avg, mx);
  // 0.7 fardepth: copies remade only where they no longer fit, never without a flight frame (far_depth.h RemakeRing).
  Log("far depth: remakes: depth %llu, HDR %llu (only the copies that no longer fit; %llu kept through them); "
      "view-frames deferred without a flight frame %llu, backstop %llu",
      u(fdexport::g_remakesDepth), u(fdexport::g_remakesPre), u(fdexport::g_texKept), u(fdexport::g_deferredViews),
      u(fdexport::g_holdTimeouts));
  Log("far depth: in-pass hooks: upload entries switched by d3d11 and re-armed %llu, still lost at a pass end %llu, "
      "OM entries lost %llu; pre-overlay %s: overlay arms %llu, copies %llu, pushed with %llu / without %llu, skipped "
      "MSAA %llu, format %llu, no viewport %llu; dropped at the frame end %llu; post-overlay %s: copies %llu, "
      "pushed without %llu, too wide %llu",
      u(fdexport::g_usRearms), u(fdexport::g_usLost), u(fdexport::g_omLost),
      fdexport::g_preOn.load() ? "on" : "off", u(fdexport::g_preArms), u(fdexport::g_preCopies),
      u(fdexport::g_prePushed), u(fdexport::g_preMissing), u(fdexport::g_preSkipMsaa), u(fdexport::g_preSkipFormat),
      u(fdexport::g_preNoViewport), u(fdexport::g_dropped), fdexport::g_postOn.load() ? "on" : "off",
      u(fdexport::g_postCopies), u(fdexport::g_postMissing), u(fdexport::g_postSkipWide));
  Log("far depth: coverage mode %s; HDR: pre %llu (after no DLSSPass %llu), post %llu, no source yet %llu, source "
      "changed (frame voided) %llu, no ToneMappingPass after the pre %llu, sources learnt %llu, not a float format "
      "%llu; fallback to overlay: view 2 %s, view 3 %s, switches to overlay %llu, back to hdr %llu, view-frames on "
      "overlay %llu; view-frames without a pair: no source %llu, no pre point %llu, no ToneMappingPass after it %llu, "
      "format %llu",
      fdexport::HdrMode() ? "hdr" : "overlay", u(fdexport::g_hdrPre), u(fdexport::g_hdrFallback),
      u(fdexport::g_hdrPost), u(fdexport::g_hdrNoSource), u(fdexport::g_hdrMismatch), u(fdexport::g_hdrNoPost),
      u(fdexport::g_hdrLearns), u(fdexport::g_hdrBadFormat), fdexport::g_hw[0].fb ? "yes" : "no",
      fdexport::g_hw[1].fb ? "yes" : "no", u(fdexport::g_hdrToOverlay), u(fdexport::g_hdrToHdr),
      u(fdexport::g_hdrOverlayFrames), u(fdexport::g_hdrNoPair[0]), u(fdexport::g_hdrNoPair[1]),
      u(fdexport::g_hdrNoPair[2]), u(fdexport::g_hdrNoPair[3]));
  // 5f: the R8 overlay mask's own counters (FarDepthOverlayMask), only once it ran or was wanted.
  if (fdexport::g_maskOn.load() || fdexport::g_maskRuns.load() || fdexport::g_maskNoCs.load() || fdexport::g_scratchFails.load())
    Log("far depth: overlay mask %s: runs %llu, failed %llu, without its shader %llu; scratch pairs made %llu (a second "
        "one %llu times), scratch not available %llu; post read in place %llu (%s), source still an output %llu, post "
        "scratch made %llu",
        fdexport::g_maskOn.load() ? "on" : "off", u(fdexport::g_maskRuns), u(fdexport::g_maskFails),
        u(fdexport::g_maskNoCs), u(fdexport::g_scratchCreates), u(fdexport::g_scratchSecond),
        u(fdexport::g_scratchFails), u(fdexport::g_maskInPlaceRuns), fdexport::g_maskInPlace.load() ? "on" : "off",
        u(fdexport::g_maskPostBound), u(fdexport::g_postScratchCreates));
  static const char* const kMode[3] = {"learning", "viewport", "after composite"};
  // In hdr coverage the copy point is not used (the colour comes from the DLSS output): "learning" read as a
  // learning that never ends (regress-07).
  auto modeName = [&](int v) { return fdexport::ViewHdr(v) ? "not used (hdr coverage)" : kMode[fdexport::g_preMode[v - 2]]; };
  Log("far depth: pre-overlay copy point: view 2 %s, view 3 %s (learning passes with a draw into the target %d/%d, "
      "full-screen first %d/%d); copies after the composite %llu (while learning %llu), before a non-full-screen "
      "first draw %llu, composite expected but no draw into the target %llu, gave up %llu; draw hooks armed %llu, "
      "re-armed %llu, lost %llu, not armed (other module's table hooks) %llu; upload hook not armed (same) %llu",
      modeName(2), modeName(3), fdexport::g_learnSeen[0],
      fdexport::g_learnSeen[1], fdexport::g_learnFull[0], fdexport::g_learnFull[1], u(fdexport::g_cmpCopies),
      u(fdexport::g_learnCopies), u(fdexport::g_cmpMiss), u(fdexport::g_cmpNoDraw), u(fdexport::g_cmpGaveUp),
      u(fdexport::g_drawArms), u(fdexport::g_drawRearms), u(fdexport::g_drawLost), u(fdexport::g_drawSkipForeign),
      u(fdexport::g_usSkipForeign));
}

void LogStats() {
  if (fdexport::g_on.load()) FarLogStats();
  cmask::LogStats();  // R65 (nothing when off)
  {  // the context-table toggle points: the table found toggled right after each
    char b[600] = "";
    for (int k = 0; k < kTpCount; ++k) {
      const size_t n = strlen(b);
      snprintf(b + n, sizeof(b) - n, "%s%s %llu", k ? ", " : "", kTpNames[k], static_cast<unsigned long long>(g_tpHits[k].load()));
    }
    Log("fixation depth: context table found toggled right after: %s; toggle points left out (slot not d3d11's "
        "own entry / held by another hook of ours) %llu",
        b, static_cast<unsigned long long>(g_tpSkipForeign.load()));
    b[0] = 0;
    for (int k = 0; k < 32; ++k)
      if (const uint64_t v = g_togglePrev[k].load()) {
        const size_t n = strlen(b);
        snprintf(b + n, sizeof(b) - n, " [%d] %llu", k, static_cast<unsigned long long>(v));
      }
    Log("fixation depth: ... and the hook passed before it (1 upload, 3 draw, 4 OM, 5 viewport, 10+ point):%s", b);
    // r2-nodlss5
    Log("fixation depth: table found in d3d11's first-call state at an arm and re-validated %llu; tone-map arms "
        "inside another feature's draw arm %llu",
        static_cast<unsigned long long>(g_tblRevalidated.load()), static_cast<unsigned long long>(g_cpInheritedN.load()));
  }
  if (!g_coneOn.load() && !g_gridOn.load()) return;
  // R91 (R90 phase 2): what g_statMutex guards is copied (and reset) under it, then logged without it: the render
  // thread (Poll's timing) and the worker take it every frame, and Log can stall on the file for ms.
  DepthIn d{};
  std::string note;
  int conv = -1;
  double gridGpuAvg = 0, gridGpuMax = 0, gridCpuAvg = 0, gpuAvg = 0, gpuMax = 0, cpuAvg = 0, cpuMax = 0, latAvg = 0;
  uint64_t gridGpuN = 0, gpuN = 0;
  RankInfo rank[16];
  {
    std::lock_guard<std::mutex> lock(g_statMutex);
    d = g_last;
    note = g_lastNote;
    conv = g_lastConv;
    gridGpuAvg = g_gridUsN ? g_gridUsSum / g_gridUsN : 0.0;
    gridGpuMax = g_gridUsMax;
    gridGpuN = g_gridUsN;
    gridCpuAvg = g_gridCpuN ? g_gridCpuUsSum / g_gridCpuN : 0.0;
    g_gridUsSum = g_gridUsMax = g_gridCpuUsSum = 0;
    g_gridUsN = g_gridCpuN = 0;
    gpuAvg = g_gpuN ? g_gpuUsSum / g_gpuN : 0.0;
    gpuMax = g_gpuUsMax;
    gpuN = g_gpuN;
    cpuAvg = g_cpuN ? g_cpuUsSum / g_cpuN : 0.0;
    cpuMax = g_cpuUsMax;
    latAvg = g_latN ? g_latSum / g_latN : 0.0;
    g_gpuUsSum = g_gpuUsMax = g_cpuUsSum = g_cpuUsMax = g_latSum = 0;
    g_gpuN = g_cpuN = g_latN = 0;
    for (int i = 0; i < 16; ++i) rank[i] = g_rank[i];
  }
  Log("fixation depth: frames %llu, runs %llu, dispatches %llu, published %llu (valid %llu); no gaze %llu, stale "
      "%llu, no target %llu, ring full %llu, map late %llu, no SRV %llu, bad cPerView %llu, bad projection %llu; "
      "view check ok %llu (of which %llu confirmed by DCS's located or submitted views against a GazeOut of another frame) / "
      "mismatch %llu / no match %llu (convention %d), retargets %llu, OM unbinds %llu",
      static_cast<unsigned long long>(g_frames.load()), static_cast<unsigned long long>(g_runs.load()),
      static_cast<unsigned long long>(g_dispatches.load()), static_cast<unsigned long long>(g_published.load()),
      static_cast<unsigned long long>(g_publishedValid.load()), static_cast<unsigned long long>(g_noGaze.load()),
      static_cast<unsigned long long>(g_staleGaze.load()), static_cast<unsigned long long>(g_noTarget.load()),
      static_cast<unsigned long long>(g_ringFull.load()), static_cast<unsigned long long>(g_mapLate.load()),
      static_cast<unsigned long long>(g_noSrv.load()), static_cast<unsigned long long>(g_badCb.load()),
      static_cast<unsigned long long>(g_badProj.load()), static_cast<unsigned long long>(g_matchOk.load()),
      static_cast<unsigned long long>(g_mismatchLocated.load()), static_cast<unsigned long long>(g_mismatch.load()), static_cast<unsigned long long>(g_noMatch.load()),
      conv, static_cast<unsigned long long>(g_retarget.load()),
      static_cast<unsigned long long>(g_omUnbinds.load()));
  if (g_gridOn.load())
    Log("fixation depth: grid dispatches %llu, published %llu (valid %llu), ring full %llu, map late %llu; cost GPU %.1f "
        "us avg / %.1f max (%llu timed), render thread %.1f us avg",
        static_cast<unsigned long long>(g_gridDispatches.load()), static_cast<unsigned long long>(g_gridPublished.load()),
        static_cast<unsigned long long>(g_gridValid.load()), static_cast<unsigned long long>(g_gridRingFull.load()),
        static_cast<unsigned long long>(g_gridLate.load()), gridGpuAvg, gridGpuMax,
        static_cast<unsigned long long>(gridGpuN), gridCpuAvg);
  Log("fixation depth: sampled after the water passes %llu, water in the cone %llu, periphery fallback %llu",
      static_cast<unsigned long long>(g_afterWater.load()), static_cast<unsigned long long>(g_waterFrames.load()),
      static_cast<unsigned long long>(g_periphFrames.load()));
  Log("fixation depth: G-buffer depth targets seen in the pass %llu, passes missed (table rewritten) %llu, not "
      "armed (GPU dedup / D3D meter hooks) %llu; state checks %llu, differences %llu",
      static_cast<unsigned long long>(g_passDsvSeen.load()), static_cast<unsigned long long>(g_armMissed.load()),
      static_cast<unsigned long long>(g_omSkipForeign.load()),
      static_cast<unsigned long long>(g_stateChecks.load()), static_cast<unsigned long long>(g_stateDiffs.load()));
  Log("fixation depth: cost GPU %.1f us avg / %.1f max (%llu timed), render thread %.1f us avg / %.1f max; latency "
      "%.2f frames; sampled runs had %d..%d G-buffer passes",
      gpuAvg, gpuMax, static_cast<unsigned long long>(gpuN), cpuAvg, cpuMax, latAvg, g_passesMin.load(),
      g_passesMax.load());
  Log("fixation depth: readback buffers reused %llu, made %llu (R91)", static_cast<unsigned long long>(g_poolReuses.load()),
      static_cast<unsigned long long>(g_poolNew.load()));
  g_passesMin = 0;
  g_passesMax = 0;
  Log("fixation depth: last flags %u view %u near %.2f far %.2f edge %.2f/%.2f median %.2f m nearest %.2f m far "
      "median %.1f m; %s",
      d.flags, d.view, d.nearShare, d.farShare, d.edgeNearShare, d.edgeFarShare, d.medianM, d.nearestM,
      d.farMedianM, note.c_str());
  if (g_verify.load())
    for (int i = 0; i < 16; ++i) {
      const RankInfo& r = rank[i];
      if (!r.dcsSamples) continue;
      Log("fixation depth verify: run rank %d %dx%d fov L %+.3f R %+.3f U %+.3f D %+.3f -> GazeOut view %d, camera "
          "x %.4f, median %.2f m near %.2f (%d samples)",
          i, r.w, r.h, r.fov[0], r.fov[1], r.fov[2], r.fov[3], r.best, r.camX, r.median, r.nearShare, r.dcsSamples);
    }
}

// Once per second from the config loop.
void Tick(bool coneOn, bool gridOn, int verify, const wchar_t* testGaze, bool dump, const std::wstring& dumpDir,
          bool farOn = false, int farSlots = 2, int farLogProj = 0, bool farPreOverlay = true,
          int farOverlayTrace = 0, bool farPostOverlay = true, int farCoverageMode = 1, bool farOverlayMask = false) {
  ckipd::DrainTick();  // a CockpitTrueIpd 1 -> 0 drain may end here
  const bool ckOn = ckipd::Wanted();  // [Perception] CockpitTrueIpd (ckipd::Configure, before this call)
  const bool maskOn = cmask::Wanted();  // R65: [Perception] CockpitMaskExport (cmask::Configure, before this call)
  const bool depthOn = cmask::DepthWanted();  // R69: [Perception] CockpitDepthExport (cmask::ConfigureDepth)
  const bool motionOn = cmask::MotionWanted();  // R70: [Perception] CockpitMotionExport (cmask::ConfigureMotion)
  const bool symOn = cmask::SymWanted();  // R95: [Perception] SymbologyExport (cmask::ConfigureSymbology)
  // The DLSS injection's masks ([DLSS] EdgeRepairLightMask) need the pass hooks too. Their configuration, not the run state: a fault that stops the
  // injection only stops the drawing (MaskBoundary checks g_masksOn), it does not reinstall fixation depth.
  // #61: never under a D3D wrapper ([D3D] ProxyGuard=1; d3d_proxy.h MasksRefused): the masks' draw hooks would go
  // into the wrapper's table. The DLSS parts that need no mask (edge repair, presets, auto exposure, the lights'
  // brightness fallback) stay on in dlss_views.h.
  const bool lmCfg = ::dmask::g_masksCfg.load(std::memory_order_relaxed);
  const bool lmRefused = lmCfg && d3dproxy::MasksRefused(GetTickCount64());
  g_masksRefused.store(lmRefused, std::memory_order_relaxed);
  if (starsz::Wanted()) starsz::g_refused.store(d3dproxy::MasksRefused(GetTickCount64()), std::memory_order_relaxed);
  if (lmRefused && !g_masksRefusedLogged) {
    g_masksRefusedLogged = true;
    const std::wstring name = d3dproxy::WrapperName();
    Log("fixation depth: masks skipped: D3D wrapper %ls ([D3D] ProxyGuard=1); the DLSS light, wing vapour and cockpit "
        "glass masks are not drawn, the other DLSS parts stay on",
        name.empty() ? L"(unnamed)" : name.c_str());
  }
  const bool lmOn = lmCfg && !lmRefused;
  const bool on = coneOn || gridOn || farOn || ckOn || maskOn || cpass::Wanted() || lmOn ||
                  starsz::Wanted();  // R42: the colour modes use the pass hooks too; [Color] StarSize
  // A change of which outputs are on: reinstall (mappings and state follow).
  static bool lmWith = false;  // [DLSS] EdgeRepair's masks
  if (g_installed.load() &&
      (coneOn != g_coneOn.load() || gridOn != g_gridOn.load() || farOn != fdexport::g_on.load() || ckOn != g_ckWith ||
       maskOn != g_maskWith || depthOn != g_depthWith || motionOn != g_motionWith || symOn != g_symWith ||
       lmOn != lmWith))
    Uninstall();  // (lmOn going off: MaskRelease frees the masks)
  lmWith = lmOn;
  g_coneOn = coneOn;
  g_gridOn = gridOn;
  fdexport::g_on = farOn;
  fdexport::g_slots = std::clamp(farSlots, 1, fdexport::kMaxSlots);
  fdexport::g_preOn = farPreOverlay;
  fdexport::g_postOn = farPreOverlay && farPostOverlay;
  fdexport::g_maskOn = farOverlayMask;
  fdexport::g_covMode = farCoverageMode == fdexport::kCovHdr ? fdexport::kCovHdr : fdexport::kCovOverlay;
  // [Perception] FarDepthLogProj: a new value (re)starts the projection log.
  static int lastLogProj = 0;
  if (farLogProj != lastLogProj) {
    lastLogProj = farLogProj;
    fdexport::g_logProjLeft = farOn ? std::max(0, farLogProj) : 0;
  }
  // [Perception] FarDepthOverlayTrace: a new value (re)starts the overlay trace.
  static int lastOvTrace = 0;
  if (farOverlayTrace != lastOvTrace) {
    lastOvTrace = farOverlayTrace;
    fdexport::g_ovTraceLeft = farOn ? std::clamp(farOverlayTrace, 0, 600) : 0;
  }
  {
    std::vector<std::string> tl;
    {
      std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
      tl.swap(fdexport::g_ovTrace);
    }
    for (const std::string& l : tl) Log("far depth overlay trace: %s", l.c_str());
  }
  WriteToneProbeFiles();  // R91: [Color] ToneProbe's HDR files, off the render thread
  symtr::WriteFiles();    // R94: [Perception] SymbologyTrace's frame texts and target copies
  {
    std::vector<fdexport::ProjLog> pl;
    {
      std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
      pl.swap(fdexport::g_projLog);
    }
    for (const fdexport::ProjLog& e : pl)
      Log("far depth proj: frame %llu view %u P20 %+.7f P21 %+.7f P23 %+.3f P00 %.6f P11 %.6f; viewport "
          "origin %.4f,%.4f width %.1f (P20/P23 in px %+.4f)",
          static_cast<unsigned long long>(e.frame), e.view, e.p20, e.p21, e.p23, e.p00, e.p11, e.vx, e.vy, e.vw,
          e.p23 != 0 ? 0.5 * e.vw * e.p20 / e.p23 : 0.0);
  }
  float tx = 0, ty = 0;
  const bool test = testGaze && testGaze[0] && swscanf_s(testGaze, L"%f , %f", &tx, &ty) == 2;
  g_testGx = tx;
  g_testGy = ty;
  g_testGaze = test;
  g_verify = verify;
  cmask::CloseBuried(false);  // R76: the mask export's old NT handles, closed after their grace (also while it is off)
  // R85: a held set whose device was removed is released. R86: also while installed for other features with the mask
  // export off (the cockpit mask not installed: its render-thread paths do not run).
  if ((!g_installed.load() || !g_maskWith) && !g_keptInside.load()) cmask::CheckHeld();
  if (!on) {
    Uninstall();
    return;
  }
  if (!g_installed.load()) {
    Install();
    return;
  }
  if (ckOn) ckipd::TickCfg();
  else if (symOn && maskOn) ckipd::TickSymbologyOnly();  // 0.7: Sharp HUD without the dual camera (its render point)
  if (maskOn) cmask::Tick();
  static bool cameBackSaid = false;
  if (g_cameBack.load(std::memory_order_relaxed) && !cameBackSaid) {
    cameBackSaid = true;
    Log("fixation depth: another program hooked DCS's context over our entries and hands DCS's calls back to them; they go to d3d11 from there (%llu so far)",
        static_cast<unsigned long long>(g_cameBack.load()));
  }
  if (g_cycleLatched.load() && !g_cycleLogged) {
    g_cycleLogged = true;
    Log("fixation depth: a hook cycle on DCS's context was broken (%llu calls not forwarded): another module re-arms "
        "over our entries; upload and draw hooks off until the payload reloads",
        static_cast<unsigned long long>(g_cycleBreaks.load()));
  }
  if (g_fault.load()) {
    LogFaultOnce();
    return;
  }
  const ULONGLONG now = GetTickCount64();
  if (!g_gazeView.load() && now - g_lastOpen >= 1000) {
    g_lastOpen = now;
    OpenMappings();
  }
  // The cyclopean correction's eye distance (g_eyeBoostView): Depth boost's BoostOut, read-only, retried once a second.
  if (g_coneOn.load() && !g_eyeBoostView.load() && (!g_lastEyeBoostOpen || now - g_lastEyeBoostOpen >= 1000)) {
    g_lastEyeBoostOpen = now;
    if (HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, ckipd::BoostName().c_str())) {
      if (void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(ckipd::psh::BoostOut))) {
        g_eyeBoostMap = h;
        g_eyeBoostView = v;
      } else {
        CloseHandle(h);
      }
    }
  }
  if (g_cyclopeanNoEye.load(std::memory_order_relaxed) && !g_cyclopeanNoEyeLogged) {
    g_cyclopeanNoEyeLogged = true;
    Log("fixation depth: one combined gaze but no eye distance (neither Depth boost nor the dual camera is on): each "
        "view samples along its own ray");
  }
  if (dump && !dumpDir.empty() && g_dumpDir.empty()) {
    g_dumpDir = dumpDir;
    g_dumpWanted = true;
  }
  if (!dump) g_dumpDir.clear();
  static bool traced = false;
  if (verify >= 2 && !traced && g_s.ctx) {
    traced = true;
    g_trace.clear();
    g_traceDone = false;
    g_traceLeft = 600;
  }
  if (g_traceDone.exchange(false)) {
    Log("fixation depth trace (depth, begin/end, pass):");
    for (const std::string& l : g_trace) Log("  %s", l.c_str());
  }
  if (now - g_lastLog >= 30000) {
    if (g_lastLog) LogStats();
    g_lastLog = now;
  }
}

void Shutdown() {
  Uninstall(false);  // R85: the stop releases the cockpit exports' shared set (R76's records: a new generation, flags 0)
  // R85: a set held while the exports were off. Not under a commit still inside: it may be making the next set's handles.
  if (!g_keptInside.load()) cmask::ReleaseHeld("payload stop");
  cmask::CloseBuried(true);  // R76: the unload: no later Tick
  cmask::StopBuilder(g_keptInside.load());  // R91: the export's builder thread ends (a set it made and nobody took is released)
}
