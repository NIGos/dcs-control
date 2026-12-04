// GitHub NIGos/dcs-control#61: crash at mission load with DLSS improvements on a monitor, ReShade 6.8 as DCS\bin\dxgi.dll.
// Checks: the wrapper found by its module (a D3D runtime name outside the system directory, ReShade's exports) and by
// DCS's context (r146test's fake proxy: a table in another image), the DLSS masks refused under it ([D3D]
// ProxyGuard=1) and not with ProxyGuard=0, a wrapped context refusing only the masks' draw arm (ForeignTableHooks
// unchanged: the other in-pass features keep the wrapper's table), the hook
// cycle guard (a foreign hook that forwards back into ours: broken at the depth limit, nesting below it forwarded),
// and the DLSS CreateFeature flags read / written under SEH.
#pragma once

namespace r61test {

// ---- a foreign hook that forwards back into ours (the cycle), and a bounded legitimate nesting ----
int g_foreignCalls = 0;
int g_nestLeft = 0;
int g_terminalCalls = 0;
void STDMETHODCALLTYPE CycleDraw(ID3D11DeviceContext* c, UINT n, UINT sv) {
  ++g_foreignCalls;
  fixdepth::DhDraw(c, n, sv);  // "its original" is our hook
}
void STDMETHODCALLTYPE NestDraw(ID3D11DeviceContext* c, UINT n, UINT sv) {
  if (g_nestLeft-- > 0) {
    fixdepth::DhDraw(c, n, sv);  // a nested draw of our own (e.g. a fill inside a replay's bind), then it ends
    return;
  }
  ++g_terminalCalls;
}
void STDMETHODCALLTYPE CycleUpload(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                                   const void* src, UINT rp, UINT dp) {
  ++g_foreignCalls;
  fixdepth::UsHook(c, r, sub, box, src, rp, dp);
}

// ---- NGX's parameter object: DCS's creation flags ----
struct FakeParam : dlssv::NgxParam {
  uint32_t flags = 0;
  bool readable = true, fault = false;
  int sets = 0;
  void Set(const char*, unsigned long long) override {}
  void Set(const char*, float) override {}
  void Set(const char*, double) override {}
  void Set(const char*, unsigned int v) override { flags = v, ++sets; }
  void Set(const char*, int v) override {
    if (fault) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
    flags = static_cast<uint32_t>(v), ++sets;
  }
  void Set(const char*, dlssv::D3D11Res*) override {}
  void Set(const char*, dlssv::D3D12Res*) override {}
  void Set(const char*, void*) override {}
  int Get(const char*, unsigned long long*) const override { return 0; }
  int Get(const char*, float*) const override { return 0; }
  int Get(const char*, double*) const override { return 0; }
  int Get(const char*, unsigned int* v) const override {
    if (!readable) return 0;
    *v = flags;
    return dlssv::kNgxSuccess;
  }
  int Get(const char*, int*) const override { return 0; }
  int Get(const char*, dlssv::D3D11Res**) const override { return 0; }
  int Get(const char*, dlssv::D3D12Res**) const override { return 0; }
  int Get(const char*, void**) const override { return 0; }
  void Reset() override {}
};

void Run() {
  const bool guardWas = g_cfg.proxyGuard;
  const std::wstring sysDir = d3dproxy::SystemDirPath();

  // ---- pure parts of the module test ----
  Check(d3dproxy::IsD3dRuntimeName(L"DXGI.dll") && d3dproxy::IsD3dRuntimeName(L"d3d11.dll") &&
            !d3dproxy::IsD3dRuntimeName(L"d3d12.dll") && !d3dproxy::IsD3dRuntimeName(L"ReShade64.dll"),
        "#61: the D3D runtime names a proxy takes (dxgi, d3d11, d3d10*), case-insensitive");
  Check(d3dproxy::InDir(L"C:\\Windows\\System32\\dxgi.dll", L"c:\\windows\\system32") &&
            d3dproxy::InDir(L"C:\\Windows\\System32\\dxgi.dll", L"C:\\Windows\\System32\\") &&
            !d3dproxy::InDir(L"D:\\DCS World\\bin\\dxgi.dll", L"C:\\Windows\\System32") &&
            !d3dproxy::InDir(L"C:\\Windows\\System32\\sub\\dxgi.dll", L"C:\\Windows\\System32") &&
            d3dproxy::BaseName(L"D:\\DCS World\\bin\\dxgi.dll") == L"dxgi.dll",
        "#61: a module directly in the system directory, not a subfolder or another folder");

  // A D3D11 device: the system d3d11.dll and dxgi.dll are loaded in this process.
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ic = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr,
                               &ic)) &&
      FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr,
                               &ic))) {
    QvSkip("#61: no D3D11 device\n");
    return;
  }

  // ---- the module scan ----
  {
    d3dproxy::ResetForTest();
    d3dproxy::g_testNoPayloadSkip = false;
    const d3dproxy::ModuleWrapper none = d3dproxy::ScanModules();
    Check(!none.found, "#61: this process (system dxgi / d3d11 only, the payload's own exports skipped) has no wrapper");
    // The test image is the payload and exports ReShade's add-on API (r146_test.h): with the payload skip off it is
    // ReShade under another name.
    d3dproxy::g_testNoPayloadSkip = true;
    const d3dproxy::ModuleWrapper rs = d3dproxy::ScanModules();
    Check(rs.found && rs.reshade && _wcsicmp(rs.module.c_str(), d3dproxy::PathOf(GetModuleHandleW(nullptr)).c_str()) == 0,
          "#61: a module exporting ReShade's add-on API is a wrapper, whatever its name");
    d3dproxy::g_testNoPayloadSkip = false;
    // Another system directory: the loaded system d3d11.dll / dxgi.dll now sit outside it (a proxy in DCS's bin).
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    d3dproxy::g_testSystemDir = tmp;
    const d3dproxy::ModuleWrapper named = d3dproxy::ScanModules();
    d3dproxy::g_testSystemDir.clear();
    const std::wstring base = d3dproxy::BaseName(named.module);
    Check(named.found && !named.reshade && d3dproxy::IsD3dRuntimeName(base) && d3dproxy::InDir(named.module, sysDir),
          "#61: a dxgi.dll / d3d11.dll loaded from outside the system directory is a wrapper");
  }

  // ---- REVIEW_R1 #2: DCS Control's own Cheeky loader (<DCS>\bin\dxgi.dll with DLSS 5 / Foveated SR) is no wrapper ----
  {
    Check(d3dproxy::IsD3dRuntimeName(L"dxgi2.dll"), "#61: dxgi2.dll (the pilot's dxgi.dll chained behind Cheeky's loader) is a D3D runtime name");
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring dir = std::wstring(exe).substr(0, std::wstring(exe).find_last_of(L"\\/") + 1);
    const std::wstring cheekyPath = dir + L"r61_cheeky\\dxgi.dll", proxyPath = dir + L"r61_proxy\\dxgi.dll";
    HMODULE cheeky = LoadLibraryExW(cheekyPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    HMODULE proxy = LoadLibraryExW(proxyPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    const bool loaded = cheeky && proxy && cheeky != proxy && cheeky != GetModuleHandleW(L"dxgi.dll");
    Check(loaded, "#61: the two stand-in dxgi.dll proxies load beside the system's (r61_cheeky, r61_proxy)");
    if (loaded) {
      d3dproxy::ModuleWrapper w;
      Check(d3dproxy::IsCheekyLoader(cheeky) && !d3dproxy::ModuleIsWrapper(cheeky, sysDir, &w) && !w.found,
            "#61: DCS Control's Cheeky loader as dxgi.dll outside the system directory is not a wrapper (CheekyBootstrap_Status)");
      Check(!d3dproxy::IsCheekyLoader(proxy) && d3dproxy::ModuleIsWrapper(proxy, sysDir, &w) && w.found && !w.reshade &&
                _wcsicmp(w.module.c_str(), proxyPath.c_str()) == 0,
            "#61: another program's dxgi.dll outside the system directory is still a wrapper");
      // The whole scan: only the other program's proxy is found, never the loader.
      FreeLibrary(proxy);
      proxy = nullptr;
      d3dproxy::ResetForTest();
      const d3dproxy::ModuleWrapper onlyCheeky = d3dproxy::ScanModules();
      Check(!onlyCheeky.found, "#61: a process with DCS Control's Cheeky loader and no other proxy has no wrapper (the masks are drawn)");
      g_cfg.proxyGuard = true;
      d3dproxy::ResetForTest();
      Check(!d3dproxy::MasksRefused(GetTickCount64()), "#61: with DLSS 5's loader only, [D3D] ProxyGuard=1 does not refuse the masks");
      proxy = LoadLibraryExW(proxyPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
      d3dproxy::ResetForTest();
      const d3dproxy::ModuleWrapper both = d3dproxy::ScanModules();
      Check(proxy && both.found && _wcsicmp(both.module.c_str(), proxyPath.c_str()) == 0,
            "#61: the loader and another program's dxgi.dll: the scan names the other one");
      g_cfg.proxyGuard = guardWas;
      d3dproxy::ResetForTest();
    }
    if (proxy) FreeLibrary(proxy);
    if (cheeky) FreeLibrary(cheeky);
  }

  // ---- the masks refused ----
  {
    d3dproxy::ResetForTest();
    g_cfg.proxyGuard = true;
    Check(!d3dproxy::MasksRefused(GetTickCount64()) && d3dproxy::WrapperName().empty(),
          "#61: no wrapper: the DLSS masks are not refused");
    d3dproxy::ResetForTest();
    d3dproxy::g_testNoPayloadSkip = true;  // the test image counts as ReShade
    const bool refused = d3dproxy::MasksRefused(GetTickCount64());
    const std::wstring name = d3dproxy::WrapperName();
    Check(refused && name.rfind(L"ReShade ", 0) == 0 &&
              name.find(d3dproxy::PathOf(GetModuleHandleW(nullptr))) != std::wstring::npos,
          "#61: a wrapper module: the masks are refused, the line names ReShade and its path");
    g_cfg.proxyGuard = false;
    Check(!d3dproxy::MasksRefused(GetTickCount64()), "#61: [D3D] ProxyGuard=0: the masks are drawn as before");
    g_cfg.proxyGuard = true;
    d3dproxy::g_testNoPayloadSkip = false;
    // Found by an object (a feature classified DCS's context or device as a proxy), no module evidence.
    d3dproxy::ResetForTest();
    d3dproxy::Verdict v;
    v.kind = d3dproxy::kProxy;
    v.module = L"X:\\fake\\wrapper.dll";
    d3dproxy::Report(v, nullptr, "context", "the #61 test", "none");
    Check(d3dproxy::MasksRefused(GetTickCount64()) && d3dproxy::WrapperName() == L"X:\\fake\\wrapper.dll",
          "#61: a D3D11 object classified as a proxy refuses the masks too, named by its module");
    d3dproxy::ResetForTest();
  }

  // ---- a wrapped context: only the masks' draw arm refused, ForeignTableHooks unchanged ----
  {
    ID3D11DeviceContext1* real = nullptr;
    ic->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&real));
    const bool built = real && r146test::BuildProxyClass();
    r146test::FakeProxy proxyObj{r146test::g_pxVt, real};
    auto* proxy = reinterpret_cast<ID3D11DeviceContext*>(&proxyObj);
    d3dproxy::g_testNoPayloadSkip = true;  // the fake wrapper's code is in this image
    d3dproxy::ResetForTest();
    g_cfg.proxyGuard = true;
    const bool refusedWas = fixdepth::g_masksRefused.load();
    fixdepth::g_masksRefused = false;
    fixdepth::NoteContextTable(ic);
    const bool base = fixdepth::ForeignTableHooks();
    Check(built && !fixdepth::g_ctxWrapped.load() && !fixdepth::MaskHooksRefused(),
          "#61: d3d11's own context is not a wrapper's table; the masks may arm");
    fixdepth::NoteContextTable(proxy);
    Check(built && fixdepth::g_ctxWrapped.load() && fixdepth::MaskHooksRefused(),
          "#61: a wrapped context ([D3D] ProxyGuard=1): the masks' draw arm is refused");
    Check(fixdepth::ForeignTableHooks() == base,
          "#61: a wrapped context leaves ForeignTableHooks as it was (dual camera, colour modes, far depth keep the "
          "wrapper's table)");
    {
      std::lock_guard<std::mutex> lock(d3dproxy::g_lineMutex);
      Check(d3dproxy::g_line.find("found by fixation depth") != std::string::npos &&
                d3dproxy::g_line.find("DLSS masks are not drawn") != std::string::npos,
            "#61: one 'd3d proxy:' line says fixation depth found it and what it does");
    }
    g_cfg.proxyGuard = false;
    Check(fixdepth::ForeignTableHooks() == base && !fixdepth::MaskHooksRefused(),
          "#61: [D3D] ProxyGuard=0: the masks hook the wrapper's table as before");
    g_cfg.proxyGuard = true;
    fixdepth::NoteContextTable(ic);
    Check(fixdepth::ForeignTableHooks() == base && !fixdepth::MaskHooksRefused(), "#61: back on d3d11's context: as before");
    fixdepth::g_ctxWrapped = false;
    fixdepth::g_masksRefused = refusedWas;
    d3dproxy::g_testNoPayloadSkip = false;
    d3dproxy::ResetForTest();
    if (real) real->Release();
  }

  // ---- the hook cycle guard ----
  {
    namespace fd = fixdepth;
    void* const drawWas = fd::g_dOrig[fd::fdexport::kDkDraw];
    const bool faultWas = fd::g_fault.load();
    int dummy = 0;
    auto* c = reinterpret_cast<ID3D11DeviceContext*>(&dummy);  // not DCS's context: the hooks only forward
    // Legitimate nesting (3 levels) below the limit: everything forwarded, nothing latched.
    fd::g_dOrig[fd::fdexport::kDkDraw] = reinterpret_cast<void*>(&NestDraw);
    g_nestLeft = 3, g_terminalCalls = 0;
    const uint64_t b0 = fd::g_cycleBreaks.load();
    fd::DhDraw(c, 3, 0);
    Check(g_terminalCalls == 1 && fd::g_cycleBreaks.load() == b0 && !fd::g_cycleLatched.load() && fd::t_hookDepth == 0,
          "#61: a nested draw below the cycle limit is forwarded unchanged");
    // A foreign hook whose original is ours: broken at the limit instead of a stack overflow.
    fd::g_dOrig[fd::fdexport::kDkDraw] = reinterpret_cast<void*>(&CycleDraw);
    g_foreignCalls = 0;
    fd::DhDraw(c, 3, 0);
    Check(g_foreignCalls == fd::kCycleDepth && fd::g_cycleBreaks.load() == b0 + 1 && fd::g_cycleLatched.load() &&
              fd::g_fault.load() && fd::ForeignTableHooks() && fd::t_hookDepth == 0,
          "#61: a draw hook cycle is broken at the depth limit; fault latched, no further hooks");
    fd::g_cycleLatched = false;
    fd::g_fault = faultWas;
    fd::g_dOrig[fd::fdexport::kDkDraw] = drawWas;
    // The upload hook, the same.
    const fd::UsFn usWas = fd::g_usOrig;
    fd::g_usOrig = &CycleUpload;
    g_foreignCalls = 0;
    const uint8_t bytes[16] = {};
    fd::UsHook(c, nullptr, 0, nullptr, bytes, 0, 0);
    Check(g_foreignCalls == fd::kCycleDepth && fd::g_cycleBreaks.load() == b0 + 2 && fd::g_cycleLatched.load() &&
              fd::t_hookDepth == 0,
          "#61: an upload hook cycle is broken at the depth limit");
    fd::g_usOrig = usWas;
    fd::g_cycleLatched = false;
    fd::g_fault = faultWas;
  }

  // ---- DLSS CreateFeature: the creation flags under SEH ----
  {
    FakeParam p;
    uint32_t before = 0, after = 0;
    p.flags = 8;  // depth inverted
    Check(dlssv::CreateFlagsSeh(&p, true, &before, &after) == 2 && before == 8 && after == (8u | 64u) &&
              p.flags == (8u | 64u) && p.sets == 1,
          "#61: ForceAutoExposure adds auto exposure to DCS's creation flags");
    p.sets = 0;
    Check(dlssv::CreateFlagsSeh(&p, true, &before, &after) == 1 && after == (8u | 64u) && p.sets == 0,
          "#61: flags that have auto exposure already are left alone");
    p.flags = 8;
    Check(dlssv::CreateFlagsSeh(&p, false, &before, &after) == 1 && after == 8u && p.flags == 8u,
          "#61: ForceAutoExposure off: the flags are only read");
    p.readable = false;
    Check(dlssv::CreateFlagsSeh(&p, true, &before, &after) == 0, "#61: unreadable flags: nothing set");
    p.readable = true;
    p.fault = true;
    after = 12345;
    Check(dlssv::CreateFlagsSeh(&p, true, &before, &after) == -1 && after == 12345u,
          "#61: a fault inside NGX's parameter object is caught (the flags count as DCS's)");
  }

  g_cfg.proxyGuard = guardWas;
  d3dproxy::g_testNoPayloadSkip = false;
  d3dproxy::ResetForTest();
  ic->Release();
  dev->Release();
}

}  // namespace r61test
