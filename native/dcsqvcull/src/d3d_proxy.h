// R146: DCS's D3D11 objects behind a device proxy (ReShade, Special K, a debug layer). GitHub NIGos/dcs-control#8.
//
// A proxy such as ReShade (dxgi.dll / d3d11.dll in DCS's bin, or any name: it inline-hooks d3d11's
// D3D11CreateDevice* exports) hands DCS a wrapper device and a wrapper immediate context. Their tables are C++
// class vtables in the proxy's image (read-only data, shared by every context the proxy wraps, never rewritten),
// and each method forwards to the real d3d11 object after the proxy's own tracking (ReShade's add-on events:
// render-target / depth-stencil binds, draws, clears). The proxy's own work (ReShade's effects at Present, its
// overlay, its add-ons) runs on the real context underneath, where hooks on the wrapper's table see nothing.
// D3D11 child objects (shaders, resources) are not wrapped: their GetDevice reports the real device.
//
// What follows from it in this payload (docs/research/R146_reshade_compat.md):
//  - Every context-table hook patches the table of the context it is handed, i.e. the wrapper's: calls go DCS ->
//    our hook -> wrapper -> d3d11, so the proxy still sees every call we forward. Nothing bypasses it to d3d11's
//    own table.
//  - The split filter skips Set* calls whose arguments equal its shadow of DCS's context. Calls the proxy makes on
//    the real context (its state block around effects and overlay, an add-on that binds state mid-frame) never
//    reach the shadow; a skip after an incomplete restore leaves the proxy's state bound for DCS's draws. It is not
//    installed under a proxy ([D3D] ProxyGuard=1, the default; 0 hooks the wrapper's table as before).
//  - Shadow instancing finds CEffect's device (the wrapper) and its shaders' device (the real one). Under ReShade without
//    add-ons (BehindReShade) it takes the wrapper, as DCS does, for itself and batching; the recorders make their
//    contexts and lists on the real device and execute them on its immediate context, so that no hook of ours in the
//    wrapper's class table, which every context it wraps shares, runs on a worker. ReShade's effects run at Present and
//    see the same picture. An add-on may count or replace each draw: with one loaded, and under any other proxy, the
//    device is refused and those parts stay off, but for VREM (kVrem). The tone-map toggle points take d3d11's own
//    entries only (fixation_depth.h InD3d11), PerceptionOnly's context check needs d3d11's IUnknown entries
//    (perception_device.h): under a wrapper those stay off, as before R146.
//  - Writes into a read-only wrapper table (protect / write / restore) are serialised (d3dstate.h).
//
// Detection: the IUnknown and GetDevice entries (slots 0..3) of an object's table. d3d11 keeps a context's table
// in the context object, but these four entries point into the system d3d11.dll; a wrapper's point into its own
// image. The system d3d11.dll is named by its full path: a proxy may itself be loaded as bin\d3d11.dll.
// ReShade: its image exports ReShadeRegisterAddon (ReShade 5.0+; checked on ReShade 6.8.0's ReShade64.dll).
// One log line per session ("d3d proxy: ..."), whichever feature finds the wrapper first.
// Included once from main.cpp (main/features.inc) after d3dstate.h and the globals it uses (Log, g_cfg).
#pragma once
#include <psapi.h>  // K32EnumProcessModules (kernel32: no import library needed)
#include <algorithm>

namespace d3dproxy {

enum Kind { kUnknown = 0, kD3d11 = 1, kProxy = 2 };

struct Verdict {
  int kind = kUnknown;
  bool reshade = false;      // the owner exports ReShade's add-on API
  HMODULE owner = nullptr;   // the wrapper's module (kProxy; null when its code is in no module)
  std::wstring module;       // its path
  std::string version;       // its file version "a.b.c.d" (empty when it has none)
};

// Tests: this path counts as the system d3d11.dll (empty = GetSystemDirectory\d3d11.dll).
std::wstring g_testSystemD3d11;
// Tests: the test image is both the payload and the fake wrapper, so its entries are not skipped as ours.
bool g_testNoPayloadSkip = false;

inline HMODULE OwnerOf(const void* p) {
  HMODULE m = nullptr;
  if (!p || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(p), &m))
    return nullptr;
  return m;
}

inline std::wstring PathOf(HMODULE m) {
  wchar_t path[MAX_PATH * 2] = {};
  const DWORD n = m ? GetModuleFileNameW(m, path, MAX_PATH * 2) : 0;
  return n && n < MAX_PATH * 2 ? std::wstring(path, n) : std::wstring();
}

inline std::wstring SystemD3d11Path() {
  if (!g_testSystemD3d11.empty()) return g_testSystemD3d11;
  wchar_t sys[MAX_PATH] = {};
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  return n && n < MAX_PATH ? std::wstring(sys, n) + L"\\d3d11.dll" : std::wstring();
}

inline bool IsSystemD3d11(HMODULE m) {
  if (!m) return false;
  const std::wstring p = PathOf(m), s = SystemD3d11Path();
  return !p.empty() && !s.empty() && _wcsicmp(p.c_str(), s.c_str()) == 0;
}

inline bool ExportsReShadeApi(HMODULE m) {
  return m && (GetProcAddress(m, "ReShadeRegisterAddon") != nullptr || GetProcAddress(m, "ReShadeRegisterEvent") != nullptr);
}

// File version from the module's own version resource (no version.dll).
inline std::string ModuleVersion(HMODULE m) {
  if (!m) return std::string();
  HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16));  // VS_VERSION_INFO, RT_VERSION
  HGLOBAL g = r ? LoadResource(m, r) : nullptr;
  const auto* p = g ? static_cast<const uint8_t*>(LockResource(g)) : nullptr;
  const DWORD size = r ? SizeofResource(m, r) : 0;
  if (!p || size < sizeof(VS_FIXEDFILEINFO)) return std::string();
  for (DWORD at = 0; at + sizeof(VS_FIXEDFILEINFO) <= size; at += 4) {
    VS_FIXEDFILEINFO fi;
    memcpy(&fi, p + at, sizeof(fi));
    if (fi.dwSignature != 0xFEEF04BD) continue;
    char b[64];
    snprintf(b, sizeof(b), "%u.%u.%u.%u", HIWORD(fi.dwFileVersionMS), LOWORD(fi.dwFileVersionMS),
             HIWORD(fi.dwFileVersionLS), LOWORD(fi.dwFileVersionLS));
    return b;
  }
  return std::string();
}

// Slots 0..3 (QueryInterface, AddRef, Release, GetDevice) of obj's table; false when unreadable.
inline bool ReadHead(const void* obj, void* out[4]) {
  __try {
    if (!obj || (reinterpret_cast<uintptr_t>(obj) & 7)) return false;
    void* const* vt = *static_cast<void* const* const*>(obj);
    if (!vt || (reinterpret_cast<uintptr_t>(vt) & 7)) return false;
    for (int i = 0; i < 4; ++i) out[i] = vt[i];
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// A D3D11 device or context (any COM object whose slots 0..3 are IUnknown + GetDevice / d3d11's own).
// Entries of this payload are ignored (none of its hooks sits in these slots; a stale one would not say "proxy").
inline Verdict Classify(const void* obj) {
  Verdict v;
  void* head[4] = {};
  if (!ReadHead(obj, head)) return v;
  int own = 0;
  for (int i = 0; i < 4; ++i) {
    if (!g_testNoPayloadSkip && d3ds::InPayload(head[i])) continue;
    const HMODULE m = OwnerOf(head[i]);
    if (IsSystemD3d11(m)) {
      ++own;
      continue;
    }
    v.kind = kProxy;
    v.owner = m;
    v.module = m ? PathOf(m) : std::wstring(L"(code in no module)");
    v.reshade = ExportsReShadeApi(m);
    v.version = ModuleVersion(m);
    return v;
  }
  v.kind = own ? kD3d11 : kUnknown;
  return v;
}

// ---- session state and the one log line ----
std::atomic<int> g_seen{kUnknown};  // the first verdict a feature reported (kProxy latches)
std::mutex g_lineMutex;
std::string g_line;                 // the logged line (tests)
std::wstring g_seenModule;          // #61: the wrapper's module of the first kProxy verdict (under g_lineMutex)

inline bool GuardOn() { return g_cfg.proxyGuard; }

// Logs the wrapper once per session. noun: "context" / "device"; who: the feature that found it; action: what
// that feature does about it.
inline void Report(const Verdict& v, const void* obj, const char* noun, const char* who, const char* action) {
  if (v.kind != kProxy) {
    int none = kUnknown;
    if (v.kind == kD3d11) g_seen.compare_exchange_strong(none, kD3d11);
    return;
  }
  {
    std::lock_guard<std::mutex> lock(g_lineMutex);
    if (g_seenModule.empty()) g_seenModule = v.module;
  }
  if (g_seen.exchange(kProxy) == kProxy) return;
  std::string api;
  if (v.reshade) api = v.version.empty() ? " (ReShade add-on API)" : " (ReShade add-on API, version " + v.version + ")";
  else if (!v.version.empty()) api = " (version " + v.version + ")";
  char line[1024];
  qvlog::Format(line, sizeof(line),
                "d3d proxy: DCS's D3D11 %s %p is wrapped by %ls%s, found by %s; %s. The tone-map toggle points take "
                "d3d11's own entries only",
                noun, obj, v.module.c_str(), api.c_str(), who, action);
  {
    std::lock_guard<std::mutex> lock(g_lineMutex);
    g_line = line;
  }
  Log("%s", line);
}

// Split filter, before it hooks DCS's context table: true = leave it stock (a wrapper and [D3D] ProxyGuard=1).
inline bool RefuseSplitFilter(const void* ctx) {
  const Verdict v = Classify(ctx);
  const bool refuse = v.kind == kProxy && GuardOn();
  Report(v, ctx, "context", "the split filter",
         refuse ? "split filter left stock ([D3D] ProxyGuard=1)"
                : "split filter hooks the wrapper's table ([D3D] ProxyGuard=0)");
  return refuse;
}

// Whether wrapper forwards to real: a value stored through the one is read back through the other.
inline bool SameDevice(ID3D11Device* wrapper, ID3D11Device* real) {
  // {6B1E0C52-93D7-4F0E-A2C4-3D5F7B8E9A10}
  static const GUID kMark = {0x6b1e0c52, 0x93d7, 0x4f0e, {0xa2, 0xc4, 0x3d, 0x5f, 0x7b, 0x8e, 0x9a, 0x10}};
  void* const mark = wrapper;
  void* read = nullptr;
  UINT size = sizeof(read);
  if (FAILED(wrapper->SetPrivateData(kMark, sizeof(mark), &mark))) return false;
  const bool same = SUCCEEDED(real->GetPrivateData(kMark, &size, &read)) && size == sizeof(read) && read == mark;
  wrapper->SetPrivateData(kMark, 0, nullptr);
  return same;
}

// A module named as ReShade's add-ons are (it loads *.addon and *.addon64 only). Its built-in ones only read.
inline bool IsReShadeAddon(const std::wstring& path) {
  const size_t dot = path.find_last_of(L"./\\");
  if (dot == std::wstring::npos || path[dot] != L'.') return false;
  return _wcsicmp(path.c_str() + dot, L".addon64") == 0 || _wcsicmp(path.c_str() + dot, L".addon") == 0;
}
inline std::vector<HMODULE> LoadedModules() {
  std::vector<HMODULE> mods(1024);
  DWORD need = 0;
  for (int pass = 0; pass < 2; ++pass) {
    const DWORD room = static_cast<DWORD>(mods.size() * sizeof(HMODULE));
    if (!K32EnumProcessModules(GetCurrentProcess(), mods.data(), room, &need)) return {};
    if (need <= room) break;
    mods.resize(need / sizeof(HMODULE) + 64);
  }
  mods.resize(std::min<size_t>(mods.size(), need / sizeof(HMODULE)));
  return mods;
}
// kVrem: only VREM (DCS VR mod, github.com/lefufu/DCS-world-reshade-VREM and VREM2, read 2026-12-30). It replaces DCS's
// shaders when they are created and follows a list of them at each bind. None is a shadow shader, but the cockpit's
// G-buffer vertex shader tells it that a flight, not the map, is drawn: the G-buffer recorder would hide it.
enum Addons { kNoAddon = 0, kVrem = 1, kOtherAddon = 2 };
inline Addons AddonOf(const std::wstring& path) {
  if (!IsReShadeAddon(path)) return kNoAddon;
  std::wstring name = path.substr(path.find_last_of(L"/\\") + 1);
  std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return static_cast<wchar_t>(towupper(c)); });
  return name.find(L"VREM") != std::wstring::npos ? kVrem : kOtherAddon;
}
inline Addons LoadedAddons() {
  const std::vector<HMODULE> mods = LoadedModules();
  Addons all = mods.empty() ? kOtherAddon : kNoAddon;  // no list (it failed): refused rather than guessed
  for (HMODULE m : mods) all = std::max(all, AddonOf(PathOf(m)));
  return all;
}

// Shadow instancing: dev (CEffect's) is ReShade's wrapper of real (DCS's shaders' own), and no add-on but VREM is loaded:
// null, or why the wrapper is not taken.
inline const char* BehindReShadeWhy(ID3D11Device* dev, ID3D11Device* real) {
  const Verdict v = Classify(dev);
  if (v.kind != kProxy) return "it is no wrapper of the shaders' device";
  if (!v.reshade) return "its wrapper is not ReShade";
  if (!real || Classify(real).kind != kD3d11 || !SameDevice(dev, real)) return "the device under ReShade was not found";
  if (LoadedAddons() == kOtherAddon) return "a ReShade add-on is loaded, and it may need every draw of DCS";
  return nullptr;
}

// Shadow instancing found CEffect's device on another device than its shaders: names the wrapper, if it is one.
inline void NoteDevice(ID3D11Device* dev) {
  if (!dev || g_seen.load() == kProxy) return;
  Report(Classify(dev), dev, "device", "shadow instancing",
         g_cfg.splitFilter && GuardOn() ? "split filter left stock ([D3D] ProxyGuard=1)"
                                        : "context-table features follow the wrapper's table");
}

// ---- #61 (GitHub NIGos/dcs-control#61): a wrapper found by its module, before any D3D11 object is known ----
// Crash at mission load with DLSS improvements on a monitor, ReShade 6.8 as DCS\bin\dxgi.dll. Fixation depth draws
// the DLSS masks through hooks in DCS's context table (fixation_depth.h MaskBoundary / ArmDraws); under a wrapper
// that table is the wrapper's and those hooks were never tested there. The masks are therefore refused under a
// wrapper ([D3D] ProxyGuard=1): fixation depth does not install for them, and they are never armed. Evidence, either:
//  - a D3D11 object of DCS classified as a proxy by any feature (g_seen, Classify above: the exact test), or
//  - a module of the process named dxgi.dll / d3d11.dll / d3d10*.dll loaded from outside the system directory
//    (a proxy DLL in DCS's bin: ReShade, DXVK, Special K, OptiScaler), or a module exporting ReShade's add-on API
//    (ReShade under any name). Read before DCS creates its device, so nothing is armed in the first frames.
//    DCS Control's own Cheeky loader (DLSS 5 / Foveated Super Resolution install it as <DCS>\bin\dxgi.dll) is not a
//    wrapper (IsCheekyLoader); the pilot's own dxgi.dll chained behind it as dxgi2.dll is.
// This payload's own image is skipped (its own exports are never a wrapper; the tests' image is, g_testNoPayloadSkip).
std::wstring g_testSystemDir;  // tests: this directory counts as the system directory (empty = GetSystemDirectory)

inline std::wstring SystemDirPath() {
  if (!g_testSystemDir.empty()) return g_testSystemDir;
  wchar_t sys[MAX_PATH] = {};
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  return n && n < MAX_PATH ? std::wstring(sys, n) : std::wstring();
}

// The file name (after the last separator) of path, and whether path sits directly in dir (case-insensitive).
inline std::wstring BaseName(const std::wstring& path) {
  const size_t s = path.find_last_of(L"\\/");
  return s == std::wstring::npos ? path : path.substr(s + 1);
}
inline bool InDir(const std::wstring& path, const std::wstring& dir) {
  const size_t s = path.find_last_of(L"\\/");
  if (s == std::wstring::npos || dir.empty()) return false;
  std::wstring d = dir;
  while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
  return s == d.size() && _wcsnicmp(path.c_str(), d.c_str(), s) == 0;
}

// The D3D runtime names a proxy DLL takes (DCS renders through dxgi + d3d11). dxgi2.dll: the pilot's own dxgi.dll
// (ReShade, an overlay) moved behind DCS Control's Cheeky loader, which chains to it (DeploymentPlanner AddLoader).
inline bool IsD3dRuntimeName(const std::wstring& base) {
  static const wchar_t* const kNames[] = {L"dxgi.dll", L"d3d11.dll", L"d3d10.dll", L"d3d10_1.dll", L"d3d10core.dll", L"dxgi2.dll"};
  for (const wchar_t* n : kNames)
    if (_wcsicmp(base.c_str(), n) == 0) return true;
  return false;
}

struct ModuleWrapper {
  bool found = false;
  bool reshade = false;
  std::wstring module;
  std::string version;
};

// DCS Control's Cheeky loader (cheeky/dxgi.dll, cheeky-focus/dxgi.dll): it forwards DXGI's exports to the system
// DXGI (or to the chained dxgi2.dll) and hands back their objects unwrapped, so DCS's device and context stay d3d11's.
// Recognised by the export Cheeky's loaders tell each other apart by (CheekyBootstrap_Status, bootstrap/loader.cpp;
// dxgi_proxy.cpp ignores a dxgi2.dll that has it): in every Cheeky build and update, which a hash list is not. Should a
// build ever wrap an object, the object test (Classify) still finds it.
inline bool IsCheekyLoader(HMODULE m) { return m && GetProcAddress(m, "CheekyBootstrap_Status") != nullptr; }

// One module: a wrapper by name (a D3D runtime name outside the system directory, not our Cheeky loader) or by
// ReShade's exports.
inline bool ModuleIsWrapper(HMODULE m, const std::wstring& sysDir, ModuleWrapper* out) {
  if (!m) return false;
  if (!g_testNoPayloadSkip && d3ds::InPayload(m)) return false;
  const std::wstring path = PathOf(m);
  if (path.empty()) return false;
  const bool reshade = ExportsReShadeApi(m);
  const bool named = IsD3dRuntimeName(BaseName(path)) && !InDir(path, sysDir) && !IsCheekyLoader(m);
  if (!reshade && !named) return false;
  if (out) {
    out->found = true;
    out->reshade = reshade;
    out->module = path;
    out->version = ModuleVersion(m);
  }
  return true;
}

inline ModuleWrapper ScanModules() {
  ModuleWrapper w;
  const std::wstring sysDir = SystemDirPath();
  for (HMODULE m : LoadedModules())
    if (ModuleIsWrapper(m, sysDir, &w)) return w;
  return w;
}

// The scan's latch: found once, kept for the session (a proxy DLL is never unloaded under DCS). Not found: scanned
// again after 5 s (DCS may load its dxgi / d3d11 imports late).
std::atomic<int> g_modState{0};  // 0 not scanned, 1 none yet, 2 found
ULONGLONG g_modLast = 0;         // config thread
ModuleWrapper g_mod;             // under g_lineMutex

// Payload hygiene (P_EFFICIENCY.md P16; config thread only): without a wrapper (no ReShade: nearly always) the 5-s scan
// ran for the whole session: every module's path, two export lookups and a file-version read, ~300 modules. A scan's
// verdict depends only on which modules are loaded (a module's path, exports and version do not change while it is
// loaded) and an unload can only take a wrapper away, so a scan finds nothing new unless a module was loaded since the
// last one. The loader's load notification (LdrRegisterDllNotification, registered before the first scan; only counts,
// under the loader lock) tells: the 5-s check scans again only when the count moved, or when kModFullRescanMs passed
// since the last scan (the safety rescan), or when the notification is not registered (then every 5 s, as before).
// Unregistered by Stop (ModNotifyStop) before the payload can unload.
constexpr ULONGLONG kModFullRescanMs = 60000;
struct LdrNotifyData {
  ULONG Flags;
  const void* FullDllName;
  const void* BaseDllName;
  void* DllBase;
  ULONG SizeOfImage;
};
std::atomic<uint64_t> g_modLoads{0};       // module loads seen by the notification
std::atomic<void*> g_modCookie{nullptr};   // the registration (config thread registers, Stop takes it)
std::atomic<bool> g_modStopped{false};     // Stop ran: never registered again
bool g_modNotifyTried = false;             // config thread
uint64_t g_modLoadsAtScan = 0;             // config thread: g_modLoads before the last scan
ULONGLONG g_modLastFull = 0;               // config thread: the last scan
std::atomic<uint64_t> g_modScans{0}, g_modSkips{0};  // tests
VOID CALLBACK OnModLoad(ULONG reason, const LdrNotifyData*, PVOID) {
  if (reason == 1) g_modLoads.fetch_add(1, std::memory_order_release);  // 1 = loaded
}
inline void ModUnregister(void* cookie) {
  using UnregFn = LONG(NTAPI*)(PVOID);
  if (const auto unreg = reinterpret_cast<UnregFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnregisterDllNotification")))
    unreg(cookie);
}
inline void ModNotifyStart() {
  if (g_modNotifyTried) return;
  g_modNotifyTried = true;
  if (g_modStopped.load()) return;
  using RegFn = LONG(NTAPI*)(ULONG, VOID(CALLBACK*)(ULONG, const LdrNotifyData*, PVOID), PVOID, PVOID*);
  const auto reg = reinterpret_cast<RegFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
  void* cookie = nullptr;
  if (!reg || reg(0, &OnModLoad, nullptr, &cookie) != 0 || !cookie) return;
  g_modCookie.store(cookie);
  // A Stop that ran meanwhile (a worker that outlived StopWorkerThreads' wait) found no cookie: taken back here.
  if (g_modStopped.load())
    if (void* c = g_modCookie.exchange(nullptr)) ModUnregister(c);
}
// DcsQvPayload_Stop: the callback out before the payload can be unloaded, and never registered again.
inline void ModNotifyStop() {
  g_modStopped.store(true);
  if (void* c = g_modCookie.exchange(nullptr)) ModUnregister(c);
}
// Whether the 5-s check must scan: always the first time, without the notification, after a module load since the
// last scan, or kModFullRescanMs after the last scan.
inline bool ModScanNeeded(ULONGLONG now) {
  if (g_modState.load() == 0 || !g_modCookie.load()) return true;
  if (g_modLoads.load(std::memory_order_acquire) != g_modLoadsAtScan) return true;
  return now - g_modLastFull >= kModFullRescanMs;
}

inline bool ModuleWrapperFound(ULONGLONG now) {
  if (g_modState.load() == 2) return true;
  if (g_modState.load() == 1 && now - g_modLast < 5000) return false;
  g_modLast = now;
  ModNotifyStart();  // before the first scan's count: a load during it moves the count
  if (!ModScanNeeded(now)) {
    g_modSkips.fetch_add(1, std::memory_order_relaxed);
    return false;  // g_modState stays 1: nothing loaded since a scan that found none
  }
  g_modLoadsAtScan = g_modLoads.load(std::memory_order_acquire);
  g_modLastFull = now;
  g_modScans.fetch_add(1, std::memory_order_relaxed);
  const ModuleWrapper w = ScanModules();
  if (!w.found) {
    g_modState = 1;
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(g_lineMutex);
    g_mod = w;
  }
  g_modState = 2;
  return true;
}

// The wrapper's name for a log line ("ReShade 6.8.0.0 (<path>)" / "<path>"), or empty when none is known.
inline std::wstring WrapperName() {
  std::lock_guard<std::mutex> lock(g_lineMutex);
  if (g_modState.load() == 2) {
    std::wstring s = g_mod.reshade ? L"ReShade " : L"";
    if (!g_mod.version.empty()) s += std::wstring(g_mod.version.begin(), g_mod.version.end()) + L" ";
    return s + L"(" + g_mod.module + L")";
  }
  return g_seen.load() == kProxy ? g_seenModule : std::wstring();
}

// The DLSS masks' in-pass hooks are refused: [D3D] ProxyGuard=1 and a wrapper found (a classified object or a
// module). Config thread (fixdepth::Tick), once a second; render thread reads the latched flags only.
inline bool MasksRefused(ULONGLONG now) {
  if (!GuardOn()) return false;
  const bool byObject = g_seen.load() == kProxy;
  const bool byModule = ModuleWrapperFound(now);
  return byObject || byModule;
}

// Tests: a fresh session.
inline void ResetForTest() {
  g_seen = kUnknown;
  g_modState = 0;
  g_modLast = 0;
  std::lock_guard<std::mutex> lock(g_lineMutex);
  g_line.clear();
  g_seenModule.clear();
  g_mod = ModuleWrapper{};
}

}  // namespace d3dproxy
