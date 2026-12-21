// DCS Control: tests of the Cheeky DXGI loader's GitHub #80 changes (patches/cheeky/dcs_dxgi_proxy.cpp). Each mode runs
// in a fresh process (one ctest each): the loader is copied into its own folder as dxgi.dll, with the fake host beside it,
// and Windows' own dxgi.dll is not loaded before the loader loads it. CPU only: factories, no device.
//   race            16 threads make the first DXGI calls at once (shipping loader)
//   early           a DLL calls CreateDXGIFactory1 from its DllMain (shipping loader)
//   reentrant       the "system" DXGI (a fixture, test-hooks loader) calls back into the loader while it is being loaded,
//                   and another thread calls in meanwhile: no fail-fast, both calls forwarded
//   private-first   the first call is a private export (MASM thunk) and the fixture calls a factory during that load: no
//                   chain start or host wait inside the load, the thunk passes five arguments and the last error
//   missing         the system DXGI cannot be loaded: the typed calls return an error, the log says why; a private
//                   export (child process) stops the process only after its log line
//   missing-export  the system DXGI lacks CreateDXGIFactory2: an error and a log line naming the export
#include <Windows.h>
#include <dxgi1_2.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace {
using StatusFn = unsigned (*)();
using FactoryFn = HRESULT (WINAPI*)(REFIID, void**);
using Factory2Fn = HRESULT (WINAPI*)(UINT, REFIID, void**);
using RemovalFn = HRESULT (WINAPI*)();
using ValueFn = LONG (*)(unsigned);

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::wstring read_log(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    require(bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xff && static_cast<unsigned char>(bytes[1]) == 0xfe,
        "loader log missing or without its UTF-16 mark");
    return std::wstring(reinterpret_cast<const wchar_t*>(bytes.data() + 2), (bytes.size() - 2) / sizeof(wchar_t));
}

size_t count(const std::wstring& text, const std::wstring& part) {
    size_t found = 0;
    for (size_t at = text.find(part); at != std::wstring::npos; at = text.find(part, at + 1)) ++found;
    return found;
}

std::string narrow(const std::wstring& text) {
    std::string out;
    for (wchar_t c : text) out += c < 128 ? static_cast<char>(c) : '?';
    return out;
}

void require_line(const std::wstring& log, const std::wstring& part) {
    require(log.find(part) != std::wstring::npos, "loader log lacks \"" + narrow(part) + "\"; log:\n" + narrow(log));
}

unsigned wait_for_start(StatusFn status) {
    const ULONGLONG deadline = GetTickCount64() + 15000;
    while (status() == 1 && GetTickCount64() < deadline) Sleep(10);
    return status();
}

struct Fixture {
    fs::path directory, loader, log;
};

// host null: no Cheeky host beside the loader (startup status 3), so nothing calls DXGI before the test does.
Fixture make_fixture(const wchar_t* proxy, const wchar_t* host, const wchar_t* extra = nullptr) {
    wchar_t executable[32768]{};
    require(GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable)) != 0, "test executable path");
    Fixture fixture;
    fixture.directory = fs::path(executable).parent_path() /
        (L"loader-fixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(fixture.directory / L"CheekyFoveatedDLSS");
    fixture.loader = fixture.directory / L"dxgi.dll";
    fixture.log = fixture.directory / L"CheekyFoveatedDLSS-Loader.log";
    fs::copy_file(proxy, fixture.loader);
    if (host) fs::copy_file(host, fixture.directory / L"CheekyFoveatedDLSS" / L"CheekyFoveatedDLSSHost.dll");
    if (extra) fs::copy_file(extra, fixture.directory / fs::path(extra).filename());
    return fixture;
}

HMODULE load_loader(const Fixture& fixture) {
    require(GetModuleHandleW(L"dxgi.dll") == nullptr, "a dxgi.dll was loaded before the test (the test must start fresh)");
    const HMODULE loader = LoadLibraryExW(fixture.loader.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(loader != nullptr, "loader failed to load");
    return loader;
}

template <class Fn> Fn proc(HMODULE module, const char* name) {
    const auto value = reinterpret_cast<Fn>(GetProcAddress(module, name));
    require(value != nullptr, std::string("export missing: ") + name);
    return value;
}

void release(void* object) {
    if (object) static_cast<IUnknown*>(object)->Release();
}

void check_start_line(const std::wstring& log) {
    require_line(log, L"Cheeky loader 0.5.4-dcsc.");
    require_line(log, L"(DCS Control build of Cheeky's dxgi.dll) attached in process " + std::to_wstring(GetCurrentProcessId()));
}

int race(const wchar_t* proxy, const wchar_t* host) {
    const auto fixture = make_fixture(proxy, host);
    const HMODULE loader = load_loader(fixture);
    const auto create1 = proc<FactoryFn>(loader, "CreateDXGIFactory1");
    const auto create2 = proc<Factory2Fn>(loader, "CreateDXGIFactory2");
    const HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::vector<HRESULT> results(16, E_PENDING);
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < results.size(); ++i)
        threads.emplace_back([&, i] {
            WaitForSingleObject(go, INFINITE);
            void* factory{};
            results[i] = i % 2 ? create1(__uuidof(IDXGIFactory1), &factory) : create2(0, __uuidof(IDXGIFactory2), &factory);
            release(factory);
        });
    SetEvent(go);
    for (auto& thread : threads) thread.join();
    for (const HRESULT result : results) require(SUCCEEDED(result), "a racing first DXGI call failed");
    require(wait_for_start(proc<StatusFn>(loader, "CheekyBootstrap_Status")) == 2, "host startup");
    const auto log = read_log(fixture.log);
    check_start_line(log);
    require(count(log, L"Windows' DXGI loaded from ") == 1, "Windows' DXGI was not published exactly once:\n" + narrow(log));
    require(log.find(L"fail-fast") == std::wstring::npos && log.find(L"returned an error") == std::wstring::npos, "an error was logged:\n" + narrow(log));
    std::puts("PASS loader: 16 racing first DXGI calls forwarded, one publication, version line logged");
    return 0;
}

int early(const wchar_t* proxy, const wchar_t* early_dll) {
    // No host: the DllMain call below is the first DXGI call of the process (it loads Windows' DXGI under the loader lock).
    const auto fixture = make_fixture(proxy, nullptr, early_dll);
    const HMODULE loader = load_loader(fixture);
    require(wait_for_start(proc<StatusFn>(loader, "CheekyBootstrap_Status")) == 3, "no host: startup status 3");
    const HMODULE early_module = LoadLibraryExW((fixture.directory / fs::path(early_dll).filename()).c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(early_module != nullptr, "the early fixture failed to load");
    const auto value = proc<ValueFn>(early_module, "CheekyLoaderEarly_Value");
    require(value(0) == 1, "the early fixture made no DXGI call from its DllMain");
    std::printf("CreateDXGIFactory1 from DllMain returned 0x%08lx\n", static_cast<unsigned long>(value(1)));
    void* factory{};
    require(SUCCEEDED(proc<FactoryFn>(loader, "CreateDXGIFactory1")(__uuidof(IDXGIFactory1), &factory)), "CreateDXGIFactory1 after the early call");
    release(factory);
    const auto log = read_log(fixture.log);
    check_start_line(log);
    require(log.find(L"fail-fast") == std::wstring::npos, "fail-fast logged:\n" + narrow(log));
    std::puts("PASS loader: a DXGI call from another DLL's DllMain is forwarded, later calls work");
    return 0;
}

int reentrant(const wchar_t* proxy, const wchar_t* fake_system) {
    // No host: the main thread's call is the one that loads the "system" DXGI.
    const auto fixture = make_fixture(proxy, nullptr, fake_system);
    const auto fake_path = fixture.directory / fs::path(fake_system).filename();
    SetEnvironmentVariableW(L"CHEEKY_TEST_SYSTEM_DXGI", fake_path.c_str());
    const std::wstring event_name = L"CheekyLoaderTestLoad-" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"CHEEKY_TEST_LOAD_EVENT", event_name.c_str());
    const HANDLE loading = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
    require(loading != nullptr, "event");
    const HMODULE loader = load_loader(fixture);
    const auto create1 = proc<FactoryFn>(loader, "CreateDXGIFactory1");
    const auto create2 = proc<Factory2Fn>(loader, "CreateDXGIFactory2");
    // Another thread calls in while the "system" DXGI is being loaded (the fixture signals, then holds the load 300 ms).
    HRESULT other = E_PENDING;
    std::thread racer([&] {
        WaitForSingleObject(loading, INFINITE);
        void* factory{};
        other = create2(0, __uuidof(IDXGIFactory2), &factory);
        release(factory);
    });
    void* factory{};
    const HRESULT first = create1(__uuidof(IDXGIFactory1), &factory);
    release(factory);
    racer.join();
    require(SUCCEEDED(first), "the first CreateDXGIFactory1 failed");
    require(SUCCEEDED(other), "CreateDXGIFactory2 on another thread during the load failed");
    const HMODULE fake = GetModuleHandleW(fake_path.c_str());
    require(fake != nullptr, "the system DXGI fixture was not loaded");
    const auto value = proc<ValueFn>(fake, "CheekyLoaderFakeSystem_Value");
    require(value(0) == 1, "the fixture made no call back into the loader during its load");
    require(value(1) >= 1, "the call made during the load was not forwarded to the system DXGI (fixture export not reached)");
    require(value(2) == S_FALSE, "the call made during the load did not return the fixture's result");
    const auto log = read_log(fixture.log);
    check_start_line(log);
    require_line(log, L"Cheeky loader: a DXGI call made while " + fake_path.wstring() + L" was loading (a program reacting to the load) was forwarded to it.");
    require(count(log, L"Windows' DXGI loaded from ") == 1, "Windows' DXGI was not published exactly once:\n" + narrow(log));
    require(log.find(L"fail-fast") == std::wstring::npos && log.find(L"returned an error") == std::wstring::npos, "an error was logged:\n" + narrow(log));
    std::puts("PASS loader: a call made during the system DXGI load and one from another thread are forwarded, no fail-fast");
    return 0;
}

int private_first(const wchar_t* proxy, const wchar_t* fake_system) {
    const auto fixture = make_fixture(proxy, nullptr, fake_system);
    const auto fake_path = fixture.directory / fs::path(fake_system).filename();
    SetEnvironmentVariableW(L"CHEEKY_TEST_SYSTEM_DXGI", fake_path.c_str());
    const HMODULE loader = load_loader(fixture);
    using CompatFn = unsigned long long (*)(unsigned long long, unsigned long long, unsigned long long, unsigned long long, unsigned long long);
    const auto compat = proc<CompatFn>(loader, "CompatValue");
    const ULONGLONG started = GetTickCount64();
    for (unsigned pass = 0; pass < 2; ++pass) {   // the first resolves (and loads), the second uses the cached target
        SetLastError(7);
        const auto value = compat(1, 10, 100, 1000, 10000);
        const DWORD error = GetLastError();
        require(value == 1 + 20 + 300 + 4000 + 50000, "the thunk did not pass five arguments (pass " + std::to_string(pass) + ")");
        require(error == 1234, "the thunk did not leave the target's last error (pass " + std::to_string(pass) + ", got " + std::to_string(error) + ")");
    }
    require(GetTickCount64() - started < 5000, "the private call waited for the host inside the load");
    const auto fake_value = proc<ValueFn>(GetModuleHandleW(fake_path.c_str()), "CheekyLoaderFakeSystem_Value");
    require(fake_value(0) == 1 && fake_value(2) == S_FALSE, "the factory call made during the load was not forwarded");
    const auto log = read_log(fixture.log);
    require_line(log, L"was loading (a program reacting to the load) was forwarded to it.");
    require(log.find(L"fail-fast") == std::wstring::npos, "fail-fast logged:\n" + narrow(log));
    std::puts("PASS loader: a private export first, a factory call during its load forwarded, five arguments and the last error passed");
    return 0;
}

int missing(const wchar_t* proxy, const wchar_t* host, const wchar_t* self_mode) {
    const auto fixture = make_fixture(proxy, host);
    const auto absent = fixture.directory / L"absent" / L"dxgi.dll";
    SetEnvironmentVariableW(L"CHEEKY_TEST_SYSTEM_DXGI", absent.c_str());
    const HMODULE loader = load_loader(fixture);
    void* factory = reinterpret_cast<void*>(1);
    const HRESULT first = proc<FactoryFn>(loader, "CreateDXGIFactory1")(__uuidof(IDXGIFactory1), &factory);
    require(FAILED(first) && factory == nullptr, "CreateDXGIFactory1 did not fail cleanly without the system DXGI");
    factory = reinterpret_cast<void*>(1);
    require(FAILED(proc<Factory2Fn>(loader, "CreateDXGIFactory2")(0, __uuidof(IDXGIFactory2), &factory)) && factory == nullptr, "CreateDXGIFactory2");
    require(FAILED(proc<RemovalFn>(loader, "DXGIDeclareAdapterRemovalSupport")()), "DXGIDeclareAdapterRemovalSupport");
    wait_for_start(proc<StatusFn>(loader, "CheekyBootstrap_Status"));
    auto log = read_log(fixture.log);
    check_start_line(log);
    require_line(log, L"Cheeky loader: could not load " + absent.wstring() + L" (Win32=");
    require_line(log, L"CreateDXGIFactory1 returned an error to the game, as the line above says (Win32=");
    require(log.find(L"fail-fast") == std::wstring::npos, "a typed call fail-fasted:\n" + narrow(log));
    // A private export (unknown signature) still stops the process, after its log line: in a child process, without
    // Windows Error Reporting's dialog (CHEEKY_TEST_NO_FAILFAST: the test build exits with the fail-fast status).
    SetEnvironmentVariableW(L"CHEEKY_TEST_NO_FAILFAST", L"1");
    wchar_t executable[32768]{};
    GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    std::wstring command = L"\"" + std::wstring(executable) + L"\" " + self_mode + L" \"" + fixture.loader.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process), "child process");
    require(WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0, "child process did not end");
    DWORD code{};
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    require(code == 0xC0000602u, "the private export did not stop the process with the fail-fast status (exit " + std::to_string(code) + ")");
    log = read_log(fixture.log);
    require_line(log, L"Cheeky loader: could not load " + absent.wstring());
    require_line(log, L"CompatValue cannot be forwarded to Windows' DXGI");
    std::puts("PASS loader: without the system DXGI the typed calls return errors, the log names the module and the error, a private export stops only after its line");
    return 0;
}

// Child of "missing": loads the loader already in the fixture and calls a private export.
int missing_child(const wchar_t* loader_path) {
    const HMODULE loader = LoadLibraryExW(loader_path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(loader != nullptr, "child: loader");
    proc<void (*)()>(loader, "CompatValue")();
    return 3; // not reached
}

int missing_export(const wchar_t* proxy, const wchar_t* host) {
    const auto fixture = make_fixture(proxy, host);
    wchar_t system[MAX_PATH]{};
    require(GetSystemDirectoryW(system, ARRAYSIZE(system)) != 0, "system folder");
    const auto version = fs::path(system) / L"version.dll"; // a real system DLL without DXGI's exports
    SetEnvironmentVariableW(L"CHEEKY_TEST_SYSTEM_DXGI", version.c_str());
    const HMODULE loader = load_loader(fixture);
    void* factory = reinterpret_cast<void*>(1);
    require(FAILED(proc<Factory2Fn>(loader, "CreateDXGIFactory2")(0, __uuidof(IDXGIFactory2), &factory)) && factory == nullptr, "CreateDXGIFactory2 without the export");
    wait_for_start(proc<StatusFn>(loader, "CheekyBootstrap_Status"));
    const auto log = read_log(fixture.log);
    require_line(log, L"Cheeky loader: Windows' DXGI (" + version.wstring() + L") has no export CreateDXGIFactory2 (Win32=127)");
    require_line(log, L"CreateDXGIFactory2 returned an error to the game");
    std::puts("PASS loader: a missing export returns an error and is named in the log with the Windows error");
    return 0;
}
}

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    try {
        require(argc >= 3, "Usage: loader-tests race|early|reentrant|missing|missing-export <proxy.dll> <fake-host.dll> [fixture.dll]");
        const std::wstring mode = argv[1];
        if (mode == L"missing-child") return missing_child(argv[2]);
        require(argc >= 4, "proxy and fake host required");
        if (mode == L"race") return race(argv[2], argv[3]);
        if (mode == L"early") { require(argc == 5, "early fixture required"); return early(argv[2], argv[4]); }
        if (mode == L"reentrant") { require(argc == 5, "system DXGI fixture required"); return reentrant(argv[2], argv[4]); }
        if (mode == L"private-first") { require(argc == 5, "system DXGI fixture required"); return private_first(argv[2], argv[4]); }
        if (mode == L"missing") return missing(argv[2], argv[3], L"missing-child");
        if (mode == L"missing-export") return missing_export(argv[2], argv[3]);
        throw std::runtime_error("unknown mode");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL loader: %s (Win32=%lu)\n", error.what(), GetLastError());
        return 1;
    }
}
