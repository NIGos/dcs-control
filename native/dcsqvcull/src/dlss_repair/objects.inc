// Compilation and the D3D objects: per view, idle release, tile lists, tone
// Part of dlss_repair.h, included there in its place (inside its namespace); not a header of its own.

// Worker: compile the four repair shaders and the emitter mask's pixel shader once (d3dcompiler_47 from System32, as cockpit_mask.h).
inline bool Compile() {
  if (g_blobs.load()) return true;
  wchar_t sys[MAX_PATH];
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  if (!m) return false;
  using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);
  auto compile = reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile"));
  if (!compile) return false;
  auto one = [&](const char* src, size_t len, const char* name, std::vector<uint8_t>& out, const char* target = "cs_5_0",
                 const D3D_SHADER_MACRO* defs = nullptr, bool optional = false) {
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(src, len, name, defs, nullptr, "main", target, 1u << 15 /*OPTIMIZATION_LEVEL3*/, 0,
                               &code, &err);
    bool ok = SUCCEEDED(hr) && code;
    if (ok) {
      const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
      out.assign(b, b + code->GetBufferSize());
    } else if (optional) {
      out.clear();
      if (!g_optWhy[0])
        strncpy_s(g_optWhy, (std::string(name) + ": " + (err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "compile failed")).c_str(),
                  _TRUNCATE);
    } else if (!g_why[0]) {
      const std::string why = std::string("shader ") + name + ": " +
                              (err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "compile failed");
      strncpy_s(g_why, why.c_str(), _TRUNCATE);
    }
    if (code) code->Release();
    if (err) err->Release();
    return ok;
  };
  // The tone pass and the blend run over the tile lists (DREP_TILE_LIST, kListShader): every variant.
  const D3D_SHADER_MACRO list[] = {{"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO listTone[] = {{"DREP_LIST_TONE", "1"}, {nullptr, nullptr}};
  if (!one(kAgeShader, sizeof(kAgeShader) - 1, "dlss_repair_age", g_ageBlob) ||
      !one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend", g_blendBlob, "cs_5_0", list) ||
      !one(kListShader, sizeof(kListShader) - 1, "dlss_repair_list", g_listBlob) ||
      !one(kListShader, sizeof(kListShader) - 1, "dlss_repair_list_tone", g_listToneBlob, "cs_5_0", listTone) ||
      !one(kListArgsShader, sizeof(kListArgsShader) - 1, "dlss_repair_list_args", g_listArgsBlob) ||
      !one(kInjectShader, sizeof(kInjectShader) - 1, "dlss_repair_inject", g_injBlob))
    return false;
  // The in-place blend (a typed UAV load of DLSS's output): optional, the copy path without it.
  const D3D_SHADER_MACRO inPlace[] = {{"DREP_INPLACE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_inplace", g_blendInBlob, "cs_5_0", inPlace, true);
  // The tone pass and the toned blend, both read paths; optional.
  const D3D_SHADER_MACRO tone[] = {{"DREP_TONE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO toneIn[] = {{"DREP_TONE", "1"}, {"DREP_INPLACE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  one(kToneShader, sizeof(kToneShader) - 1, "dlss_repair_tone", g_toneBlob, "cs_5_0", list, true);
  one(kToneShader, sizeof(kToneShader) - 1, "dlss_repair_tone_inplace", g_toneInBlob, "cs_5_0", inPlace, true);
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_tone", g_blendToneBlob, "cs_5_0", tone, true);
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_tone_inplace", g_blendToneInBlob, "cs_5_0", toneIn, true);
  // The scene meter of the low-light gate: optional (without it the gate stays open: the repair runs as before).
  one(kMeterShader, sizeof(kMeterShader) - 1, "dlss_repair_meter", g_meterBlob, "cs_5_0", nullptr, true);
  if (g_toneBlob.empty() || g_blendToneBlob.empty())
    Log("dlss repair: the DLSS 5 colour transfer shaders did not compile (%s): with DLSS 5 the repair leaves its output alone",
        g_optWhy);
  // The emitter mask's replay pixel shader (fixation_depth.h creates it at its first replay): before g_blobs, so the
  // masks (which need g_blobs) never run without it.
  if (!::dmask::g_masksPsReady.load()) {
    if (!one(::dmask::kLmPsSrc, sizeof(::dmask::kLmPsSrc) - 1, "dlss_mask_emitter_ps", ::dmask::g_lmPsBlob, "ps_5_0"))
      return false;
    // The alpha effects' depth (optional: without it the effects carry no depth and keep the depth-less pick).
    one(::dmask::kFxDepthPsSrc, sizeof(::dmask::kFxDepthPsSrc) - 1, "dlss_mask_fxdepth_ps", ::dmask::g_fxDepthPsBlob,
        "ps_5_0", nullptr, true);
    ::dmask::g_masksPsReady.store(true, std::memory_order_release);
  }
  g_blobs = true;
  return true;
}

inline void Stop(const char* why) {
  if (g_dead.load()) return;
  if (why != g_why) strncpy_s(g_why, why, _TRUNCATE);  // before g_dead: the worker reads it once it sees g_dead
  if (g_dead.exchange(true)) return;
  Log("dlss repair: off for this session: %s", g_why);
}
// What both passes share (the shaders, the constant buffer) failed: the repair and the injection off for the session.
inline void StopAll(const char* why) {
  if (!g_injDead.load()) {
    g_injWhy.store(why);
    g_injDead.store(true);
  }
  Stop(why);
}

// The faults EvalHook catches (diagnostics): counted, the last code kept; the latches' reasons
// carry the code (the worker logs them). CatchFault is the __except filter (it only records).
inline std::atomic<uint64_t> g_faultN{0};
inline std::atomic<uint32_t> g_faultCode{0};
inline int CatchFault(unsigned long code) {
  g_faultN.fetch_add(1, std::memory_order_relaxed);
  g_faultCode.store(static_cast<uint32_t>(code), std::memory_order_relaxed);
  return 1;  // EXCEPTION_EXECUTE_HANDLER
}
inline char g_injFaultWhy[96] = {};
inline void InjFault() {  // render thread, after a fault in Before
  if (g_injDead.load()) return;
  snprintf(g_injFaultWhy, sizeof(g_injFaultWhy), "a fault in the injection pass (exception 0x%08X)",
           static_cast<unsigned>(g_faultCode.load(std::memory_order_relaxed)));
  g_injWhy.store(g_injFaultWhy);
  g_injDead.store(true);
}
inline void RepairFault() {  // render thread, after a fault in After
  char why[96];
  snprintf(why, sizeof(why), "a fault in the repair pass (exception 0x%08X)",
           static_cast<unsigned>(g_faultCode.load(std::memory_order_relaxed)));
  Stop(why);
}

inline bool EnsureBase(ID3D11Device* dev) {
  if (g_dev == dev && g_ageCs && g_blendCs && g_listCs && g_listToneCs && g_injCs && g_cb) return true;
  if (!g_blobs.load()) return false;
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_blendInCs), Rel(g_injCs), Rel(g_cb), Rel(g_listCs), Rel(g_listToneCs);
  Rel(g_toneCs), Rel(g_toneInCs), Rel(g_blendToneCs), Rel(g_blendToneInCs), Rel(g_meterCs);
  g_dev = dev;
  g_typedLoad = -1;
  for (ViewState& v : g_v) v.inPlace = -1;  // decided again on this device
  if (FAILED(dev->CreateComputeShader(g_ageBlob.data(), g_ageBlob.size(), nullptr, &g_ageCs)) ||
      FAILED(dev->CreateComputeShader(g_blendBlob.data(), g_blendBlob.size(), nullptr, &g_blendCs)) ||
      FAILED(dev->CreateComputeShader(g_listBlob.data(), g_listBlob.size(), nullptr, &g_listCs)) ||
      FAILED(dev->CreateComputeShader(g_listToneBlob.data(), g_listToneBlob.size(), nullptr, &g_listToneCs)) ||
      FAILED(dev->CreateComputeShader(g_injBlob.data(), g_injBlob.size(), nullptr, &g_injCs))) {
    StopAll("compute shader creation failed");
    return false;
  }
  // Optional: a device without typed UAV loads of other formats may refuse it (the copy path then).
  if (!g_blendInBlob.empty() &&
      FAILED(dev->CreateComputeShader(g_blendInBlob.data(), g_blendInBlob.size(), nullptr, &g_blendInCs)))
    g_blendInCs = nullptr;
  // DLSS 5, optional: a shader the device refuses leaves its path without the transfer.
  auto opt = [dev](const std::vector<uint8_t>& b, ID3D11ComputeShader** cs) {
    if (!b.empty() && FAILED(dev->CreateComputeShader(b.data(), b.size(), nullptr, cs))) *cs = nullptr;
  };
  opt(g_toneBlob, &g_toneCs), opt(g_toneInBlob, &g_toneInCs), opt(g_blendToneBlob, &g_blendToneCs), opt(g_blendToneInBlob, &g_blendToneInCs);
  opt(g_meterBlob, &g_meterCs);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = sizeof(Params);
  bd.Usage = D3D11_USAGE_DYNAMIC;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &g_cb))) {
    StopAll("constant buffer creation failed");
    return false;
  }
  return true;
}

inline void FreeList(ViewState& v) {
  Rel(v.args), Rel(v.argsAll), Rel(v.argsUav), Rel(v.argsCs);
  Rel(v.countsSrv), Rel(v.countsAllSrv), Rel(v.counts), Rel(v.countsAll);
  for (int k = 0; k < 2; ++k) Rel(v.listApp[k]);
  for (int k = 0; k < 3; ++k) Rel(v.listUav[k]), Rel(v.list[k]);
  v.listN = 0;
}
inline void FreeView(ViewState& v) {
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]);
  for (int k = 0; k < 2; ++k) Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  Rel(v.injUav), Rel(v.inj);
  Rel(v.oldSrv), Rel(v.old);
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  Rel(v.meterUav), Rel(v.meter);
  for (ID3D11Buffer*& b : v.meterStage) Rel(b);
  v.meterN = 0;
  FreeList(v);
  FreeCache(v.color), FreeCache(v.mv), FreeCache(v.depth), FreeCache(v.out);
  v.injW = v.injH = v.oldW = v.oldH = 0;
  v.injFmt = v.oldFmt = v.inPlaceFmt = DXGI_FORMAT_UNKNOWN;
  v.inPlace = -1;
  v.w = v.h = 0;
  v.havePrev = false;
  v.ageValid = false;
  v.closedN = 0, v.parked = false;
}

// Every D3D object of the repair (render thread, or the payload stop with no evaluation of ours in flight): turned off
// live, it gives its VRAM back; turned on again, EnsureBase / EnsureView / BeginTiming create them anew.
inline void ReleaseAll() {
  for (ViewState& v : g_v) {
    FreeView(v);
    v.handle = nullptr;
    v.used = 0;
    v.lastUse = 0;
  }
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_blendInCs), Rel(g_injCs), Rel(g_cb), Rel(g_listCs), Rel(g_listToneCs);
  Rel(g_toneCs), Rel(g_toneInCs), Rel(g_blendToneCs), Rel(g_blendToneInCs), Rel(g_meterCs);
  FreeTiming();
  g_dev = nullptr;
  g_typedLoad = -1;
}
// The repair or the injection turned off live (render thread): what only that pass uses goes (the repair: the ages, the
// depth copies and the output copy; the injection: the MV copy); with both off, everything (ReleaseAll).
inline void ReleaseUnused(bool repairOn, bool injOn) {
  if (!repairOn && !injOn) {
    ReleaseAll();
    return;
  }
  for (ViewState& v : g_v) {
    if (!repairOn) {
      for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
      for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
      Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
      Rel(v.oldSrv), Rel(v.old);
      Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
      v.toneN = 0;
      Rel(v.meterUav), Rel(v.meter);
      for (ID3D11Buffer*& b : v.meterStage) Rel(b);
      v.meterN = 0;
      FreeList(v);
      FreeCache(v.out);
      v.w = v.h = v.oldW = v.oldH = 0;
      v.oldFmt = DXGI_FORMAT_UNKNOWN;
      v.havePrev = false;
      v.ageValid = false;
      v.closedN = 0, v.parked = false;
    }
    if (!injOn) {
      Rel(v.injUav), Rel(v.inj);
      v.injW = v.injH = 0;
      v.injFmt = DXGI_FORMAT_UNKNOWN;
    }
  }
}

// A slot whose feature has not been evaluated for 2 s (a mission change: DCS creates new features and never releases
// the old ones) gives its textures and its views of DCS's textures back (render thread, at most once a second).
inline int FreeIdleNow(int64_t now, int64_t freq) {
  int n = 0;
  for (ViewState& v : g_v)
    if (v.handle && v.lastUse && now - v.lastUse > 2 * freq) {
      FreeView(v);
      v.handle = nullptr;
      v.used = 0;
      v.lastUse = 0;
      ++n;
    }
  return n;
}
inline void FreeIdleSlots(int64_t now, int64_t freq) {
  static int64_t lastCheck = 0;
  if (now - lastCheck < freq) return;
  lastCheck = now;
  FreeIdleNow(now, freq);
}

// With DLSS not evaluating (the main menu, a long load) nothing above ever ran, so idle slots
// and a pending release kept their VRAM. The worker does it then: no evaluation for more than 2 s and none inside NGX
// (g_inFlight 0, read under g_evalLock: EvalHook counts itself in first, then takes the lock around its own use of
// this state, ReleaseUnused / Before and After, so it waits while the worker frees). Release only (free-threaded).
inline SRWLOCK g_evalLock = SRWLOCK_INIT;
struct IdleWork {
  bool release = false;    // the pending release (a pass turned off)
  bool freeSlots = false;  // the slots idle for 2 s
};
// Pure (dlss_lifecycle_test.h): what the worker frees now.
inline IdleWork IdleDecide(int64_t now, int64_t lastEval, int64_t freq, int inFlight, bool releasePending, bool anySlot) {
  IdleWork w;
  if (inFlight != 0 || freq <= 0) return w;
  if (lastEval != 0 && now - lastEval <= 2 * freq) return w;  // DLSS evaluates: the render thread does it
  w.release = releasePending;
  w.freeSlots = anySlot;
  return w;
}
inline bool AnySlotHeld() {
  for (const ViewState& v : g_v)
    if (v.handle) return true;
  return false;
}
inline std::atomic<uint64_t> g_idleFreed{0};  // slots the worker freed (diagnostics)
inline bool IdleFreeSeh(bool release, bool slots, int64_t now, int64_t freq, int* freed) {
  __try {
    if (release) ReleaseUnused(g_on.load(), g_injOn.load());
    if (slots) *freed = FreeIdleNow(now, freq);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// Worker (about once a second). inFlight: dlssv::life::g_inFlight, read here under the lock.
inline void IdleTick(const std::atomic<int>& inFlight) {
  if (!TryAcquireSRWLockExclusive(&g_evalLock)) return;  // an evaluation holds it: the render thread is at work
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const int64_t now = NowQpc();
  const IdleWork w = IdleDecide(now, g_lastEvalQpc.load(std::memory_order_relaxed), f.QuadPart,
                                inFlight.load(std::memory_order_seq_cst), g_releasePending.load(), AnySlotHeld());
  int freed = 0;
  bool ok = true;
  if (w.release) g_releasePending.store(false);
  if (w.release || w.freeSlots) ok = IdleFreeSeh(w.release, w.freeSlots, now, f.QuadPart, &freed);
  ReleaseSRWLockExclusive(&g_evalLock);
  if (freed) g_idleFreed.fetch_add(static_cast<uint64_t>(freed), std::memory_order_relaxed);
  if (!ok) Log("dlss repair: a fault while freeing idle DLSS state on the worker (left as it was)");
}

// Tests: the history's longest gap in QPC ticks, and no age limit on the masks (0: 100 ms for both). WARP on a loaded PC
// is slower than that between two frames.
inline int64_t g_testHistoryGap = 0;

// The fresh masks of the view DLSS evaluates (fixation_depth.h): by its colour target; two views sharing one target,
// the nearest viewport origin, on a tie the mask cleared last (dmask::PickViewMasks). AddRef'd under the masks' shared
// lock (the caller releases them after its dispatch).
inline void FindViewMasks(const void* color, uint32_t bx, uint32_t by, uint32_t w, uint32_t hh, ID3D11ShaderResourceView** light,
                          ID3D11ShaderResourceView** part, ID3D11ShaderResourceView** glass) {
  *light = nullptr;
  if (part) *part = nullptr;
  if (glass) *glass = nullptr;
  if (!::dmask::g_masksOn.load(std::memory_order_relaxed)) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  const uint64_t cur = ::dmask::g_frame.load(std::memory_order_relaxed);
  const bool wantPart = part && ::dmask::g_pmThr.load(std::memory_order_relaxed) > 0;
  const bool wantGlass = glass && ::dmask::g_glThr.load(std::memory_order_relaxed) > 0;
  // The shared lock is released on every way out, a fault in an AddRef included (the
  // exception goes on to the caller's SEH: Before / After run under it; the views AddRef'd so far are held in its
  // outputs and released by the caller). No C++ object with a destructor lives in this frame (SEH unwinding).
  AcquireSRWLockShared(&::dmask::g_masksLock);
  __try {
    // This frame's mask (by fixation depth's frame number; the 100 ms age only guards a frame counter that stopped).
    const int bi = ::dmask::PickViewMasks(::dmask::g_viewMasks, 4, color, bx, by, w, hh, cur, q.QuadPart,
                                         g_testHistoryGap ? INT64_MAX : f.QuadPart);
    if (bi >= 0) {
      const ::dmask::ViewMasks* best = &::dmask::g_viewMasks[bi];
      // Each output set only once its reference is taken (a fault leaves no unreferenced view for the caller to release).
      ID3D11ShaderResourceView* sv = static_cast<ID3D11ShaderResourceView*>(best->srv);
      sv->AddRef();
      *light = sv;
      if (wantPart && best->psrv) {
        sv = static_cast<ID3D11ShaderResourceView*>(best->psrv);
        sv->AddRef();
        *part = sv;
      }
      if (wantGlass && best->gsrv) {
        sv = static_cast<ID3D11ShaderResourceView*>(best->gsrv);
        sv->AddRef();
        *glass = sv;
      }
    }
  } __finally {
    ReleaseSRWLockShared(&::dmask::g_masksLock);
  }
}

// The feature's textures: the ages (R16_UINT: the age and the emitter age, DREP_SHARED), the two depth copies, at its
// render size, and the two cut counters.
inline bool EnsureView(ID3D11Device* dev, ViewState& v, uint32_t w, uint32_t h) {
  if (v.w == w && v.h == h && v.age[0] && v.dz[0] && v.cut[0] && v.tiles) return true;
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  v.w = v.h = 0, v.havePrev = false, v.ageValid = false;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  D3D11_SHADER_RESOURCE_VIEW_DESC bs{};
  bs.Format = DXGI_FORMAT_R32_UINT, bs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, bs.Buffer.NumElements = 1;
  D3D11_UNORDERED_ACCESS_VIEW_DESC bu{};
  bu.Format = DXGI_FORMAT_R32_UINT, bu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, bu.Buffer.NumElements = 1;
  for (int k = 0; k < 2; ++k)
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.cut[k])) || FAILED(dev->CreateShaderResourceView(v.cut[k], &bs, &v.cutSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.cut[k], &bu, &v.cutUav[k])))
      return false;
  D3D11_TEXTURE2D_DESC d{};
  d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  for (int k = 0; k < 2; ++k) {
    d.Format = DXGI_FORMAT_R16_UINT;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.age[k])) || FAILED(dev->CreateShaderResourceView(v.age[k], nullptr, &v.ageSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.age[k], nullptr, &v.ageUav[k])))
      return false;
    d.Format = DXGI_FORMAT_R16_FLOAT;  // reversed Z times 2^15 (DREP_DEPTH_FRONT)
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.dz[k])) || FAILED(dev->CreateShaderResourceView(v.dz[k], nullptr, &v.dzSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.dz[k], nullptr, &v.dzUav[k])))
      return false;
  }
  d.Width = TileCount(w), d.Height = TileCount(h), d.Format = DXGI_FORMAT_R8_UINT;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.tiles)) || FAILED(dev->CreateShaderResourceView(v.tiles, nullptr, &v.tilesSrv)) ||
      FAILED(dev->CreateUnorderedAccessView(v.tiles, nullptr, &v.tilesUav)))
    return false;
  v.w = w, v.h = h;
  return true;
}
// Whether the blend reads this feature's output in place (render thread; asked once per device and output format).
inline bool g_testForceCopy = false;  // tests: the copy path on a device that reads in place
inline bool InPlaceFor(ID3D11Device* dev, ViewState& v, DXGI_FORMAT f) {
  if (g_testForceCopy) return false;
  if (v.inPlace >= 0 && v.inPlaceFmt == f) return v.inPlace != 0;
  if (g_typedLoad < 0) {
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2{};
    g_typedLoad = SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2))) && o2.TypedUAVLoadAdditionalFormats ? 1 : 0;
  }
  D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs{f, 0};
  if (FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs, sizeof(fs)))) fs.OutFormatSupport2 = 0;
  v.inPlaceFmt = f;
  v.inPlace = InPlaceBlendOk(f, g_typedLoad == 1, fs.OutFormatSupport2, g_blendInCs != nullptr) ? 1 : 0;
  return v.inPlace != 0;
}

// A parameter's texture description (false: not a single-sample, single-slice 2D texture).
inline bool Tex2DDesc(ID3D11Resource* res, D3D11_TEXTURE2D_DESC* d) {
  ID3D11Texture2D* t = nullptr;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return false;
  t->GetDesc(d);
  t->Release();
  return d->SampleDesc.Count == 1 && d->ArraySize == 1;
}
// The SRV format of a depth-stencil format's depth channel (UNKNOWN: not one we read).
inline DXGI_FORMAT DepthReadFormat(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
      return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
      return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}
// The cached SRV of a parameter's texture (its own format; a depth texture read as its depth channel), or null.
inline ID3D11ShaderResourceView* CachedSrv(ID3D11Device* dev, ViewCache& vc, ID3D11Resource* res, bool depth) {
  if (vc.res == res && vc.srv) return vc.srv;
  FreeCache(vc);
  D3D11_TEXTURE2D_DESC d{};
  if (!Tex2DDesc(res, &d)) return nullptr;
  vc.desc = d;
  if (!(d.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return nullptr;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sd.Texture2D.MipLevels = 1;
  sd.Format = depth ? DepthReadFormat(d.Format) : d.Format;
  if (depth && sd.Format == DXGI_FORMAT_UNKNOWN) return nullptr;
  if (FAILED(dev->CreateShaderResourceView(res, depth ? &sd : nullptr, &vc.srv))) return nullptr;
  vc.res = res;
  return vc.srv;
}
// The cached UAV of DLSS's Output, or null.
inline ID3D11UnorderedAccessView* CachedUav(ID3D11Device* dev, ViewCache& vc, ID3D11Resource* res) {
  if (vc.res == res && vc.uav) return vc.uav;
  FreeCache(vc);
  D3D11_TEXTURE2D_DESC d{};
  if (!Tex2DDesc(res, &d)) return nullptr;
  vc.desc = d;
  if (!(d.BindFlags & D3D11_BIND_UNORDERED_ACCESS)) return nullptr;
  if (FAILED(dev->CreateUnorderedAccessView(res, nullptr, &vc.uav))) return nullptr;
  vc.res = res;
  return vc.uav;
}

// The state slot of a DLSS feature, by its handle; the least recently used one is taken over.
inline int SlotOf(const void* h) {
  int lru = 0;
  for (int i = 0; i < 8; ++i) {
    if (g_v[i].handle == h) {
      g_v[i].used = ++g_useClock;
      return i;
    }
    if (g_v[i].used < g_v[lru].used) lru = i;
  }
  g_v[lru].handle = h;
  g_v[lru].used = ++g_useClock;
  g_v[lru].havePrev = false;
  g_v[lru].ageValid = false;
  g_v[lru].closedN = 0, g_v[lru].parked = false;  // f7: a new feature makes its textures as usual (ResolveAfter)
  g_v[lru].loggedGen = 0;  // a new feature: its own 'first view' line
  return lru;
}

// The tile lists for an output of outW x outH (render thread): the two lists, the list of every tile, the arguments.
inline bool EnsureList(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH) {
  const uint32_t tw = TileCount(outW), th = TileCount(outH), n = tw * th;
  if (v.args && v.listN == n) return true;
  FreeList(v);
  std::vector<uint32_t> all(n);
  for (uint32_t y = 0; y < th; ++y)
    for (uint32_t x = 0; x < tw; ++x) all[y * tw + x] = x | (y << 16);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4 * n, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = 4;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = n;
  const D3D11_SUBRESOURCE_DATA allData{all.data(), 0, 0};
  bool ok = true;
  for (int k = 0; k < 3 && ok; ++k) {
    ok = SUCCEEDED(dev->CreateBuffer(&bd, k == 2 ? &allData : nullptr, &v.list[k])) &&
         SUCCEEDED(dev->CreateUnorderedAccessView(v.list[k], &ud, &v.listUav[k]));
    if (k < 2) {
      D3D11_UNORDERED_ACCESS_VIEW_DESC ua = ud;
      ua.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
      ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(v.list[k], &ua, &v.listApp[k]));
    }
  }
  UINT whole[6];
  ListArgs(n, whole), ListArgs(n, whole + 3);
  const UINT init[6] = {0, 1, 1, 0, 1, 1};
  const bool big = n > kListRow;  // the counts go through argsCs (BuildTileLists)
  D3D11_BUFFER_DESC ad{};
  ad.ByteWidth = sizeof(init), ad.Usage = D3D11_USAGE_DEFAULT, ad.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
  const D3D11_SUBRESOURCE_DATA sd{init, 0, 0}, sw{whole, 0, 0};
  ok = ok && SUCCEEDED(dev->CreateBuffer(&ad, &sw, &v.argsAll));
  ad.BindFlags = big ? D3D11_BIND_UNORDERED_ACCESS : 0u;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&ad, &sd, &v.args));
  if (ok && big) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC au{};
    au.Format = DXGI_FORMAT_R32_UINT, au.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, au.Buffer.NumElements = 6;
    ok = SUCCEEDED(dev->CreateUnorderedAccessView(v.args, &au, &v.argsUav)) && !g_listArgsBlob.empty() &&
         SUCCEEDED(dev->CreateComputeShader(g_listArgsBlob.data(), g_listArgsBlob.size(), nullptr, &v.argsCs));
  }
  // The counts (blend, tone): written each frame (CopyStructureCount), and the whole output's.
  const UINT countsInit[2] = {0, 0}, countsWhole[2] = {n, n};
  D3D11_BUFFER_DESC cd{};
  cd.ByteWidth = sizeof(countsInit), cd.Usage = D3D11_USAGE_DEFAULT, cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SHADER_RESOURCE_VIEW_DESC cs{};
  cs.Format = DXGI_FORMAT_R32_UINT, cs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, cs.Buffer.NumElements = 2;
  const D3D11_SUBRESOURCE_DATA ci{countsInit, 0, 0}, cw{countsWhole, 0, 0};
  ok = ok && SUCCEEDED(dev->CreateBuffer(&cd, &ci, &v.counts)) && SUCCEEDED(dev->CreateShaderResourceView(v.counts, &cs, &v.countsSrv));
  cd.Usage = D3D11_USAGE_IMMUTABLE;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&cd, &cw, &v.countsAll)) &&
       SUCCEEDED(dev->CreateShaderResourceView(v.countsAll, &cs, &v.countsAllSrv));
  if (!ok) {
    FreeList(v);
    return false;
  }
  v.listN = n;
  return true;
}

// Where the tone pass and the blend run this frame: their indirect arguments (the blend's at 0 bytes, the tone pass's
// at 12), their lists and the lists' counts (gListN: the tone pass's t3, the blend's t8; countBuf for the tests).
struct TileDispatch {
  ID3D11Buffer* args = nullptr;
  ID3D11UnorderedAccessView* blendList = nullptr;
  ID3D11UnorderedAccessView* toneList = nullptr;
  ID3D11ShaderResourceView* counts = nullptr;
  ID3D11Buffer* countBuf = nullptr;
};
// The light clamp acts on every pixel (on, without the emitter gate): every tile can change.
inline bool EveryTile(const Params& p) { return p.lightRatio > 0.f && !(p.flags & flag::kEmitterAges); }
// The tile lists of an output of outW x outH (kListShader: listCs the blend's, listToneCs with the tone pass's for DLSS
// 5), with the passes' constant buffer bound (b0), counted into v.args. everyTile (EveryTile): no list pass, the list
// of every tile. Leaves t0 and u0..u1 unbound.
inline TileDispatch BuildTileLists(ID3D11DeviceContext* c, ViewState& v, ID3D11ComputeShader* listCs, ID3D11ComputeShader* listToneCs,
                                   ID3D11ShaderResourceView* tilesSrv, uint32_t outW, uint32_t outH, bool everyTile) {
  if (everyTile) return TileDispatch{v.argsAll, v.listUav[2], v.listUav[2], v.countsAllSrv, v.countsAll};
  ID3D11ShaderResourceView* none = nullptr;
  ID3D11UnorderedAccessView* noUav[2] = {};
  const UINT zero2[2] = {0, 0};  // the append views' counts start at 0
  const bool tone = listToneCs != nullptr;
  ID3D11UnorderedAccessView* ul[2] = {v.listApp[0], tone ? v.listApp[1] : nullptr};
  c->CSSetShader(tone ? listToneCs : listCs, nullptr, 0);
  c->CSSetShaderResources(0, 1, &tilesSrv);
  c->CSSetUnorderedAccessViews(0, 2, ul, zero2);
  c->Dispatch(TileCount(TileCount(outW)), TileCount(TileCount(outH)), 1);
  c->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
  c->CSSetShaderResources(0, 1, &none);
  c->CopyStructureCount(v.counts, 0, v.listApp[0]);
  if (tone) c->CopyStructureCount(v.counts, 4, v.listApp[1]);
  if (v.argsCs) {  // more than kListRow tiles: a 2D grid (ListArgs)
    ID3D11UnorderedAccessView* noArgs = nullptr;
    c->CSSetShader(v.argsCs, nullptr, 0);
    c->CSSetShaderResources(0, 1, &v.countsSrv);
    c->CSSetUnorderedAccessViews(0, 1, &v.argsUav, nullptr);
    c->Dispatch(1, 1, 1);
    c->CSSetUnorderedAccessViews(0, 1, &noArgs, nullptr);
    c->CSSetShaderResources(0, 1, &none);
  } else {  // X = count, Y = 1
    c->CopyStructureCount(v.args, 0, v.listApp[0]);
    if (tone) c->CopyStructureCount(v.args, 12, v.listApp[1]);
  }
  return TileDispatch{v.args, v.listUav[0], v.listUav[1], v.countsSrv, v.counts};
}
// The tone pass's per-tile sums for an output of outW x outH (render thread).
inline bool EnsureTone(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH) {
  const uint32_t n = TileCount(outW) * TileCount(outH);
  if (v.tone && v.toneN == n) return true;
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = kToneTileBytes * n, bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = kToneTileBytes;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.Format = DXGI_FORMAT_UNKNOWN, sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sd.Buffer.NumElements = n;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = n;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.tone)) || FAILED(dev->CreateShaderResourceView(v.tone, &sd, &v.toneSrv)) ||
      FAILED(dev->CreateUnorderedAccessView(v.tone, &ud, &v.toneUav))) {
    Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
    return false;
  }
  v.toneN = n;
  return true;
}

// Whether DLSS's Output holds DLSS 5 (Cheeky's DLSS-NR) after this evaluation. The signal is Cheeky's status block
// (native/cheeky/source/src/dcs_status_block.hpp, Local\DcsVrControlStatus-<pid>, published from DCS's Present every 100 ms):
// flags 1 (NR on: the setting and the in-flight DLSS 5 key), 8 (attached to DCS's device), fresh (published within
// 2 s), and DLSS-NR actually evaluating: nr_evaluations_per_second > 0 (NR on but failing or
// not reached, e.g. no NGX feature yet, leaves the output plain). With flag 2 (DCSVR_QUAD_FOCUS: NR on the Quad Views
// focus pair only) a view counts only when it is known to be a focus view: a Cheeky stand-in handle (the deferred focus
// feature) or a feature created at the focus size; a periphery view and a view of no known class keep the plain repair
// (in quad focus a view of no known class is never one of Cheeky's NR views).
struct CheekyStatusHead {  // the first fields of DcsVrStatusV1 (128 bytes, magic 'DVRS', version 1)
  uint32_t magic, version, size, sequence;
  uint64_t publishMs;
  uint32_t pid, flags;
  uint32_t nrState, nrEvalsPerSec;  // DlssNrState; successful DLSS-NR evaluations per second (all views)
};
static_assert(sizeof(CheekyStatusHead) == 40 && offsetof(CheekyStatusHead, flags) == 28 &&
                  offsetof(CheekyStatusHead, nrEvalsPerSec) == 36,
              "Cheeky status block layout (native/cheeky/source/src/dcs_status_block.hpp DcsVrStatusV1)");
constexpr uint32_t kCheekyStatusMagic = 0x53525644u, kCheekyNrOn = 1u, kCheekyQuadFocus = 2u, kCheekyAttached = 8u;
// cls: dlssv::Class (0 unknown, 1 periphery, 2 focus).
inline bool Dlss5Output(bool statusOk, uint32_t flags, uint32_t nrEvalsPerSec, uint64_t ageMs, bool standIn, int cls) {
  if (!statusOk || ageMs > 2000 || !(flags & kCheekyNrOn) || !(flags & kCheekyAttached) || nrEvalsPerSec == 0) return false;
  return !(flags & kCheekyQuadFocus) || standIn || cls == 2 /*dlssv::kFocus*/;
}
// The DLSS 5 state is logged per view class (a Cheeky stand-in counts as focus), once at each
// change of that class's state: with quad focus the periphery (plain) and the focus (toned) alternate every frame, and one
// shared state logged every flip. state: 0 plain, 1 DLSS 5 left alone, 2 toned. True: log this one.
inline int Dlss5LogClass(bool standIn, int cls) { return standIn ? 2 : (cls == 1 || cls == 2 ? cls : 0); }
// The low-light gate's focus views: the class when known (a Cheeky stand-in of the periphery is periphery), a stand-in of
// unknown class counts as focus (final audit B1).
inline bool GateFocusView(bool standIn, int cls) { return cls == 2 || (cls == 0 && standIn); }
inline bool Dlss5LogChange(int (&logged)[3], int logCls, int state) {
  int& l = logged[logCls < 0 || logCls > 2 ? 0 : logCls];
  if (state == l) return false;
  const bool log = l >= 0 || state != 0;  // the first plain state is not news
  l = state;
  return log;
}
inline HANDLE g_cheekyMap = nullptr;
inline std::atomic<const volatile uint8_t*> g_cheekyView{nullptr};
