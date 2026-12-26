// NGX's parameter object and names; the detour of a function by its first bytes
// Part of dlss_views.h, included there in its place (inside its namespace); not a header of its own.

// ---- NGX / NvAPI constants (the DLSS SDK 310.9.16 headers and NvApiDriverSettings.h) ------------------------------
constexpr int kFeatureSuperSampling = 1;       // NVSDK_NGX_Feature_SuperSampling
constexpr int kNgxSuccess = 1;                 // NVSDK_NGX_Result_Success
constexpr uint32_t kNgxCreateAutoExposure = 64u;  // NVSDK_NGX_DLSS_Feature_Flags_AutoExposure ([DLSS] ForceAutoExposure)
constexpr int kNgxFeatureNotFound = static_cast<int>(0xBAD00004);  // NVSDK_NGX_Result_FAIL_FeatureNotFound (R132)
constexpr uint32_t kDrsSrPreset = 0x10E41DF3;  // NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION_ID (read by the snippet)
constexpr uint32_t kDrsSrOverride = 0x10E41E01;  // NGX_DLSS_SR_OVERRIDE_ID (the "latest DLL" swap, read by the core)
constexpr uint32_t kDrsPresetOff = 0, kDrsPresetDefault = 0x00fffffe, kDrsPresetLatest = 0x00ffffff;
constexpr int32_t kNvapiOk = 0, kNvapiSettingNotFound = -160;
// nvapi_QueryInterface ids (nvapi_interface.h)
constexpr uint32_t kQiInitialize = 0x0150e828, kQiCreateSession = 0x0694d52e, kQiLoadSettings = 0x375dbd6b,
                   kQiFindApplicationByName = 0xeee566b2, kQiGetSetting = 0x73bf8338, kQiGetBaseProfile = 0xda8466a0,
                   kQiDestroySession = 0xdad9cff8;
// NVDRS_SETTING_V1 / NVDRS_APPLICATION_V4 (nvapi.h R580 SDK): sizes, versions, offsets.
constexpr size_t kSettingSize = 12320, kSettingLocation = 4108, kSettingU32Current = 8220;
constexpr uint32_t kSettingVer = 0x13020;
constexpr size_t kAppSize = 20492;
constexpr uint32_t kAppVer = 0x4500c;
const char* const kHintKeys[6] = {"DLSS.Hint.Render.Preset.DLAA",        "DLSS.Hint.Render.Preset.Quality",
                                  "DLSS.Hint.Render.Preset.Balanced",    "DLSS.Hint.Render.Preset.Performance",
                                  "DLSS.Hint.Render.Preset.UltraPerformance", "DLSS.Hint.Render.Preset.UltraQuality"};
const wchar_t* const kNgxCore = L"_nvngx.dll";
const wchar_t* const kQvfrModule = L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll";

// NVSDK_NGX_Parameter's ABI (nvsdk_ngx_params.h): the same virtual declarations in the same order, so MSVC gives it
// the same vtable as the SDK's (DCS and the core are MSVC builds too). D3D11Res / D3D12Res stand for ID3D11Resource /
// ID3D12Resource (only pointers to them pass; the types matter only for telling the overloads apart).
struct D3D11Res;
struct D3D12Res;
struct NgxParam {
  virtual void Set(const char* name, unsigned long long v) = 0;
  virtual void Set(const char* name, float v) = 0;
  virtual void Set(const char* name, double v) = 0;
  virtual void Set(const char* name, unsigned int v) = 0;
  virtual void Set(const char* name, int v) = 0;
  virtual void Set(const char* name, D3D11Res* v) = 0;
  virtual void Set(const char* name, D3D12Res* v) = 0;
  virtual void Set(const char* name, void* v) = 0;
  virtual int Get(const char* name, unsigned long long* v) const = 0;
  virtual int Get(const char* name, float* v) const = 0;
  virtual int Get(const char* name, double* v) const = 0;
  virtual int Get(const char* name, unsigned int* v) const = 0;
  virtual int Get(const char* name, int* v) const = 0;
  virtual int Get(const char* name, D3D11Res** v) const = 0;
  virtual int Get(const char* name, D3D12Res** v) const = 0;
  virtual int Get(const char* name, void** v) const = 0;
  virtual void Reset() = 0;
};

using CreateFn = int(__cdecl*)(void* ctx, int feature, NgxParam* params, void** handle);
using GetSettingFn = int(__cdecl*)(void* session, void* profile, uint32_t id, void* setting);
using QueryFn = void*(__cdecl*)(uint32_t id);

// ---- presets ---------------------------------------------------------------------------------------------------
inline const char* PresetName(uint32_t v) {
  static const char* const n[] = {"default", "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                  "N",       "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
  if (v <= 26) return n[v];
  if (v == kDrsPresetDefault) return "default";
  if (v == kDrsPresetLatest) return "latest";
  return "?";
}
// The presets a key may ask for: the CNN presets A-F (A-D exist only in DCS's 310.2.1; 310.9 falls back to its default
// for them) and the transformers J-M. G-I and N-O are "do not use" in the SDK.
inline bool PresetAllowed(int v) { return (v >= 1 && v <= 6) || (v >= 10 && v <= 13); }
// An ini value: empty or "0" = 0 (off); one letter (either case) or the NGX number of an allowed preset; anything else
// -1 (not usable: treated as off and logged).
inline int ParsePreset(const wchar_t* s) {
  if (!s) return 0;
  while (*s == L' ' || *s == L'\t') ++s;
  size_t n = wcslen(s);
  while (n && (s[n - 1] == L' ' || s[n - 1] == L'\t' || s[n - 1] == L'\r' || s[n - 1] == L'\n')) --n;
  if (n == 0) return 0;
  if (n == 1 && ((s[0] >= L'A' && s[0] <= L'Z') || (s[0] >= L'a' && s[0] <= L'z'))) {
    const int v = (s[0] >= L'a' ? s[0] - L'a' : s[0] - L'A') + 1;
    return PresetAllowed(v) ? v : -1;
  }
  int v = 0;
  for (size_t i = 0; i < n; ++i) {
    if (s[i] < L'0' || s[i] > L'9' || i >= 3) return -1;
    v = v * 10 + (s[i] - L'0');
  }
  if (v == 0) return 0;
  return PresetAllowed(v) ? v : -1;
}

// ---- view classification by output size ---------------------------------------------------------------------------
struct Size {
  uint32_t w = 0, h = 0;
};
struct ViewSizes {
  Size periph, focus;        // the left eye's (both eyes' on most headsets)
  Size periphRight, focusRight;  // 0x0: as the left eye's
  Size PeriphRight() const { return periphRight.w ? periphRight : periph; }
  Size FocusRight() const { return focusRight.w ? focusRight : focus; }
};
enum Class { kUnknown = 0, kPeriph = 1, kFocus = 2 };
constexpr uint32_t kSizeTolerance = 2;
inline const char* ClassName(int c) { return c == kPeriph ? "periphery" : c == kFocus ? "focus" : "unknown view"; }
inline bool Near(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) <= kSizeTolerance; }
inline bool SizesUsable(const ViewSizes& s) {
  const auto ok = [](const Size& z) { return z.w >= 16 && z.h >= 16 && z.w <= 16384 && z.h <= 16384; };
  // Different is enough: the log says which is which, and a focus view can be the smaller one (a small focus at a high
  // periphery resolution, Pimax Play's Performance).
  const auto pair = [&](const Size& p, const Size& f) { return ok(p) && ok(f) && !(Near(p.w, f.w) && Near(p.h, f.h)); };
  return pair(s.periph, s.focus) && pair(s.PeriphRight(), s.FocusRight());
}
// DCS's own pixel density (its option VR.pixel_density): its DLSS makes Quad Views' size times it, cut to whole texels, then
// up to the next multiple of 4 (measured: eight sizes of two flights at 0.9).
inline Size AtDensity(const Size& z, double density) {
  const auto at = [&](uint32_t v) { return density == 1 ? v : (static_cast<uint32_t>(v * density + 1e-6) + 3) & ~3u; };
  return {at(z.w), at(z.h)};
}
inline ViewSizes AtDensity(const ViewSizes& s, double density) {
  return {AtDensity(s.periph, density), AtDensity(s.focus, density), AtDensity(s.periphRight, density), AtDensity(s.focusRight, density)};
}
// [DLSS] DcsPixelDensity: 1 for anything DCS's option cannot be.
inline double UsableDensity(double v) { return v >= 0.1 && v <= 10 ? v : 1; }
// VR.pixel_density in DCS's options.lua; 0: none, or not one plain number.
inline double ParseDcsDensity(const std::string& text) {
  static const std::string key = "[\"pixel_density\"]";
  size_t at = text.find(key);
  if (at == std::string::npos || text.find(key, at + 1) != std::string::npos) return 0;
  at = text.find_first_not_of(" \t", at + key.size());
  if (at == std::string::npos || text[at] != '=') return 0;
  at = text.find_first_not_of(" \t", at + 1);
  if (at == std::string::npos) return 0;
  double v = 0;
  const char* const end = text.data() + text.size();
  const auto [p, ec] = std::from_chars(text.data() + at, end, v);
  return ec == std::errc{} && (p == end || strchr(",} \t\r\n", *p)) && v >= 0.1 && v <= 10 ? v : 0;
}
// The density DCS started with. DCS started again by itself (its "Restart now" after a change in its options) reads the new
// options.lua, while DcsQvCull.ini has the one of the last Launch: options.lua as it was at the module's start goes first. `text`
// is asked once: a density changed later in the same session is the next start's.
struct StartDensity {
  double at = -1;
  template <class Text>
  double Get(double ini, Text&& text) {
    if (at < 0) at = ParseDcsDensity(text());
    return at > 0 ? at : ini;
  }
};
inline Class Classify(uint32_t outW, uint32_t outH, const ViewSizes& s) {
  if (!SizesUsable(s) || !outW || !outH) return kUnknown;
  const auto is = [&](const Size& z) { return Near(outW, z.w) && Near(outH, z.h); };
  const bool p = is(s.periph) || is(s.PeriphRight());
  const bool f = is(s.focus) || is(s.FocusRight());
  if (p == f) return kUnknown;
  return p ? kPeriph : kFocus;
}
// The last "Recommended peripheral resolution: WxH" and "Recommended focus resolution: WxH" of QVFR's log text, each with
// the right eye's size when its line has one.
inline bool ParseQvfrLog(const std::string& t, ViewSizes* out) {
  const auto last = [&](const char* key, Size* z, Size* right) {
    const size_t at = t.rfind(key);
    if (at == std::string::npos) return false;
    unsigned w = 0, h = 0;
    if (sscanf_s(t.c_str() + at + strlen(key), "%ux%u", &w, &h) != 2) return false;
    z->w = w, z->h = h;
    const size_t eye = t.find(", right eye ", at);
    if (eye != std::string::npos && eye < t.find('\n', at)) {
      if (sscanf_s(t.c_str() + eye, ", right eye %ux%u", &w, &h) != 2 || !w || !h) return false;
      right->w = w, right->h = h;
    }
    return true;
  };
  ViewSizes v;
  if (!last("Recommended peripheral resolution: ", &v.periph, &v.periphRight) ||
      !last("Recommended focus resolution: ", &v.focus, &v.focusRight))
    return false;
  if (!SizesUsable(v)) return false;
  *out = v;
  return true;
}

// ---- prologue length decoder -----------------------------------------------------------------------------------------
// Accepts only the position-independent instructions compilers put in x64 prologues: push r64, mov/lea/alu r <-> r/m
// (no RIP-relative or absolute operand), sub/add/and r/m, imm, movups/movaps xmm <-> r/m. Anything else is 0 (rejected).
inline size_t ModrmLen(const uint8_t* p) {
  const uint8_t m = p[0], mod = m >> 6, rm = m & 7;
  if (mod == 3) return 1;
  size_t n = 1;
  if (rm == 4) {
    n = 2;
    if (mod == 0 && (p[1] & 7) == 5) return 0;  // SIB without base: disp32 absolute
  } else if (mod == 0 && rm == 5) {
    return 0;  // RIP-relative: would need relocation
  }
  if (mod == 1) n += 1;
  else if (mod == 2) n += 4;
  return n;
}
inline size_t InsnLen(const uint8_t* p) {
  size_t i = 0;
  if ((p[0] & 0xF0) == 0x40) i = 1;  // REX
  const uint8_t op = p[i];
  if (op >= 0x50 && op <= 0x57) return i + 1;  // push r64
  switch (op) {
    case 0x89: case 0x8B: case 0x8D: case 0x01: case 0x03: case 0x29: case 0x2B: case 0x31: case 0x33: case 0x85:
    case 0x39: case 0x3B: {
      const size_t m = ModrmLen(p + i + 1);
      return m ? i + 1 + m : 0;
    }
    case 0x83: {
      const size_t m = ModrmLen(p + i + 1);
      return m ? i + 1 + m + 1 : 0;
    }
    case 0x81: {
      const size_t m = ModrmLen(p + i + 1);
      return m ? i + 1 + m + 4 : 0;
    }
    case 0x0F: {
      const uint8_t o2 = p[i + 1];
      if (o2 != 0x10 && o2 != 0x11 && o2 != 0x28 && o2 != 0x29) return 0;
      const size_t m = ModrmLen(p + i + 2);
      return m ? i + 2 + m : 0;
    }
    default:
      return 0;
  }
}
constexpr size_t kPatchLen = 14, kMaxCopy = 32;
// Whole instructions covering at least kPatchLen bytes (at most kMaxCopy), or 0.
inline size_t PrologueLen(const uint8_t* p) {
  size_t n = 0;
  while (n < kPatchLen) {
    const size_t l = InsnLen(p + n);
    if (!l) return 0;
    n += l;
  }
  return n <= kMaxCopy ? n : 0;
}

// ---- persistent inline detour --------------------------------------------------------------------------------------
// Code page (execute-read): +0 the stub, jmp [rip -> data page +0]; +16 the trampoline, the original n bytes then
// jmp [rip+0] back to target + n. Data page (read-write): +0 the hook pointer (the slot), +8 magic and n, +16 the
// original bytes. The target's first n bytes become jmp [rip+0] -> code page, padded with int3. Never freed: a later
// payload finds it again from the patched bytes and repoints the slot.
constexpr size_t kPage = 4096;
constexpr uint32_t kMagic = 0x32325152;  // "RQ22"
struct Detour {
  const char* name = "";
  void** slot = nullptr;
  void* tramp = nullptr;
  uint8_t* target = nullptr;  // the patched function (CheckChained)
};

bool SafeRead(const void* p, void* out, size_t n) {
  __try {
    memcpy(out, p, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// ---- chained detour (behind another program's 5-byte jump) -----------------------------------------------------------
// MinHook / Detours hooks begin the target with jmp rel32 (E9) and return to target + 5 from their trampoline, so only
// those 5 bytes may change: they are pointed at our stub, on pages within +-2 GB, and our trampoline is
// jmp [rip+0] -> the other hook's destination (decoded from the jump as found). Call order: DCS -> ours -> theirs ->
// the original. Measured 2026-11-21: Cheeky's DLSS layer MinHooks NVSDK_NGX_D3D11_CreateFeature about 40 s before
// DcsQvCull starts. If the other program unhooks (writes its 5 saved bytes back), ours is gone too: harmless.
// Same page layout as below; the data page header carries kMagicChain and n = 5, the saved bytes are the jump as found.
constexpr uint32_t kMagicChain = 0x33325152;  // "RQ23"
// Two pages (code + data) whose every byte is within rel32 reach of `from` (the end of the jump), or nullptr.
inline uint8_t* AllocNear(const uint8_t* from) {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  const uintptr_t gran = si.dwAllocationGranularity, size = 2 * kPage, reach = 0x7FF00000;
  const uintptr_t f = reinterpret_cast<uintptr_t>(from);
  const uintptr_t minA = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
  const uintptr_t maxA = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
  const uintptr_t lo = (f > reach + minA ? f - reach : minA + gran - 1) / gran * gran;
  const uintptr_t hi = f + reach - size < maxA ? f + reach - size : maxA - size;
  auto tryAt = [&](uintptr_t a) -> uint8_t* {
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(reinterpret_cast<void*>(a), &m, sizeof(m)) || m.State != MEM_FREE ||
        reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize < a + size)
      return nullptr;
    return static_cast<uint8_t*>(
        VirtualAlloc(reinterpret_cast<void*>(a), size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  };
  for (uintptr_t a = f / gran * gran; a >= lo && a >= gran; a -= gran)  // below first (MinHook's order)
    if (uint8_t* p = tryAt(a)) return p;
  for (uintptr_t a = (f + gran - 1) / gran * gran; a <= hi; a += gran)
    if (uint8_t* p = tryAt(a)) return p;
  return nullptr;
}
inline uint8_t* Rel32Dest(const uint8_t* at, const uint8_t* jmp5) {
  int32_t rel = 0;
  memcpy(&rel, jmp5 + 1, 4);
  return const_cast<uint8_t*>(at) + 5 + rel;
}
int CheckChained(Detour* d);
// regress-07: the chain page of a target, kept in the process environment (DCSQVCULL_CHAIN_<target address>) so that
// a later payload finds it again even when another program's jump replaced our chain in between (a hot reload: without
// it every payload start in that state took a new pair of pages).
inline void ChainPageName(const uint8_t* target, wchar_t* name, size_t n) {
  swprintf_s(name, n, L"DCSQVCULL_CHAIN_%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(target)));
}
inline void RememberChainPage(const uint8_t* target, const uint8_t* page) {
  wchar_t name[48], value[24];
  ChainPageName(target, name, 48);
  swprintf_s(value, L"%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(page)));
  SetEnvironmentVariableW(name, value);
}
inline uint8_t* PriorChainPage(const uint8_t* target) {
  wchar_t name[48], value[24] = {};
  ChainPageName(target, name, 48);
  const DWORD n = GetEnvironmentVariableW(name, value, 24);
  if (!n || n >= 24) return nullptr;
  auto* page = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(wcstoull(value, nullptr, 16)));
  uint8_t stub[6] = {};
  uint32_t hdr[2] = {};
  const int32_t wantRel = static_cast<int32_t>(kPage - 6);
  MEMORY_BASIC_INFORMATION m{};
  if (!page || (reinterpret_cast<uintptr_t>(page) & (kPage - 1)) || !VirtualQuery(page, &m, sizeof m) || m.State != MEM_COMMIT ||
      !SafeRead(page, stub, 6) || stub[0] != 0xFF || stub[1] != 0x25 || memcmp(stub + 2, &wantRel, 4) != 0 ||
      !SafeRead(page + kPage + 8, hdr, 8) || hdr[0] != kMagicChain || hdr[1] != 5)
    return nullptr;
  return page;
}

// Target begins with E9 (cur: its first bytes). Result as InstallDetour (2 reuse, 3 chained now, 4 chained again on
// the page an earlier payload had chained it on).
int InstallChained(uint8_t* target, const uint8_t* cur, void* hook, Detour* d, bool reuseOnly) {
  uint8_t* dest = Rel32Dest(target, cur);
  uint8_t stub[6] = {}, tr[14] = {}, orig[5] = {};
  uint32_t hdr[2] = {};
  const int32_t wantRel = static_cast<int32_t>(kPage - 6);
  const bool looksOurs = !(reinterpret_cast<uintptr_t>(dest) & (kPage - 1)) && SafeRead(dest, stub, 6) &&
                         stub[0] == 0xFF && stub[1] == 0x25 && memcmp(stub + 2, &wantRel, 4) == 0 &&
                         SafeRead(dest + kPage + 8, hdr, 8) && hdr[0] == kMagicChain;
  if (looksOurs) {  // an earlier payload's chain: its trampoline must lead to the jump it saved
    uint8_t* back = nullptr;
    if (hdr[1] != 5 || !SafeRead(dest + kPage + 16, orig, 5) || !SafeRead(dest + 16, tr, 14) || orig[0] != 0xE9 ||
        tr[0] != 0xFF || tr[1] != 0x25 || tr[2] || tr[3] || tr[4] || tr[5])
      return -3;
    memcpy(&back, tr + 6, 8);
    if (back != Rel32Dest(target, orig)) return -3;
    d->slot = reinterpret_cast<void**>(dest + kPage);
    d->tramp = dest + 16;
    d->target = target;
    InterlockedExchangePointer(d->slot, hook);
    return 2;
  }
  if (reuseOnly) return -6;
  if (uint8_t* prior = PriorChainPage(target)) {
    Detour again = *d;
    again.slot = reinterpret_cast<void**>(prior + kPage);
    again.tramp = prior + 16;
    again.target = target;
    if (CheckChained(&again) >= 0) {
      d->slot = again.slot, d->tramp = again.tramp, d->target = target;
      InterlockedExchangePointer(d->slot, hook);
      return 4;
    }
  }
  uint8_t* page = AllocNear(target + 5);
  if (!page) return -4;
  memset(page, 0xCC, kPage);
  page[0] = 0xFF, page[1] = 0x25;
  memcpy(page + 2, &wantRel, 4);
  uint8_t* t = page + 16;
  t[0] = 0xFF, t[1] = 0x25;
  memset(t + 2, 0, 4);
  memcpy(t + 6, &dest, 8);
  void** slot = reinterpret_cast<void**>(page + kPage);
  *slot = t;
  const uint32_t h[2] = {kMagicChain, 5};
  memcpy(page + kPage + 8, h, 8);
  memcpy(page + kPage + 16, cur, 5);
  DWORD old;
  if (!VirtualProtect(page, kPage, PAGE_EXECUTE_READ, &old)) {
    VirtualFree(page, 0, MEM_RELEASE);
    return -4;
  }
  FlushInstructionCache(GetCurrentProcess(), page, kPage);
  uint8_t patch[5] = {0xE9};
  const int64_t rel = reinterpret_cast<intptr_t>(page) - reinterpret_cast<intptr_t>(target + 5);
  const int32_t rel32 = static_cast<int32_t>(rel);
  memcpy(patch + 1, &rel32, 4);
  const qvpatch::Site site{target, patch, 5};
  if (rel != rel32 || !qvpatch::WriteSuspended(&site, 1, 20)) {
    VirtualFree(page, 0, MEM_RELEASE);  // the target was not written: nobody can reach the page
    return -5;
  }
  d->slot = slot;
  d->tramp = t;
  d->target = target;
  RememberChainPage(target, page);
  InterlockedExchangePointer(d->slot, hook);
  return 3;
}

// regress-07: the other program can write its jump at the target again after we chained in front of it (MinHook writes
// the 5 bytes again whenever its hook is re-enabled), and then our hook no longer runs. The worker checks it: 0 the
// target still jumps to our chain page; 1 it jumped somewhere else and is chained again, on the SAME page (no new
// allocation per re-chain, and a later payload's reuse check above still finds the page consistent: its trampoline and
// its saved jump are both the new ones); -1 not a chained detour (nothing to check); -2 the target no longer starts
// with a jump (the other program unhooked: ours went with it, as documented above); -3 / -4 the re-chain could not be
// written (out of reach, or no clear moment). The trampoline and the target are written in one suspended write.
int CheckChained(Detour* d) {
  uint8_t* target = d->target;
  if (!target || !d->slot) return -1;
  uint8_t* page = reinterpret_cast<uint8_t*>(d->slot) - kPage;
  uint32_t hdr[2] = {};
  if (!SafeRead(page + kPage + 8, hdr, 8) || hdr[0] != kMagicChain) return -1;
  uint8_t cur[5] = {};
  if (!SafeRead(target, cur, 5)) return -1;
  if (cur[0] == 0xE9 && Rel32Dest(target, cur) == page) return 0;
  if (cur[0] != 0xE9) return -2;
  uint8_t* dest = Rel32Dest(target, cur);
  if (dest == page + 16) return -2;  // never chain to ourselves
  uint8_t tr[14] = {0xFF, 0x25, 0, 0, 0, 0};
  memcpy(tr + 6, &dest, 8);
  uint8_t patch[5] = {0xE9};
  const int64_t rel = reinterpret_cast<intptr_t>(page) - reinterpret_cast<intptr_t>(target + 5);
  const int32_t rel32 = static_cast<int32_t>(rel);
  if (rel != rel32) return -3;
  memcpy(patch + 1, &rel32, 4);
  const qvpatch::Site sites[2] = {{page + 16, tr, sizeof tr}, {target, patch, sizeof patch}};
  if (!qvpatch::WriteSuspended(sites, 2, 20)) return -4;
  memcpy(page + kPage + 16, cur, 5);  // the jump now chained to (the data page is read-write)
  return 1;
}

// Result: 1 = patched now, 2 = an earlier payload's patch reused, 3 = chained now behind another program's jump, 4 =
// chained again on an earlier payload's chain page,
// < 0 = nothing installed (-1 unreadable, -2 prologue not accepted, -3 a foreign patch, -4 no memory, -5 the write
// failed, -6 reuseOnly and no earlier patch of ours). reuseOnly: only an earlier payload's patch may be taken up.
int InstallDetour(uint8_t* target, void* hook, Detour* d, bool reuseOnly = false) {
  uint8_t cur[kMaxCopy] = {};
  if (!target || !SafeRead(target, cur, sizeof(cur))) return -1;
  if (cur[0] == 0xE9) return InstallChained(target, cur, hook, d, reuseOnly);
  if (cur[0] == 0xFF && cur[1] == 0x25 && !cur[2] && !cur[3] && !cur[4] && !cur[5]) {
    uint8_t* page = nullptr;
    memcpy(&page, cur + 6, 8);
    // R126 (DCS Control's review of the DRS filter): the slot is written with one atomic exchange; a page that is not
    // page-aligned (every VirtualAlloc result is) is not ours.
    if (reinterpret_cast<uintptr_t>(page) & (kPage - 1)) return -3;
    uint8_t stub[6] = {};
    uint32_t hdr[2] = {};
    uint8_t orig[kMaxCopy] = {}, tr[kMaxCopy + 14] = {};
    const int32_t wantRel = static_cast<int32_t>(kPage - 6);
    if (!page || !SafeRead(page, stub, 6) || !SafeRead(page + kPage + 8, hdr, 8) || stub[0] != 0xFF ||
        stub[1] != 0x25 || memcmp(stub + 2, &wantRel, 4) != 0 || hdr[0] != kMagic || hdr[1] < kPatchLen ||
        hdr[1] > kMaxCopy)
      return -3;
    const size_t n = hdr[1];
    uint8_t* back = nullptr;
    if (!SafeRead(page + kPage + 16, orig, n) || !SafeRead(page + 16, tr, n + 14) || memcmp(tr, orig, n) != 0 ||
        tr[n] != 0xFF || tr[n + 1] != 0x25)
      return -3;
    memcpy(&back, tr + n + 6, 8);
    if (back != target + n) return -3;
    d->slot = reinterpret_cast<void**>(page + kPage);
    d->tramp = page + 16;
    InterlockedExchangePointer(d->slot, hook);
    return 2;
  }
  if (reuseOnly) return -6;
  const size_t n = PrologueLen(cur);
  if (!n) return -2;
  auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!page) return -4;
  memset(page, 0xCC, kPage);
  const int32_t rel = static_cast<int32_t>(kPage - 6);
  page[0] = 0xFF, page[1] = 0x25;
  memcpy(page + 2, &rel, 4);
  uint8_t* tr = page + 16;
  memcpy(tr, cur, n);
  tr[n] = 0xFF, tr[n + 1] = 0x25;
  memset(tr + n + 2, 0, 4);
  uint8_t* back = target + n;
  memcpy(tr + n + 6, &back, 8);
  void** slot = reinterpret_cast<void**>(page + kPage);
  *slot = tr;  // pass-through until the hook is set below
  const uint32_t hdr[2] = {kMagic, static_cast<uint32_t>(n)};
  memcpy(page + kPage + 8, hdr, 8);
  memcpy(page + kPage + 16, cur, n);
  DWORD old;
  if (!VirtualProtect(page, kPage, PAGE_EXECUTE_READ, &old)) {
    VirtualFree(page, 0, MEM_RELEASE);
    return -4;
  }
  FlushInstructionCache(GetCurrentProcess(), page, kPage);
  uint8_t patch[kMaxCopy];
  memset(patch, 0xCC, sizeof(patch));
  patch[0] = 0xFF, patch[1] = 0x25;
  memset(patch + 2, 0, 4);
  memcpy(patch + 6, &page, 8);
  const qvpatch::Site site{target, patch, n};
  if (!qvpatch::WriteSuspended(&site, 1, 20)) {
    VirtualFree(page, 0, MEM_RELEASE);  // the target was not written: nobody can reach the page
    return -5;
  }
  d->slot = slot;
  d->tramp = tr;
  InterlockedExchangePointer(d->slot, hook);
  return 1;
}
inline const char* DetourError(int r) {
  switch (r) {
    case -1: return "its code is not readable";
    case -2: return "its prologue is not one this build knows how to relocate (another driver version?)";
    case -3: return "it carries a patch that is not ours";
    case -4: return "no memory for the stub";
    case -5: return "the patch could not be written safely";
    case -6: return "no earlier patch of ours to take up";
    default: return "?";
  }
}
// For a "not hooked" line: the target's first 12 bytes and, when they start with a jump (another program hooked it
// first: MinHook's E9 rel32, an FF 25 absolute jump, mov rax/r11 + jmp), where the jump leads, followed through up to
// two relay pages: "48 89 ..." or "E9 .. .. -> jmp to private memory -> jmp to Cheeky.dll+0x1a2b0". Reads through
// SafeRead, so an unreadable address is reported.
inline bool ReadCode(const void* at, uint8_t* out, size_t n) { return SafeRead(at, out, n); }
inline const uint8_t* JumpTarget(const uint8_t* at) {
  uint8_t b[14];
  if (!ReadCode(at, b, sizeof b)) return nullptr;
  int32_t rel = 0;
  uint64_t abs = 0;
  if (b[0] == 0xE9) { memcpy(&rel, b + 1, 4); return at + 5 + rel; }
  if (b[0] == 0xEB) return at + 2 + static_cast<int8_t>(b[1]);
  if (b[0] == 0xFF && b[1] == 0x25) {
    memcpy(&rel, b + 2, 4);
    return ReadCode(at + 6 + rel, reinterpret_cast<uint8_t*>(&abs), 8) ? reinterpret_cast<const uint8_t*>(abs) : nullptr;
  }
  if (b[0] == 0x48 && b[1] == 0xB8 && b[10] == 0xFF && b[11] == 0xE0) { memcpy(&abs, b + 2, 8); return reinterpret_cast<const uint8_t*>(abs); }
  if (b[0] == 0x49 && b[1] == 0xBB && b[10] == 0x41 && b[11] == 0xFF && b[12] == 0xE3) { memcpy(&abs, b + 2, 8); return reinterpret_cast<const uint8_t*>(abs); }
  return nullptr;
}
inline size_t AppendCode(char* out, size_t cap, size_t len, const char* fmt, ...) {
  if (len + 1 >= cap) return len;
  va_list a;
  va_start(a, fmt);
  const int w = vsnprintf(out + len, cap - len, fmt, a);
  va_end(a);
  return w < 0 ? len : (std::min)(cap - 1, len + static_cast<size_t>(w));
}
inline void DescribeCode(const uint8_t* target, char* out, size_t cap) {
  if (!out || !cap) return;
  out[0] = 0;
  uint8_t b[12];
  if (!target || !ReadCode(target, b, sizeof b)) { snprintf(out, cap, "first bytes unreadable"); return; }
  size_t len = 0;
  for (size_t i = 0; i < sizeof b && len + 4 < cap; ++i) len = AppendCode(out, cap, len, i ? " %02x" : "%02x", b[i]);
  const uint8_t* at = target;
  for (int hop = 0; hop < 3 && len + 8 < cap; ++hop) {
    const uint8_t* to = JumpTarget(at);
    if (!to) break;
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH] = {};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(to), &m) &&
        m && GetModuleFileNameW(m, path, MAX_PATH)) {
      const wchar_t* name = wcsrchr(path, L'\\');
      len = AppendCode(out, cap, len, " -> jmp to %ls+0x%llx", name ? name + 1 : path,
                      static_cast<unsigned long long>(to - reinterpret_cast<const uint8_t*>(m)));
      break;  // in a module: the program that hooked it
    }
    len = AppendCode(out, cap, len, " -> jmp to private memory (a hook's relay page)");
    at = to;
  }
}
// Pass-through (the hook pointer back to the trampoline); the patch and pages stay for the next payload.
inline void Release(Detour* d) {
  if (d->slot && d->tramp) InterlockedExchangePointer(d->slot, d->tramp);
}
