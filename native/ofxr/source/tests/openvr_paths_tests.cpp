// SteamVR's folder read from openvrpaths.vrpath, with letters outside ASCII in
// the user's folder, in the library's and both ways JSON may write them.
#include "xrfg/openvr_paths.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
int g_failed = 0;
void check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAILED: " << what << '\n';
        ++g_failed;
    }
}
} // namespace

int main() {
    using xrfg::openvr_runtime_from_vrpath;
    check(openvr_runtime_from_vrpath(
              "{\"config\":[\"C:\\\\Steam\\\\config\"],\"runtime\" : [\n\t\"C:\\\\Steam\\\\steamapps\\\\common\\\\SteamVR\"\n],\"version\":1}") ==
              L"C:\\Steam\\steamapps\\common\\SteamVR",
        "a plain path");
    const std::wstring wanted = L"D:\\\u0418\u0433\u0440\u044b \u00e9\\SteamVR";
    check(openvr_runtime_from_vrpath(
              "{\"runtime\":[\"D:\\\\\xD0\x98\xD0\xB3\xD1\x80\xD1\x8B \xC3\xA9\\\\SteamVR\"]}") == wanted,
        "letters as UTF-8");
    check(openvr_runtime_from_vrpath(
              "{\"runtime\":[\"D:\\\\\\u0418\\u0433\\u0440\\u044B \\u00e9\\\\SteamVR\"]}") == wanted,
        "letters as \\uXXXX");
    check(openvr_runtime_from_vrpath("{\"runtime\":[\"D:\\/SteamVR\"]}") == L"D:/SteamVR", "an escaped slash");
    check(openvr_runtime_from_vrpath("{\"runtime\":[\"D:\\\\u00e9\"]}") == L"D:\\u00e9",
        "a folder named like an escape");
    check(openvr_runtime_from_vrpath("{\"runtime\":[]}").empty() &&
              openvr_runtime_from_vrpath("{\"runtime\":[\"\"]}").empty() &&
              openvr_runtime_from_vrpath("{}").empty() &&
              openvr_runtime_from_vrpath("{\"runtime\":[\"D:").empty(),
        "nothing there");

    // The user's folder, outside every Windows code page at once.
    const std::filesystem::path local = std::filesystem::current_path() /
        L"openvr-paths-\u041f\u0438\u043b\u043e\u0442-\u00e9-\u98db\u884c";
    std::error_code error;
    std::filesystem::create_directories(local / L"openvr", error);
    {
        std::ofstream file(local / L"openvr" / L"openvrpaths.vrpath", std::ios::binary);
        file << "{\"runtime\":[\"D:\\\\\xD0\x98\xD0\xB3\xD1\x80\xD1\x8B \xC3\xA9\\\\SteamVR\"]}";
    }
    SetEnvironmentVariableW(L"LOCALAPPDATA", local.c_str());
    check(xrfg::openvr_runtime_path() == wanted, "the file in the user's folder");
    std::filesystem::remove_all(local, error);
    check(xrfg::openvr_runtime_path().empty(), "no file");
    if (g_failed == 0) {
        std::cout << "OpenVR path tests passed\n";
    }
    return g_failed == 0 ? 0 : 1;
}
