// R122: the optional per-view DLSS preset (src\dlss_views.h). A fake NGX API: a parameter object with the NGX vtable
// layout, a fake NVSDK_NGX_D3D11_CreateFeature and a fake NvAPI_DRS_GetSetting in executable memory, both starting
// with the real prologues of the driver this was written on (_nvngx.dll 32.0.16.1742, nvapi64_impl.dll), so the real
// detour code patches them. Checks: preset parsing, view classification by size, QVFR log parsing, the prologue
// decoder, the driver-profile rule, the decision (only the periphery gets the preset, key 0 = no-op, unknown sizes left
// alone, kill switch, a fault contained), the hook end to end, the hot-reload order (NGX after the payload, a second
// payload generation reusing the patch, stop = pass-through), and IgnoreDriverPreset (filter only before NGX, only the
// preset setting, only DLSS callers; the driver's preset made explicit on the focus). No NvAPI or NGX call is made.
#pragma once

namespace r122test {

using dlssv::NgxParam;

// A parameter block with NGX's vtable layout: unsigned values by name, Set calls counted.
struct FakeParam : NgxParam {
  std::map<std::string, unsigned long long> v;
  int sets = 0;
  bool fault = false;  // Get faults (an access violation), as a bad DCS pointer would
  void Set(const char* n, unsigned long long x) override { v[n] = x, ++sets; }
  void Set(const char* n, float x) override { v[n] = static_cast<unsigned long long>(x), ++sets; }
  void Set(const char* n, double x) override { v[n] = static_cast<unsigned long long>(x), ++sets; }
  void Set(const char* n, unsigned int x) override { v[n] = x, ++sets; }
  void Set(const char* n, int x) override { v[n] = static_cast<unsigned long long>(x), ++sets; }
  void Set(const char*, dlssv::D3D11Res*) override { ++sets; }
  void Set(const char*, dlssv::D3D12Res*) override { ++sets; }
  void Set(const char*, void*) override { ++sets; }
  template <class T>
  int G(const char* n, T* x) const {
    if (fault) {
      volatile int* bad = nullptr;
      *x = static_cast<T>(*bad);  // access violation: Decide's SEH must contain it
    }
    auto it = v.find(n);
    if (it == v.end()) return static_cast<int>(0xBAD00005);
    *x = static_cast<T>(it->second);
    return dlssv::kNgxSuccess;
  }
  int Get(const char* n, unsigned long long* x) const override { return G(n, x); }
  int Get(const char* n, float* x) const override { return G(n, x); }
  int Get(const char* n, double* x) const override { return G(n, x); }
  int Get(const char* n, unsigned int* x) const override { return G(n, x); }
  int Get(const char* n, int* x) const override { return G(n, x); }
  int Get(const char*, dlssv::D3D11Res**) const override { return static_cast<int>(0xBAD00005); }
  int Get(const char*, dlssv::D3D12Res**) const override { return static_cast<int>(0xBAD00005); }
  int Get(const char*, void**) const override { return static_cast<int>(0xBAD00005); }
  void Reset() override {}
};
// A feature as DCS creates it: every preset hint 'C' (3).
void DcsFeature(FakeParam& p, unsigned inW, unsigned inH, unsigned outW, unsigned outH) {
  p.v.clear();
  p.v["Width"] = inW, p.v["Height"] = inH, p.v["OutWidth"] = outW, p.v["OutHeight"] = outH;
  for (const char* k : dlssv::kHintKeys) p.v[k] = 3;
  p.sets = 0;
}
bool AllHints(const FakeParam& p, unsigned want) {
  for (const char* k : dlssv::kHintKeys) {
    auto it = p.v.find(k);
    if (it == p.v.end() || it->second != want) return false;
  }
  return true;
}
dlssv::ViewSizes QvSizes() {
  dlssv::ViewSizes s;
  s.periph = {1040, 1028};
  s.focus = {2028, 2004};
  return s;
}

// ---- the fakes in executable memory ---------------------------------------------------------------------------------
// What the fake CreateFeature body saw (it tail-jumps here after its prologue).
int g_createCalls = 0;
unsigned g_seenHint = 0;
int __cdecl FakeCreateBody(void* ctx, int feature, NgxParam* params, void** handle) {
  ++g_createCalls;
  g_seenHint = 0;
  if (params) params->Get(dlssv::kHintKeys[2], &g_seenHint);
  if (handle) *handle = ctx;
  return feature == dlssv::kFeatureSuperSampling ? dlssv::kNgxSuccess : static_cast<int>(0xBAD00001);
}
int g_gsCalls = 0;
uint32_t g_gsLastId = 0;
int __cdecl FakeGetSettingBody(void*, void*, uint32_t id, void*) {
  ++g_gsCalls;
  g_gsLastId = id;
  return 0;  // NVAPI_OK
}
// _nvngx.dll's NVSDK_NGX_D3D11_CreateFeature prologue (16 bytes: mov [rsp+18h],rbp; push rsi; push rdi; push r14;
// sub rsp,40h; mov rax,[rcx]), then its undo and a tail jump to FakeCreateBody (arguments untouched).
const uint8_t kCreatePrologue[16] = {0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41,
                                     0x56, 0x48, 0x83, 0xec, 0x40, 0x48, 0x8b, 0x01};
// nvapi64_impl.dll's NvAPI_DRS_GetSetting prologue (15 bytes of stores to the home area).
const uint8_t kGetSettingPrologue[15] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c,
                                         0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
// _nvngx.dll 32.0.16.2124 (driver 621.24, 2026-11-07): the first 32 bytes of NVSDK_NGX_D3D11_CreateFeature as read
// from the file (RVA 0x67b30); its first 16 are kCreatePrologue. nvapi64_impl.dll 621.24's GetSetting starts with
// kGetSettingPrologue too.
const uint8_t kCreate2124[32] = {0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x40, 0x48, 0x8b, 0x01,
                                 0x44, 0x8b, 0xf2, 0x48, 0x8d, 0x54, 0x24, 0x60, 0x49, 0x8b, 0xf1, 0x49, 0x8b, 0xe8, 0x48, 0x8b};
const uint8_t kGetSetting2124[32] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48,
                                     0x89, 0x7c, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xec, 0x40, 0x49, 0x8b, 0xd9, 0x41, 0x8b, 0xf8};
// Another program's MinHook-style hook in front of the fake (as Cheeky's DLSS layer does on the real export): what it saw.
int g_foreignCalls = 0;
unsigned g_foreignHint = 0;
void* g_foreignTramp = nullptr;
int __cdecl ForeignDetour(void* ctx, int feature, NgxParam* params, void** handle) {
  ++g_foreignCalls;
  g_foreignHint = 0;
  if (params) params->Get(dlssv::kHintKeys[2], &g_foreignHint);
  return reinterpret_cast<int(__cdecl*)(void*, int, NgxParam*, void**)>(g_foreignTramp)(ctx, feature, params, handle);
}
uint8_t* MakeFake(const uint8_t* prologue, size_t n, const uint8_t* undo, size_t undoLen, void* body) {
  auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!p) return nullptr;
  memset(p, 0xCC, 4096);
  size_t o = 0;
  memcpy(p + o, prologue, n), o += n;
  if (undo && undoLen) memcpy(p + o, undo, undoLen), o += undoLen;
  p[o++] = 0x48, p[o++] = 0xB8;  // mov rax, imm64
  memcpy(p + o, &body, 8), o += 8;
  p[o++] = 0xFF, p[o++] = 0xE0;  // jmp rax
  FlushInstructionCache(GetCurrentProcess(), p, 4096);
  return p;
}
uint8_t* MakeFakeCreate() {
  // add rsp,40h; pop r14; pop rdi; pop rsi; mov rbp,[rsp+18h]
  const uint8_t undo[] = {0x48, 0x83, 0xC4, 0x40, 0x41, 0x5E, 0x5F, 0x5E, 0x48, 0x8B, 0x6C, 0x24, 0x18};
  return MakeFake(kCreatePrologue, sizeof(kCreatePrologue), undo, sizeof(undo), reinterpret_cast<void*>(&FakeCreateBody));
}
uint8_t* MakeFakeGetSetting() {
  return MakeFake(kGetSettingPrologue, sizeof(kGetSettingPrologue), nullptr, 0,
                  reinterpret_cast<void*>(&FakeGetSettingBody));
}

// Back to a fresh payload generation (statics as at load); the patched code and its pages stay, as in DCS.
void NewGeneration() {
  using namespace dlssv;
  g_periph = 0, g_focus = 0, g_ignore = false, g_killed = false;
  g_createState = 0, g_getSettingState = 0;
  g_create = Detour{"NVSDK_NGX_D3D11_CreateFeature"};
  g_getSetting = Detour{"NvAPI_DRS_GetSetting"};
  g_createOrig = nullptr, g_getSettingOrig = nullptr;
  g_nvGetSetting = nullptr;
  g_drs = DrsInfo{};
  g_drsState = -1;  // tests: never touch the real NvAPI (set to 1 with a fake profile where needed)
  StoreSizes({});
  g_qvfrLogTime = 0;
  g_creates = 0, g_applied = 0, g_hiddenReads = 0, g_getSettingCalls = 0;
  g_waitLogged = false, g_warned = false, g_offLogged = true, g_badKeyLogged = false;
  g_loggedPeriph = g_loggedFocus = 0;
  g_testCreateTarget = nullptr, g_testGetSettingTarget = nullptr;
  g_testNgxUp = false, g_testAnyCaller = false, g_testNoQvfrModule = false;
  g_testQvfrLog.clear();
  g_testGetSettingObs = nullptr;
  SetEnvironmentVariableW(kHiddenEnv, nullptr);
}
std::wstring WriteQvfrLog(const char* text) {
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring path = std::wstring(tmp) + L"qv_r122_qvfr_" + std::to_wstring(GetCurrentProcessId()) + L".log";
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
    fputs(text, f);
    fclose(f);
  }
  return path;
}
const char* const kQvfrText =
    "2026-10-21 20:47:12 +0200: Recommended peripheral resolution: 1040x1028 (0.192x density)\n"
    "2026-10-21 20:47:12 +0200: Recommended focus resolution: 2028x2004 (1.100x density)\n";

void Pure() {
  using namespace dlssv;
  // Preset keys.
  Check(ParsePreset(L"0") == 0 && ParsePreset(L"") == 0 && ParsePreset(nullptr) == 0 && ParsePreset(L" 0 ") == 0,
        "R122 preset key: empty / 0 = off");
  Check(ParsePreset(L"E") == 5 && ParsePreset(L"e") == 5 && ParsePreset(L" K ") == 11 && ParsePreset(L"M") == 13 &&
            ParsePreset(L"5") == 5 && ParsePreset(L"13") == 13 && ParsePreset(L"F") == 6 && ParsePreset(L"J") == 10,
        "R122 preset key: letters (either case) and NGX numbers");
  Check(ParsePreset(L"G") == -1 && ParsePreset(L"N") == -1 && ParsePreset(L"14") == -1 && ParsePreset(L"7") == -1 &&
            ParsePreset(L"E5") == -1 && ParsePreset(L"1000") == -1 && ParsePreset(L"-5") == -1,
        "R122 preset key: the SDK's do-not-use presets and junk are refused (-1)");
  Check(strcmp(PresetName(5), "E") == 0 && strcmp(PresetName(13), "M") == 0 && strcmp(PresetName(kDrsPresetLatest), "latest") == 0,
        "R122 preset names");

  // View classification by output size.
  const ViewSizes s = QvSizes();
  Check(Classify(1040, 1028, s) == kPeriph && Classify(2028, 2004, s) == kFocus, "R122 classify: periphery and focus by output size");
  Check(Classify(1042, 1026, s) == kPeriph && Classify(2026, 2006, s) == kFocus, "R122 classify: 2 px tolerance");
  Check(Classify(1043, 1028, s) == kUnknown && Classify(1500, 1500, s) == kUnknown && Classify(0, 0, s) == kUnknown &&
            Classify(604, 596, s) == kUnknown && Classify(5424, 5356, s) == kUnknown,
        "R122 classify: any other size (render size, stereo, 2D) is unknown");
  ViewSizes zero;
  ViewSizes same = s;
  same.focus = same.periph;
  Check(!SizesUsable(zero) && !SizesUsable(same) && Classify(1040, 1028, zero) == kUnknown && Classify(1040, 1028, same) == kUnknown,
        "R122 classify: sizes that make no sense (zero, equal) classify nothing");
  // A focus picture smaller than the periphery's (Pimax Play's Performance): Quad Views' log names which is which.
  ViewSizes tight;
  tight.periph = {1628, 1606}, tight.focus = {1452, 1604};
  Check(SizesUsable(tight) && Classify(1628, 1606, tight) == kPeriph && Classify(1452, 1604, tight) == kFocus,
        "R122 classify: a focus view smaller than the periphery's is told apart too");
  // DCS's own pixel density (0.9 in a pilot's two flights): DLSS makes Quad Views' sizes times it.
  struct Dense {
    ViewSizes qv;
    Size periph, focus;
  };
  bool dense = true;
  for (const Dense& x : {Dense{{{1022, 976}, {5166, 7586}}, {920, 880}, {4652, 6828}}, Dense{{{1294, 1236}, {3882, 2210}}, {1164, 1112}, {3496, 1992}}}) {
    const ViewSizes at = AtDensity(x.qv, 0.9), one = AtDensity(x.qv, 1);
    dense = dense && at.periph.w == x.periph.w && at.periph.h == x.periph.h && at.focus.w == x.focus.w && at.focus.h == x.focus.h &&
            Classify(x.periph.w, x.periph.h, at) == kPeriph && Classify(x.focus.w, x.focus.h, at) == kFocus && !at.periphRight.w && !at.focusRight.w &&
            one.periph.w == x.qv.periph.w && one.periph.h == x.qv.periph.h && one.focus.w == x.qv.focus.w && one.focus.h == x.qv.focus.h;
  }
  Check(dense, "R122 classify: DCS's pixel density 0.9: its DLSS sizes are known as periphery and focus; density 1 leaves Quad Views' sizes");
  Check(UsableDensity(0.9) == 0.9 && UsableDensity(1.5) == 1.5 && UsableDensity(0) == 1 && UsableDensity(-1) == 1 && UsableDensity(1e9) == 1 &&
            UsableDensity(std::nan("")) == 1,
        "R122 classify: a pixel density that DCS cannot have counts as 1");

  // QVFR's log.
  ViewSizes v;
  const std::string two = std::string(
      "x: Recommended peripheral resolution: 900x890 (0.166x density)\nx: Recommended focus resolution: 1800x1780 (1.0x)\n") + kQvfrText;
  Check(ParseQvfrLog(two, &v) && v.periph.w == 1040 && v.periph.h == 1028 && v.focus.w == 2028 && v.focus.h == 2004,
        "R122 QVFR log: the last session's sizes");
  ViewSizes u;
  Check(!ParseQvfrLog("Recommended peripheral resolution: 1040x1028\n", &u) && !ParseQvfrLog("", &u) &&
            !ParseQvfrLog("Recommended peripheral resolution: 1040x1028\nRecommended focus resolution: 1040x1028\n", &u) &&
            u.periph.w == 0 &&
            ParseQvfrLog("Recommended peripheral resolution: 2028x2004\nRecommended focus resolution: 1040x1028\n", &u) &&
            u.periph.w == 2028 && u.focus.w == 1040,
        "R122 QVFR log: a missing line or equal sizes give no sizes, a focus smaller than the periphery does");
  // Eyes of different sizes (GitHub #78): the right eye's follow on the same lines (Quad Views patch 0044).
  const char* const uneven =
      "x: Recommended peripheral resolution: 1828x1708 (0.320x density), right eye 1700x1708\r\n"
      "x: Recommended focus resolution: 1960x1888 (1.100x density), right eye 1824x1888\r\n"
      "x:   Stereo pixel count was: 60895904 (5704x5338)\r\n";
  ViewSizes e;
  Check(ParseQvfrLog(uneven, &e) && Classify(1828, 1708, e) == kPeriph && Classify(1700, 1708, e) == kPeriph &&
            Classify(1960, 1888, e) == kFocus && Classify(1824, 1888, e) == kFocus && Classify(1764, 1888, e) == kUnknown,
        "R122 classify: eyes of different sizes, both peripheries and both focus views known");
  for (const auto& [w, h, want] : {std::tuple{1700u, 1708u, 5u}, std::tuple{1824u, 1888u, 11u}}) {
    FakeParam p;
    DcsFeature(p, w / 2, h / 2, w, h);
    Decision d;
    Decide(&p, 5, 11, false, 0, e, &d);
    Check(d.preset == static_cast<int>(want) && AllHints(p, want), "R122 decide: the right eye gets its preset too");
  }
  Check(!ParseQvfrLog("Recommended peripheral resolution: 1828x1708 (0.3x density), right eye junk\n"
                      "Recommended focus resolution: 1960x1888 (1.1x density)\n", &u),
        "R122 QVFR log: a broken right-eye size gives no sizes");
  // A right focus of the left periphery's size: that size is neither, the other two stay known.
  ViewSizes x;
  Check(ParseQvfrLog("Recommended peripheral resolution: 1800x1700 (x), right eye 1600x1600\n"
                     "Recommended focus resolution: 1960x1888 (x), right eye 1800x1700\n", &x) &&
            Classify(1800, 1700, x) == kUnknown && Classify(1960, 1888, x) == kFocus && Classify(1600, 1600, x) == kPeriph,
        "R122 classify: a size that is one eye's focus and the other's periphery is unknown");
  Check(ParseQvfrLog(two, &v) && v.periphRight.w == 0 && v.focusRight.w == 0, "R122 QVFR log: equal eyes, no right size");

  // Prologue decoder.
  const uint8_t evalP[] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57,
                           0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x30, 0, 0, 0, 0, 0, 0, 0, 0};
  const uint8_t allocP[] = {0x40, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x83, 0x3d, 0xea, 0x74, 0x07, 0x00, 0x00, 0x48, 0x8b,
                            0xf9, 0x75, 0x46, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  const uint8_t initP[] = {0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
                           0x48, 0x81, 0xec, 0x90, 0x02, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  uint8_t cp[32] = {}, gp[32] = {}, jmp[32] = {0xE9, 1, 2, 3, 4};
  memcpy(cp, kCreatePrologue, 16), memcpy(gp, kGetSettingPrologue, 15);
  Check(PrologueLen(cp) == 16 && PrologueLen(gp) == 15 && PrologueLen(evalP) == 15 && PrologueLen(initP) == 14,
        "R122 decoder: the NGX core's CreateFeature / EvaluateFeature / Init and NvAPI's GetSetting prologues");
  Check(PrologueLen(allocP) == 0 && PrologueLen(jmp) == 0, "R122 decoder: a RIP-relative operand or a jump is refused");
  uint8_t hooked2124[32];
  memcpy(hooked2124, kCreate2124, 32);
  hooked2124[0] = 0xE9;  // MinHook's 5-byte jump over mov [rsp+18h],rbp
  Check(PrologueLen(kCreate2124) == 16 && PrologueLen(kGetSetting2124) == 15 && PrologueLen(hooked2124) == 0,
        "R122 decoder: driver 621.24's CreateFeature / GetSetting prologues (16 / 15 bytes); MinHooked: not relocated");

  // The driver-profile rule (the snippet's order: application profile, then base profile).
  DrsInfo d;
  d.state = 1;
  d.appPresetSet = true, d.appPreset = 13;
  Check(ForcedPreset(d) == 13, "R122 driver profile: application preset M forces M");
  d.appPreset = 0;
  d.basePresetSet = true, d.basePreset = 13;
  Check(ForcedPreset(d) == 0, "R122 driver profile: application preset off wins over the base profile");
  d.appPresetSet = false;
  Check(ForcedPreset(d) == 13, "R122 driver profile: no application value -> the base profile's");
  d.basePreset = kDrsPresetDefault;
  Check(ForcedPreset(d) == 0, "R122 driver profile: 'default' forces nothing");
  d.basePreset = kDrsPresetLatest;
  Check(ForcedPreset(d) == kDrsPresetLatest, "R122 driver profile: 'latest' forces");
  d.state = -1;
  Check(ForcedPreset(d) == 0, "R122 driver profile: unread forces nothing");

  // DLSS modules (the callers whose preset read IgnoreDriverPreset filters).
  Check(IsDlssModulePath(L"E:\\DCS World\\bin\\nvngx_dlss.dll") &&
            IsDlssModulePath(L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions\\20318480\\files\\160_E658700.bin") &&
            IsDlssModulePath(L"c:/programdata/nvidia/ngx/models/dlss/x.bin") && IsDlssModulePath(L"NVNGX_DLSS.DLL"),
        "R122 caller check: DCS's nvngx_dlss.dll and the driver's OTA copy are DLSS modules");
  Check(!IsDlssModulePath(L"C:\\Windows\\System32\\DriverStore\\FileRepository\\nv\\_nvngx.dll") &&
            !IsDlssModulePath(L"C:\\Windows\\System32\\nvapi64.dll") && !IsDlssModulePath(L"E:\\DCS\\bin\\DCS.exe") &&
            !IsDlssModulePath(L"") &&
            !IsDlssModulePath(nullptr),
        "R122 caller check: the NGX core, NvAPI, DCS and empty paths are not");
}

void Decisions() {
  using namespace dlssv;
  const ViewSizes s = QvSizes();
  FakeParam p;
  // Only the periphery gets the preset.
  DcsFeature(p, 604, 596, 1040, 1028);
  Decision d;
  Decide(&p, 5, 0, false, 0, s, &d);
  Check(d.cls == kPeriph && d.preset == 5 && AllHints(p, 5) && d.dcsHintRead && d.dcsHint == 3 && d.inW == 604,
        "R122 decide: periphery feature -> all six hints = E (DCS's C read for the log)");
  DcsFeature(p, 1176, 1164, 2028, 2004);
  d = Decision{};
  Decide(&p, 5, 0, false, 0, s, &d);
  Check(d.cls == kFocus && d.preset == 0 && p.sets == 0 && AllHints(p, 3),
        "R122 decide: focus feature with FocusPreset=0 -> untouched (no Set)");
  d = Decision{};
  Decide(&p, 5, 11, false, 0, s, &d);
  Check(d.preset == 11 && AllHints(p, 11), "R122 decide: FocusPreset=K -> the focus gets K");
  // FocusPreset on its own (0.7.4): the focus gets it, the periphery keeps DCS's hint.
  DcsFeature(p, 1176, 1164, 2028, 2004);
  d = Decision{};
  Decide(&p, 0, 11, false, 0, s, &d);
  Check(d.cls == kFocus && d.preset == 11 && AllHints(p, 11) && !strcmp(d.why, "set"),
        "R122 decide: FocusPreset=K alone (PeripheryPreset=0) -> the focus gets K");
  DcsFeature(p, 604, 596, 1040, 1028);
  d = Decision{};
  Decide(&p, 0, 11, false, 0, s, &d);
  Check(d.cls == kPeriph && d.preset == 0 && p.sets == 0 && AllHints(p, 3) && !strcmp(d.why, "PeripheryPreset=0"),
        "R122 decide: FocusPreset=K alone -> the periphery untouched (no Set)");
  // Both keys 0: no-op.
  d = Decision{};
  Decide(&p, 0, 0, false, 0, s, &d);
  Check(d.preset == 0 && p.sets == 0 && AllHints(p, 3), "R122 decide: PeripheryPreset=0 and FocusPreset=0 -> no change");
  // Kill switch.
  d = Decision{};
  Decide(&p, 5, 0, true, 0, s, &d);
  Check(d.preset == 0 && p.sets == 0, "R122 decide: kill switch -> no change");
  // Unknown sizes left alone.
  DcsFeature(p, 900, 900, 1500, 1500);
  d = Decision{};
  Decide(&p, 5, 11, false, 0, s, &d);
  Check(d.cls == kUnknown && d.preset == 0 && p.sets == 0, "R122 decide: a size matching no view -> untouched");
  DcsFeature(p, 604, 596, 1040, 1028);
  d = Decision{};
  Decide(&p, 5, 11, false, 0, ViewSizes{}, &d);
  Check(d.preset == 0 && p.sets == 0, "R122 decide: Quad Views sizes unknown -> untouched");
  // IgnoreDriverPreset in force: the driver's preset made explicit where we set none.
  DcsFeature(p, 1176, 1164, 2028, 2004);
  d = Decision{};
  Decide(&p, 5, 0, false, 13, s, &d);
  Check(d.preset == 13 && d.fromDriver && AllHints(p, 13), "R122 decide: driver preset hidden -> the focus gets it (M) explicitly");
  DcsFeature(p, 604, 596, 1040, 1028);
  d = Decision{};
  Decide(&p, 5, 0, false, 13, s, &d);
  Check(d.preset == 5 && !d.fromDriver, "R122 decide: ... while the periphery gets PeripheryPreset");
  d = Decision{};
  Decide(&p, 5, 0, true, 13, s, &d);
  Check(d.preset == 13 && d.fromDriver, "R122 decide: ... and with the kill switch every feature gets the driver's preset back");
  // A fault in DCS's parameter object is contained.
  FakeParam f;
  DcsFeature(f, 604, 596, 1040, 1028);
  f.fault = true;
  d = Decision{};
  Decide(&f, 5, 0, false, 0, s, &d);
  Check(d.fault && d.preset == 0 && f.sets == 0, "R122 decide: an access violation reading the parameters is contained (feature untouched)");
}

void Hooks() {
  using namespace dlssv;
  NewGeneration();
  uint8_t* fake = MakeFakeCreate();
  if (!fake) {
    QvSkip("R122 hooks: no executable memory\n");
    return;
  }
  const auto create = reinterpret_cast<CreateFn>(fake);
  int ctxDummy = 0;
  FakeParam p;
  void* h = nullptr;
  // Unhooked fake works.
  DcsFeature(p, 604, 596, 1040, 1028);
  g_createCalls = 0;
  int r = create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  Check(r == kNgxSuccess && g_createCalls == 1 && g_seenHint == 3, "R122 fake CreateFeature runs unhooked (DCS's hint C)");

  // Key 0: Tick installs nothing.
  g_testCreateTarget = fake;
  Tick(0, 0, false, false);
  uint8_t b0[16] = {};
  memcpy(b0, fake, 16);
  Check(g_createState.load() == 0 && memcmp(b0, kCreatePrologue, 16) == 0, "R122 key 0: nothing installed, code untouched");

  // NGX not loaded yet (the payload starts first): waiting, retried by the next tick.
  g_testCreateTarget = nullptr;
  g_testQvfrLog = WriteQvfrLog(kQvfrText);
  Tick(5, 0, false, false);
  const bool waited = g_createState.load() == 0 && g_waitLogged;
  g_testCreateTarget = fake;  // "NGX loads"
  Tick(5, 0, false, false);
  Check(waited && g_createState.load() == 1 && fake[0] == 0xFF && fake[1] == 0x25,
        "R122 hot-reload order: NGX loading after the payload -> waits, installs at the next tick");
  Check(SizesUsable(CurrentSizes()) && g_pW.load() == 1040 && g_fH.load() == 2004, "R122 sizes read from the QVFR log");

  // The hook end to end: periphery E, focus untouched, unknown untouched, one log line per creation.
  StartReportCapture();
  DcsFeature(p, 604, 596, 1040, 1028);
  r = create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const bool periphOk = r == kNgxSuccess && g_seenHint == 5 && h == &ctxDummy;
  DcsFeature(p, 1176, 1164, 2028, 2004);
  r = create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const bool focusOk = r == kNgxSuccess && g_seenHint == 3;
  DcsFeature(p, 300, 300, 640, 480);
  r = create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const bool unknownOk = r == kNgxSuccess && g_seenHint == 3;
  DcsFeature(p, 604, 596, 1040, 1028);
  const int callsBefore = g_createCalls;
  r = create(&ctxDummy, 11 /* another feature */, &p, &h);
  const bool otherOk = r != kNgxSuccess && g_createCalls == callsBefore + 1 && g_seenHint == 3;
  const std::string log = StopReportCapture();
  Check(periphOk && focusOk && unknownOk && otherOk,
        "R122 hook: periphery gets E, focus and unknown sizes keep DCS's hint, other NGX features pass through");
  Check(log.find("create #1 periphery 604x596->1040x1028: preset E requested (DCS hint C)") != std::string::npos &&
            log.find("create #2 focus 1176x1164->2028x2004: unchanged, FocusPreset=0") != std::string::npos &&
            log.find("create #3 unknown view 300x300->640x480: unchanged, size matches no Quad Views view") != std::string::npos &&
            log.find("driver override unknown") != std::string::npos && log.find("create #4") == std::string::npos,
        "R122 log: one line per DLSS creation with the view class, the requested preset and the driver override state");

  // Kill switch at the next tick: pass-through.
  Tick(5, 0, false, true);
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const bool killOk = g_seenHint == 3;
  Tick(5, 0, false, false);
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  Check(killOk && g_seenHint == 5, "R122 kill switch: DCS's hint while on, the preset again when off");

  // Live mode: another letter while on is taken at the next tick (the next creation gets it), with one log line; the
  // same keys again log nothing.
  StartReportCapture();
  Tick(6, 11, false, false);
  Tick(6, 11, false, false);
  const std::string liveLog = StopReportCapture();
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const bool livePeriph = g_seenHint == 6;
  DcsFeature(p, 1176, 1164, 2028, 2004);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const std::string liveLine = "dlss views: changed live: periphery preset F, focus K (applies at the next mission load)";
  const size_t liveAt = liveLog.find(liveLine);
  Check(livePeriph && g_seenHint == 11 && liveAt != std::string::npos &&
            liveLog.find("changed live", liveAt + liveLine.size()) == std::string::npos,
        "R122 live change: F on the periphery and K on the focus from the next creation, one log line");
  Tick(5, 0, false, false);

  // DCS at pixel density 0.9: the same Quad Views sizes, its periphery features 936x928.
  const auto at09 = [&](double density) {
    Tick(5, 0, false, false, false, false, static_cast<int>(life::kRuleMinEvals), false, RepairConfig{}, density);
    DcsFeature(p, 540, 536, 936, 928);
    create(&ctxDummy, kFeatureSuperSampling, &p, &h);
    return g_seenHint;
  };
  StartReportCapture();
  const int before09 = at09(1), with09 = at09(0.9);
  at09(0.9);
  const std::string densLog = StopReportCapture();
  const size_t densAt = densLog.find("dlss views: DCS's pixel density 0.90");
  Check(before09 == 3 && with09 == 5 && densAt != std::string::npos && densLog.find("pixel density", densAt + 30) == std::string::npos,
        "R122 hook: [DLSS] DcsPixelDensity 0.9: the periphery's features are known at DCS's sizes, one log line");
  Tick(5, 0, false, false);
  {
    const auto lua = [](const char* v) { return std::string("options = {\n\t[\"VR\"] = {\n\t\t[\"msaaMaskSize\"] = 0.42,\n\t\t[\"pixel_density\"] = ") + v + "\n\t},\n}\n"; };
    Check(ParseDcsDensity(lua("0.9,")) == 0.9 && ParseDcsDensity(lua("1,")) == 1 && ParseDcsDensity(lua("1.3")) == 1.3 && ParseDcsDensity(lua("\"x\",")) == 0 &&
              ParseDcsDensity(lua("nil,")) == 0 && ParseDcsDensity(lua("0,")) == 0 && ParseDcsDensity("") == 0 && ParseDcsDensity(lua("1,") + lua("2,")) == 0,
          "R122: DCS's pixel density read from its options.lua; none for anything that is not one plain number");
    int asked = 0;
    const auto with = [&](const char* v) { return [&asked, lua, v] { return ++asked, lua(v); }; };
    StartDensity restarted, none;
    const bool first = restarted.Get(0.9, with("1.2,")) == 1.2 && restarted.Get(0.9, with("0.8,")) == 1.2 && asked == 1;
    Check(first && restarted.Get(1, with("0.8,")) == 1.2 && none.Get(0.9, [] { return std::string(); }) == 0.9 && none.Get(0.8, with("2,")) == 0.8,
          "R122: DCS restarted by itself runs with options.lua's density, not the last Launch's; one changed later in the session is the next start's");
  }

  // A second payload generation (hot reload): the patch is found again and reused, not stacked.
  uint8_t patched[16];
  memcpy(patched, fake, 16);
  NewGeneration();
  g_testQvfrLog = WriteQvfrLog(kQvfrText);
  g_testCreateTarget = fake;
  StartReportCapture();
  Tick(13, 0, false, false);  // the new generation asks for M on the periphery
  const std::string log2 = StopReportCapture();
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  Check(g_createState.load() == 1 && memcmp(patched, fake, 16) == 0 && g_seenHint == 13 &&
            log2.find("earlier payload's patch reused") != std::string::npos,
        "R122 hot reload: the next payload reuses the patch (same bytes) and its hook is the one called");

  // Payload stop: pass-through.
  Stop();
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  Check(g_seenHint == 3, "R122 stop: the hook passes through (DCS's hint)");

  // Another program's MinHook-style hook already on the export (Cheeky's DLSS layer, measured 2026-11-21): its 5-byte
  // jmp rel32 -> relay (jmp [rip] -> its detour) and its trampoline (the 5 saved bytes, then back to target + 5). We
  // chain in front of it: only those 5 bytes change, the real prologue still runs (in its trampoline).
  if (uint8_t* mh = MakeFakeCreate()) {
    uint8_t* mhTramp = mh + 0x800;
    uint8_t* relay = mh + 0x880;
    memcpy(mhTramp, mh, 5);
    mhTramp[5] = 0xFF, mhTramp[6] = 0x25;
    memset(mhTramp + 7, 0, 4);
    uint8_t* back5 = mh + 5;
    memcpy(mhTramp + 11, &back5, 8);
    relay[0] = 0xFF, relay[1] = 0x25;
    memset(relay + 2, 0, 4);
    void* fd = reinterpret_cast<void*>(&ForeignDetour);
    memcpy(relay + 6, &fd, 8);
    g_foreignTramp = mhTramp;
    const int32_t relRelay = static_cast<int32_t>(relay - (mh + 5));
    mh[0] = 0xE9;
    memcpy(mh + 1, &relRelay, 4);
    FlushInstructionCache(GetCurrentProcess(), mh, 4096);
    const auto mhCreate = reinterpret_cast<CreateFn>(mh);
    {  // the "not hooked" line names who hooked it first: relay page, then the detour's module (this test program)
      char code[200], plain[200];
      DescribeCode(mh, code, sizeof code);
      DescribeCode(kCreate2124, plain, sizeof plain);
      const std::string c = code;
      Check(c.rfind("e9 ", 0) == 0 && c.find("-> jmp to private memory") != std::string::npos && c.find(".exe+0x") != std::string::npos &&
                std::string(plain) == "48 89 6c 24 18 56 57 41 56 48 83 ec",
            "R122 hook failure line: first bytes, the jump through the relay page into the hooking module");
      char none[200];
      DescribeCode(nullptr, none, sizeof none);
      Check(std::string(none) == "first bytes unreadable", "R122 hook failure line: an unreadable target");
    }
    uint8_t mhBytes[16];
    memcpy(mhBytes, mh, 16);
    g_foreignCalls = 0, g_createCalls = 0;
    DcsFeature(p, 604, 596, 1040, 1028);
    r = mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    const bool aloneOk = r == kNgxSuccess && g_foreignCalls == 1 && g_createCalls == 1 && g_seenHint == 3;
    NewGeneration();
    g_testQvfrLog = WriteQvfrLog(kQvfrText);
    g_testCreateTarget = mh;
    StartReportCapture();
    Tick(5, 0, false, false);
    const std::string mhLog = StopReportCapture();
    uint8_t* ourStub = dlssv::Rel32Dest(mh, mh);
    const bool shapeOk = g_createState.load() == 1 && mh[0] == 0xE9 && ourStub != relay &&
                         !(reinterpret_cast<uintptr_t>(ourStub) & 4095) && memcmp(mh + 5, mhBytes + 5, 11) == 0 &&
                         mhLog.find("chained in front of another program's hook") != std::string::npos;
    Check(aloneOk && shapeOk, "R122 behind a MinHook jump: only its 5 bytes redirected to our stub, the rest untouched");
    DcsFeature(p, 604, 596, 1040, 1028);
    h = nullptr;
    r = mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    Check(r == kNgxSuccess && h == &ctxDummy && g_seenHint == 5 && g_foreignHint == 5 && g_foreignCalls == 2 &&
              g_createCalls == 2,
          "R122 chained: our preset E set first, the other hook and the real prologue then run (both see E)");
    DcsFeature(p, 1176, 1164, 2028, 2004);
    r = mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    Check(r == kNgxSuccess && g_seenHint == 3 && g_foreignCalls == 3, "R122 chained: the focus keeps DCS's hint");
    {
      // regress-07: the other program writes its jump again over ours (MinHook re-enabling its hook): the worker's tick
      // chains in front of it again, on the same page, and says so; a tick with the chain in place changes nothing.
      mh[0] = 0xE9;
      memcpy(mh + 1, &relRelay, 4);
      FlushInstructionCache(GetCurrentProcess(), mh, 16);
      StartReportCapture();
      Tick(5, 0, false, false);
      Tick(5, 0, false, false);
      const std::string again = StopReportCapture();
      DcsFeature(p, 604, 596, 1040, 1028);
      r = mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
      size_t lines = 0;
      for (size_t at = again.find("chained in front of it again"); at != std::string::npos; at = again.find("chained in front of it again", at + 1)) ++lines;
      Check(dlssv::Rel32Dest(mh, mh) == ourStub && lines == 1 && r == kNgxSuccess && g_seenHint == 5 && g_foreignCalls == 4 &&
                g_createCalls == 4,
            "R122 chained (regress-07): the other program's jump written again is chained again on the same page, once, ours first");
      g_foreignCalls = 3, g_createCalls = 3;  // the counts the checks below expect
    }
    uint8_t chained[16];
    memcpy(chained, mh, 16);
    NewGeneration();
    g_testQvfrLog = WriteQvfrLog(kQvfrText);
    g_testCreateTarget = mh;
    StartReportCapture();
    Tick(13, 0, false, false);
    const std::string mhLog2 = StopReportCapture();
    DcsFeature(p, 604, 596, 1040, 1028);
    mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    Check(g_createState.load() == 1 && memcmp(chained, mh, 16) == 0 && g_seenHint == 13 && g_foreignCalls == 4 &&
              mhLog2.find("earlier payload's patch reused") != std::string::npos,
          "R122 chained, hot reload: the next payload takes up its chain (same bytes), not stacked");
    Stop();
    DcsFeature(p, 604, 596, 1040, 1028);
    mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    const bool stopOk = g_seenHint == 3 && g_foreignCalls == 5;
    memcpy(mh, kCreatePrologue, 5);  // the other program unhooks: writes its saved bytes back
    FlushInstructionCache(GetCurrentProcess(), mh, 16);
    DcsFeature(p, 604, 596, 1040, 1028);
    r = mhCreate(&ctxDummy, kFeatureSuperSampling, &p, &h);
    Check(stopOk && r == kNgxSuccess && g_seenHint == 3 && g_foreignCalls == 5 && g_createCalls == 6,
          "R122 chained: stop passes through the other hook; its unhook leaves the original code working");
    NewGeneration();
    g_testCreateTarget = mh;
    mh[0] = 0xE9;
    memcpy(mh + 1, &relRelay, 4);
    StartReportCapture();
    Tick(5, 0, false, false);  // no QVFR log needed: installing is what is checked
    const std::string fresh = StopReportCapture();
    Check(g_createState.load() == 1 && dlssv::Rel32Dest(mh, mh) != relay,
          "R122 chained: a fresh install after the other program re-hooked chains again");
    Check(dlssv::Rel32Dest(mh, mh) == ourStub && fresh.find("on an earlier payload's page") != std::string::npos,
          "R122 chained (regress-07): that install reuses the earlier payload's chain page (no new pages per reload)");
    NewGeneration();
  }

  // A foreign patch: nothing installed.
  uint8_t* foreign = MakeFakeCreate();
  if (foreign) {
    const uint8_t jmpFar[14] = {0xFF, 0x25, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    memcpy(foreign, jmpFar, 14);
    NewGeneration();
    g_testCreateTarget = foreign;
    Tick(5, 0, false, false);
    Check(g_createState.load() == -1 && memcmp(foreign, jmpFar, 14) == 0, "R122 a foreign patch on CreateFeature: not hooked, left alone");
  }
  uint8_t* odd = MakeFakeCreate();
  if (odd) {
    odd[0] = 0x48, odd[1] = 0x8b, odd[2] = 0x05;  // mov rax,[rip+...]: an unknown driver build's prologue
    uint8_t before[16];
    memcpy(before, odd, 16);
    NewGeneration();
    g_testCreateTarget = odd;
    Tick(5, 0, false, false);
    Check(g_createState.load() == -1 && memcmp(before, odd, 16) == 0, "R122 an unknown CreateFeature prologue: not hooked, code untouched");
  }
  NewGeneration();
}

void IgnoreDriver() {
  using namespace dlssv;
  uint8_t* fakeCreate = MakeFakeCreate();
  uint8_t* fakeGs = MakeFakeGetSetting();
  uint8_t* lateGs = MakeFakeGetSetting();
  if (!fakeCreate || !fakeGs || !lateGs) {
    QvSkip("R122 IgnoreDriverPreset: no executable memory\n");
    return;
  }
  const auto create = reinterpret_cast<CreateFn>(fakeCreate);
  const auto gs = reinterpret_cast<GetSettingFn>(fakeGs);
  int ctxDummy = 0;
  void* h = nullptr;
  FakeParam p;
  // NGX already up (DCS today): nothing installed, the code untouched, logged.
  NewGeneration();
  g_drsState = 1;
  g_drs.state = 1, g_drs.appPresetSet = true, g_drs.appPreset = 13;
  g_testGetSettingTarget = lateGs;
  g_testNgxUp = true;
  g_testCreateTarget = fakeCreate;
  g_testQvfrLog = WriteQvfrLog(kQvfrText);
  StartReportCapture();
  Tick(5, 0, true, false);
  const std::string late = StopReportCapture();
  Check(g_getSettingState.load() == -2 && memcmp(lateGs, kGetSettingPrologue, 15) == 0 &&
            late.find("IgnoreDriverPreset: not possible in this DCS session") != std::string::npos &&
            late.find("WARNING: the NVIDIA driver profile forces DLSS preset M") != std::string::npos,
        "R122 IgnoreDriverPreset after NGX started: nothing installed, logged, plus the one-time NVIDIA App warning");
  StartReportCapture();
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const std::string lateLine = StopReportCapture();
  Check(g_seenHint == 5 && lateLine.find("driver override: forces preset M, ACTIVE") != std::string::npos,
        "R122 log: the creation line says the driver override is active");
  Stop();

  // Before NGX: the filter is installed; only DLSS modules' reads of the preset setting are hidden.
  NewGeneration();
  g_drsState = 1;
  g_drs.state = 1, g_drs.appPresetSet = true, g_drs.appPreset = 13;
  g_testGetSettingTarget = fakeGs;
  g_testNgxUp = false;
  g_testCreateTarget = fakeCreate;
  g_testQvfrLog = WriteQvfrLog(kQvfrText);
  StartReportCapture();
  Tick(5, 0, true, false);
  const std::string early = StopReportCapture();
  Check(g_getSettingState.load() == 1 && fakeGs[0] == 0xFF && early.find("NvAPI_DRS_GetSetting filtered") != std::string::npos &&
            early.find("WARNING") == std::string::npos,
        "R122 IgnoreDriverPreset before NGX: the GetSetting filter is installed (no App warning)");
  g_gsCalls = 0;
  int r1 = gs(nullptr, nullptr, kDrsSrPreset, nullptr);  // caller: the test exe, not a DLSS module
  Check(r1 == 0 && g_gsCalls == 1 && g_hiddenReads.load() == 0, "R122 filter: a non-DLSS caller's preset read passes");
  g_testAnyCaller = true;  // from here every caller counts as the DLSS snippet
  int r2 = gs(nullptr, nullptr, kDrsSrOverride, nullptr);
  int r3 = gs(nullptr, nullptr, 0x10AFB768 /* SR mode */, nullptr);
  Check(r2 == 0 && r3 == 0 && g_gsCalls == 3 && g_gsLastId == 0x10AFB768, "R122 filter: other settings pass (latest-DLL override, mode)");
  int r4 = gs(nullptr, nullptr, kDrsSrPreset, nullptr);
  Check(r4 == kNvapiSettingNotFound && g_gsCalls == 3 && g_hiddenReads.load() == 1 && HiddenThisSession(),
        "R122 filter: DLSS's read of the preset setting returns NVAPI_SETTING_NOT_FOUND");
  // Then the creations: periphery E, focus = the driver's M made explicit.
  StartReportCapture();
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const unsigned pe = g_seenHint;
  DcsFeature(p, 1176, 1164, 2028, 2004);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const unsigned fo = g_seenHint;
  const std::string lines = StopReportCapture();
  Check(pe == 5 && fo == 13 && lines.find("preset M requested (the driver profile's preset, made explicit)") != std::string::npos &&
            lines.find("hidden from DLSS since NGX start") != std::string::npos,
        "R122 IgnoreDriverPreset: periphery E, focus keeps the driver's M (explicit hint), logged");
  // Key back to 0 in the same session: DLSS still knows no driver preset, so every feature gets M explicitly.
  Tick(0, 0, false, false);
  DcsFeature(p, 604, 596, 1040, 1028);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  const unsigned off0 = g_seenHint;
  int r5 = gs(nullptr, nullptr, kDrsSrPreset, nullptr);
  Check(off0 == 13 && r5 == 0, "R122 IgnoreDriverPreset then key 0: the driver's M restored explicitly, the filter passes");
  // A new payload generation keeps that knowledge (process environment).
  NewGeneration();
  PublishHiddenEnv();  // the pid-tagged value (an inherited or global "1" no longer counts)
  g_drsState = 1;
  g_drs.state = 1, g_drs.appPresetSet = true, g_drs.appPreset = 13;
  g_testCreateTarget = fakeCreate;
  Tick(0, 0, false, false);
  g_createState = 0;
  Tick(5, 0, false, false);  // installs (reuse); IgnoreDriverPreset now 0
  Tick(0, 0, false, false);
  DcsFeature(p, 1176, 1164, 2028, 2004);
  create(&ctxDummy, kFeatureSuperSampling, &p, &h);
  Check(g_seenHint == 13, "R122 hot reload after a hidden read: the next payload still restores the driver's M");
  Stop();
  Release(&g_getSetting);
  NewGeneration();
}

void Run() {
  Pure();
  Decisions();
  Hooks();
  IgnoreDriver();
}

}  // namespace r122test
