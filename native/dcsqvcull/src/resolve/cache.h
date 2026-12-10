// Content-gated resolution (update-robust plan §2.5): the per-module cache.
//
// %LOCALAPPDATA%\DcsControl\resolve\<module>-<stamp>-<sizeOfImage>-<textDigest>.json, written by the payload after a
// full resolution. The key is the PE stamp, SizeOfImage and the digest of the code sections (pe.h TextDigest): the
// stamp alone never selects an entry. What a hit gives is only where to look: the resolver skips the scans and runs
// every verification again at the cached places (masked hashes, call targets, extraction agreement). If one of them
// fails, the whole entry is dropped and the module is resolved from scratch. A corrupt file, another manifest version
// or another key is ignored. Nothing here can make a dependency Verified. Header-only, C++17.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace resolve {
namespace cache {

constexpr int kFormat = 1;
inline std::wstring g_dir;          // tests: their own folder; empty: %LOCALAPPDATA%\DcsControl\resolve
inline bool g_disabled = false;     // tests: no cache at all

struct Key {
  std::wstring module;
  uint32_t stamp = 0, size = 0;
  uint64_t text = 0;
};
struct DepEntry {
  std::string id, state;
  uint32_t rva = 0;
  int64_t value = 0;
  std::vector<uint32_t> sites;
};
struct File {
  uint64_t manifest = 0;
  Key key;
  std::vector<DepEntry> deps;
};

inline std::wstring Dir() {
  if (!g_dir.empty()) return g_dir;
  wchar_t b[MAX_PATH] = {};
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", b, MAX_PATH);
  if (!n || n >= MAX_PATH) return std::wstring();
  return std::wstring(b) + L"\\DcsControl\\resolve";
}
inline std::wstring PathFor(const Key& k) {
  const std::wstring d = Dir();
  if (d.empty()) return d;
  wchar_t name[160];
  swprintf_s(name, L"\\%s-%08x-%x-%016llx.json", k.module.c_str(), k.stamp, k.size,
             static_cast<unsigned long long>(k.text));
  return d + name;
}

// ---- Writing --------------------------------------------------------------------------------------------------

inline std::string Narrow(const std::wstring& w) {
  std::string s;
  for (wchar_t c : w) s += c < 0x80 ? static_cast<char>(c) : '?';
  return s;
}
inline std::string Hex(uint64_t v) {
  char b[24];
  snprintf(b, sizeof(b), "%llx", static_cast<unsigned long long>(v));
  return b;
}
inline std::string Serialize(const File& f) {
  std::string s = "{\n  \"format\": 1,\n  \"manifest\": \"" + Hex(f.manifest) + "\",\n  \"module\": \"" +
                  Narrow(f.key.module) + "\",\n  \"stamp\": \"" + Hex(f.key.stamp) + "\",\n  \"size\": \"" +
                  Hex(f.key.size) + "\",\n  \"text\": \"" + Hex(f.key.text) + "\",\n  \"deps\": [";
  for (size_t i = 0; i < f.deps.size(); ++i) {
    const DepEntry& d = f.deps[i];
    std::string sites;
    for (size_t k = 0; k < d.sites.size(); ++k) sites += (k ? "," : "") + Hex(d.sites[k]);
    s += std::string(i ? ",\n" : "\n") + "    {\"id\": \"" + d.id + "\", \"state\": \"" + d.state + "\", \"rva\": \"" +
         Hex(d.rva) + "\", \"value\": \"" + Hex(static_cast<uint64_t>(d.value)) + "\", \"sites\": \"" + sites + "\"}";
  }
  return s + "\n  ]\n}\n";
}
inline bool CreateDirs(const std::wstring& dir) {
  for (size_t i = 3; i <= dir.size(); ++i)
    if (i == dir.size() || dir[i] == L'\\') {
      const std::wstring part = dir.substr(0, i);
      if (!CreateDirectoryW(part.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
  return true;
}
// Written to a temporary file and moved into place (a reader never sees half a file). False: nothing written.
inline bool Write(const File& f) {
  if (g_disabled) return false;
  const std::wstring path = PathFor(f.key);
  if (path.empty() || !CreateDirs(Dir())) return false;
  const std::string text = Serialize(f);
  const std::wstring tmp = path + L".tmp";
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD put = 0;
  const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &put, nullptr) && put == text.size();
  CloseHandle(h);
  if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  return true;
}

// ---- Reading (a strict reader of the format above: anything else is corrupt) ------------------------------------

class Reader {
 public:
  explicit Reader(const std::string& s) : s_(s) {}
  bool Ws() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_;
    return i_ < s_.size();
  }
  bool Eat(char c) { return Ws() && s_[i_] == c ? (++i_, true) : false; }
  bool Peek(char c) { return Ws() && s_[i_] == c; }
  bool Str(std::string& out) {
    if (!Eat('"')) return false;
    out.clear();
    while (i_ < s_.size() && s_[i_] != '"') {
      if (s_[i_] == '\\' || static_cast<unsigned char>(s_[i_]) < 0x20) return false;
      out += s_[i_++];
    }
    return i_ < s_.size() && s_[i_++] == '"';
  }
  bool Int(int& out) {
    if (!Ws()) return false;
    size_t j = i_;
    while (j < s_.size() && s_[j] >= '0' && s_[j] <= '9') ++j;
    if (j == i_ || j - i_ > 6) return false;
    out = atoi(s_.substr(i_, j - i_).c_str());
    i_ = j;
    return true;
  }
  bool End() { return !Ws(); }

 private:
  const std::string& s_;
  size_t i_ = 0;
};
inline bool ParseHex(const std::string& s, uint64_t& out) {
  if (s.empty() || s.size() > 16) return false;
  out = 0;
  for (char c : s) {
    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (d < 0) return false;
    out = out << 4 | static_cast<uint64_t>(d);
  }
  return true;
}
inline bool Parse(const std::string& text, File& f) {
  Reader r(text);
  std::string k, v;
  int format = 0;
  uint64_t x = 0;
  if (!r.Eat('{') || !r.Str(k) || k != "format" || !r.Eat(':') || !r.Int(format) || format != kFormat) return false;
  const char* fields[] = {"manifest", "module", "stamp", "size", "text"};
  for (const char* name : fields) {
    if (!r.Eat(',') || !r.Str(k) || k != name || !r.Eat(':') || !r.Str(v)) return false;
    if (k == "module") {
      f.key.module.assign(v.begin(), v.end());
      continue;
    }
    if (!ParseHex(v, x)) return false;
    if (k == "manifest") f.manifest = x;
    else if (k == "stamp") f.key.stamp = static_cast<uint32_t>(x);
    else if (k == "size") f.key.size = static_cast<uint32_t>(x);
    else f.key.text = x;
  }
  if (!r.Eat(',') || !r.Str(k) || k != "deps" || !r.Eat(':') || !r.Eat('[')) return false;
  while (!r.Peek(']')) {
    if (!f.deps.empty() && !r.Eat(',')) return false;
    DepEntry d;
    const char* dfields[] = {"id", "state", "rva", "value", "sites"};
    if (!r.Eat('{')) return false;
    for (int i = 0; i < 5; ++i) {
      if ((i && !r.Eat(',')) || !r.Str(k) || k != dfields[i] || !r.Eat(':') || !r.Str(v)) return false;
      if (i == 0) d.id = v;
      else if (i == 1) d.state = v;
      else if (i == 2) {
        if (!ParseHex(v, x) || x > 0xffffffffu) return false;
        d.rva = static_cast<uint32_t>(x);
      } else if (i == 3) {
        if (!ParseHex(v, x)) return false;
        d.value = static_cast<int64_t>(x);
      } else {
        size_t at = 0;
        while (at < v.size()) {
          const size_t comma = v.find(',', at);
          const std::string part = v.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
          if (!ParseHex(part, x) || x > 0xffffffffu) return false;
          d.sites.push_back(static_cast<uint32_t>(x));
          if (comma == std::string::npos) break;
          at = comma + 1;
        }
      }
    }
    if (!r.Eat('}')) return false;
    f.deps.push_back(d);
  }
  return r.Eat(']') && r.Eat('}') && r.End();
}

// The entry for this key and manifest version, or false (none, unreadable, corrupt, another key or version).
inline bool Read(const Key& k, uint64_t manifest, File& out) {
  if (g_disabled) return false;
  const std::wstring path = PathFor(k);
  if (path.empty()) return false;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  std::string text;
  char buf[4096];
  DWORD got = 0;
  while (text.size() < (1u << 20) && ReadFile(h, buf, sizeof(buf), &got, nullptr) && got) text.append(buf, got);
  CloseHandle(h);
  File f;
  if (!Parse(text, f) || f.manifest != manifest || f.key.stamp != k.stamp || f.key.size != k.size ||
      f.key.text != k.text || _wcsicmp(f.key.module.c_str(), k.module.c_str()) != 0)
    return false;
  out = f;
  return true;
}

}  // namespace cache
}  // namespace resolve
