// DCSVR paths (patch 0040): Quad Views' own folders and log by their wide paths, so a Windows user folder with letters
// outside the ANSI code page (a Polish or CJK user name) still gets its log and settings.
//
// Upstream found the layer's folder with GetModuleFileNameA, %LOCALAPPDATA% with getenv and opened the log with
// std::ofstream(std::string): each goes through the ANSI code page, so a letter it lacks became '?' and the log folder
// was never found (tested: "José" worked on Windows-1252, "Łukasz" and "张伟" did not). std::filesystem::path::string()
// also throws for such a letter, and the layer called it to log the configuration file it reads.
// Header-only: compiled into the layer (framework/entry.cpp, layer.cpp) and by tests/quadviews-paths.
#pragma once

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace dcsvr::paths {

// UTF-8 text of a path, for the log (which is UTF-8) and for matching against UTF-8 settings. Never throws.
inline std::string Utf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}
inline std::string Utf8(const std::filesystem::path& path) { return Utf8(path.native()); }

// A path for Log(fmt::format(...)): UTF-8, with '%' doubled, since Log passes its text to vsnprintf as the format (a
// folder named "100%" would otherwise be read as a conversion).
inline std::string ForLog(const std::filesystem::path& path) {
    std::string out;
    for (const char c : Utf8(path)) {
        out += c;
        if (c == '%') out += '%';
    }
    return out;
}

// The full path of a module (nullptr: the executable), however long.
inline std::filesystem::path ModulePath(HMODULE module) {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0) return {};
        if (n < buffer.size()) { buffer.resize(n); return buffer; }
        if (buffer.size() >= 32768) return {};
        buffer.resize(buffer.size() * 2);
    }
}

// The folder of the module that holds <address> (the layer's DLL).
inline std::filesystem::path ModuleFolder(const void* address) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &module))
        return {};
    return ModulePath(module).parent_path();
}

// %LOCALAPPDATA% as the process has it now (wide); empty when it is not set (upstream crashed there).
inline std::filesystem::path LocalAppData() {
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (length <= 1) return {};
    std::wstring value(length, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", value.data(), length);
    if (n == 0 || n >= length) return {};
    value.resize(n);
    return value;
}

// <folder>\<file> for a file of Quad Views' own folder under %LOCALAPPDATA% (settings.cfg, the coverage dumps); empty
// when the folder is (no %LOCALAPPDATA%): the caller skips the file instead of using a path relative to the current
// folder (review of the 0.7.3 candidate, layers finding 7).
inline std::filesystem::path UserFile(const std::filesystem::path& folder, const wchar_t* file) {
    if (folder.empty() || !file || !*file) return {};
    return folder / file;
}

// Creates <folder> (its parent must exist, as %LOCALAPPDATA% does) and opens <folder>\<file> for the log, emptied as
// upstream did (std::ios_base::ate on a std::ofstream). True when the log is open.
inline bool OpenLog(std::ofstream& log, const std::filesystem::path& folder, const std::wstring& file) {
    if (folder.empty()) return false;
    CreateDirectoryW(folder.c_str(), nullptr);
    log.open(folder / file, std::ios_base::ate);
    return log.is_open();
}

}  // namespace dcsvr::paths
