// Where the tests that need DCS's own compiled shaders (*.meta2) read them. Read only, always, and in this order:
//   1. Saved Games\DCS\metashaders2, the live cache. It belongs to the pilot: a DCS update, a repair or a shader mod
//      empties it and DCS refills it with only what it compiles itself, so it may hold nothing, or no tree shader.
//   2. QV_META2_DIR=<folder of *.meta2>: a saved copy of such a cache (keep the DCS build it came from in its name).
//   3. the caches DCS ships with its maps: <install>\Mods\terrains\<map>\misc\metacache\base (dcs_install.h finds the
//      install: DCS_BIN, DCS_ROOT, Steam, registry; DCS_ROOT=none: not read).
// A test takes the first source that holds the shader it needs, and prints which. What it then compares does not depend
// on the source. Nothing found anywhere: the test skips or fails as it did with the live cache alone.
#pragma once

namespace shsrc {

struct Source {
  std::string name;                // printed
  std::vector<std::wstring> dirs;  // folders of *.meta2
  bool shipped = false;            // the maps' caches (their install folder: dcsinstall::Root())
};
inline bool IsDir(const std::wstring& d) {
  const DWORD a = d.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(d.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
inline std::wstring LiveDir() {
  wchar_t prof[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  return n && n < MAX_PATH ? std::wstring(prof) + L"\\Saved Games\\DCS\\metashaders2" : std::wstring();
}
// fn(full path) for every *.meta2 of a folder until it returns true.
template <class Fn>
bool EachFile(const std::wstring& dir, Fn fn) {
  WIN32_FIND_DATAW fd;
  const HANDLE h = FindFirstFileW((dir + L"\\*.meta2").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  bool stop = false;
  do stop = !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fn(dir + L"\\" + fd.cFileName);
  while (!stop && FindNextFileW(h, &fd));
  FindClose(h);
  return stop;
}
// The sources that exist on this PC, in the order above.
inline std::vector<Source> Sources() {
  std::vector<Source> v;
  if (IsDir(LiveDir())) v.push_back({"Saved Games metashaders2", {LiveDir()}});
  if (const std::wstring d = dcsinstall::EnvVar(L"QV_META2_DIR"); !d.empty()) {
    if (IsDir(d)) v.push_back({"QV_META2_DIR", {d}});
    else printf("  shader source: QV_META2_DIR is not a folder: %ls\n", d.c_str());
  }
  if (dcsinstall::Found()) {
    Source s{"DCS's shipped map caches", {}, true};
    const std::wstring t = dcsinstall::Root() + L"Mods\\terrains\\";
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((t + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
      do {
        if (fd.cFileName[0] == L'.') continue;
        if (const std::wstring d = t + fd.cFileName + L"\\misc\\metacache\\base"; IsDir(d)) s.dirs.push_back(d);
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
    if (!s.dirs.empty()) v.push_back(s);
  }
  return v;
}
// The first *.meta2 file over the sources (or in one of them) for which fn(path) is true.
template <class Fn>
std::wstring Find(const std::vector<Source>& from, Fn fn, std::string* name = nullptr) {
  std::wstring hit;
  for (const Source& s : from)
    for (const std::wstring& d : s.dirs)
      if (EachFile(d, [&](const std::wstring& f) { return fn(f) ? (hit = f, true) : false; })) {
        if (name) *name = s.name;
        printf("  shader source: %s: %ls\n", s.name.c_str(), hit.c_str());
        return hit;
      }
  return hit;
}
// The effect of a cache file, lower case ("metashaders/terrain/5.1/speedtree5.1.fx"), read here on its own: the pick
// must not lean on bb_pack.h's reader, which the tests are to check.
inline std::string EffectOf(const std::wstring& path) {
  std::string head(size_t{1} << 16, '\0');
  const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return {};
  DWORD got = 0;
  const bool ok = ReadFile(f, &head[0], static_cast<DWORD>(head.size()), &got, nullptr) != 0;
  CloseHandle(f);
  head.resize(ok ? got : 0);
  const size_t a = head.find("metashaders/");
  if (a == std::string::npos) return {};
  std::string fx = head.substr(a, head.find('|', a) - a);
  for (char& c : fx) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return fx;
}
inline bool IsTree(const std::wstring& f) {
  const std::string e = EffectOf(f);
  return e.find("speedtree") != std::string::npos && e.find("shadow") == std::string::npos;
}
inline bool IsTreeShadow(const std::wstring& f) {
  const std::string e = EffectOf(f);
  return e.find("speedtree") != std::string::npos && e.find("shadow") != std::string::npos;
}

}  // namespace shsrc
