// Install, the suite's phases, statistics, shutdown
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// Shaders root from the NGModel.dll location: <DCS>\bin\NGModel.dll ->
// <DCS>\Bazar\shaders\ .
std::wstring FindShaderRoot(HMODULE ng) {
  wchar_t p[MAX_PATH];
  const DWORD n = GetModuleFileNameW(ng, p, MAX_PATH);
  if (!n || n >= MAX_PATH) return std::wstring();
  std::wstring s(p);
  for (int i = 0; i < 2; ++i) {
    const size_t slash = s.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return std::wstring();
    s.resize(slash);
  }
  s += L"\\Bazar\\shaders\\";
  const DWORD a = GetFileAttributesW((s + L"model\\common\\uniforms.hlsl").c_str());
  return a == INVALID_FILE_ATTRIBUTES ? std::wstring() : s;
}

// Returns nullptr when NGModel and dx11backend have the code this part relies on (by content, any build). Sets g_at.
const char* VerifyBuild(uint8_t* ng, uint8_t* dx) {
  Addrs& a = g_at;
  // NGModel by content (ng_build.h, update-robust S1): ModelMaterialMT's vtable by its RTTI class, unique.
  std::string why;
  a.model = ngb::Ready(ng, resolve::gen::kLeverShadowInstNg, &why) ? ngb::DepRva(ng, resolve::gen::NG_matVtbl) : 0;
  // dx11backend by content too (update-robust wave 2: "shadow instancing (dx11backend)"): the five classes by RTTI,
  // GetDevice / GetVertexShader at their slots (masked hash, or exact bytes when they have no .pdata), DX11Shader's
  // constructor and key / macro builders (the code re-implemented here) by their masked hashes.
  namespace rg = resolve::gen;
  std::string dxWhy;
  const char* leafBad = nullptr;
  const bool dxReady = resolve::payload::Ready(rg::kLeverShadowInstDx, &dxWhy);  // takes Mu() itself
  if (dxReady) {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    leafBad = resolve::LeavesOk(resolve::payload::Get(), dx, rg::kLeverShadowInstDx);
  }
  auto rva = [&](uint16_t dep) { return dxReady && !leafBad ? resolve::payload::Rva(dep) : 0u; };
  a.shader = rva(rg::DX_shaderVtbl);
  a.effect = rva(rg::DX_effectVtbl);
  a.effectGetDevice = rva(rg::DX_effectGetDevice);
  a.shaderVar = rva(rg::DX_shaderVarVtbl);
  a.getVertexShader = rva(rg::DX_getVertexShader);
  a.tech = rva(rg::DX_techVtbl);
  a.pass = rva(rg::DX_passVtbl);
  if (!a.model || !allocslab::RttiIs(ng, reinterpret_cast<void**>(ng + a.model), ".?AVModelMaterialMT@model@@")) {
    thread_local std::string line;
    line = "shadow inst: NGModel ModelMaterialMT does not match this build (" + why + "); skipped";
    return line.c_str();
  }
  if (!a.shader || !a.effect || !a.effectGetDevice || !a.shaderVar || !a.getVertexShader || !a.tech || !a.pass) {
    thread_local std::string line;
    line = "shadow inst: dx11backend DX11Shader/effects code does not match this build (" +
           (leafBad ? std::string(leafBad) + " differs" : dxWhy) + "); skipped";
    return line.c_str();
  }
  auto** effectVt = reinterpret_cast<void**>(dx + a.effect);
  auto** varVt = reinterpret_cast<void**>(dx + a.shaderVar);
  if (!allocslab::RttiIs(dx, reinterpret_cast<void**>(dx + a.shader), ".?AVDX11Shader@RenderAPI@@") ||
      !allocslab::RttiIs(dx, effectVt, ".?AVCEffect@D3DX11Effects@@") ||
      !allocslab::RttiIs(dx, varVt, ".?AUSShaderGlobalVariable@D3DX11Effects@@") ||
      !allocslab::RttiIs(dx, reinterpret_cast<void**>(dx + a.tech), ".?AUSTechnique@D3DX11Effects@@") ||
      !allocslab::RttiIs(dx, reinterpret_cast<void**>(dx + a.pass), ".?AUSPassBlock@D3DX11Effects@@") ||
      reinterpret_cast<uint8_t*>(effectVt[4]) != dx + a.effectGetDevice ||
      reinterpret_cast<uint8_t*>(varVt[32]) != dx + a.getVertexShader)
    return "shadow inst: dx11backend DX11Shader/effects code does not match this build; skipped";
  return nullptr;
}

bool Install() {
  // Claimed atomically (-3 while installing): the payload worker and a suite
  // phase can both call it, and two first calls each started compile workers
  // (only the last set's handles kept: Shutdown freed the results under the
  // others) and allocated the maps twice.
  int idle = 0;
  if (!g_state.compare_exchange_strong(idle, -3)) return g_state.load() > 0;
  auto* ng = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"NGModel.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!ng || !dx) {
    g_state = 0;  // retried later
    return false;
  }
  g_state = -1;
  if (const char* why = VerifyBuild(ng, dx)) {
    Log("%s", why);
    return false;
  }
  // The material layout the texture readers below use (ReadTexCountDrawRaw: TexN / Tex), from this NGModel.dll's own
  // drawShadow (update-robust F2: never the default of whichever part asked first).
  ngb::Use(ng);
  g_root = FindShaderRoot(reinterpret_cast<HMODULE>(ng));
  if (g_root.empty()) {
    Log("shadow inst: Bazar\\shaders\\model\\common\\uniforms.hlsl not found next to bin\\; skipped");
    return false;
  }
  char already[MAX_PATH] = "not loaded";
  if (HMODULE m = GetModuleHandleW(L"d3dcompiler_47.dll")) GetModuleFileNameA(m, already, MAX_PATH);
  if (!g_compiler.Load()) {
    Log("shadow inst: System32 d3dcompiler_47.dll (D3DCompile2/D3DReflect) not available; skipped");
    return false;
  }
  if (!instcount::Install()) {
    Log("shadow inst: shadow caster hook unavailable; skipped");
    return false;
  }
  g_ng = ng;
  g_dx = dx;
  g_shaderVtbl = dx + g_at.shader;
  g_modelVtbl = ng + g_at.model;
  g_map = new MapEntry[kMapSize];
  g_mapUsed = 0;
  g_mapOccupied = 0;
  g_mapCapLogged = false;
  g_texMapCapLogged = false;
  for (auto& u : g_mapUsedKind) u = 0;
  g_texMap = new TexEntry[kTexMapSize];
  g_texMapUsed = 0;
  g_stop = false;
  // Disk cache in the module's folder (tests configure their own first).
  bool configured;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    configured = g_cacheConfigured;
  }
  // [Model] ShaderCacheDir when it is usable, else the module's own folder as before.
  const char* cacheWhy = nullptr;
  const char* wantedWhy = g_cacheChoice.why;
  if (!configured) {
    bool wanted = g_cacheChoice.configured;
    if (wanted && !qvcachedir::CreateTree(g_cacheChoice.dir)) {
      wanted = false;
      wantedWhy = "folder missing and not creatable";
    }
    if (wanted && (wantedWhy = CacheInit(g_cacheChoice.dir, g_compiler)) != nullptr) wanted = false;
    if (!wanted) cacheWhy = CacheInit(g_dir.empty() ? std::wstring() : g_dir + L"cache\\", g_compiler);
  }
  std::wstring cacheDir;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    cacheDir = g_cacheDir;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (PrewarmItem& it : g_prewarm) delete it.s;
    g_prewarm.clear();
    g_prewarmState = 0;
    g_prewarmBusy = 0;
    g_prewarmAt = GetTickCount64() + g_prewarmDelayMs;
  }
  g_prewarmFound = g_prewarmCurrent = g_prewarmCompiled = g_prewarmSkipped = 0;
  g_workerCount = qvcachedir::Workers(g_workersWanted, qvcachedir::LogicalProcessors());
  for (int i = 0; i < g_workerCount; ++i)
    g_workers[i] = CreateThread(nullptr, 0, qvexit::Thread<Worker>, nullptr, 0, nullptr);
  instcount::g_observer.store(&Observer);
  g_state = 1;
  Log("shadow inst: ready (compiler %s; DCS process had %s; sources %ls; %d compile workers)",
      g_compiler.path.c_str(), already, g_root.c_str(), g_workerCount);
  if (wantedWhy && !g_cacheChoiceRaw.empty())
    Log("shadow inst: cache: [Model] ShaderCacheDir=%ls not used (%s); the module's own folder instead",
        g_cacheChoiceRaw.c_str(), wantedWhy);
  if (!cacheDir.empty())
    Log("shadow inst: cache: %ls (format %u, edit version %u%s)", cacheDir.c_str(), kCacheFormat, kCacheEditVersion,
        g_prewarmOn.load() ? "; prewarm on" : "; prewarm off");
  else
    Log("shadow inst: cache: off (%s); every key is compiled", cacheWhy ? cacheWhy : "not configured");
  return true;
}

// The selection mirror's checks that failed (bits), and their names for the log (regress-07: the line said only
// "differs", not which part).
enum : uint32_t {
  kSelSlot = 1,
  kSelSceneRenderable = 2,
  kSelCodeBits = 4,
  kSelDrawDispatch = 8,
  kSelDrawTable = 16,
  kSelFlir = 32
};
std::string SelFailText(uint32_t failed) {
  static const char* const kNames[6] = {
      "ModelMaterialMT vtable slot 4 is not the analysed draw (another hook or another build)",
      "SceneRenderable code hash", "selection code hash", "draw dispatch code hash", "draw table hash",
      "FLIR threshold (draw's RIP operand)"};
  std::string s;
  for (int i = 0; i < 6; ++i)
    if (failed & (1u << i)) {
      if (!s.empty()) s += ", ";
      s += kNames[i];
    }
  return s.empty() ? "none" : s;
}

inline uint32_t SelectionFailures(uint8_t* ng, void** matVt) {
  uint32_t selFailed = 0;
  if (reinterpret_cast<uint8_t*>(SlotOriginal(&matVt[4])) != ng + ngb::At(ng, kModelDraw)) selFailed |= kSelSlot;
  if (!SceneRenderableIs(ng)) selFailed |= kSelSceneRenderable;
  if (!ngb::CodeIs(ng, kSelCode, kSelCodeEnd, kSelCodeHash)) selFailed |= kSelCodeBits;
  if (!ngb::CodeIs(ng, kDrawDispatch, kDrawDispatchEnd, kDrawDispatchHash)) selFailed |= kSelDrawDispatch;
  if (!ngb::CodeIs(ng, kDrawTable, kDrawTableEnd, kDrawTableHash)) selFailed |= kSelDrawTable;
  if (!ngb::At(ng, kFlirThreshold)) selFailed |= kSelFlir;  // the constant draw compares, by its verified operand
  return selFailed;
}

// G-buffer part: the shared pipeline plus gb_count.h's SceneRenderable hook
// with our observer (one HookSlot for both). The selection mirror is enabled
// only when the mirrored NGModel code matches its hashes.
bool InstallGb() {
  if (g_gbInstalled.load()) return true;
  if (!Install()) return false;
  if (!gbcount::Install()) {
    Log("gbuffer inst: SceneRenderable hook unavailable; skipped");
    return false;
  }
  auto** matVt = reinterpret_cast<void**>(g_ng + g_at.model);
  const uint32_t selFailed = SelectionFailures(g_ng, matVt);
  g_selOk = selFailed == 0;
  if (g_selOk) memcpy(&g_flirThreshold, g_ng + ngb::At(g_ng, kFlirThreshold), 4);
  if (!g_selOk)
    Log("gbuffer inst: ModelMaterialMT::draw selection code differs from the analysed build (failed: %s); no "
        "selection log",
        SelFailText(selFailed).c_str());
  gbcount::g_observer.store(&GbObserver);
  g_gbInstalled = true;
  Log("gbuffer inst: ready (SceneRenderable observer on gb_count's hook; selection mirror %s)",
      g_selOk ? "verified" : "off");
  return true;
}

// Stage-1 action of [Model] ShadowInstancing: collect and compile.
void SetOn(bool on) {
  g_on = on;
  if (on && !Install()) return;
  g_collect = ShadowKeysWanted();
}

// [Model] ShadowTextureSkip: the masks come from the compiled shadow keys, so
// the shadow casters' keys are collected and compiled while it is on.
bool SetOnTex(bool on) {
  g_onTex = on;
  if (on && !Install()) return false;
  g_collect = ShadowKeysWanted();
  return true;
}

// [Model] ShadowRecorder: the same for the recorder, with or without ShadowInstancing.
bool SetOnRec(bool on) {
  g_onRec = on;
  if (on && !Install()) return false;
  g_collect = ShadowKeysWanted();
  return true;
}

// [Model] GBufferBatching: collect and compile the G-buffer keys while on.
bool SetOnGb(bool on) {
  g_onGb = on;
  if (on && !InstallGb()) {
    g_collectGb = false;
    return false;
  }
  g_collectGb = on;
  return true;
}

struct Totals {
  uint32_t seen = 0, rejected = 0, queued = 0, keys = 0, done = 0, ok = 0, busy = 0, created = 0, map = 0;
};
// queued and busy are for both kinds; the rest for the given kind.
Totals Snap(int kind = kKindShadow) {
  Totals t;
  std::lock_guard<std::mutex> lock(g_mutex);
  const bool gb = kind == kKindGb;
  t.seen = (gb ? g_seenGb : g_seenShaders).load();
  t.rejected = (gb ? g_rejectedGb : g_rejectedSnapshots).load();
  t.queued = static_cast<uint32_t>(g_queue.size() + g_pendingCreate.size() + g_inboxCount.load());
  for (auto& kv : g_results) t.keys += kv.second->kind == kind;
  t.done = (gb ? g_keysDoneGb : g_keysDone).load();
  t.ok = (gb ? g_keysOkGb : g_keysOk).load();
  t.busy = static_cast<uint32_t>(g_busy);
  t.created = g_vsCreatedKind[gb ? kKindGb : kKindShadow].load();
  t.map = g_mapUsedKind[gb ? kKindGb : kKindShadow].load();
  return t;
}

// Waits until every queued key has compiled (or abort / 30 min); seconds.
double WaitCompiles(const std::atomic<bool>& abort) {
  const ULONGLONG t0 = GetTickCount64();
  for (;;) {
    const Totals t = Snap();
    if ((t.queued == 0 && t.busy == 0) || abort.load() || GetTickCount64() - t0 > 30ull * 60 * 1000) break;
    Sleep(250);
  }
  return (GetTickCount64() - t0) / 1000.0;
}

// Per-key lines of one kind again from this thread (so they land in the
// report), compile-time and failure summaries. Caller holds g_mutex.
void LogKeysLocked(int kind, const char* tag) {
  std::vector<double> ms;
  std::map<std::string, std::vector<std::string>> failed;
  double total = 0;
  std::vector<const KeyResult*> done;
  for (auto& kv : g_results) {
    const KeyResult& r = *kv.second;
    if (r.kind != kind) continue;
    if (r.msA + r.msB > 0) {
      ms.push_back(r.msA + r.msB);
      total += r.msA + r.msB;
    }
    if (!r.ok && !r.why.empty()) failed[r.why].push_back(r.path);
    if (r.done && !r.line.empty()) done.push_back(&r);
  }
  std::sort(done.begin(), done.end(), [](const KeyResult* a, const KeyResult* b) { return a->index < b->index; });
  for (const KeyResult* r : done) Log("  %s", r->line.c_str());
  std::sort(ms.begin(), ms.end());
  if (!ms.empty())
    Log("  %s: compile time per key (a+b): min %.0f ms, median %.0f ms, max %.0f ms, total %.1f s on %d workers", tag,
        ms.front(), ms[ms.size() / 2], ms.back(), total / 1000.0, g_workerCount);
  for (auto& kv : failed) {
    std::string paths;
    for (size_t i = 0; i < kv.second.size() && i < 6; ++i) paths += (i ? ", " : "") + kv.second[i];
    Log("  %s: failed x%zu: %s [%s%s]", tag, kv.second.size(), kv.first.c_str(), paths.c_str(),
        kv.second.size() > 6 ? ", ..." : "");
  }
}

// [Suite] ShadowInstCompile: collect for collectMs, wait for every compile,
// log the summary. abort is polled while waiting.
void SuitePhase(int collectMs, const std::atomic<bool>& abort) {
  if (!Install()) {
    Log("  shadow inst: not available (see above)");
    return;
  }
  g_collect = true;
  Sleep(collectMs);
  g_collect = ShadowKeysWanted();
  const double waitS = WaitCompiles(abort);
  const Totals t = Snap();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const std::string& l : g_rejectLog)
      if (l.compare(0, 9, "g-buffer ") != 0) Log("  shadow inst: unusable shader: %s", l.c_str());
    LogKeysLocked(kKindShadow, "shadow inst");
  }
  Log("  shadow inst: %u DX11Shader objects seen (%u unusable), %u keys: %u OK, %u failed, %u not finished; "
      "%u VS objects created, %u map entries; waited %.1f s",
      t.seen, t.rejected, t.keys, t.ok, t.done - t.ok, t.keys - t.done, t.created, t.map, waitS);
  const std::string cache = CacheSummary();
  if (!cache.empty()) Log("  %s", cache.c_str());
}

// [Suite] GBufferInstCompile (R13 stage 1): collect the G-buffer keys seen in
// model passes 1 and 2 for collectMs, log the technique/pass selection, wait
// for every compile, log one line per key (checks 1-4 and the reflection
// gate) and the totals. frames: the quad-frame counter (per-frame figures).
void SuitePhaseGb(int collectMs, const std::atomic<bool>& abort, const std::atomic<uint64_t>* frames) {
  if (!InstallGb()) {
    Log("  gbuffer inst: not available (see above)");
    return;
  }
  SelReset();  // small RT 2: the shared counters zeroed, the lanes' values kept as the base
  const uint64_t f0 = frames ? frames->load() : 0;
  g_selCounting = true;  // before the collection starts: no counted item of the window is missed
  g_collectGb = true;
  Sleep(collectMs);
  g_collectGb = g_onGb.load();
  g_selCounting = false;
  const uint64_t nf = frames ? frames->load() - f0 : 0;
  const double per = nf ? static_cast<double>(nf) : collectMs / 1000.0;
  if (g_selOk) {
    Log("  gbuffer inst: ModelMaterialMT draws by model pass -> technique pass, per %s (%llu frames):",
        nf ? "frame" : "s", static_cast<unsigned long long>(nf));
    for (int p = 0; p < kSelModelPasses; ++p) {
      std::string line;
      uint64_t sum = 0;
      for (int t = 0; t < kSelSlots; ++t)
        for (int i = 0; i < kSelPassIdx; ++i) {
          const uint64_t n = SelCount(p, t, i);
          if (!n) continue;
          sum += n;
          char b[96];
          if (i == 16)
            snprintf(b, sizeof(b), "%s%s all passes %.1f", line.empty() ? "" : ", ", kTechSlotName[t], n / per);
          else
            snprintf(b, sizeof(b), "%s%s P%d %.1f", line.empty() ? "" : ", ", kTechSlotName[t], i, n / per);
          line += b;
        }
      if (sum) Log("  gbuffer inst:   pass %d (%.1f): %s", p, sum / per, line.c_str());
    }
    if (SelOtherCount()) Log("  gbuffer inst:   passes >= 16: %.1f", SelOtherCount() / per);
  }
  const double waitS = WaitCompiles(abort);
  const Totals t = Snap(kKindGb);
  uint32_t keysPrevUnused = 0, keysPsoVsOnly = 0, passes = 0, passesPrevUnused = 0;
  std::map<std::string, uint32_t> usedBy[kStages];  // member -> keys
  std::string prevUsedKeys;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const std::string& l : g_rejectLog)
      if (l.compare(0, 9, "g-buffer ") == 0) Log("  gbuffer inst: unusable shader: %s", l.c_str() + 9);
    LogKeysLocked(kKindGb, "gbuffer inst");
    for (auto& kv : g_results) {
      const KeyResult& r = *kv.second;
      if (r.kind != kKindGb || !r.ok) continue;
      const GbSummary g = SummarizeGb(r);
      passes += g.passes;
      passesPrevUnused += g.prevUnused;
      if (g.prevUnused == g.passes)
        ++keysPrevUnused;
      else if (prevUsedKeys.size() < 300)
        prevUsedKeys += (prevUsedKeys.empty() ? "" : "; ") + r.path + " " + g.prevUsedAt + g.notAnalysed;
      keysPsoVsOnly += g.psoVsOnly == g.passes;
      for (int st = 0; st < kStages; ++st) {
        std::vector<std::string> v = g.names[st];
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
        for (const std::string& n : v) ++usedBy[st][n];
      }
    }
  }
  Log("  gbuffer inst: %u DX11Shader objects seen in passes 1-2 (%u unusable), %u keys: %u OK, %u failed, %u not "
      "finished; %u VS objects created, %u map entries; waited %.1f s",
      t.seen, t.rejected, t.keys, t.ok, t.done - t.ok, t.keys - t.done, t.created, t.map, waitS);
  Log("  gbuffer inst: gate: prevFrameTransform unused in every stage of every pass for %u of %u OK keys (%u of %u "
      "technique passes); posStructOffset VS-only in %u keys%s%s",
      keysPrevUnused, t.ok, passesPrevUnused, passes, keysPsoVsOnly, prevUsedKeys.empty() ? "" : "; used: ",
      prevUsedKeys.c_str());
  for (int st = 0; st < kStages; ++st) {
    if (usedBy[st].empty()) continue;
    std::string line;
    for (auto& kv : usedBy[st]) line += (line.empty() ? "" : ", ") + kv.first + " " + std::to_string(kv.second);
    Log("  gbuffer inst: def_uniforms members USED by the %s of any pass (keys): %s", kStageName[st], line.c_str());
  }
}

// [Suite] GBufferTexCount (R14 lead 3 gate): collect the G-buffer keys for
// warmMs and wait for their compiles (disk cache hits are fast), then count
// for countMs (collection stays on) and log per-frame figures. frames: the
// quad-frame counter (per second without it).
void SuitePhaseGbTex(int warmMs, int countMs, const std::atomic<bool>& abort, const std::atomic<uint64_t>* frames) {
  if (!InstallGb()) {
    Log("  gbuffer tex: not available (see above)");
    return;
  }
  g_collectGb = true;
  Sleep(warmMs);
  const double waitS = WaitCompiles(abort);
  TexCountClear();
  const uint64_t f0 = frames ? frames->load() : 0;
  g_texCountOn = true;
  Sleep(countMs);
  g_texCountOn = false;
  for (int i = 0; i < 2000 && g_inTexCount.load() != 0; ++i) Sleep(1);
  const uint64_t nf = frames ? frames->load() - f0 : 0;
  g_collectGb = g_onGb.load();
  if (g_inTexCount.load() != 0) {
    Log("  gbuffer tex: the counting thread did not leave the counter within 2 s; no report");  // its data stays (leaked)
    return;
  }
  const Totals t = Snap(kKindGb);
  const double per = nf ? static_cast<double>(nf) : countMs / 1000.0;
  const char* unit = nf ? "frame" : "s";
  const TexCountTotals& c = g_tc;
  Log("  gbuffer tex: %llu frames counted; waited %.1f s for the G-buffer keys first (%u keys: %u OK, %u failed, %u not "
      "finished)",
      static_cast<unsigned long long>(nf), waitS, t.keys, t.ok, t.done - t.ok, t.keys - t.done);
  Log("  gbuffer tex: G-buffer ModelMaterialMT draws (model pass 1, opaque, normal* P0) %.1f/%s, bound texture sets "
      "(handles != -1) %.1f/%s, %.2f per draw",
      c.draws / per, unit, c.sets / per, unit, c.draws ? static_cast<double>(c.sets) / c.draws : 0.0);
  const uint64_t known = c.sets - c.unknownSets;
  Log("  gbuffer tex: sets whose variable no stage of that technique pass reads in our (a) compile: %.1f/%s = %.1f%% "
      "of all sets, %.1f%% of the %.1f/%s known sets; at ~19 ns per set (R10 C2 rate) about %.3f ms/%s",
      c.unread / per, unit, c.sets ? 100.0 * c.unread / c.sets : 0.0, known ? 100.0 * c.unread / known : 0.0,
      known / per, unit, c.unread * 19e-6 / per, unit);
  {
    std::map<std::string, uint64_t> why;
    for (auto& kv : g_tcUnknownWhy) why[kv.first] += kv.second;
    std::vector<std::pair<uint64_t, std::string>> v;
    for (auto& kv : why) v.push_back({kv.second, kv.first});
    std::sort(v.rbegin(), v.rend());
    std::string line;
    char b[64];
    for (size_t i = 0; i < v.size() && i < 8; ++i) {
      snprintf(b, sizeof(b), " %.1f", v[i].first / per);
      line += (i ? "; " : ": ") + v[i].second + b;
    }
    Log("  gbuffer tex: unknown sets %.1f/%s (%.1f%% of all sets) on %.1f draws/%s%s", c.unknownSets / per, unit,
        c.sets ? 100.0 * c.unknownSets / c.sets : 0.0, c.unknownDraws / per, unit, line.c_str());
  }
  {
    std::map<std::string, uint64_t> byName;
    for (auto& kv : g_tcUnreadByName) byName[kv.first->empty() ? std::string("(unnamed)") : *kv.first] += kv.second;
    std::vector<std::pair<uint64_t, std::string>> v;
    for (auto& kv : byName) v.push_back({kv.second, kv.first});
    std::sort(v.rbegin(), v.rend());
    std::string line;
    char b[64];
    for (size_t i = 0; i < v.size() && i < 10; ++i) {
      snprintf(b, sizeof(b), " %.1f", v[i].first / per);
      line += (i ? ", " : "") + v[i].second + b;
    }
    Log("  gbuffer tex: top unread variables (sets/%s, %zu distinct): %s", unit, v.size(),
        line.empty() ? "-" : line.c_str());
  }
  uint32_t unmappable = 0;
  for (auto& kv : g_tcMasks) unmappable += kv.second->e.state <= 0;
  Log("  gbuffer tex: not counted: pass-1 opaque cockpit draws %.1f/%s, selection mirror disagreed %.1f/%s, items on "
      "other threads %.1f/%s; %zu (shader, normal* P0) masks, %u unknown",
      c.cockpit / per, unit, c.selMismatch / per, unit, g_texCountOtherThread.load() / per, unit, g_tcMasks.size(),
      unmappable);
  TexCountClear();
}

// Payload unload: stop collecting, join the workers, then release.
// release = false: a user of the VS objects and compile results (shadow
// batching, G-buffer batching, a recorder) could not be drained, so they are
// left alive (the workers are still stopped). Before, they were released
// while such a pass could still read them.
void Shutdown(bool release = true) {
  if (g_state.load() <= 0) {  // never installed: only an adopted device to give back
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state.load() >= -1 && g_device && release) {
      g_device->Release();
      g_device = nullptr;
    }
    return;
  }
  instcount::g_observer.store(nullptr);
  if (gbcount::g_observer.load() == &GbObserver) gbcount::g_observer.store(nullptr);
  g_texCountOn = false;
  g_collect = false;
  g_collectGb = false;
  g_stop = true;
  // Small RT 2 (kSr2ObsLane): every lane entry made before a g_stop read that saw false is visible from here on.
  FlushProcessWriteBuffers();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_cv.notify_all();
  }
  bool joined = true;
  for (HANDLE& h : g_workers) {
    if (!h) continue;
    // D3DCompile cannot be interrupted: a worker finishes its current effect.
    if (WaitForSingleObject(h, 60000) != WAIT_OBJECT_0) joined = false;
    CloseHandle(h);
    h = nullptr;
  }
  for (int i = 0; i < 1000 && (g_inObserver.load() != 0 || ObsLanesInFlight() != 0); ++i) Sleep(1);
  if (!joined || g_inObserver.load() != 0 || ObsLanesInFlight() != 0) {
    g_state = -2;
    Log("shadow inst: a compile worker did not stop within 60 s; its objects are leaked, not released");
    return;
  }
  if (!release) {
    g_state = -2;
    Log("shadow inst: a pass using its shaders was still running at unload; its objects are left alive");
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  uint32_t released = 0;
  if (g_map) {
    for (size_t i = 0; i < kMapSize; ++i) g_map[i].shader.store(nullptr);
  }
  if (g_texMap) {
    for (size_t i = 0; i < kTexMapSize; ++i) g_texMap[i].shader.store(nullptr);
  }
  for (auto& kv : g_results) {
    for (Snapshot* w : kv.second->waiters) delete w;
    for (PassVs& p : kv.second->vs)
      if (p.vs) {
        p.vs->Release();
        p.vs = nullptr;
        ++released;
      }
    delete kv.second;
  }
  g_results.clear();
  DrainInboxLocked();  // R90 H2
  for (Snapshot* s : g_queue) delete s;
  g_queue.clear();
  for (auto& pc : g_pendingCreate) delete pc.first;
  g_pendingCreate.clear();
  for (PrewarmItem& it : g_prewarm) delete it.s;
  g_prewarm.clear();
  if (g_device) g_device->Release();
  g_device = nullptr;
  if (g_underDevice) g_underDevice->Release();
  g_underDevice = nullptr;
  g_gbInstalled = false;
  g_state = -2;  // never re-installed by this payload (it is being unloaded)
  Log("shadow inst: unloaded (%u VS objects released)", released);
}
