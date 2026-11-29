// R63 lua-cpath-separator: the Lua hook loads the loader by its exact path (package.loadlib), so a Saved Games /
// write-dir path containing ';' (legal in folder names; Lua splits package.cpath on it) still loads the module.
// Runs lua\DcsQvCull.lua in DCS's own lua.dll (Lua 5.1) with lfs / log stubbed and a stand-in loader
// (qv_fake_payload.dll, which exports luaopen_DcsQvCull) under a folder named "qv r63;lua".
// Blind-spot audit 2026-11-29 C2: the same with a write dir outside ASCII ("qv é ü ø 日本", a Windows account
// named that way). lfs.writedir() gives UTF-8 (DCS's edCore.dll converts every path with CP_UTF8 only), and DCS's
// lua.dll turns a UTF-8 path into UTF-16 for LoadLibraryW (package.loadlib) and for io.open: the module loads.
#pragma once

namespace r63lua {

using State = void*;
using NewStateFn = State (*)();
using OpenLibsFn = void (*)(State);
using LoadStringFn = int (*)(State, const char*);
using LoadFileFn = int (*)(State, const char*);
using PcallFn = int (*)(State, int, int, int);
using ToLStringFn = const char* (*)(State, int, size_t*);
using SetTopFn = void (*)(State, int);
using CloseFn = void (*)(State);

std::wstring ExeDir() {
  wchar_t p[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, p, MAX_PATH);
  std::wstring s(p);
  return s.substr(0, s.find_last_of(L'\\') + 1);
}

std::string Narrow(const std::wstring& w) {
  std::string s;
  for (wchar_t c : w) s += static_cast<char>(c < 128 ? c : '?');
  return s;
}

std::string Utf8(const std::wstring& w) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// The hook run in a fresh state with lfs.writedir() = root (as UTF-8); its first two log lines.
struct Lua {
  NewStateFn newState;
  OpenLibsFn openLibs;
  LoadStringFn loadString;
  LoadFileFn loadFile;
  PcallFn pcall;
  ToLStringFn toLString;
  SetTopFn setTop;
  CloseFn closeState;
};
bool RunHook(const Lua& f, const std::wstring& exe, const std::wstring& root, std::string& first) {
  const std::wstring mod = root + L"Scripts\\DcsQvCull\\";
  CreateDirectoryW(root.c_str(), nullptr);
  CreateDirectoryW((root + L"Scripts").c_str(), nullptr);
  CreateDirectoryW(mod.c_str(), nullptr);
  const bool copied = CopyFileW((exe + L"qv_fake_payload.dll").c_str(), (mod + L"DcsQvCull.dll").c_str(), FALSE) != 0;
  bool ok = false;
  if (copied) {
    State L = f.newState();
    f.openLibs(L);
    const std::string prelude = "lfs = {writedir = function() return [[" + Utf8(root) +
                                "]] end}\nLOG = {}\nlog = {INFO = 1, ERROR = 2, write = function(s, l, m) LOG[#LOG + 1] = "
                                "m end}\n";
    ok = f.loadString(L, prelude.c_str()) == 0 && f.pcall(L, 0, 0, 0) == 0;
    const std::string hook = Narrow(exe) + "..\\lua\\DcsQvCull.lua";
    ok = ok && f.loadFile(L, hook.c_str()) == 0 && f.pcall(L, 0, 0, 0) == 0;
    if (ok && f.loadString(L, "return tostring(LOG[1]) .. ' | ' .. tostring(LOG[2])") == 0 && f.pcall(L, 0, 1, 0) == 0) {
      size_t n = 0;
      const char* s = f.toLString(L, -1, &n);
      if (s) first.assign(s, n);
      f.setTop(L, 0);
    }
    f.closeState(L);
  }
  // The stand-in stays loaded by Lua's handle until the state closed; then the folder can go.
  DeleteFileW((mod + L"DcsQvCull.dll").c_str());
  RemoveDirectoryW(mod.c_str());
  RemoveDirectoryW((root + L"Scripts").c_str());
  RemoveDirectoryW(root.c_str());
  return copied && ok;
}

void Run() {
  HMODULE lua = dcsinstall::Found() ? LoadLibraryW((dcsinstall::Bin() + L"lua.dll").c_str()) : nullptr;
  if (!lua) {
    dcsinstall::Skip("R63 Lua hook with ';' and non-ASCII letters in the write dir (DCS's lua.dll)");
    return;
  }
  Lua f{reinterpret_cast<NewStateFn>(GetProcAddress(lua, "luaL_newstate")),
        reinterpret_cast<OpenLibsFn>(GetProcAddress(lua, "luaL_openlibs")),
        reinterpret_cast<LoadStringFn>(GetProcAddress(lua, "luaL_loadstring")),
        reinterpret_cast<LoadFileFn>(GetProcAddress(lua, "luaL_loadfile")),
        reinterpret_cast<PcallFn>(GetProcAddress(lua, "lua_pcall")),
        reinterpret_cast<ToLStringFn>(GetProcAddress(lua, "lua_tolstring")),
        reinterpret_cast<SetTopFn>(GetProcAddress(lua, "lua_settop")),
        reinterpret_cast<CloseFn>(GetProcAddress(lua, "lua_close"))};
  const std::wstring exe = ExeDir();
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  if (!f.newState || !f.openLibs || !f.loadString || !f.loadFile || !f.pcall || !f.toLString || !f.setTop ||
      !f.closeState || GetFileAttributesW((exe + L"qv_fake_payload.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
    QvSkip("R63 Lua hook: lua.dll exports or the stand-in module unavailable\n");
  } else {
    std::string first;
    const bool ok = RunHook(f, exe, std::wstring(tmp) + L"qv r63;lua" + std::to_wstring(GetCurrentProcessId()) + L"\\", first);
    printf("     (Lua hook log: %s)\n", first.c_str());
    Check(ok && first.rfind("native module loaded", 0) == 0,
          "R63 Lua hook: a write dir with ';' (\"qv r63;lua\") still loads the module (exact path, no package.cpath)");
    // C2: letters outside ASCII and outside the ANSI code page (a Windows account named so).
    first.clear();
    const bool ok2 = RunHook(f, exe,
                             std::wstring(tmp) + L"qv é ü ø 日本 " + std::to_wstring(GetCurrentProcessId()) + L"\\",
                             first);
    printf("     (Lua hook log, non-ASCII write dir: %s)\n", first.c_str());
    Check(ok2 && first.rfind("native module loaded", 0) == 0,
          "C2 Lua hook: a non-ASCII write dir (\"qv \xc3\xa9 \xc3\xbc \xc3\xb8 \xe6\x97\xa5\xe6\x9c\xac\", UTF-8 from lfs.writedir) "
          "still loads the module (DCS's lua.dll: UTF-8 to LoadLibraryW)");
  }
  FreeLibrary(lua);
}

}  // namespace r63lua
