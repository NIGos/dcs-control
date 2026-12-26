// The preset per view: the driver's override, the view sizes, the decision
// Part of dlss_views.h, included there in its place (inside its namespace); not a header of its own.

// ---- driver profile (read-only) ------------------------------------------------------------------------------------
struct DrsInfo {
  int state = 0;  // 0 not read, 1 read, -1 NvAPI unavailable, -2 the read faulted
  bool appFound = false;
  bool appPresetSet = false, basePresetSet = false, appOverrideSet = false;
  uint32_t appPreset = 0, basePreset = 0, appOverride = 0;
  int appPresetLocation = -1;  // NVDRS_SETTING_LOCATION: 0 current profile, 1 global, 2 base, 3 default
};
inline bool PresetForces(uint32_t v) { return v != kDrsPresetOff && v != kDrsPresetDefault; }
// The preset the driver forces on DLSS-SR for this process (0 = none): the snippet's order, the application profile's
// value, else the base profile's.
inline uint32_t ForcedPreset(const DrsInfo& d) {
  if (d.state != 1) return 0;
  if (d.appPresetSet) return PresetForces(d.appPreset) ? d.appPreset : 0;
  if (d.basePresetSet && PresetForces(d.basePreset)) return d.basePreset;
  return 0;
}

// ---- state ---------------------------------------------------------------------------------------------------------
std::atomic<int> g_periph{0}, g_focus{0};
std::atomic<bool> g_ignore{false}, g_killed{false};
// 0 not installed yet, 1 installed, -1 failed (latched), -2 (GetSetting only) too late: NGX was already initialised
std::atomic<int> g_createState{0}, g_getSettingState{0};
Detour g_create{"NVSDK_NGX_D3D11_CreateFeature"}, g_getSetting{"NvAPI_DRS_GetSetting"};
std::atomic<CreateFn> g_createOrig{nullptr};
std::atomic<GetSettingFn> g_getSettingOrig{nullptr};
GetSettingFn g_nvGetSetting = nullptr;  // NvAPI's own (resolved by ReadDrs; the GetSetting hook's target)
DrsInfo g_drs;
std::atomic<int> g_drsState{0};
std::atomic<uint32_t> g_pW{0}, g_pH{0}, g_fW{0}, g_fH{0};
std::atomic<uint32_t> g_pRW{0}, g_pRH{0}, g_fRW{0}, g_fRH{0};  // the right eye's where it differs, else 0
inline void StoreSizes(const ViewSizes& v) {
  // The right eye's first: on the first fill a feature created meanwhile finds no usable left size yet, not a left one
  // without its right.
  g_pRW = v.periphRight.w, g_pRH = v.periphRight.h, g_fRW = v.focusRight.w, g_fRH = v.focusRight.h;
  g_pW = v.periph.w, g_pH = v.periph.h, g_fW = v.focus.w, g_fH = v.focus.h;
}
std::atomic<double> g_density{1};  // DCS's pixel density ([DLSS] DcsPixelDensity, UsableDensity)
std::atomic<uint64_t> g_qvfrLogTime{0};
std::atomic<uint32_t> g_creates{0}, g_applied{0}, g_hiddenReads{0}, g_getSettingCalls{0};
std::mutex g_sizeMutex;
bool g_waitLogged = false, g_warned = false, g_offLogged = true, g_badKeyLogged = false;
bool g_autoExpLogged = false;  // [DLSS] ForceAutoExposure as the last log line named it
inline std::atomic<bool> g_autoExposure{false};  // [DLSS] ForceAutoExposure: OR NVSDK_NGX_DLSS_Feature_Flags_AutoExposure at creation
inline std::atomic<bool> g_diagLogs{false};      // [DLSS] Instrument: the evaluate hook's diagnosis logs (inputs, repair counters)
inline std::atomic<int> g_inputsLogged{0};       // evaluations whose inputs were logged (render thread)
// The presets the last log line named: another letter while on (DCS Control's Live mode) gets its own line.
int g_loggedPeriph = 0, g_loggedFocus = 0;
// Tests only (null / empty / false in the payload): stand-ins for the modules, the caller check and QVFR's log.
uint8_t* g_testCreateTarget = nullptr;
uint8_t* g_testGetSettingTarget = nullptr;
bool g_testNgxUp = false;      // with g_testGetSettingTarget: "NGX is already initialised"
bool g_testAnyCaller = false;  // every GetSetting caller counts as a DLSS module
std::wstring g_testQvfrLog;
bool g_testNoQvfrModule = false;
void (*g_testGetSettingObs)(uint32_t id, bool hidden) = nullptr;  // every GetSetting call through the hook

inline ViewSizes CurrentSizes() {
  ViewSizes s;
  s.periph = {g_pW.load(), g_pH.load()};
  s.focus = {g_fW.load(), g_fH.load()};
  s.periphRight = {g_pRW.load(), g_pRH.load()};
  s.focusRight = {g_fRW.load(), g_fRH.load()};
  return s;
}

std::wstring QvfrLogPath() {
  if (!g_testQvfrLog.empty()) return g_testQvfrLog;
  wchar_t buf[MAX_PATH] = {};
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (!n || n >= MAX_PATH) return L"";
  return std::wstring(buf) + L"\\Quad-Views-Foveated\\Quad-Views-Foveated.log";
}
uint64_t FileTime64(const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

// Reads QVFR's log when it changed since the last read. True when usable sizes are known afterwards.
bool RefreshSizes() {
  std::lock_guard<std::mutex> lock(g_sizeMutex);
  if (!g_testNoQvfrModule && g_testQvfrLog.empty() && !GetModuleHandleW(kQvfrModule)) {
    StoreSizes({});  // no Quad Views in this process: no class
    return false;
  }
  const std::wstring path = QvfrLogPath();
  WIN32_FILE_ATTRIBUTE_DATA fa{};
  if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return SizesUsable(CurrentSizes());
  const uint64_t t = FileTime64(fa.ftLastWriteTime);
  if (t == g_qvfrLogTime.load()) return SizesUsable(CurrentSizes());
  if (g_testQvfrLog.empty()) {  // written by this process's session, not an older one
    FILETIME c, e, k, u;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) && t < FileTime64(c)) return false;
  }
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return SizesUsable(CurrentSizes());
  LARGE_INTEGER sz{};
  GetFileSizeEx(h, &sz);
  constexpr int64_t kCap = 4 << 20;  // the tail: the session's lines are the last ones
  const int64_t from = sz.QuadPart > kCap ? sz.QuadPart - kCap : 0;
  std::string text(static_cast<size_t>(sz.QuadPart - from), '\0');
  LARGE_INTEGER off{};
  off.QuadPart = from;
  DWORD got = 0;
  const bool ok = SetFilePointerEx(h, off, nullptr, FILE_BEGIN) && !text.empty() &&
                  ReadFile(h, &text[0], static_cast<DWORD>(text.size()), &got, nullptr);
  CloseHandle(h);
  if (!ok) return SizesUsable(CurrentSizes());
  text.resize(got);
  g_qvfrLogTime = t;
  ViewSizes v;
  if (!ParseQvfrLog(text, &v)) {
    StoreSizes({});
    return false;
  }
  const ViewSizes old = CurrentSizes();
  StoreSizes(v);
  const auto differ = [](const Size& a, const Size& b) { return a.w != b.w || a.h != b.h; };
  if (differ(old.periph, v.periph) || differ(old.focus, v.focus) || differ(old.periphRight, v.periphRight) ||
      differ(old.focusRight, v.focusRight)) {
    char right[80] = "";
    if (v.periphRight.w || v.focusRight.w)
      snprintf(right, sizeof(right), "; right eye periphery %ux%u, focus %ux%u", v.PeriphRight().w, v.PeriphRight().h,
               v.FocusRight().w, v.FocusRight().h);
    Log("dlss views: Quad Views sizes periphery %ux%u, focus %ux%u%s (from Quad-Views-Foveated.log)", v.periph.w,
        v.periph.h, v.focus.w, v.focus.h, right);
  }
  return true;
}

// ---- the hooks ----------------------------------------------------------------------------------------------------
struct Decision {
  int cls = kUnknown;
  uint32_t inW = 0, inH = 0, outW = 0, outH = 0;
  uint32_t dcsHint = 0;
  bool dcsHintRead = false;
  int preset = 0;           // what we set (0 = left as DCS asked)
  bool fromDriver = false;  // preset = the driver profile's, made explicit (IgnoreDriverPreset hid it from DLSS)
  bool fault = false;
  const char* why = "";
};

inline uint32_t GetU(const NgxParam* p, const char* name, bool* ok) {
  unsigned int u = 0;
  if (p->Get(name, &u) == kNgxSuccess) {
    if (ok) *ok = true;
    return u;
  }
  int i = 0;
  if (p->Get(name, &i) == kNgxSuccess && i >= 0) {
    if (ok) *ok = true;
    return static_cast<uint32_t>(i);
  }
  if (ok) *ok = false;
  return 0;
}

// No C++ objects with destructors here (SEH). driverPreset: the driver profile's forced preset, to make explicit on a
// feature we would otherwise leave alone (0 = none). Non-zero only once IgnoreDriverPreset has hidden the profile from
// DLSS in this process: DLSS then knows no driver preset at all, and this keeps the user's preset where we set none.
void DecideImpl(NgxParam* p, int periph, int focus, bool killed, int driverPreset, const ViewSizes& sizes,
                Decision* d) {
  d->outW = GetU(p, "OutWidth", nullptr);
  d->outH = GetU(p, "OutHeight", nullptr);
  d->inW = GetU(p, "Width", nullptr);
  d->inH = GetU(p, "Height", nullptr);
  d->dcsHint = GetU(p, kHintKeys[2], &d->dcsHintRead);  // Balanced (DCS sets all six alike)
  d->cls = Classify(d->outW, d->outH, sizes);
  int want = 0;
  if (periph <= 0 && focus <= 0) {
    d->why = "off ([DLSS] PeripheryPreset=0, FocusPreset=0)";
  } else if (killed) {
    d->why = "kill switch on";
  } else if (!SizesUsable(sizes)) {
    d->why = "Quad Views sizes unknown";
  } else if (d->cls == kUnknown) {
    d->why = "size matches no Quad Views view";
  } else {
    want = d->cls == kPeriph ? periph : focus;
    if (want <= 0) d->why = d->cls == kPeriph ? "PeripheryPreset=0" : "FocusPreset=0";
  }
  if (want <= 0 && driverPreset > 0) {
    want = driverPreset;
    d->fromDriver = true;
  }
  if (want <= 0) return;
  for (const char* k : kHintKeys) p->Set(k, static_cast<unsigned int>(want));
  d->preset = want;
  if (!d->fromDriver) d->why = "set";
}
void Decide(NgxParam* p, int periph, int focus, bool killed, int driverPreset, const ViewSizes& sizes, Decision* d) {
  __try {
    DecideImpl(p, periph, focus, killed, driverPreset, sizes, d);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    d->fault = true;
    d->preset = 0;
  }
}

// The driver's forced preset when it is one a hint can name (A-Z), else 0 ("latest" or none).
inline int NameableForced() {
  if (g_drsState.load() != 1) return 0;
  const uint32_t f = ForcedPreset(g_drs);
  return f >= 1 && f <= 26 ? static_cast<int>(f) : 0;
}
// "DLSS was shown no driver preset in this process": our counter, or the process environment (it survives payload
// hot reloads). An environment variable is inherited by child processes (and a user can set it globally), so the
// value is tagged with the process: "1:<pid>" counts only in that process. Transition: a bare "1" (DCS Control's
// OpenXR layer, dcsvr_drs_preset_filter.h, before it tags the pid) counts only while that layer is loaded here.
const wchar_t* const kHiddenEnv = L"DCSQV_DLSS_DRIVER_PRESET_HIDDEN";
const wchar_t* const kPresetFilterLayer = L"XR_APILAYER_DCSVR_pupil_shift.dll";
inline bool HiddenEnvValueOk(const wchar_t* v, DWORD pid, bool layerLoaded) {
  if (!v || v[0] != L'1') return false;
  if (v[1] == 0) return layerLoaded;  // bare "1": the layer's (transition)
  if (v[1] != L':' || !v[2]) return false;
  wchar_t* end = nullptr;
  const unsigned long p = wcstoul(v + 2, &end, 10);
  return end && *end == 0 && p == pid;
}
inline bool HiddenEnvSet() {
  wchar_t v[32] = {};
  const DWORD n = GetEnvironmentVariableW(kHiddenEnv, v, 32);
  if (!n || n >= 32) return false;
  return HiddenEnvValueOk(v, GetCurrentProcessId(), GetModuleHandleW(kPresetFilterLayer) != nullptr);
}
inline void PublishHiddenEnv() {
  wchar_t v[32];
  swprintf_s(v, L"1:%lu", static_cast<unsigned long>(GetCurrentProcessId()));
  SetEnvironmentVariableW(kHiddenEnv, v);
}
inline bool HiddenThisSession() {
  if (g_hiddenReads.load() > 0) return true;
  return HiddenEnvSet();
}

std::string OverrideText() {
  const int st = g_drsState.load();
  if (st == 0) return "driver override unknown (profile not read yet)";
  if (st < 0) return "driver override unknown (NvAPI unavailable)";
  const uint32_t f = ForcedPreset(g_drs);
  if (!f) return "driver override: none";
  char b[160];
  if (HiddenThisSession())
    snprintf(b, sizeof(b), "driver override: forces preset %s, hidden from DLSS since NGX start (IgnoreDriverPreset)",
             PresetName(f));
  else
    snprintf(b, sizeof(b), "driver override: forces preset %s, ACTIVE (it wins over the preset requested here)",
             PresetName(f));
  return b;
}

void Report(const Decision& d, int result, uint32_t seq, const char* tail = "") {
  const std::string ovr = OverrideText();
  char hint[24];
  snprintf(hint, sizeof(hint), "%s", d.dcsHintRead ? PresetName(d.dcsHint) : "?");
  if (d.fault)
    Log("dlss views: create #%u: fault reading DCS's parameters; feature left as DCS asked; %s; result 0x%x%s", seq,
        ovr.c_str(), static_cast<unsigned>(result), tail);
  else if (d.preset)
    Log("dlss views: create #%u %s %ux%u->%ux%u: preset %s requested%s (DCS hint %s); %s; result 0x%x%s", seq,
        ClassName(d.cls), d.inW, d.inH, d.outW, d.outH, PresetName(static_cast<uint32_t>(d.preset)),
        d.fromDriver ? " (the driver profile's preset, made explicit)" : "", hint, ovr.c_str(),
        static_cast<unsigned>(result), tail);
  else
    Log("dlss views: create #%u %s %ux%u->%ux%u: unchanged, %s (DCS hint %s); %s; result 0x%x%s", seq,
        ClassName(d.cls), d.inW, d.inH, d.outW, d.outH, d.why, hint, ovr.c_str(), static_cast<unsigned>(result), tail);
}

// R126 (R124: DCS created the four DLSS features twice, about 1 s apart, at every mission restart): who called
// CreateFeature (module file name + offset of the return address) and the handle it got. Log only.
void CallerText(void* ret, char* out, size_t n) {
  HMODULE m = nullptr;
  wchar_t p[MAX_PATH * 2] = {};
  DWORD len = 0;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(ret), &m) &&
      m)
    len = GetModuleFileNameW(m, p, MAX_PATH * 2);
  if (!m || !len || len >= MAX_PATH * 2) {
    snprintf(out, n, "0x%llx (no module)", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ret)));
    return;
  }
  const wchar_t* base = p;
  for (const wchar_t* c = p; *c; ++c)
    if (*c == L'\\' || *c == L'/') base = c + 1;
  char name[MAX_PATH] = {};
  if (!WideCharToMultiByte(CP_UTF8, 0, base, -1, name, sizeof(name), nullptr, nullptr)) snprintf(name, sizeof(name), "?");
  snprintf(out, n, "%s+0x%llx", name,
           static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ret) - reinterpret_cast<uintptr_t>(m)));
}
void CreateTail(void* ret, void** handle, char* out, size_t n) {
  char caller[MAX_PATH + 40];
  CallerText(ret, caller, sizeof(caller));
  void* h = nullptr;
  uint32_t id = 0;
  const bool haveH = handle && SafeRead(handle, &h, sizeof(h));
  const bool haveId = haveH && h && SafeRead(h, &id, sizeof(id));
  char hs[64];
  if (!haveH)
    snprintf(hs, sizeof(hs), "none");
  else if (haveId)
    snprintf(hs, sizeof(hs), "0x%llx (id %u)", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), id);
  else
    snprintf(hs, sizeof(hs), "0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
  snprintf(out, n, "; caller %s; handle %s", caller, hs);
}
