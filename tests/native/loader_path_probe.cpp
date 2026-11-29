// The OpenXR loader's own path handling (OpenXR-SDK src/common: platform_utils.hpp, filesystem_utils.cpp) on an
// XR_API_LAYER_PATH folder, one step at a time, as the loader reads an explicit layer:
//   env      GetEnvironmentVariableW, converted to UTF-8 (PlatformUtilsGetEnv)
//   exists   FileSysUtilsPathExists on that UTF-8 folder
//   list     FileSysUtilsFindFilesInPath (the manifest is among the files)
//   open     std::ifstream on the UTF-8 manifest path (manifest_file.cpp opens every manifest this way)
//   library  the manifest's absolute library_path: FileSysUtilsIsAbsolutePath and FileSysUtilsPathExists
//   load     LoadLibraryExW of utf8_to_wide(library_path), with the flags of loader_platform.hpp
// Built twice: with std::filesystem (as DCS 2.9.32's Visualizer.dll is: its imports and code show the STL's
// filesystem functions, no FindFirstFileW loop of its own) and with the loader's Win32 fallback
// (DISABLE_STD_FILESYSTEM). The process keeps the CRT's "C" locale, as DCS does (edCore.dll calls
// setlocale(LC_ALL, "C")). DCS.exe has no UTF-8 activeCodePage in its manifest.
//
// loader_path_probe --self-test <scratch folder>: builds layer folders named in ASCII, with a letter of the ANSI code
// page (é), a Polish letter, and CJK letters; checks that every step passes for the ASCII folder and that a non-ASCII
// folder fails to open its manifest (the step DCS Control works around by deploying the layers to an ASCII folder).
// The DLL a manifest names is loader_path_dll.dll next to this program. Exit 0 when the expectations hold.
#include "filesystem_utils.hpp"
#include "platform_utils.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

// The loader defines this in its logger; the probe prints it.
void LogPlatformUtilsError(const std::string& message) { std::printf("platform utils: %s\n", message.c_str()); }

namespace {
#ifdef DISABLE_STD_FILESYSTEM
const char* const kMode = "win32-fallback";
#else
const char* const kMode = "std-filesystem";
#endif

struct Steps {
    bool env = false, exists = false, list = false, open = false, library = false, load = false;
};

std::wstring Here() {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring dir(self);
    return dir.substr(0, dir.find_last_of(L'\\'));
}

bool WriteWide(const std::wstring& path, const std::string& bytes) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
    return true;
}

std::string JsonEscape(const std::string& utf8) {
    std::string out;
    for (char c : utf8) {
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    return out;
}

// One layer folder: <root>\<name>\layers\probe.json naming <root>\<name>\loader_path_dll.dll (UTF-8, absolute).
std::wstring MakeLayerFolder(const std::wstring& root, const std::wstring& name) {
    const std::wstring base = root + L"\\" + name;
    const std::wstring layers = base + L"\\layers";
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(base.c_str(), nullptr);
    CreateDirectoryW(layers.c_str(), nullptr);
    const std::wstring dll = base + L"\\loader_path_dll.dll";
    CopyFileW((Here() + L"\\loader_path_dll.dll").c_str(), dll.c_str(), FALSE);
    const std::string manifest = "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_TEST_path\",\"library_path\":\"" +
                                 JsonEscape(wide_to_utf8(dll)) + "\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"path probe\"}}";
    WriteWide(layers + L"\\probe.json", manifest);
    return layers;
}

Steps Probe(const std::wstring& folder) {
    Steps s;
    SetEnvironmentVariableW(L"XR_API_LAYER_PATH", folder.c_str());
    const std::string env = PlatformUtilsGetEnv("XR_API_LAYER_PATH");
    s.env = utf8_to_wide(env) == folder;
    try { s.exists = FileSysUtilsPathExists(env); } catch (...) { s.exists = false; }
    try {
        std::vector<std::string> files;
        s.list = FileSysUtilsFindFilesInPath(env, files) && std::find(files.begin(), files.end(), "probe.json") != files.end();
    } catch (...) { s.list = false; }
    std::string manifestPath;
    FileSysUtilsCombinePaths(env, "probe.json", manifestPath);
    {
        std::ifstream json(manifestPath, std::ifstream::in);
        s.open = json.is_open();
    }
    // library_path as the JSON holds it (UTF-8), read here with a wide open so this step does not depend on "open".
    const std::wstring dll = folder.substr(0, folder.find_last_of(L'\\')) + L"\\loader_path_dll.dll";
    const std::string library = wide_to_utf8(dll);
    try { s.library = FileSysUtilsIsAbsolutePath(library) && FileSysUtilsPathExists(library); } catch (...) { s.library = false; }
    if (HMODULE m = LoadLibraryExW(utf8_to_wide(library).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR)) {
        s.load = true;
        FreeLibrary(m);
    }
    return s;
}

const char* Word(bool ok) { return ok ? "ok" : "FAIL"; }

void Print(const char* label, const Steps& s) {
    std::printf("%s %-8s env=%s exists=%s list=%s open=%s library=%s load=%s\n", kMode, label, Word(s.env), Word(s.exists),
                Word(s.list), Word(s.open), Word(s.library), Word(s.load));
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring(argv[1]) == L"--self-test") {
        const std::wstring root = argv[2];
        struct Case { const char* label; std::wstring name; bool ascii; };
        const Case cases[] = {
            {"ascii", L"Jose", true},
            {"ansi-cp", L"José", false},     // é: in Windows-1252 and every Western code page
            {"polish", L"Łukasz", false},    // Ł: not in Windows-1252
            {"cjk", L"张伟", false},      // not in any single-byte code page
        };
        int failures = 0;
        std::printf("ANSI code page %u, CRT locale C\n", GetACP());
        for (const auto& c : cases) {
            const Steps s = Probe(MakeLayerFolder(root, c.name));
            Print(c.label, s);
            // The loader never gets past the manifest for a non-ASCII folder; LoadLibraryExW itself is wide.
            const bool expected = c.ascii ? (s.env && s.exists && s.list && s.open && s.library && s.load) : (s.env && !s.open && s.load);
            if (!expected) {
                std::printf("  unexpected for %s\n", c.label);
                ++failures;
            }
        }
        return failures;
    }
    if (argc == 2) {
        Print("folder", Probe(argv[1]));
        return 0;
    }
    std::printf("loader_path_probe --self-test <scratch folder> | loader_path_probe <layer folder>\n");
    return 2;
}
