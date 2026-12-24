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

// Head angle: DCS's two centering commands reach Quad Views, only while head angle is on, and a failure there never
// stops the callbacks chained with it (here the CPU optimizations' tick and the height above the ground).
const char* const kRecenterPrelude = R"LUA(
now, wantedNow, recenters, agls, starts, reads, LOG, events = 0, true, 0, 0, 0, 0, {}, {}
os.clock = function() return now end
os.getenv = function(n) return n == 'DCSVR_HEAD_FOCUS' and '1' or nil end
lfs = {writedir = function() return 'X:\\none\\' end, attributes = function() return nil end}
log = {INFO = 1, ERROR = 2, WARNING = 3, write = function(s, l, m) LOG[#LOG + 1] = m end}
local fns = {
  luaopen_DcsQvCull = function() return true end,
  DcsQvCull_Recenter = function() recenters = recenters + 1 end,
  DcsQvCull_RecenterWanted = function() return wantedNow end,
  DcsQvCull_AglWanted = function() return true end,
  DcsQvCull_Agl = function() agls = agls + 1 end,
  DcsQvCull_AudioWanted = function() starts = starts + 1 return false end,
  DcsQvCull_AudioAircraft = function() end, DcsQvCull_AudioState = function() end}
package.loadlib = function(p, n) return fns[n] end
Export = {LoGetAltitudeAboveGroundLevel = function() return 100 end}
actions = {iCommandViewCenter = 36, iHeadTrackerPosReset = 216}
Input = {getEnvTable = function() return {Actions = actions} end,
         getInputActions = function() reads = reads + 1 return events end}
package.loaded.Input = Input
DCS = {setUserCallbacks = function(c) CB = c end}
function frames(n, action)
  events = action and {{action = 5}, {action = action}} or {}
  for i = 1, n do now = now + 0.25 CB.onSimulationFrame() end
end
function headLog() local n = 0 for _, m in ipairs(LOG) do if m:find('Head angle', 1, true) then n = n + 1 end end return n end
)LUA";
struct RecenterCase { const char* name; const char* before; const char* after; };
const RecenterCase kRecenterCases[] = {
    {"both centering commands, once per press",
     "", "CB.onSimulationStart() frames(3, 36) frames(1) frames(3, 216) frames(2, 7) frames(1) "
     "return recenters == 2 and agls == 10 and headLog() == 0"},
    {"DCS's input is not read while head angle is off, and is again once it is on",
     "wantedNow = false", "CB.onSimulationStart() frames(4, 36) local none = reads == 0 and recenters == 0 wantedNow = true "
     "frames(1) frames(1, 216) return none and reads == 2 and recenters == 1"},
    {"one command missing: the other still works",
     "actions.iCommandViewCenter = nil", "CB.onSimulationStart() frames(1, 36) frames(1) frames(1, 216) "
     "return recenters == 1 and headLog() == 0"},
    {"no command in DCS: one log line, nothing read",
     "actions = {}", "CB.onSimulationStart() frames(3, 36) CB.onSimulationStart() frames(2) "
     "return reads == 0 and recenters == 0 and headLog() == 1 and agls == 5"},
    {"no Input module: one log line, the other callbacks go on",
     "package.loaded.Input = nil package.preload.Input = function() error('gone') end",
     "CB.onSimulationStart() frames(5) return headLog() == 1 and agls == 5 and starts > 0"},
    {"a failing input read ends only this part, with one log line",
     "", "CB.onSimulationStart() frames(1, 36) Input.getInputActions = function() reads = reads + 1 error('broken') end reads = 0 "
     "frames(5) return recenters == 1 and reads == 1 and headLog() == 1 and agls == 6"},
    {"an input read that returns nothing ends only this part",
     "Input.getInputActions = function() end", "CB.onSimulationStart() frames(5) return headLog() == 1 and agls == 5"},
};
void RunRecenter(const Lua& f, const std::wstring& exe) {
  const std::string hook = Narrow(exe) + "..\\lua\\DcsQvCull.lua";
  for (const RecenterCase& c : kRecenterCases) {
    State L = f.newState();
    f.openLibs(L);
    std::string got = "the hook did not run";
    const auto run = [&](const std::string& code) {
      return f.loadString(L, code.c_str()) == 0 && f.pcall(L, 0, 1, 0) == 0;
    };
    bool ok = run(std::string(kRecenterPrelude) + c.before) && f.loadFile(L, hook.c_str()) == 0 && f.pcall(L, 0, 0, 0) == 0;
    ok = ok && run(std::string("local ok = (function() ") + c.after +
                   " end)() return (ok and 'ok' or 'no') .. ' recenters ' .. recenters .. ' reads ' .. reads .. ' agl ' .. "
                   "agls .. ' log ' .. tostring(LOG[#LOG])");
    if (const char* s = f.toLString(L, -1, nullptr)) got = s;
    Check(ok && got.rfind("ok", 0) == 0, (std::string("Lua hook, view centering: ") + c.name).c_str());
    if (!ok || got.rfind("ok", 0) != 0) printf("     (%s)\n", got.c_str());
    f.closeState(L);
  }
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
  if (f.newState && f.openLibs && f.loadString && f.loadFile && f.pcall && f.toLString && f.closeState) RunRecenter(f, exe);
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
