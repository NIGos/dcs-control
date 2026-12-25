// DCS Control build of CheekyFoveatedDLSS's DXGI proxy loader: bootstrap/dxgi_proxy.cpp of Cheeky v0.5.4 (d6c18b2),
// by the CheekyFoveatedDLSS authors, with changes by DCS Control. GPL-3.0 like the rest of Cheeky (LICENSE).
// scripts/patch-cheeky.py copies this file over the upstream one; everything not listed here behaves as upstream.
//
// Changes (GitHub #80: DCS ended in a fail-fast in this file a tenth of a second after starting, on one PC):
// - Windows' own dxgi.dll is loaded by whichever call needs it first, on any thread, also when that call runs inside
//   the load itself (a program hooked into DCS that reacts to the load by calling DXGI): the Windows loader hands the
//   nested call the module it is loading. Upstream published the handle only after the load returned, so such a nested
//   call looked up the export in a null module and the process ended.
// - Every failure is written to CheekyFoveatedDLSS-Loader.log before anything else happens: the module tried, the
//   export, the Windows error. The calls with a known signature (the factories, DXGIDeclareAdapterRemovalSupport,
//   DXGIGetDebugInterface1) then return an error to the game; the private exports keep upstream's fail-fast (their
//   signatures are unknown, so no return value can be invented).
// - The log is started when the loader attaches, with its version, so it exists whatever happens next.
// - A call that comes before this DLL's own DllMain gets an answer. That was #80's cause: with "Disable fullscreen
//   optimizations" ticked for DCS.exe, Windows' compatibility layer calls SetAppCompatStringPointer as soon as a module
//   named dxgi.dll is mapped, when Windows' own cannot be loaded yet. It is answered with 0; Windows calls again when its
//   own dxgi.dll loads, and that call is forwarded, so the setting still works.
// - (Earlier DCS Control change, kept) a Chromium child or another program beside DCS.exe never writes the log.
#include "loader.hpp"

#include <cstdarg>
#include <cstdio>
#include <cwchar>

#ifndef CHEEKY_DCSC_LOADER_VERSION
#define CHEEKY_DCSC_LOADER_VERSION L"0.5.4-dcsc.2"
#endif

// Read by the MASM thunks (defined below, after the export table).
extern "C" __declspec(align(8)) void* cheeky_dxgi_targets[];
extern "C" IMAGE_DOS_HEADER __ImageBase;  // this module, known before DllMain

namespace {
// Windows 10/11 x64 DXGI exports. Names are resolved independently so a private
// export missing on an older OS does not prevent supported exports from working.
// Keep these indices identical to dxgi_exports.asm and dxgi.def ordinals.
constexpr const char* exports[] = {
    "ApplyCompatResolutionQuirking", "CompatString", "CompatValue", "DXGIDumpJournal",
    "PIXBeginCapture", "PIXEndCapture", "PIXGetCaptureState", "SetAppCompatStringPointer",
    "UpdateHMDEmulationStatus", "CreateDXGIFactory", "CreateDXGIFactory1", "CreateDXGIFactory2",
    "DXGID3D10CreateDevice", "DXGID3D10CreateLayeredDevice", "DXGID3D10GetLayeredDeviceSize",
    "DXGID3D10RegisterLayers", "DXGIDeclareAdapterRemovalSupport", "DXGIDisableVBlankVirtualization",
    "DXGIGetDebugInterface1", "DXGIReportAdapterConfiguration"
};
// Windows' dxgi.dll, published by the first load that returns (read and written with interlocked operations).
PVOID volatile g_dxgi{};
HMODULE g_proxy{}, g_chain{};
bool g_prepared{}, g_attached{};  // written under the Windows loader's lock (prepare, DllMain)
INIT_ONCE g_chain_once = INIT_ONCE_STATIC_INIT;
thread_local bool g_loading_chain{};
// A chained mod may hook these proxy exports and keep a trampoline back here.
// Nested calls bypass the chain; a second bounce fails instead of overflowing.
thread_local unsigned g_forward_depth{};
// Loads of Windows' dxgi.dll this thread is inside (a call made by a hook during the load is one level deeper).
thread_local unsigned g_system_loading{};
// The log and Windows' dxgi.dll paths, set once by prepare (later calls never ask the Windows loader for a path: that could wait for the loader lock while another thread holds it and waits for the log).
bool g_log_enabled{};
wchar_t g_log_path[32768]{};
wchar_t g_system_path[MAX_PATH]{};
DWORD g_system_path_error{};   // non-zero: g_system_path could not be made
SRWLOCK g_log_lock = SRWLOCK_INIT;
bool g_log_started{};          // under g_log_lock
thread_local bool g_logging{}; // a file API hook that logs again on this thread goes to the debugger only
volatile LONG g_nested_logged{};

struct ForwardCallScope {
    ForwardCallScope() noexcept { ++g_forward_depth; }
    ~ForwardCallScope() { --g_forward_depth; }
};

// A file beside this loader (bin\<name> in DCS).
bool sibling_path(const wchar_t* name, wchar_t* path, size_t capacity) noexcept {
    const DWORD length = GetModuleFileNameW(g_proxy, path, static_cast<DWORD>(capacity));
    if (length == 0 || length >= capacity) return false;
    wchar_t* filename = wcsrchr(path, L'\\');
    if (filename == nullptr) return false;
    const size_t remaining = capacity - static_cast<size_t>(filename + 1 - path);
    if (wcslen(name) >= remaining) return false;
    return wcscpy_s(filename + 1, remaining, name) == 0;
}

// One line to the debugger and to CheekyFoveatedDLSS-Loader.log. The first line of the process creates the file, the
// next ones append. Keeps the caller's last error. Only file APIs under its lock (no DLL load, no module path query),
// so it is safe inside DllMain.
void loader_log(const wchar_t* format, ...) noexcept {
    const DWORD error = GetLastError();
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t line[1024]{};
    int used = swprintf_s(line, L"%02u:%02u:%02u.%03u ", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    if (used < 0) used = 0;
    va_list arguments;
    va_start(arguments, format);
    // Two characters stay free for the line end.
    _vsnwprintf_s(line + used, ARRAYSIZE(line) - 2 - static_cast<size_t>(used), _TRUNCATE, format, arguments);
    va_end(arguments);
    wcscat_s(line, L"\r\n");
    OutputDebugStringW(line);
    // A Chromium child or another program beside DCS.exe never rewrites the game's loader log (g_log_enabled false).
    if (g_log_enabled && !g_logging) {
        g_logging = true;
        AcquireSRWLockExclusive(&g_log_lock);
        {
            const HANDLE log = CreateFileW(g_log_path, g_log_started ? FILE_APPEND_DATA : GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, g_log_started ? OPEN_ALWAYS : CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (log != INVALID_HANDLE_VALUE) {
                DWORD written{};
                if (!g_log_started) {
                    const wchar_t bom = 0xfeff;
                    WriteFile(log, &bom, sizeof(bom), &written, nullptr);
                }
                WriteFile(log, line, static_cast<DWORD>(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
                CloseHandle(log);
                g_log_started = true;
            }
        }
        ReleaseSRWLockExclusive(&g_log_lock);
        g_logging = false;
    }
    SetLastError(error);
}

#ifdef CHEEKY_DCSC_LOADER_TEST_HOOKS
// Test build only (CheekyStandaloneProxyTestHooks): never in the loader DCS Control ships.
bool test_flag(const wchar_t* name) noexcept {
    wchar_t value[4]{};
    return GetEnvironmentVariableW(name, value, ARRAYSIZE(value)) != 0;
}
#endif

// Windows' dxgi.dll path into g_system_path (once, when the loader attaches).
bool system_dxgi_path(wchar_t (&path)[MAX_PATH]) noexcept {
#ifdef CHEEKY_DCSC_LOADER_TEST_HOOKS
    const DWORD redirected = GetEnvironmentVariableW(L"CHEEKY_TEST_SYSTEM_DXGI", path, MAX_PATH);
    if (redirected != 0 && redirected < MAX_PATH) return true;
#endif
    const UINT length = GetSystemDirectoryW(path, MAX_PATH);
    constexpr wchar_t suffix[] = L"\\dxgi.dll";
    if (length == 0) return false;
    if (length + ARRAYSIZE(suffix) > MAX_PATH) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return false; }
    return wcscat_s(path, suffix) == 0;
}

// The paths, once: from DllMain, or from a call that comes before it. Such a call runs on the thread that is loading this
// DLL, so nothing else can be in here, and DllMain finds the work done. A Chromium child or another program beside DCS.exe
// never writes the log.
void prepare() noexcept {
    if (g_prepared) return;
    const DWORD entry_error = GetLastError();
    g_proxy = reinterpret_cast<HMODULE>(&__ImageBase);
    g_log_enabled = !cheeky_bootstrap_helper_process() &&
        sibling_path(L"CheekyFoveatedDLSS-Loader.log", g_log_path, ARRAYSIZE(g_log_path));
    if (!system_dxgi_path(g_system_path)) {
        const DWORD error = GetLastError();
        g_system_path_error = error ? error : ERROR_PATH_NOT_FOUND;
    }
    g_prepared = true;
    SetLastError(entry_error);
}

HMODULE published_dxgi() noexcept {
    return static_cast<HMODULE>(InterlockedCompareExchangePointer(&g_dxgi, nullptr, nullptr));
}

// Windows' dxgi.dll; null (last error set, reason logged) when it cannot be loaded.
HMODULE system_dxgi() noexcept {
    if (const HMODULE loaded = published_dxgi()) return loaded;
    // Not published yet: load it here, whichever thread this is. Another thread loading it at the same time is
    // serialized by the Windows loader and gets the module once that load has finished. A call from inside this
    // thread's own load (a hook that reacts to the load) loads it again, and the Windows loader returns the module it is
    // loading: that call is forwarded to it, but only the outermost load publishes it (its attach has then finished).
    // A hook that does the same again inside that nested call is not followed further.
    if (g_system_loading >= 2) {
        loader_log(L"Cheeky loader: Windows' dxgi.dll was requested again while loading it twice on this thread; the call fails.");
        SetLastError(ERROR_POSSIBLE_DEADLOCK);
        return nullptr;
    }
    if (g_system_path_error != 0) {
        loader_log(L"Cheeky loader: the path of Windows' dxgi.dll could not be made (Win32=%lu).", g_system_path_error);
        SetLastError(g_system_path_error);
        return nullptr;
    }
    ++g_system_loading;
    // An absolute system path prevents recursion into the game-local proxy.
    const HMODULE module = LoadLibraryExW(g_system_path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const DWORD error = GetLastError();
    --g_system_loading;
    if (module == nullptr || module == g_proxy) {
        loader_log(L"Cheeky loader: could not load %ls (Win32=%lu).", g_system_path, module ? ERROR_INVALID_HANDLE : error);
        SetLastError(module ? ERROR_INVALID_HANDLE : (error ? error : ERROR_MOD_NOT_FOUND));
        return nullptr;
    }
    if (g_system_loading != 0) {
        if (InterlockedExchange(&g_nested_logged, 1) == 0)
            loader_log(L"Cheeky loader: a DXGI call made while %ls was loading (a program reacting to the load) was forwarded to it.", g_system_path);
        return module;
    }
    // The first load to return publishes; a later one keeps its reference (the module stays loaded either way).
    const PVOID previous = InterlockedCompareExchangePointer(&g_dxgi, module, nullptr);
    if (previous == nullptr) loader_log(L"Cheeky loader: Windows' DXGI loaded from %ls.", g_system_path);
    return previous ? static_cast<HMODULE>(previous) : module;
}

BOOL CALLBACK load_chain(PINIT_ONCE, PVOID, PVOID*) noexcept {
    // Reentrant exports during the second proxy's DllMain use System32 directly.
    g_loading_chain = true;
    wchar_t path[32768]{};
    if (sibling_path(L"dxgi2.dll", path, ARRAYSIZE(path))) {
        const DWORD attributes = GetFileAttributesW(path);
        const wchar_t* message = L"dxgi2.dll absent; forwarding to System32 DXGI";
        DWORD error = 0;
        if (attributes != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) {
            const HMODULE candidate = LoadLibraryExW(path, nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            error = candidate ? 0 : GetLastError();
            if (candidate && candidate != g_proxy && !GetProcAddress(candidate, "CheekyBootstrap_Status")) {
                g_chain = candidate;
                message = L"dxgi2.dll loaded; forwarding its exports, with System32 fallback for missing exports";
            } else {
                message = candidate ? L"dxgi2.dll is another Cheeky loader; ignored" :
                    L"dxgi2.dll failed to load; forwarding to System32 DXGI";
            }
            // Retain loaded DLLs: third-party initialization may install hooks.
        }
        loader_log(L"Cheeky: %ls (Win32=%lu)", message, error);
    }
    g_loading_chain = false;
    return TRUE;
}

[[noreturn]] void missing_system_export(unsigned index) noexcept {
    loader_log(L"Cheeky loader: %hs cannot be forwarded to Windows' DXGI (see the line above); the process stops here, "
        L"as Windows stops a program whose import is missing (fail-fast).", index < ARRAYSIZE(exports) ? exports[index] : "an unknown export");
#ifdef CHEEKY_DCSC_LOADER_TEST_HOOKS
    // The tests check the log and the exit code without Windows Error Reporting's dialog.
    if (test_flag(L"CHEEKY_TEST_NO_FAILFAST")) TerminateProcess(GetCurrentProcess(), 0xC0000602u);
#endif
    // Private DXGI signatures vary, so inventing an HRESULT return here would
    // corrupt callers with another ABI. Match an unresolved import's hard failure.
    RaiseFailFastException(nullptr, nullptr, 0);
    TerminateProcess(GetCurrentProcess(), ERROR_PROC_NOT_FOUND);
    __assume(0);
}

void log_early(unsigned index) noexcept {
    loader_log(L"Cheeky loader: %hs was called before the loader had attached (Windows does that with a compatibility "
        L"setting such as \"Disable fullscreen optimizations\" on DCS.exe).", exports[index]);
}

// The forwarding target of export `index`: dxgi2.dll's for the chainable public entry points, otherwise Windows'.
// Null (logged, last error set) when Windows' dxgi.dll or the export cannot be had.
FARPROC resolve(unsigned index) noexcept {
    if (index >= ARRAYSIZE(exports)) { SetLastError(ERROR_INVALID_INDEX); return nullptr; }
    if (!g_attached) {
        prepare();
        log_early(index);
    }
    const HMODULE system = system_dxgi();
    if (system == nullptr) return nullptr;
    // Before DllMain, or inside the chain's or Windows' DXGI load on this thread: System32 directly, nothing cached, no
    // chain started.
    const bool reentrant = !g_attached || g_loading_chain || g_system_loading != 0;
    if (!reentrant) InitOnceExecuteOnce(&g_chain_once, load_chain, nullptr, nullptr);
    // Some proxies advertise private DXGI exports but leave their forwarding
    // pointers null when renamed. Only chain the supported public entry points;
    // Windows' own D3D11 runtime calls private helpers such as CompatValue.
    const bool chainable = (index >= 9 && index <= 11) || index == 16 || index == 18;
    FARPROC target = !reentrant && g_chain && chainable ? GetProcAddress(g_chain, exports[index]) : nullptr;
    if (!target) target = GetProcAddress(system, exports[index]);
    if (target == nullptr) {
        const DWORD error = GetLastError();
        loader_log(L"Cheeky loader: Windows' DXGI (%ls) has no export %hs (Win32=%lu).", g_system_path, exports[index], error);
        SetLastError(error ? error : ERROR_PROC_NOT_FOUND);
        return nullptr;
    }
    // Do not permanently bypass the chain when resolving during its initialization.
    if (!reentrant) InterlockedExchangePointer(&cheeky_dxgi_targets[index], reinterpret_cast<void*>(target));
    return target;
}
}

namespace {
// SetAppCompatStringPointer before DllMain: Windows' compatibility layer announces its settings to the module named
// dxgi.dll. Windows' own cannot be loaded at that moment (the load fails with ERROR_NOT_FOUND). The answer is 0, which is
// safe for any x64 function that returns an integer or nothing.
constexpr unsigned kCompatString = 7;
ULONG_PTR compat_string_before_attach() noexcept { return 0; }
}

extern "C" {
// Read by the MASM thunks. Interlocked publication avoids torn/stale writes.
__declspec(align(8)) void* cheeky_dxgi_targets[ARRAYSIZE(exports)]{};

// The MASM thunks' resolver: their signatures are unknown, so a target that cannot be had ends the process (logged).
FARPROC cheeky_dxgi_resolve(unsigned index) noexcept {
    const DWORD error = GetLastError();
    if (!g_attached && index == kCompatString) {
        prepare();
        log_early(index);
        SetLastError(error);
        return reinterpret_cast<FARPROC>(&compat_string_before_attach);
    }
    const FARPROC target = resolve(index);
    if (target == nullptr) missing_system_export(index);
    SetLastError(error);
    return target;
}
}

namespace {
// The target of a typed wrapper: through the chain on the first level, Windows' own on a nested call (a hooked
// export bouncing back here). Null when it cannot be had (logged).
FARPROC typed_target(unsigned index) noexcept {
    if (g_forward_depth <= 1) return resolve(index);
    const HMODULE system = system_dxgi();
    if (system == nullptr) return nullptr;
    const FARPROC target = GetProcAddress(system, exports[index]);
    if (target == nullptr) {
        const DWORD error = GetLastError();
        loader_log(L"Cheeky loader: Windows' DXGI (%ls) has no export %hs (Win32=%lu).", g_system_path, exports[index], error);
        SetLastError(error ? error : ERROR_PROC_NOT_FOUND);
    }
    return target;
}

// The error a typed wrapper returns when its target cannot be had, after one log line naming the call.
HRESULT unavailable(unsigned index) noexcept {
    const DWORD error = GetLastError();
    loader_log(L"Cheeky loader: %hs returned an error to the game, as the line above says (Win32=%lu).", exports[index], error);
    return HRESULT_FROM_WIN32(error ? error : ERROR_PROC_NOT_FOUND);
}
}

extern "C" {
HRESULT WINAPI cheeky_proxy_CreateDXGIFactory(REFIID iid, void** factory) noexcept {
    ForwardCallScope scope;
    if (g_forward_depth > 2) {
        if (factory) *factory = nullptr;
        return static_cast<HRESULT>(0x887A0001L); // DXGI_ERROR_INVALID_CALL
    }
    using Fn = HRESULT (WINAPI*)(REFIID, void**);
    const DWORD entry_error = GetLastError();
    const FARPROC target = typed_target(9);
    if (!target) { if (factory) *factory = nullptr; return unavailable(9); }
    SetLastError(entry_error);
    const HRESULT result = reinterpret_cast<Fn>(target)(iid, factory);
    const DWORD error = GetLastError();
    if (SUCCEEDED(result) && !g_loading_chain && g_system_loading == 0 && g_forward_depth == 1) cheeky_bootstrap_after_factory();
    SetLastError(error);
    return result;
}

HRESULT WINAPI cheeky_proxy_CreateDXGIFactory1(REFIID iid, void** factory) noexcept {
    ForwardCallScope scope;
    if (g_forward_depth > 2) {
        if (factory) *factory = nullptr;
        return static_cast<HRESULT>(0x887A0001L);
    }
    using Fn = HRESULT (WINAPI*)(REFIID, void**);
    const DWORD entry_error = GetLastError();
    const FARPROC target = typed_target(10);
    if (!target) { if (factory) *factory = nullptr; return unavailable(10); }
    SetLastError(entry_error);
    const HRESULT result = reinterpret_cast<Fn>(target)(iid, factory);
    const DWORD error = GetLastError();
    if (SUCCEEDED(result) && !g_loading_chain && g_system_loading == 0 && g_forward_depth == 1) cheeky_bootstrap_after_factory();
    SetLastError(error);
    return result;
}

HRESULT WINAPI cheeky_proxy_CreateDXGIFactory2(UINT flags, REFIID iid, void** factory) noexcept {
    ForwardCallScope scope;
    if (g_forward_depth > 2) {
        if (factory) *factory = nullptr;
        return static_cast<HRESULT>(0x887A0001L);
    }
    using Fn = HRESULT (WINAPI*)(UINT, REFIID, void**);
    const DWORD entry_error = GetLastError();
    const FARPROC target = typed_target(11);
    if (!target) { if (factory) *factory = nullptr; return unavailable(11); }
    SetLastError(entry_error);
    const HRESULT result = reinterpret_cast<Fn>(target)(flags, iid, factory);
    const DWORD error = GetLastError();
    if (SUCCEEDED(result) && !g_loading_chain && g_system_loading == 0 && g_forward_depth == 1) cheeky_bootstrap_after_factory();
    SetLastError(error);
    return result;
}

HRESULT WINAPI cheeky_proxy_DXGIDeclareAdapterRemovalSupport() noexcept {
    ForwardCallScope scope;
    if (g_forward_depth > 2) return static_cast<HRESULT>(0x887A0001L);
    using Fn = HRESULT (WINAPI*)();
    const DWORD entry_error = GetLastError();
    const FARPROC target = typed_target(16);
    if (!target) return unavailable(16);
    SetLastError(entry_error);
    return reinterpret_cast<Fn>(target)();
}

HRESULT WINAPI cheeky_proxy_DXGIGetDebugInterface1(UINT flags, REFIID iid, void** output) noexcept {
    ForwardCallScope scope;
    if (g_forward_depth > 2) {
        if (output) *output = nullptr;
        return static_cast<HRESULT>(0x887A0001L);
    }
    using Fn = HRESULT (WINAPI*)(UINT, REFIID, void**);
    const DWORD entry_error = GetLastError();
    const FARPROC target = typed_target(18);
    if (!target) { if (output) *output = nullptr; return unavailable(18); }
    SetLastError(entry_error);
    return reinterpret_cast<Fn>(target)(flags, iid, output);
}
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        prepare();
        // First line of the log, whatever happens next (GitHub #80: a crash left no log at all).
        loader_log(L"Cheeky loader %ls (DCS Control build of Cheeky's dxgi.dll) attached in process %lu.",
            CHEEKY_DCSC_LOADER_VERSION, GetCurrentProcessId());
        cheeky_bootstrap_attach(module);
        g_attached = true;
        // Start early, but perform all DLL loading and graphics work on a worker.
        // In particular, never wait for that worker in this entry point.
        cheeky_bootstrap_start(CheekyBootstrapHost::standalone);
    }
    return TRUE;
}
