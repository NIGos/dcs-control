// Config thread: install, uninstall, Tick, statistics lines
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Control (config thread)
// ---------------------------------------------------------------------------

// [Perception] CockpitMask* (before fixdepth::Tick, which installs or uninstalls).
void Configure(bool on, int divisor, int views, double nearM, int dilate, int dump = 0, int logFrames = 0,
               const std::wstring& dumpDir = std::wstring()) {
  // CockpitMaskDump / CockpitMaskLog: a new value (re)starts them.
  static int lastDump = 0, lastLog = 0;
  // R70: the dump folder for every dump (the depth and motion dumps too, without a mask dump; live, R70's first run
  // lost its motion dumps: the folder was set only by CockpitMaskDump).
  if (on && !dumpDir.empty()) g_dumpDir = dumpDir;
  if (dump != lastDump) {
    lastDump = dump;
    if (on && dump > 0 && !dumpDir.empty()) {
      g_dumpDir = dumpDir;
      g_clearMaskDir = true;  // R91
      g_dumpLeft = std::min(dump, 300);
    }
  }
  if (logFrames != lastLog) {
    lastLog = logFrames;
    g_logLeft = on ? std::clamp(logFrames, 0, 1000) : 0;
  }
  if (!g_on.load() && on) {  // the name is fixed while installed
    g_blockName = cm::block_name;
    g_dBlockName = cdp::block_name;  // R69
    g_mBlockName = cmv::block_name;  // R70
    g_sBlockName = csy::block_name;  // R95
    const std::wstring suffix = perc_sfx::SuffixW();  // R79: the shared rule (perception_suffix.h), was CRT getenv_s
    g_blockName += suffix;
    g_dBlockName += suffix;
    g_mBlockName += suffix;
    g_sBlockName += suffix;
  }
  g_div = divisor > 0 ? ClampDiv(divisor) : 0;
  g_views = static_cast<uint32_t>(views) & 15u ? static_cast<uint32_t>(views) & 15u : 3u;
  g_nearM = static_cast<float>(std::clamp(nearM, 0.0, 20.0));
  g_dilate = std::clamp(dilate, 0, kMaxDilate);
  g_on = on;
  cpass::g_symWant = on && g_symOn.load();  // R95 (ConfigureSymbology runs before this)
}

// R69: [Perception] CockpitDepthExport / CockpitDepthDump (before Configure; a change of the export reinstalls the
// mask export through fixation_depth.h's Tick: DepthWanted() is part of its install key).
void ConfigureDepth(bool on, int dump = 0) {
  static int lastDump = 0;
  if (dump != lastDump) {
    lastDump = dump;
    if (on && dump > 0) {
      g_clearDepthDir = true;  // R91
      g_ddumpLeft = std::min(dump, 300);
    }
  }
  g_depthOn = on;
}

// R70: [Perception] CockpitMotionExport / CockpitMotionClass / CockpitMotionDump (before Configure; a change of the
// export reinstalls the mask export through fixation_depth.h's Tick: MotionWanted() is part of its install key).
// Revision 4: focus / plane = [Perception] CockpitMotionFocus / CockpitMotionDepth, assumeJitterFree = [Dev]
// CockpitMotionFocusAssumeJitterFree (all default 0). A change of either key retries a larger set that failed; no
// reinstall: the next commit relays out when the set lacks what is wanted (Capture / Relayout).
void ConfigureMotion(bool on, bool cls = true, int dump = 0, bool focus = false, bool plane = false,
                     bool assumeJitterFree = false) {
  static int lastDump = 0;
  if (focus != g_motionFocus.load() || plane != g_motionPlane.load() || assumeJitterFree != g_focusJitterAssumed.load()) {
    // Review LOW-1: retried only when a key goes on from both off (an A/B toggle of one key under VRAM pressure no
    // longer rebuilds the failing set and swaps in a new generation every time); a relayout to another layout
    // retries too (Relayout).
    const bool wasAny = g_motionFocus.load() || g_motionPlane.load();
    if ((focus || plane) && !wasAny && g_extFailed.exchange(false))
      Log("cockpit mask: the larger motion set is tried again (a key turned on)");
    if (on && (focus || plane || g_motionFocus.load() || g_motionPlane.load()))
      Log("cockpit mask: motion contract revision 4: CockpitMotionFocus=%d (the focus views' MVs and class), "
          "CockpitMotionDepth=%d (the per-pixel depth plane), [Dev] CockpitMotionFocusAssumeJitterFree=%d",
          focus ? 1 : 0, plane ? 1 : 0, assumeJitterFree ? 1 : 0);
  }
  if (on && focus) g_focusViewsKept = true;  // the mask's views include 2 / 3 from now on (15. at the top)
  g_focusJitterAssumed = assumeJitterFree;
  g_motionPlane = plane;
  g_motionFocus = focus;
  if (dump != lastDump) {
    lastDump = dump;
    if (on && dump > 0) {
      g_clearMotionDir = true;  // R91
      g_mdumpLeft = std::min(dump, 300);
    }
  }
  g_motionClass = cls;
  g_motionOn = on;
  // The OM hooks note the MV render target only while MVs are copied (a reader alive): idle costs nothing.
  // R76 (HB-1): the render thread owns it (SetIdle / SetMotionIdle; Install); here it is only cleared when the export
  // goes off (a change of the export reinstalls, and Install sets it again).
  if (!on) fixdepth::g_mvWanted = false;
}

// R95: [Perception] SymbologyExport / SymbologyAlpha (before Configure; a change of the export reinstalls the mask export
// through fixation_depth.h's Tick: SymWanted() is part of its install key). The colour pass is wanted with it (the
// tone-map draw's second evaluation).
// R97: publishAlways = [Dev] SymbologyPublishAlways (default 0): produced and published without the symbology block's
// reader heartbeat (OFXR 0053's OFF arm reads the windows with hud_symbology=0); read live by the render thread.
// #64: helmetOnly = [Perception] SymbologyHelmetOnly (g_symHelmetOnly); a change while the export runs makes every view
// learn afresh (its HUD field belongs to the other mode).
void ConfigureSymbology(bool on, bool alpha = true, bool publishAlways = false, bool helmetOnly = false,
                        bool helmetFixed = true) {
  if (on != g_symOn.load()) g_symVramNote = on ? 1 : 2;  // R97 (Dev): logged by the render thread (its device)
  if (helmetOnly != g_symHelmetOnly.load()) {
    if (on)
      Log("cockpit mask: [Perception] SymbologyHelmetOnly=%d (%s)", helmetOnly ? 1 : 0,
          helmetOnly ? "only the helmet's symbols in the symbology layer; the HUD stays in the image (#64)"
                     : "the HUD and the helmet's symbols in the symbology layer");
    g_symHelmetOnly = helmetOnly;
    sym::NoteMissionEvent();  // (the render thread's ResetLearn at the next overlay pass)
  }
  if (publishAlways != g_symPublishAlways.load())
    Log("cockpit mask: [Dev] SymbologyPublishAlways=%d (the symbology %s)", publishAlways ? 1 : 0,
        publishAlways ? "is produced and published without its reader's heartbeat; the mask's heartbeat still applies"
                      : "follows its reader's heartbeat again");
  g_symPublishAlways = publishAlways;
  g_symAlpha = alpha;
  g_symHelmetFixed = helmetFixed;
  g_symOn = on;
  cpass::g_symWant = on && g_on.load();
}

// R71: [Perception] CockpitFgDump=N (a new value > 0 requests a session of N consecutive frames, 1-300) into
// <base>g_dump\<date_time>\; base is the dev folder (DcsQvCull\dev\ in dev mode), else the log folder.
void ConfigureFg(int frames, const std::wstring& base) {
  static int last = 0;
  if (frames == last) return;
  last = frames;
  if (frames > 0 && !base.empty()) {
    {
      std::lock_guard<std::mutex> lock(g_fgBaseMutex);
      g_fgBase = base;
    }
    g_fgReq = std::min(frames, 300);
  } else {
    g_fgReq = 0;
  }
}

// fixation_depth.h Install, before its callback goes in.
void ReleaseHeld(const char* why);
void Install() {
  if (!g_on.load()) return;
  // R85: a held set whose device was removed is released before anything is published.
  if (g_held && g_r.dev && DevRemoved(g_r.dev)) ReleaseHeld("device removed");
  g_cmInstalled = true;  // R86
  g_stopping = false;
  g_fault = false;
  DropPending();
  g_f = Frame{};
  g_relayout = true;
  for (auto& w : g_srcW) w = 0;
  for (auto& h : g_srcH) h = 0;
  // R88: the flight signal starts again (the quad frames before this install are not this frame's).
  g_quadSeen = g_quadFrame.load(std::memory_order_relaxed);
  g_flightBits = 0;
  g_flightNoted = ~0ull;
  g_gateClosedMs = 0;
  g_gateTimedOut = false;
  g_bPending = false;  // R91 (Uninstall discarded it; the render thread is not in this module now)
  EnsureBuilder();
  if (!g_gen) g_gen = SeedGen();
  if (!g_held) g_hdr = cm::Header{};  // R85: held, the inactive record (generation, handles, maskSeq) stays
  if (!OpenBlock()) Log("cockpit mask: %ls could not be mapped; export off", g_blockName.c_str());
  // R67: idle until a reader heartbeat is fresh (a reader that kept the block mapped across a reload: active at once).
  LARGE_INTEGER f, q;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&q);
  g_qpcFreq = f.QuadPart;
  cm::Header* blk = g_view.load();
  g_idle = !(blk && cm::reader_alive(blk, q.QuadPart, g_qpcFreq));
  g_idleA = g_idle;
  // R69: the depth companion (its own block and heartbeat), mapped before the mask header goes out.
  if (!g_held) g_dhdr = cdp::Header{};  // R85
  g_dIdle = true;
  if (DepthWanted() && blk) {
    if (OpenDepthBlock()) {
      cdp::Header* dblk = g_dview.load();
      g_dIdle = !cdp::reader_alive(dblk, q.QuadPart, g_qpcFreq);
      PublishDepthHeader();  // magic, v1, reader_heartbeat (+ idle), not active yet
    } else {
      Log("cockpit mask: %ls could not be mapped; depth companion off", g_dBlockName.c_str());
    }
  }
  g_dIdleA = g_dIdle;
  // R70: the motion companion (its own block and heartbeat).
  if (!g_held) g_mhdr = cmv::Header{};  // R85
  g_mIdle = true;
  g_mPrev = MotionPrev{};
  if (MotionWanted() && blk) {
    if (OpenMotionBlock()) {
      g_mIdle = !cmv::reader_alive(g_mview.load(), q.QuadPart, g_qpcFreq);
      PublishMotionHeader();
    } else {
      Log("cockpit mask: %ls could not be mapped; motion companion off", g_mBlockName.c_str());
    }
  }
  g_mIdleA = g_mIdle;
  // R95: the symbology companion (its own block and heartbeat); the colour pass's hook into it.
  if (!g_held) g_shdr = csy::Header{};
  g_sIdle = true;
  cpass::g_symQuery = &sym::ToneQuery;
  cpass::g_symDone = &sym::ToneDone;
  cpass::g_symDrawBegin = &sym::ToneDrawBegin;  // R97: the draw's GPU time in the symbology's cost line
  ckipd::ocpu::g_symRec = &sym::Record;  // ovl_cpu.h's render point: the records' types
  ckipd::ocpu::g_symReplayEnd = &sym::ReplayEnd;
  if (SymWanted() && blk) {
    if (OpenSymBlock()) {
      g_sIdle = !(csy::reader_alive(g_sview.load(), q.QuadPart, g_qpcFreq) ||
                  g_symPublishAlways.load(std::memory_order_relaxed));  // R97: [Dev] SymbologyPublishAlways
      sym::TickQv(true);
      sym::NoteInstall();  // R97: the record render point's state is logged by Tick once it is known
      PublishSymHeader();
    } else {
      Log("cockpit mask: %ls could not be mapped; symbology companion off", g_sBlockName.c_str());
    }
  }
  g_sIdleA = g_sIdle;
  fixdepth::g_mvWanted = MvWantedNow();  // R76: the mask's heartbeat too (HB-3)
  PublishHeader();  // magic, v1, reader_heartbeat (+ idle), not active yet: a reader may store its heartbeat now
  fdexport::g_maskUploads = !g_idle;  // this pass's gProj on the CPU (the rect's FOV), only while masks are made
  // R91 (R90 phase 2): the 12 compute shaders (D3DCompile, 50-400 ms) and the base objects (parameter buffer, fences
  // and their NT handles, queries) here on the config thread, not at the first capture on the render thread; the
  // render thread's EnsureBase then finds them made. DCS's device unknown here (fixation_depth.h Install found none):
  // the render thread makes the base objects at its first capture, as before (the shaders are compiled already).
  if (!Compile()) {
    static bool logged = false;
    if (!logged) Log("cockpit mask: compute shaders not compiled (%s); the export makes no mask", g_compileError.c_str());
    logged = true;
  } else if (g_s.dev && g_s.ctx) {
    g_baseFromInstall = true;
    const bool ok = EnsureBase(g_s.dev, g_s.ctx);
    g_baseFromInstall = false;
    if (!ok) Log("cockpit mask: shaders / fences could not be made on DCS's device at the install");
  }
  if (g_xrHookWanted.load()) InstallXr();
  Log("cockpit mask: on (%ls; divisor %d, views 0x%x, near %.2f m, dilate %d); reader heartbeat %s",
      g_blockName.c_str(), g_div.load(), g_views.load(), g_nearM.load(), g_dilate.load(),
      g_idle ? "absent: idle (no dispatch, no fence signal) until a reader stores one" : "fresh: active");
  if (g_dview.load())
    Log("cockpit mask: depth companion on (%ls, R16G16_FLOAT metres, contract revision %u); its reader heartbeat %s",
        g_dBlockName.c_str(), cdp::contract_revision, g_dIdle ? "absent: no depth until a reader stores one" : "fresh");
  if (g_mview.load())
    Log("cockpit mask: motion companion on (%ls, DCS's MVs of views 0 / 1%s at render resolution%s%s, contract revision "
        "%u; jitter_free %s, sky_is_infinity %s); its reader heartbeat %s",
        g_mBlockName.c_str(), g_motionFocus.load() ? " and the focus views 2 / 3" : "",
        g_motionClass.load() ? " + class byte" : "", g_motionPlane.load() ? " + depth plane" : "", cmv::contract_revision,
        kMvJitterFree ? "set (R70 T1)" : "not set (unproven)", kMvSkyIsInfinity ? "set (R70 T2)" : "not set (unproven)",
        g_mIdle ? "absent: no copy until a reader stores one" : "fresh");
  if (g_sview.load())  // R95
    Log("cockpit mask: symbology companion on (%ls, E RGBA16F + class R8_UINT, capacities %u / %u, coverage alpha %s, "
        "%s, contract revision %u; record render point %s); its reader heartbeat %s%s",
        g_sBlockName.c_str(), sym::g_capPeri.load(), sym::g_capFocus.load(), g_symAlpha.load() ? "on" : "off",
        g_symHelmetOnly.load() ? "helmet symbols only (SymbologyHelmetOnly, #64)" : "HUD and helmet symbols",
        csy::contract_revision,
        sym::RenderPoint() ? "hooked"
                           : "not hooked yet (ovl_cpu.h installs it with the cockpit dual camera, CockpitTrueIpd with "
                             "the cpu overlay path; checked every frame, its state is logged once known)",
        g_sIdle ? "absent: nothing until a reader stores one" : "fresh",
        g_symPublishAlways.load() ? "; [Dev] SymbologyPublishAlways=1: produced and published without its reader's "
                                    "heartbeat (the mask's still applies)"
                                  : "");
}

// A call is still inside H_EndFrame (it commits with fixation depth's context and our objects). After UninstallXr a
// call that comes in later only forwards.
bool XrInside() { return g_xeBusy.load() != 0; }
// fixation_depth.h Uninstall: first (the hook out, while the boundary callback still runs), then Release after the
// callback drained.
void UninstallHook() {
  g_stopping = true;
  UninstallXr();
}
// R85: why the set cannot be held (nullptr: it can).
const char* HoldBlocker() {
  if (!g_r.dev || !g_r.baseOk || !g_r.haveLayout || !g_r.tex[0] || !g_r.texH[0]) return "nothing made";
  if (g_fault.load() || fixdepth::g_fault.load()) return "a fault is latched";
  if (DevRemoved(g_r.dev)) return "the device was removed";
  return nullptr;
}

// R85: what an uninstall releases while the set is held: DCS's targets (the MV SRVs, the overlay's), the overlay's
// views, the debug staging; the timing queries are made anew (one may be begun). Textures, UAVs, fences, NT handles,
// shaders and the parameter buffer stay.
void HoldRes() {
  covl::ReleaseAllRes();
  sym::ReleaseTargets();  // R95: DCS's HDR targets
  sym::ReleaseQueriesB();
  sym::MakeQueriesB(g_r.dev);
  ReleaseDumps();
  for (auto& m : g_r.mvSrv) {
    RelP(m.srv);
    RelP(m.res);
    m = Res::MvSrv{};
  }
  ReleaseQueries();
  MakeQueries(g_r.dev);
}

// hold (R85; false: the payload stop): keep the shared set (see the top: 11.) unless HoldBlocker says why not.
void Uninstall(bool hold = true) {
  fdexport::g_maskUploads = false;
  DiscardBuild();  // R91: a set requested but not swapped in (made by the builder or being made): released
  DropPending();
  g_f = Frame{};
  // R86: fixation_depth.h's Uninstall calls this at every reinstall, also when the mask export is off (this module not
  // installed): a held set stays as it is (before: held again, counted and logged per reinstall), and with nothing
  // held no new generation goes into the blocks a reader maps (before: one per reinstall of another feature).
  if (!g_cmInstalled && hold) {
    CloseBuried(false);
    fixdepth::g_mvWanted = false;
    return;
  }
  g_cmInstalled = false;
  const char* blocker = HoldBlocker();
  if (hold && !blocker) {
    HoldRes();
    g_held = true;
    g_heldForMap = false;  // R88: an uninstall's hold now (republished, counted as R85)
    g_holds++;
    CloseSymBlock(true);  // R95
    CloseMotionBlock(true);  // inactive, the same generation and handles
    CloseDepthBlock(true);
    CloseBlock(true);
    Log("cockpit mask: off: shared set of generation %u held (mask%s%s: the same textures, fences and NT handles when "
        "the export is on again; R85)", g_gen, g_r.haveDepth ? ", depth" : "", g_r.haveMotion ? ", motion" : "");
  } else {
    if (g_held || (blocker && strcmp(blocker, "nothing made") != 0) || (!hold && !blocker)) {
      if (g_held) g_heldReleases++;
      Log("cockpit mask: shared set of generation %u released at the uninstall (%s)", g_gen,
          !hold ? "payload stop" : blocker);
    }
    g_held = false;
    ReleaseAll();
    // R76: the last records carry a new generation (flags 0), so a reader that read the old one and opens its handles
    // right now fails its re-check (generation) instead of keeping what it opened; and the handles keep their 2 s
    // grace (closed by the config loop's Tick, fixation_depth.h; at Shutdown at once), as the contract promises.
    BumpGen();
    g_hdr.generation = g_dhdr.generation = g_mhdr.generation = g_shdr.generation = g_gen;
    RetireUnmapped();  // R85: first, a companion whose block this install did not map (its held record)
    CloseSymBlock();  // R95
    CloseMotionBlock();  // R70
    CloseDepthBlock();  // R69: inactive first
    CloseBlock();
  }
  CloseBuried(false);
  g_dIdle = true;
  g_dIdleA = true;
  g_mIdle = true;
  g_mIdleA = true;
  g_sIdle = true;  // R95
  g_sIdleA = true;
  sym::ClosePupil();
  g_mPrev = MotionPrev{};
  fixdepth::g_mvWanted = false;
}

// R85: the held set released while the export is off (config thread, nothing installed; or Install before it maps):
// R76's records (a new generation, flags 0, no handles) into the blocks a reader still maps, the handles' 2 s grace.
void ReleaseHeld(const char* why) {
  if (!g_held) return;
  g_held = false;
  g_heldReleases++;
  const uint32_t old = g_gen;
  ReleaseAll();
  BumpGen();
  g_hdr.generation = g_dhdr.generation = g_mhdr.generation = g_shdr.generation = g_gen;
  PublishSymHeader(true);  // R95
  PublishMotionHeader(true);  // the blocks mapped (not expected: the callers run while nothing is installed)
  PublishDepthHeader(true);
  PublishHeader(true);
  RetireUnmapped();  // the others: a reader may still map them
  CloseBuried(false);
  Log("cockpit mask: held shared set of generation %u released (%s); generation %u published inactive, the old NT "
      "handles closed after their grace", old, why, g_gen);
}

// R85: once per second while nothing is installed (fixation_depth.h Tick): a removed device releases the held set.
void CheckHeld() {
  if (g_held && g_r.dev && DevRemoved(g_r.dev)) ReleaseHeld("device removed");
}

// Once per second: a hook not installed yet (no OpenXR session at the install) is retried; old handles closed.
void Tick() {
  CloseBuried(false);
  std::vector<DumpFile> files, dfiles, mfiles;
  std::vector<std::vector<uint8_t>> mcls;
  std::vector<std::vector<uint8_t>> mplane;  // revision 4: the depth planes of mfiles (same order)
  std::vector<std::string> lines;
  std::vector<FgOut> fgOuts;  // R71
  {
    std::lock_guard<std::mutex> lock(g_dbgMutex);
    fgOuts.swap(g_fgOut);
    files.swap(g_dumpOut);
    dfiles.swap(g_ddumpOut);
    mfiles.swap(g_mdumpOut);
    mcls.swap(g_mdumpCls);
    mplane.swap(g_mdumpPlane);  // revision 4
    lines.swap(g_logOut);
  }
  if (!fgOuts.empty()) FgWrite(fgOuts);  // R71: CockpitFgDump
  if (!mfiles.empty() && !g_dumpDir.empty()) {  // R70: motion dumps
    const wchar_t last = g_dumpDir.back();
    const std::wstring dir = g_dumpDir + (last == L'\\' || last == L'/' ? L"" : L"\\") + L"cockpit_motion";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (g_clearMotionDir.exchange(false)) ClearDumpDir(dir);  // R91
    for (size_t i = 0; i < mfiles.size(); ++i) {
      const DumpFile& f = mfiles[i];
      const std::wstring base = dir + L"\\" + f.name;
      if (FILE* o = _wfsopen((base + L".r16g16f").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.pgm.data(), 1, f.pgm.size(), o);
        fclose(o);
      }
      if (i < mcls.size() && !mcls[i].empty())
        if (FILE* o = _wfsopen((base + L".r8").c_str(), L"wb", _SH_DENYWR)) {
          fwrite(mcls[i].data(), 1, mcls[i].size(), o);
          fclose(o);
        }
      if (i < mplane.size() && !mplane[i].empty())  // revision 4 (review HIGH-2)
        if (FILE* o = _wfsopen((base + L".r16f").c_str(), L"wb", _SH_DENYWR)) {
          fwrite(mplane[i].data(), 1, mplane[i].size(), o);
          fclose(o);
        }
      if (FILE* o = _wfsopen((base + L".txt").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.text.data(), 1, f.text.size(), o);
        fclose(o);
      }
    }
    Log("cockpit mask: %zu motion dump(s) written to %ls", mfiles.size(), dir.c_str());
  }
  if (!dfiles.empty() && !g_dumpDir.empty()) {  // R69: depth dumps
    const wchar_t last = g_dumpDir.back();
    const std::wstring dir = g_dumpDir + (last == L'\\' || last == L'/' ? L"" : L"\\") + L"cockpit_depth";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (g_clearDepthDir.exchange(false)) ClearDumpDir(dir);  // R91
    for (const DumpFile& f : dfiles) {
      const std::wstring base = dir + L"\\" + f.name;
      if (FILE* o = _wfsopen((base + L".r16g16f").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.pgm.data(), 1, f.pgm.size(), o);
        fclose(o);
      }
      if (FILE* o = _wfsopen((base + L".txt").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.text.data(), 1, f.text.size(), o);
        fclose(o);
      }
    }
    Log("cockpit mask: %zu depth dump(s) written to %ls", dfiles.size(), dir.c_str());
  }
  for (const std::string& l : lines) Log("cockpit mask %s", l.c_str());
  if (!files.empty() && !g_dumpDir.empty()) {
    // R66: the dev / log folder comes with its trailing separator (live it logged "dev\\\\cockpit_mask").
    const wchar_t last = g_dumpDir.back();
    const std::wstring dir = g_dumpDir + (last == L'\\' || last == L'/' ? L"" : L"\\") + L"cockpit_mask";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (g_clearMaskDir.exchange(false)) ClearDumpDir(dir);  // R91
    for (const DumpFile& f : files) {
      const std::wstring base = dir + L"\\" + f.name;
      if (FILE* o = _wfsopen((base + L".pgm").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.pgm.data(), 1, f.pgm.size(), o);
        fclose(o);
      }
      if (FILE* o = _wfsopen((base + L".txt").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(f.text.data(), 1, f.text.size(), o);
        fclose(o);
      }
    }
    Log("cockpit mask: %zu dump(s) written to %ls", files.size(), dir.c_str());
  }
  const ULONGLONG now = GetTickCount64();
  // R67: idle <-> active transitions, at most one line per 5 s (the count covers what happened since the last line).
  {
    static uint64_t seenIdle = 0, seenActive = 0;
    static ULONGLONG lastLine = 0;
    const uint64_t ti = g_toIdle.load(), ta = g_toActive.load();
    if ((ti != seenIdle || ta != seenActive) && now - lastLine >= 5000) {
      lastLine = now;
      const unsigned long long n = (ti - seenIdle) + (ta - seenActive);
      seenIdle = ti;
      seenActive = ta;
      Log("cockpit mask: reader %s (%llu transition%s since the last line)",
          g_idleA.load() ? "heartbeat absent or older than 2 s: idle, no dispatch, no fence signal"
                         : "heartbeat fresh: active, masks committed",
          n, n == 1 ? "" : "s");
    }
  }
  if (g_mview.load()) {  // R70: the motion block's heartbeat transitions, at most one line per 5 s
    static uint64_t seenIdle = 0, seenActive = 0;
    static ULONGLONG lastLine = 0;
    const uint64_t ti = g_mToIdle.load(), ta = g_mToActive.load();
    if ((ti != seenIdle || ta != seenActive) && now - lastLine >= 5000) {
      lastLine = now;
      const unsigned long long n = (ti - seenIdle) + (ta - seenActive);
      seenIdle = ti;
      seenActive = ta;
      Log("cockpit mask: motion reader %s (%llu transition%s since the last line)",
          g_mIdleA.load() ? "heartbeat absent or older than 2 s: no MV copy" : "heartbeat fresh: MVs copied while the mask is active",
          n, n == 1 ? "" : "s");
    }
  }
  if (g_sview.load()) {  // R95: the symbology block's heartbeat transitions, at most one line per 5 s
    static uint64_t seenIdle = 0, seenActive = 0;
    static ULONGLONG lastLine = 0;
    const uint64_t ti = g_sToIdle.load(), ta = g_sToActive.load();
    if ((ti != seenIdle || ta != seenActive) && now - lastLine >= 5000) {
      lastLine = now;
      const unsigned long long n = (ti - seenIdle) + (ta - seenActive);
      seenIdle = ti;
      seenActive = ta;
      Log("cockpit mask: symbology reader %s (%llu transition%s since the last line)",
          g_sIdleA.load() ? "heartbeat absent or older than 2 s: no symbology" : "heartbeat fresh: E committed while the mask is active",
          n, n == 1 ? "" : "s");
    }
    sym::TickQv(false);
    sym::TickPupil();
    sym::TickRenderPoint();  // R97
  }
  if (g_dview.load()) {  // R69: the depth block's heartbeat transitions, at most one line per 5 s
    static uint64_t seenIdle = 0, seenActive = 0;
    static ULONGLONG lastLine = 0;
    const uint64_t ti = g_dToIdle.load(), ta = g_dToActive.load();
    if ((ti != seenIdle || ta != seenActive) && now - lastLine >= 5000) {
      lastLine = now;
      const unsigned long long n = (ti - seenIdle) + (ta - seenActive);
      seenIdle = ti;
      seenActive = ta;
      Log("cockpit mask: depth reader %s (%llu transition%s since the last line)",
          g_dIdleA.load() ? "heartbeat absent or older than 2 s: no depth (mask-only shader)"
                          : "heartbeat fresh: depth committed while the mask is active",
          n, n == 1 ? "" : "s");
    }
  }
  CheckXrSlots();  // R76
  static ULONGLONG lastTry = 0;
  if (g_on.load() && g_xrHookWanted.load() && !g_xeSlot && now - lastTry >= 10000) {
    lastTry = now;
    InstallXr();
  }
}

// DcsQvCull_Status bits 39 / 40 (status_word.h): configured and committed in the last second; that commit paired.
uint64_t StatusBits() {
  if (!g_on.load() || g_idleA.load(std::memory_order_relaxed)) return 0;  // R67: idle (no reader) = not committing
  const ULONGLONG now = GetTickCount64();
  const ULONGLONG last = g_lastCommitMs.load();
  if (!last || now - last > 1000) return 0;
  // R69: bit 41, a depth slot committed in the last second (depth configured, its reader heartbeat fresh).
  const ULONGLONG lastD = g_lastDepthMs.load();
  const bool depth = g_depthOn.load() && !g_dIdleA.load(std::memory_order_relaxed) && lastD && now - lastD <= 1000;
  // R70: bit 42, a motion slot committed in the last second (motion configured, its reader heartbeat fresh).
  const ULONGLONG lastM = g_lastMotionMs.load();
  const bool motion = g_motionOn.load() && !g_mIdleA.load(std::memory_order_relaxed) && lastM && now - lastM <= 1000;
  // R95: bit 43, a symbology slot committed in the last second (configured, its reader heartbeat fresh).
  const ULONGLONG lastS = sym::g_lastCommitMs.load();
  const bool symb = g_symOn.load() && !g_sIdleA.load(std::memory_order_relaxed) && lastS && now - lastS <= 1000;
  return qvstatus::kCockpitMask | (g_lastPaired.load() ? qvstatus::kCockpitMaskPaired : 0) |
         (depth ? qvstatus::kCockpitDepth : 0) | (motion ? qvstatus::kCockpitMotion : 0) |
         (symb ? qvstatus::kCockpitSymbology : 0);
}

void LogStats() {
  if (!g_on.load()) return;
  double gAvg, gMax, cAvg, cMax, sAvg, sMax;
  uint64_t gN;
  {
    std::lock_guard<std::mutex> lock(g_statMutex);
    gAvg = g_gpuN ? g_gpuUsSum / g_gpuN : 0.0;
    gMax = g_gpuUsMax;
    gN = g_gpuN;
    cAvg = g_cpuN ? g_cpuUsSum / g_cpuN : 0.0;
    cMax = g_cpuUsMax;
    sAvg = g_cpuN ? g_sigUsSum / g_cpuN : 0.0;
    sMax = g_sigUsMax;
    g_gpuUsSum = g_gpuUsMax = g_cpuUsSum = g_cpuUsMax = g_sigUsSum = g_sigUsMax = 0;
    g_gpuN = g_cpuN = 0;
  }
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  // R67: the reader's state and its heartbeat's age (config thread: an acquire read of the reader's field).
  char reader[200] = "no block";
  if (cm::Header* v = g_view.load()) {
    const uint64_t hb = cm::reader_heartbeat_of(v).load(std::memory_order_acquire);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    char age[48] = "never";
    if (hb && g_qpcFreq > 0)
      sprintf_s(age, "%.0f ms ago", (q.QuadPart - static_cast<int64_t>(hb)) * 1000.0 / static_cast<double>(g_qpcFreq));
    sprintf_s(reader, "%s (heartbeat %s; %llu idle frames, %llu -> idle, %llu -> active, %llu fence signals)",
              g_idleA.load() ? "idle" : "active", age, u(g_idleFrames), u(g_toIdle), u(g_toActive), u(g_signals));
  }
  Log("cockpit mask: %llu views sampled (%llu after water, %llu at lighting, %llu at a transparent pass, %llu other), "
      "%llu commits (%llu paired, %llu late, %llu partial), xrEndFrame %s (%llu calls, %llu off thread, %llu empty); "
      "skipped: identity %llu, format %llu, size %llu, no FOV %llu (FOV from GazeOut %llu), no SRV %llu, reader busy %llu "
      "(%llu header refreshes), "
      "no resources %llu, dropped at frame end %llu; no stencil %llu; %llu relayouts, %llu textures; state checks %llu "
      "diffs %llu; generation %u; cost GPU %.1f us/frame avg / %.1f max (%llu timed), render thread %.1f us/frame avg / "
      "%.1f max (of which the fence signal's flush %.1f avg / %.1f max); reader %s%s",
      u(g_captures), u(g_afterWater), u(g_atLighting), u(g_atTransparent), u(g_atOther), u(g_commits), u(g_paired),
      u(g_late), u(g_partial), g_xrHooked.load() ? "hooked" : "not hooked", u(g_xeCalls), u(g_xeOffThread),
      u(g_xeEmpty), u(g_skipIdentity), u(g_skipFormat), u(g_skipSize), u(g_skipNoFov), u(g_fovGaze), u(g_skipNoSrv),
      u(g_skipBusy), u(g_busyBeats), u(g_skipNoRes), u(g_droppedAtEnd), u(g_noStencil), u(g_relayouts), u(g_texCreates),
      u(g_stateChecks), u(g_stateDiffs), g_gen, gAvg, gMax, static_cast<unsigned long long>(gN), cAvg, cMax, sAvg, sMax,
      reader, g_fault.load() ? "; FAULT latched" : "");
  {  // R88 / R91
    const uint64_t bn = g_buildN.load(), bus = g_buildUsSum.load();
    Log("cockpit mask: F10 / loading hold (R88; gate %s, quad frames %llu): %llu holds, %llu resumed with the held "
        "layout, %llu released by a new layout, %llu frames held, %llu frames waiting without a set, %llu backstops; "
        "off the render thread (R91): base objects made at the install %llu, at a capture %llu; %llu sets made by "
        "the builder (%llu inline), %llu commits waited for one, %llu discarded, %llu failed; build %.2f ms avg / "
        "%.2f max; NT handles on the render thread: %llu commits left some for the next, longest %.2f ms",
        g_flightGate.load() ? "on" : "off", static_cast<unsigned long long>(g_quadFrame.load()), u(g_mapHolds),
        u(g_mapResumes), u(g_mapRelayouts), u(g_mapHeldFrames), u(g_mapWaitFrames), u(g_mapTimeouts),
        u(g_baseAtInstall), u(g_baseAtCapture), static_cast<unsigned long long>(bn), u(g_buildsInline), u(g_buildWaits),
        u(g_buildsDiscarded), u(g_buildsFailed), bn ? bus / 1000.0 / static_cast<double>(bn) : 0.0,
        g_buildUsMax.load() / 1000.0, u(g_handleWaits), g_handleUsMax.load() / 1000.0);
  }
  if (g_dview.load() || g_mview.load()) Log("cockpit mask: %s", ctime::StatsText().c_str());  // R74a
  Log("cockpit mask: %s", covl::StatsText().c_str());  // R74b
  if (g_sview.load()) {  // R95
    const uint64_t hb = csy::reader_heartbeat_of(g_sview.load()).load(std::memory_order_acquire);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    char age[48] = "never";
    if (hb && g_qpcFreq > 0)
      sprintf_s(age, "%.0f ms ago", (q.QuadPart - static_cast<int64_t>(hb)) * 1000.0 / static_cast<double>(g_qpcFreq));
    std::string symCost;
    const std::string symMain = sym::StatsText(&symCost);
    Log("cockpit mask: %s; symbology reader %s (heartbeat %s; %llu -> idle, %llu -> active); tone-map draws with the "
        "second evaluation %llu (shaders not ready %llu)",
        symMain.c_str(), g_sIdleA.load() ? "idle" : "active", age, u(g_sToIdle), u(g_sToActive),
        u(cpass::g_symDraws), u(cpass::g_symNoPs));
    Log("cockpit mask: %s", symCost.c_str());  // R97
    if (const std::string late = sym::LateText(); !late.empty()) Log("cockpit mask: %s", late.c_str());
  }
  if (g_dview.load()) {  // R69
    const uint64_t hb = cdp::reader_heartbeat_of(g_dview.load()).load(std::memory_order_acquire);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    char age[48] = "never";
    if (hb && g_qpcFreq > 0)
      sprintf_s(age, "%.0f ms ago", (q.QuadPart - static_cast<int64_t>(hb)) * 1000.0 / static_cast<double>(g_qpcFreq));
    Log("cockpit mask: depth companion %llu commits (%llu with DCS's poses), %llu views (%llu with a dual-camera shift), "
        "no cPerView %llu, jitter known %llu / refused %llu; depth reader %s (heartbeat %s; %llu -> idle, %llu -> active)",
        u(g_dCommits), u(g_dPoses), u(g_dViews), u(g_dDual), u(g_dNoCb), u(g_dJitter), u(g_dJitterBad),
        g_dIdleA.load() ? "idle" : "active", age, u(g_dToIdle), u(g_dToActive));
  }
  if (g_mview.load()) {  // R70
    const uint64_t hb = cmv::reader_heartbeat_of(g_mview.load()).load(std::memory_order_acquire);
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    char age[48] = "never";
    if (hb && g_qpcFreq > 0)
      sprintf_s(age, "%.0f ms ago", (q.QuadPart - static_cast<int64_t>(hb)) * 1000.0 / static_cast<double>(g_qpcFreq));
    Log("cockpit mask: motion companion %llu commits, %llu views copied, %llu partial; reset %llu (first / after idle "
        "%llu, generation %llu, sequence %llu, camera cut %llu, jitter unknown %llu; origin rebases not counted as cuts %llu); no MV target %llu, no SRV %llu, "
        "size %llu, ambiguous binds %llu; motion reader %s (heartbeat %s; %llu -> idle, %llu -> active)",
        u(g_mCommits), u(g_mViews), u(g_mPartial), u(g_mResets), u(g_mResetPrev), u(g_mResetGen), u(g_mResetSeq),
        u(g_mResetCut), u(g_mResetJit), u(g_mRebaseNoCut.load()), u(g_mNoMv), u(g_mNoSrv), u(g_mBadFmt), u(fixdepth::g_mvAmbiguous),
        g_mIdleA.load() ? "idle" : "active", age, u(g_mToIdle), u(g_mToActive));
    if (g_motionFocus.load() || g_motionPlane.load() || g_mFocusViews.load() || g_mPlaneViews.load())
      Log("cockpit mask: motion revision 4: focus views copied %llu (focus_partial slots %llu), depth-plane views %llu, "
          "larger set failed %llu%s",
          u(g_mFocusViews), u(g_mFocusPartial), u(g_mPlaneViews), u(g_mExtFails),
          g_extFailed.load() ? " (revision 3's set in use)" : "");
  }
}
