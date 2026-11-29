// Quad Views' own log and folders under a Windows user folder with letters outside the ANSI code page (patch 0040,
// native/quadviews/dcsvr_paths.h). The same calls as framework/entry.cpp: %LOCALAPPDATA% read wide, the
// Quad-Views-Foveated folder made, Quad-Views-Foveated.log opened and written; for ASCII, Polish (Ł, not in
// Windows-1252) and CJK folder names. Also: the layer's own folder by its wide path, the executable's name as UTF-8, and
// a path with '%' made safe for Log's vsnprintf. Upstream's sequence (getenv, CreateDirectoryA, ofstream(string)) is
// run as well and its result printed, not asserted: it depends on this PC's ANSI code page.
// qv_paths_test <scratch folder>
#define _CRT_SECURE_NO_WARNINGS  // upstream's getenv, run for the printout
#include "dcsvr_paths.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool FileHas(const std::filesystem::path& file, const std::string& text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, file.c_str(), L"rb") != 0 || !f) return false;
    std::string data(4096, '\0');
    data.resize(fread(data.data(), 1, data.size(), f));
    fclose(f);
    return data.find(text) != std::string::npos;
}

// Upstream's framework/entry.cpp before patch 0040, for the printout.
bool UpstreamLogOpens() {
    const char* env = getenv("LOCALAPPDATA");
    if (!env) return false;
    try {
        const auto folder = std::filesystem::path(env) / "Quad-Views-Foveated";
        CreateDirectoryA(folder.string().c_str(), nullptr);
        std::ofstream log;
        log.open((folder / "Quad-Views-Foveated-upstream.log").string(), std::ios_base::ate);
        return log.is_open();
    } catch (...) { return false; }
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::printf("qv_paths_test <scratch folder>\n");
        return 2;
    }
    const std::filesystem::path root = argv[1];
    std::filesystem::create_directories(root);
    std::printf("ANSI code page %u\n", GetACP());
    struct Case { const char* label; std::wstring name; };
    const Case cases[] = {{"ascii", L"Jose"}, {"polish", L"\u0141ukasz"}, {"cjk", L"\u5f20\u4f1f"}};
    for (const auto& c : cases) {
        const std::filesystem::path local = root / c.name / L"AppData" / L"Local";
        std::filesystem::create_directories(local);
        SetEnvironmentVariableW(L"LOCALAPPDATA", local.c_str());
        _wputenv_s(L"LOCALAPPDATA", local.c_str());  // the CRT's copy, which upstream's getenv reads
        Check(dcsvr::paths::LocalAppData() == local, (std::string(c.label) + ": LOCALAPPDATA read wide").c_str());
        const std::filesystem::path folder = dcsvr::paths::LocalAppData() / "Quad-Views-Foveated";
        {
            std::ofstream log;
            const bool open = dcsvr::paths::OpenLog(log, folder, L"Quad-Views-Foveated.log");
            Check(open, (std::string(c.label) + ": the log opens").c_str());
            log << "--> xrNegotiateLoaderApiLayerInterface\n";
        }
        Check(FileHas(folder / L"Quad-Views-Foveated.log", "xrNegotiateLoaderApiLayerInterface"),
              (std::string(c.label) + ": the log is written in its folder").c_str());
        const std::string text = dcsvr::paths::ForLog(folder / L"settings.cfg");
        Check(!text.empty() && dcsvr::paths::Utf8(folder) == text.substr(0, text.find("\\settings.cfg")),
              (std::string(c.label) + ": the configuration path is logged as UTF-8, without throwing").c_str());
        std::printf("     upstream's sequence: log %s\n", UpstreamLogOpens() ? "opens" : "does NOT open");
    }
    // Without LOCALAPPDATA: no log, no crash (upstream built a path from a null pointer).
    SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
    {
        std::ofstream log;
        Check(dcsvr::paths::LocalAppData().empty() && !dcsvr::paths::OpenLog(log, {}, L"Quad-Views-Foveated.log"), "no LOCALAPPDATA: no log");
        // Patch 0041 (review of the 0.7.3 candidate, layers finding 7): no settings.cfg and no coverage dump either,
        // instead of paths relative to the current folder.
        const std::filesystem::path none;  // localAppData without %LOCALAPPDATA%
        Check(dcsvr::paths::UserFile(none, L"settings.cfg").empty() && dcsvr::paths::UserFile(none, L"dcsvr-coverage-mask.bmp").empty(),
              "no LOCALAPPDATA: no settings.cfg or dump path");
        const std::filesystem::path folder(L"C:\\Users\\\u0141ukasz\\AppData\\Local\\Quad-Views-Foveated");
        Check(dcsvr::paths::UserFile(folder, L"settings.cfg") == folder / L"settings.cfg" && dcsvr::paths::UserFile(folder, L"settings.cfg").is_absolute(),
              "with LOCALAPPDATA: settings.cfg in Quad Views' folder");
    }
    // The layer's folder and the executable's name, wide.
    Check(dcsvr::paths::ModuleFolder(&g_failures) == dcsvr::paths::ModulePath(nullptr).parent_path(), "the module's folder by its wide path");
    Check(dcsvr::paths::Utf8(dcsvr::paths::ModulePath(nullptr).filename()) == "qv_paths_test.exe", "the executable's name as UTF-8");
    Check(dcsvr::paths::ForLog(std::filesystem::path(L"C:\\100%\\x")) == "C:\\100%%\\x", "'%' doubled for Log");
    Check(dcsvr::paths::Utf8(std::filesystem::path(L"\u5f20")) == "\xe5\xbc\xa0", "UTF-8 bytes");
    std::printf("%s\n", g_failures ? "FAILED" : "PASSED");
    return g_failures;
}
