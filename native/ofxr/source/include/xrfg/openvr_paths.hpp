#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace xrfg {

// The first path under "runtime" in SteamVR's openvrpaths.vrpath, a UTF-8 JSON
// file; empty when there is none. A letter may stand as itself or as \uXXXX.
[[nodiscard]] inline std::wstring openvr_runtime_from_vrpath(std::string_view text) {
    const std::size_t key = text.find("\"runtime\"");
    const std::size_t open = key == text.npos ? key : text.find('[', key);
    const std::size_t first = open == text.npos ? open : text.find('"', open);
    const std::size_t last = first == text.npos ? first : text.find('"', first + 1);
    if (last == text.npos || last == first + 1) {
        return {};
    }
    const std::string_view utf8 = text.substr(first + 1, last - first - 1);
    const int length = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring raw(static_cast<std::size_t>(length), L'\0');
    static_cast<void>(MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), raw.data(), length));
    const auto escaped_unit = [&](std::size_t at) -> int {
        int unit = 0;
        for (std::size_t digit = at; digit < at + 4; ++digit) {
            const wchar_t c = digit < raw.size() ? raw[digit] : L'\0';
            const int value = c >= L'0' && c <= L'9' ? c - L'0'
                : c >= L'a' && c <= L'f'             ? c - L'a' + 10
                : c >= L'A' && c <= L'F'             ? c - L'A' + 10
                                                     : -1;
            if (value < 0) {
                return -1;
            }
            unit = unit * 16 + value;
        }
        return unit;
    };
    std::wstring path;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const wchar_t next = raw[i] == L'\\' && i + 1 < raw.size() ? raw[i + 1] : L'\0';
        if (next == L'\\' || next == L'/') {
            path.push_back(next);
            ++i;
        } else if (const int unit = next == L'u' ? escaped_unit(i + 2) : -1; unit > 0) {
            path.push_back(static_cast<wchar_t>(unit));
            i += 5;
        } else {
            path.push_back(raw[i]);
        }
    }
    return path;
}

// SteamVR's folder, from that file in the user's local application data: where
// SteamVR registers itself and looks itself, not the registry.
[[nodiscard]] inline std::wstring openvr_runtime_path() {
    std::wstring file(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", file.data(), static_cast<DWORD>(file.size()));
    if (length == 0 || length >= file.size()) {
        return {};
    }
    file.resize(length);
    file += L"\\openvr\\openvrpaths.vrpath";
    FILE* handle = nullptr;
    if (_wfopen_s(&handle, file.c_str(), L"rb") != 0 || handle == nullptr) {
        return {};
    }
    std::string text;
    char buffer[4096];
    for (std::size_t read; (read = fread(buffer, 1, sizeof(buffer), handle)) != 0;) {
        text.append(buffer, read);
    }
    fclose(handle);
    return openvr_runtime_from_vrpath(text);
}

} // namespace xrfg
