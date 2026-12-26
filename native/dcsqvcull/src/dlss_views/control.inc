// The create hook, the driver's settings hook, install and Tick
// Part of dlss_views.h, included there in its place (inside its namespace); not a header of its own.


// #61: DCS's creation flags read, and auto exposure added when [DLSS] ForceAutoExposure is on, under SEH: NGX's
// parameter object is another module's (a fault there was not caught by the C++ try around it, /EHsc). No C++ object
// with a destructor in this frame. Returns 0 when the flags were not readable, 1 when read and left as they were, 2
// when auto exposure was added, -1 on a fault (the flags then count as DCS's: *after is written only after the Set).
int CreateFlagsSeh(NgxParam* params, bool force, uint32_t* before, uint32_t* after) {
  __try {
    bool fok = false;
    const uint32_t flags = GetU(params, "DLSS.Feature.Create.Flags", &fok);
    if (!fok) return 0;
    *before = flags;
    if (!force || (flags & kNgxCreateAutoExposure)) {
      *after = flags;
      return 1;
    }
    params->Set("DLSS.Feature.Create.Flags", static_cast<int>(flags | kNgxCreateAutoExposure));
    *after = flags | kNgxCreateAutoExposure;
    return 2;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

int __cdecl CreateHook(void* ctx, int feature, NgxParam* params, void** handle) {
  CreateFn orig = g_createOrig.load(std::memory_order_acquire);
  if (!orig) orig = reinterpret_cast<CreateFn>(g_create.tramp);  // R130: the install instant (see life::EvalOrig)
  if (feature != kFeatureSuperSampling || !params) return orig(ctx, feature, params, handle);
  void* const ret = _ReturnAddress();  // R126: the caller, for the create line
  const uint32_t seq = g_creates.fetch_add(1) + 1;
  Decision d;
  const int periph = g_periph.load(), focus = g_focus.load();
  const bool killed = g_killed.load();
  const bool lifeOn = life::g_on.load();  // R130
  // The view's class, with or without a preset: the repair's low-light gate goes by it. QVFR's log is small and read
  // once; without its module nothing is read.
  try {
    if (!SizesUsable(CurrentSizes())) RefreshSizes();
  } catch (...) {
  }
  const int driverPreset = HiddenThisSession() ? NameableForced() : 0;
  Decide(params, periph, focus, killed, driverPreset, AtDensity(CurrentSizes(), g_density.load(std::memory_order_relaxed)), &d);
  char flagsNote[96] = {};
  // [DLSS] EdgeRepair: the flags DLSS was created with (default: depth inverted, as DCS creates it).
  uint32_t createFlags = life::drep::kNgxCreateDepthInverted;
  {  // fg-ghosting: DCS's creation flags (IsHDR 1, MVLowRes 2, MVJittered 4, DepthInverted 8, Sharpen 32, AutoExposure 64)
    uint32_t flags = 0, now = 0;
    const int fr = CreateFlagsSeh(params, g_autoExposure.load(std::memory_order_relaxed), &flags, &now);
    if (fr > 0) {
      createFlags = now;
      sprintf_s(flagsNote, "; create flags 0x%x%s", now, fr == 2 ? " (auto exposure forced)" : "");
    } else if (fr < 0) {
      sprintf_s(flagsNote, "; create flags: a fault reading or setting them (left as DCS set them)");
    }
  }
  if (d.preset) g_applied.fetch_add(1);
  life::Meas m0, m1;
  int64_t t0 = 0;
  if (lifeOn) {
    t0 = life::Now();
    life::Measure(ctx, &m0);
  }
  // R132: never beside one of our releases (the render thread's release step checks g_creating after setting
  // g_releasing; a release is four NGX calls, well under a millisecond).
  life::g_creating.fetch_add(1, std::memory_order_seq_cst);
  while (life::g_releasing.load(std::memory_order_seq_cst)) SwitchToThread();
  const int r = orig(ctx, feature, params, handle);
  life::g_creating.fetch_sub(1, std::memory_order_seq_cst);
  if (r == kNgxSuccess && life::GuardAny()) {  // R132: NGX gave a released handle's address to this new feature
    void* nh = nullptr;
    if (handle && SafeRead(handle, &nh, sizeof(nh)) && nh && life::GuardForget(nh)) {
      try {
        Log("dlss release: NGX reused the address 0x%llx of a released handle for a new feature: no longer guarded",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(nh)));
      } catch (...) {
      }
    }
  }
  if (r == kNgxSuccess && handle) {  // [DLSS] EdgeRepair: the feature's sizes, by its handle
    void* nh = nullptr;
    if (SafeRead(handle, &nh, sizeof(nh)) && nh) life::drep::RememberSizes(nh, d.inW, d.inH, d.outW, d.outH, createFlags, d.cls);
  }
  try {
    char tail[MAX_PATH + 260] = {};
    CreateTail(ret, handle, tail, sizeof(tail));
    strncat_s(tail, sizeof(tail), flagsNote, _TRUNCATE);
    if (lifeOn) {
      life::Measure(ctx, &m1);
      char lt[200] = {};
      life::NoteCreate(t0, seq, handle, d.fault ? kUnknown : d.cls, d.outW, d.outH, r, m0, m1, lt, sizeof(lt));
      strncat_s(tail, sizeof(tail), lt, _TRUNCATE);
    }
    Report(d, r, seq, tail);
  } catch (...) {
  }
  return r;
}

// "\nvngx_dlss*.dll" (DCS's copy, or one an app ships) or a file under an NGX models folder (the driver's OTA copy,
// "...\NGX\models\dlss\versions\<n>\files\<x>.bin"). Case-insensitive.
inline bool IsDlssModulePath(const wchar_t* path) {
  if (!path || !*path) return false;
  std::wstring lo(path);
  for (auto& c : lo) {
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    if (c == L'/') c = L'\\';
  }
  const size_t slash = lo.find_last_of(L'\\');
  const std::wstring base = slash == std::wstring::npos ? lo : lo.substr(slash + 1);
  return base.rfind(L"nvngx_dlss", 0) == 0 || lo.find(L"\\ngx\\models\\") != std::wstring::npos;
}
bool CallerIsDlss(void* ret) {
  if (g_testAnyCaller) return true;
  HMODULE m = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(ret), &m) ||
      !m)
    return false;
  wchar_t p[MAX_PATH * 2] = {};
  const DWORD n = GetModuleFileNameW(m, p, MAX_PATH * 2);
  return n > 0 && n < MAX_PATH * 2 && IsDlssModulePath(p);
}

int __cdecl GetSettingHook(void* session, void* profile, uint32_t id, void* setting) {
  g_getSettingCalls.fetch_add(1, std::memory_order_relaxed);
  bool hide = false;
  if (id == kDrsSrPreset && g_ignore.load(std::memory_order_relaxed) && !g_killed.load(std::memory_order_relaxed)) {
    try {
      hide = CallerIsDlss(_ReturnAddress());
    } catch (...) {
      hide = false;
    }
  }
  if (g_testGetSettingObs) g_testGetSettingObs(id, hide);
  if (hide) {
    g_hiddenReads.fetch_add(1, std::memory_order_relaxed);
    PublishHiddenEnv();
    return kNvapiSettingNotFound;
  }
  return g_getSettingOrig.load(std::memory_order_acquire)(session, profile, id, setting);
}

// ---- driver profile read (read-only) ---------------------------------------------------------------------------------
struct NvFns {
  int(__cdecl* init)();
  int(__cdecl* createSession)(void** s);
  int(__cdecl* loadSettings)(void* s);
  int(__cdecl* findApp)(void* s, const uint16_t* name, void** profile, void* app);
  GetSettingFn getSetting;
  int(__cdecl* getBase)(void* s, void** profile);
  int(__cdecl* destroySession)(void* s);
};
// Reads one DWORD setting of a profile: true when the profile has it (any location).
bool ReadU32(const NvFns& f, void* s, void* prof, uint32_t id, uint8_t* buf, uint32_t* v, int* loc) {
  memset(buf, 0, kSettingSize);
  memcpy(buf, &kSettingVer, 4);
  if (f.getSetting(s, prof, id, buf) != kNvapiOk) return false;
  memcpy(v, buf + kSettingU32Current, 4);
  if (loc) memcpy(loc, buf + kSettingLocation, 4);
  return true;
}
// No C++ objects with destructors (SEH). The buffers come from the caller.
int ReadDrsImpl(const NvFns& f, const uint16_t* fullPath, const uint16_t* baseName, uint8_t* setting, uint8_t* app,
                DrsInfo* out) {
  if (f.init() != kNvapiOk) return -1;
  void* s = nullptr;
  if (f.createSession(&s) != kNvapiOk || !s) return -1;
  if (f.loadSettings(s) == kNvapiOk) {
    void* prof = nullptr;
    memset(app, 0, kAppSize);
    memcpy(app, &kAppVer, 4);
    bool found = f.findApp(s, fullPath, &prof, app) == kNvapiOk && prof;
    if (!found) {
      prof = nullptr;
      memset(app, 0, kAppSize);
      memcpy(app, &kAppVer, 4);
      found = f.findApp(s, baseName, &prof, app) == kNvapiOk && prof;
    }
    out->appFound = found;
    if (found) {
      out->appPresetSet = ReadU32(f, s, prof, kDrsSrPreset, setting, &out->appPreset, &out->appPresetLocation);
      out->appOverrideSet = ReadU32(f, s, prof, kDrsSrOverride, setting, &out->appOverride, nullptr);
    }
    void* base = nullptr;
    if (f.getBase(s, &base) == kNvapiOk && base)
      out->basePresetSet = ReadU32(f, s, base, kDrsSrPreset, setting, &out->basePreset, nullptr);
  }
  f.destroySession(s);
  return 1;
}
int ReadDrsGuarded(const NvFns& f, const uint16_t* fullPath, const uint16_t* baseName, uint8_t* setting, uint8_t* app,
                   DrsInfo* out) {
  __try {
    return ReadDrsImpl(f, fullPath, baseName, setting, app, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -2;
  }
}

// Resolves NvAPI (nvapi64.dll from System32, pinned with its implementation module: the GetSetting detour lives there)
// and reads the profile once. Never writes it.
void ReadDrs() {
  HMODULE nv = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  HMODULE pinned = nullptr;
  if (nv) GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"nvapi64.dll", &pinned);
  const auto qi = nv ? reinterpret_cast<QueryFn>(GetProcAddress(nv, "nvapi_QueryInterface")) : nullptr;
  NvFns f{};
  if (qi) {
    f.init = reinterpret_cast<int(__cdecl*)()>(qi(kQiInitialize));
    f.createSession = reinterpret_cast<int(__cdecl*)(void**)>(qi(kQiCreateSession));
    f.loadSettings = reinterpret_cast<int(__cdecl*)(void*)>(qi(kQiLoadSettings));
    f.findApp = reinterpret_cast<int(__cdecl*)(void*, const uint16_t*, void**, void*)>(qi(kQiFindApplicationByName));
    f.getSetting = reinterpret_cast<GetSettingFn>(qi(kQiGetSetting));
    f.getBase = reinterpret_cast<int(__cdecl*)(void*, void**)>(qi(kQiGetBaseProfile));
    f.destroySession = reinterpret_cast<int(__cdecl*)(void*)>(qi(kQiDestroySession));
  }
  DrsInfo info;
  if (!f.init || !f.createSession || !f.loadSettings || !f.findApp || !f.getSetting || !f.getBase ||
      !f.destroySession) {
    info.state = -1;
  } else {
    HMODULE impl = nullptr;  // the module that implements GetSetting (nvapi64_impl.dll on current drivers)
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(f.getSetting), &impl);
    g_nvGetSetting = f.getSetting;
    std::vector<uint16_t> full(2048, 0), base(2048, 0);
    std::vector<wchar_t> path(32768, 0);
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    const wchar_t* b = path.data();
    for (DWORD i = 0; i < n; ++i)
      if (path[i] == L'\\' || path[i] == L'/') b = path.data() + i + 1;
    for (size_t i = 0; i < 2047 && path[i]; ++i) full[i] = path[i];
    for (size_t i = 0; i < 2047 && b[i]; ++i) base[i] = b[i];
    std::vector<uint8_t> setting(kSettingSize), app(kAppSize);
    const int r = ReadDrsGuarded(f, full.data(), base.data(), setting.data(), app.data(), &info);
    info.state = r == 1 ? 1 : r;
  }
  g_drs = info;
  g_drsState = info.state;
  if (info.state != 1) {
    Log("dlss views: driver profile not readable (%s); the per-feature lines say \"unknown\"",
        info.state == -2 ? "the NvAPI read faulted" : "NvAPI unavailable");
    return;
  }
  const uint32_t forced = ForcedPreset(info);
  Log("dlss views: driver profile (read-only): application profile %s; DLSS-SR preset override %s%s%s; latest-DLL "
      "override %s",
      info.appFound ? "found" : "not found",
      info.appPresetSet ? PresetName(info.appPreset) : (info.basePresetSet ? PresetName(info.basePreset) : "not set"),
      info.appPresetSet ? " (application)" : (info.basePresetSet ? " (base profile)" : ""),
      forced ? " -> forces the preset" : " -> app hints apply",
      info.appOverrideSet ? (info.appOverride ? "on" : "off") : "not set");
}


void WarnOnce() {
  if (g_warned || g_drsState.load() != 1) return;
  const uint32_t forced = ForcedPreset(g_drs);
  if (!forced || HiddenThisSession() || g_getSettingState.load() == 1) return;  // filtered in time: no warning
  g_warned = true;
  Log("dlss views: WARNING: the NVIDIA driver profile forces DLSS preset %s for this program, and that wins over "
      "[DLSS] PeripheryPreset / FocusPreset: those views keep preset %s. To use the per-view preset, set NVIDIA App > Graphics > "
      "Program settings > DCS World > DLSS Override - Model presets back to its default (the latest-DLL override can "
      "stay), then restart DCS",
      PresetName(forced), PresetName(forced));
}

bool TryInstallCreate() {
  uint8_t* target = g_testCreateTarget;
  if (!target) {
    HMODULE core = GetModuleHandleW(kNgxCore);
    if (!core) {
      if (!g_waitLogged) Log("dlss views: waiting for the NGX core (_nvngx.dll) to load");
      g_waitLogged = true;
      return false;  // retried by the next tick
    }
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, kNgxCore, &pinned);  // our patch never outlives the module
    target = reinterpret_cast<uint8_t*>(GetProcAddress(core, "NVSDK_NGX_D3D11_CreateFeature"));
    if (!target) {
      g_createState = -1;
      Log("dlss views: the NGX core has no NVSDK_NGX_D3D11_CreateFeature export; off for this session");
      return false;
    }
  }
  const int r = InstallDetour(target, reinterpret_cast<void*>(&CreateHook), &g_create);
  if (r < 0) {
    g_createState = -1;
    char code[200];
    DescribeCode(target, code, sizeof code);
    Log("dlss views: NVSDK_NGX_D3D11_CreateFeature not hooked: %s (%s); DLSS left as DCS sets it", DetourError(r), code);
    return false;
  }
  g_createOrig.store(reinterpret_cast<CreateFn>(g_create.tramp), std::memory_order_release);
  g_createState = 1;
  Log("dlss views: NVSDK_NGX_D3D11_CreateFeature hooked (%s); presets apply from the next mission load",
      r == 2 ? "earlier payload's patch reused"
             : r == 3 ? "chained in front of another program's hook"
             : r == 4 ? "chained again in front of another program's hook, on an earlier payload's page"
                      : "patched");
  return true;
}

// IgnoreDriverPreset. DLSS reads the driver profile once, inside NGX's initialisation: a filter installed after that
// changes nothing. So: installed only while NGX is not up yet (or reused when an earlier payload installed it in time).
bool TryInstallGetSetting() {
  uint8_t* target = g_testGetSettingTarget ? g_testGetSettingTarget : reinterpret_cast<uint8_t*>(g_nvGetSetting);
  if (!target) {
    g_getSettingState = -1;
    Log("dlss views: IgnoreDriverPreset: NvAPI_DRS_GetSetting unavailable; not installed");
    return false;
  }
  const bool ngxUp = g_testGetSettingTarget ? g_testNgxUp : GetModuleHandleW(kNgxCore) != nullptr;
  uint8_t first[2] = {};
  const bool ourPatchMaybe =
      SafeRead(target, first, 2) && ((first[0] == 0xFF && first[1] == 0x25) || first[0] == 0xE9);
  // NGX up: only an earlier payload's patch (absolute, or chained behind a jump) can still be taken up.
  const int r = !ngxUp || ourPatchMaybe
                    ? InstallDetour(target, reinterpret_cast<void*>(&GetSettingHook), &g_getSetting, ngxUp)
                    : -6;
  if (ngxUp && r == -6) {
    g_getSettingState = -2;
    // R126: DCS Control's OpenXR layer hosts the same filter (it loads before NGX) and says so in the environment.
    if (HiddenEnvSet())
      Log("dlss views: IgnoreDriverPreset: driver preset filter hosted by the OpenXR layer (%ls=1); nothing installed "
          "here",
          kHiddenEnv);
    else
      Log("dlss views: IgnoreDriverPreset: not possible in this DCS session: DCS initialised NGX (and DLSS read the "
          "driver profile, once) before DcsQvCull started. Nothing installed; the driver's preset stays in force");
    return false;
  }
  if (r < 0 || (ngxUp && r != 2)) {
    if (r == 1) Release(&g_getSetting);  // cannot happen (ngxUp needs our patch), kept pass-through if it did
    g_getSettingState = -1;
    Log("dlss views: IgnoreDriverPreset: NvAPI_DRS_GetSetting not hooked: %s; the driver's preset stays in force",
        r < 0 ? DetourError(r) : "unexpected state");
    return false;
  }
  g_getSettingOrig.store(reinterpret_cast<GetSettingFn>(g_getSetting.tramp), std::memory_order_release);
  g_getSettingState = 1;
  Log("dlss views: IgnoreDriverPreset: NvAPI_DRS_GetSetting filtered (%s): DLSS modules reading the DLSS-SR preset "
      "setting get \"not found\"; every other read passes; nothing is written",
      r == 2 ? "earlier payload's patch reused" : "patched before NGX started");
  return true;
}

// regress-07, worker (about once a second): a hook we chained in front of another program's (Cheeky's MinHook) is still
// in front of it; if that program wrote its jump again, chained again (CheckChained), with a line (the first three
// times, then every 100th: two programs re-writing in turn would otherwise fill the log).
struct ChainWatch {
  uint32_t again = 0;
  bool goneLogged = false, failLogged = false;
};
ChainWatch g_chainWatch[3];
void KeepChained(Detour* d, ChainWatch& w) {
  const int r = CheckChained(d);
  if (r == 1) {
    ++w.again;
    if (w.again <= 3 || w.again % 100 == 0)
      Log("dlss views: %s: another program wrote its jump over our chained hook; chained in front of it again (%u "
          "time(s) this session)",
          d->name, w.again);
  } else if (r == -2 && !w.goneLogged) {
    w.goneLogged = true;
    Log("dlss views: %s: the program we chained behind unhooked it; our hook went with it (not chained again)", d->name);
  } else if (r <= -3 && !w.failLogged) {
    w.failLogged = true;
    Log("dlss views: %s: another program wrote its jump over our chained hook and it could not be chained again (%s)",
        d->name, r == -3 ? "out of reach" : "no clear moment to write");
  }
}

// The worker's side of the repair and the injection (RepairConfig, DecideRepair, TickRepair, the parts and summary lines).
