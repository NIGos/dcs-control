// Offline checks of the loader (loader.cpp): payload swap against DCS exit,
// previous session log kept. Built and run by build_test.bat with
// qv_fake_payload.dll next to it.
#include "../src/loader.cpp"
#include <thread>

namespace {
int g_fail = 0;
void Check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++g_fail;
}
std::atomic<int> g_starts{0};
std::atomic<bool> g_exitDuringStop{false};

bool WriteText(const std::wstring& path, const char* text) {
  FILE* f = _wfopen(path.c_str(), L"wb");
  if (!f) return false;
  fputs(text, f);
  fclose(f);
  return true;
}
std::string ReadText(const std::wstring& path) {
  std::string s;
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return s;
  char buf[256];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}
}  // namespace

std::atomic<int> g_startResult{0};
extern "C" __declspec(dllexport) void QvTestStarted() { g_starts.fetch_add(1); }
extern "C" __declspec(dllexport) int QvTestStartResult() { return g_startResult.load(); }

namespace {
// R62: the loader's lines written while f runs (g_log pointed at a temporary file).
template <class F>
std::string Logged(const std::wstring& dir, F f) {
  const std::wstring path = dir + L"captured.log";
  FILE* saved = g_log;
  FILE* cap = nullptr;
  if (_wfopen_s(&cap, path.c_str(), L"wb") != 0) cap = nullptr;
  g_log = cap;
  f();
  g_log = saved;
  if (cap) fclose(cap);
  std::string s = ReadText(path);
  DeleteFileW(path.c_str());
  fputs(s.c_str(), stdout);
  return s;
}
}  // namespace
// The old payload's Stop is running when DCS starts exiting (DcsQvCull_Shutdown
// sets g_exiting first, then gives up on the swap lock after 3 s).
extern "C" __declspec(dllexport) void QvTestStopping() {
  if (g_exitDuringStop.load()) g_exiting = true;
}

int main() {
  g_log = stdout;
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring here = exe;
  here = here.substr(0, here.find_last_of(L"\\/") + 1);
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  g_dir = std::wstring(tmp) + L"qv_loader_test_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(g_dir.c_str(), nullptr);
  CreateDirectoryW((g_dir + L"payload\\").c_str(), nullptr);
  const std::wstring fake = here + L"qv_fake_payload.dll";

  // L2: DCS exits while the previous payload stops -> the new one is not started.
  {
    const LoadResult r1 = LoadPayload(fake);
    const bool first = r1 == kLoadOk && g_starts.load() == 1 && g_stopActive != nullptr;
    Sleep(50);  // a new active_<tick>.dll name
    g_exitDuringStop = true;
    const LoadResult r2 = LoadPayload(fake);
    Check(first && r2 == kLoadFailed && g_starts.load() == 1 && g_stopActive == nullptr &&
              g_quiesceActive.load() == nullptr,
          "R59 L2 loader: DCS exiting during the previous payload's Stop -> the new payload is not started");
    g_exiting = false;
    g_exitDuringStop = false;
    // Not exiting: a swap still starts the new payload.
    Sleep(50);
    const LoadResult r3 = LoadPayload(fake);
    Sleep(50);
    const LoadResult r4 = LoadPayload(fake);
    Check(r3 == kLoadOk && r4 == kLoadOk && g_starts.load() == 3,
          "R59 L2 loader: an ordinary swap still stops the old payload and starts the new one");
  }

  // log-truncated-no-old: the previous session's log survives as DcsQvCull.prev.log.
  {
    const std::wstring log = g_dir + L"DcsQvCull.log", prev = g_dir + L"DcsQvCull.prev.log";
    WriteText(prev, "older session\n");
    WriteText(log, "crashed session\n");
    const bool moved = KeepPreviousLog(g_dir);
    const bool kept = ReadText(prev) == "crashed session\n" && GetFileAttributesW(log.c_str()) == INVALID_FILE_ATTRIBUTES;
    DeleteFileW(prev.c_str());
    const bool noLog = !KeepPreviousLog(g_dir);  // no log yet (first start): nothing to keep, no error
    Check(moved && kept && noLog, "R59 loader log: the previous session's DcsQvCull.log is kept as DcsQvCull.prev.log");
  }

  // R62 d1-loader-failure-invisible: a failed Start is not "starting payload" and not the active payload.
  {
    Sleep(50);
    g_startResult = 1;  // loader API version mismatch
    LoadResult r = kLoadOk;
    const std::string log = Logged(g_dir, [&] { r = LoadPayload(fake); });
    g_startResult = 0;
    Check(r == kLoadFailed && g_stopActive == nullptr && g_quiesceActive.load() == nullptr &&
              !g_mission.Active() && log.find("loader: starting payload") == std::string::npos &&
              log.find("loader: payload start reported an error (1)") != std::string::npos,
          "R62 loader: a payload whose Start fails is neither logged as started nor kept as the active payload");
    Sleep(50);
    const std::string ok = Logged(g_dir, [&] { r = LoadPayload(fake); });
    Check(r == kLoadOk && g_stopActive != nullptr && ok.find("loader: starting payload active_") != std::string::npos,
          "R62 loader: a payload that starts is logged as 'loader: starting payload' (the app's 'loaded' line)");
    // Out of retries on one file version: one terminal line.
    int retries = 0;
    bool done[kLoadAttempts] = {};
    const std::string gave = Logged(g_dir, [&] {
      for (int i = 0; i < kLoadAttempts; ++i) done[i] = DoneWithVersion(kLoadRetry, &retries);
    });
    bool early = false;
    for (int i = 0; i + 1 < kLoadAttempts; ++i) early = early || done[i];
    Check(!early && done[kLoadAttempts - 1] && retries == 0 &&
              gave.find("loader: payload not loaded (5 attempts failed)") != std::string::npos &&
              gave.find("loader started") == std::string::npos,
          "R62 loader: giving up on a payload version after 5 failed attempts is logged");
    retries = 2;
    Check(DoneWithVersion(kLoadOk, &retries) && retries == 0, "R62 loader: a load ends the version's retries");
  }

  // Blind-spot audit C5: the session's log stops at the cap, with one "log capped" line; nothing after it.
  {
    const size_t capSave = g_logCapBytes;
    g_logCapBytes = 1000;
    g_logBytes = 0;
    g_logCapped = false;
    const std::string capped = Logged(g_dir, [&] {
      for (int i = 0; i < 200; ++i) Logf("cap test line %03d", i);
    });
    size_t count = 0;
    for (size_t at = capped.find("log capped"); at != std::string::npos; at = capped.find("log capped", at + 1)) ++count;
    const size_t mark = capped.find("loader: log capped at");
    Check(count == 1 && mark != std::string::npos && capped.find("cap test line", mark) == std::string::npos &&
              capped.find("cap test line 000") != std::string::npos && capped.size() < 1000 + 200,
          "C5 loader log: stops at the cap with one 'log capped' line");
    g_logCapBytes = capSave;
    g_logBytes = 0;
    g_logCapped = false;
    const std::string after = Logged(g_dir, [&] { Logf("cap test after reset"); });
    Check(after.find("cap test after reset") != std::string::npos, "C5 loader log: a new log (reset) writes again");
  }

  // R62 d3-dev-reload-stale-timestamp: the load waits for an unchanged write time and keeps the settled one.
  {
    const std::wstring f = g_dir + L"settle.dll";
    WriteText(f, "x");
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &a);
    FILETIME now{};
    const bool stable = SettledWriteTime(f, a.ftLastWriteTime, 10, &now) &&
                        CompareFileTime(&now, &a.ftLastWriteTime) == 0;
    // The writer touches the file during the settle (a later write time).
    FILETIME later = a.ftLastWriteTime;
    ULARGE_INTEGER u{};
    u.LowPart = later.dwLowDateTime, u.HighPart = later.dwHighDateTime;
    u.QuadPart += 10000000ull;  // +1 s
    later.dwLowDateTime = u.LowPart, later.dwHighDateTime = u.HighPart;
    HANDLE h = CreateFileW(f.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           0, nullptr);
    const bool touched = h != INVALID_HANDLE_VALUE && SetFileTime(h, nullptr, nullptr, &later);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    const bool moving = !SettledWriteTime(f, a.ftLastWriteTime, 10, &now) && CompareFileTime(&now, &later) == 0;
    DeleteFileW(f.c_str());
    const bool gone = !SettledWriteTime(f, later, 10, &now);
    Check(stable && touched && moving && gone,
          "R62 loader: a payload still being written is not loaded until its write time holds over the settle");
  }

  // R62 d2-concurrent-dcs-log-lost: another process holding DcsQvCull.log -> this session logs to DcsQvCull.<pid>.log.
  {
    const std::wstring log = g_dir + L"DcsQvCull.log";
    FILE* other = _wfsopen(log.c_str(), L"w", _SH_DENYWR);  // the earlier DCS's handle
    const bool kept = !KeepPreviousLog(g_dir);  // the move fails while it is held
    std::wstring used;
    FILE* mine = OpenLog(g_dir, &used);
    const std::wstring pidLog = g_dir + L"DcsQvCull." + std::to_wstring(GetCurrentProcessId()) + L".log";
    const bool fallback = other && mine && used == pidLog;
    if (mine) fclose(mine);
    if (other) fclose(other);
    FILE* normal = OpenLog(g_dir, &used);
    const bool primary = normal && used == log;
    if (normal) fclose(normal);
    DeleteFileW(log.c_str());
    DeleteFileW(pidLog.c_str());
    Check(kept && fallback && primary,
          "R62 loader: a log held by another DCS process -> DcsQvCull.<pid>.log instead of no log at all");
  }

  // R77 pid-log-files-accumulate: old DcsQvCull.<pid>.log files are pruned at start (the newest kept, a held one
  // kept, our own open one kept, a stale one under our pid removed; other names untouched).
  {
    auto mk = [&](const std::wstring& name, int ageMin) {
      const std::wstring p = g_dir + name;
      WriteText(p, "x\n");
      HANDLE f = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
      FILETIME ft;
      GetSystemTimeAsFileTime(&ft);
      ULARGE_INTEGER u{{ft.dwLowDateTime, ft.dwHighDateTime}};
      u.QuadPart -= static_cast<ULONGLONG>(ageMin) * 60ull * 10000000ull;
      ft.dwLowDateTime = u.LowPart, ft.dwHighDateTime = u.HighPart;
      if (f != INVALID_HANDLE_VALUE) SetFileTime(f, nullptr, nullptr, &ft), CloseHandle(f);
      return p;
    };
    auto exists = [](const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; };
    const std::wstring a = mk(L"DcsQvCull.111.log", 30), b = mk(L"DcsQvCull.222.log", 20), c = mk(L"DcsQvCull.333.log", 10);
    const std::wstring held = mk(L"DcsQvCull.444.log", 40), prev = mk(L"DcsQvCull.prev.log", 50);
    const std::wstring stale = mk(L"DcsQvCull." + std::to_wstring(GetCurrentProcessId()) + L".log", 5);
    const std::wstring own = mk(L"DcsQvCull.555.log", 60);
    FILE* other = _wfsopen(held.c_str(), L"a", _SH_DENYWR);  // a DCS still running holds its fallback log
    const int n = PrunePidLogs(g_dir, own);
    if (other) fclose(other);
    const bool ok = n == 3 && !exists(a) && !exists(b) && exists(c) && exists(held) && exists(prev) && !exists(stale) &&
                    exists(own);
    for (const std::wstring& p : {a, b, c, held, prev, stale, own}) DeleteFileW(p.c_str());
    Check(ok, "R77 loader: old DcsQvCull.<pid>.log files are pruned at start (newest, held and own kept)");
  }

  // R62 a1-dev-path-maxpath: [Dev] PayloadPath read whole; too long / missing are told apart and reported once.
  {
    const std::wstring ini = g_dir + L"dev.ini";
    const std::wstring existing = g_dir + L"payload\\";  // a directory that exists
    std::wstring longPath = g_dir;
    while (longPath.size() < 300) longPath += L"deep_build_folder\\";
    longPath += L"DcsQvCullPayload.dll";
    WritePrivateProfileStringW(L"Dev", L"PayloadPath", longPath.c_str(), ini.c_str());
    const qvdev::DevPath tooLong = qvdev::ReadDevPath(L"PayloadPath", ini);
    WritePrivateProfileStringW(L"Dev", L"PayloadPath", (g_dir + L"nope.dll").c_str(), ini.c_str());
    const qvdev::DevPath missing = qvdev::ReadDevPath(L"PayloadPath", ini);
    WritePrivateProfileStringW(L"Dev", L"PayloadPath", existing.c_str(), ini.c_str());
    const qvdev::DevPath ok = qvdev::ReadDevPath(L"PayloadPath", ini);
    WritePrivateProfileStringW(L"Dev", L"PayloadPath", L"", ini.c_str());
    const qvdev::DevPath empty = qvdev::ReadDevPath(L"PayloadPath", ini);
    DeleteFileW(ini.c_str());
    Check(tooLong.state == qvdev::kDevTooLong && tooLong.path == longPath && missing.state == qvdev::kDevMissing &&
              ok.state == qvdev::kDevOk && empty.state == qvdev::kDevEmpty,
          "R62 dev path: a 260+ character path is read whole and refused as too long (was cut to 259, silently)");
    std::wstring last;
    const bool first = qvdev::ReportOnce(tooLong, &last), again = qvdev::ReportOnce(tooLong, &last);
    const bool other = qvdev::ReportOnce(missing, &last), cleared = !qvdev::ReportOnce(ok, &last) && last.empty();
    const bool back = qvdev::ReportOnce(missing, &last);
    Check(first && !again && other && cleared && back, "R62 dev path: an unusable path is logged once per value");
  }

  // GitHub #73: the parts-off word reaches DcsQvCull_OffParts once a payload starts, is 0 when its Start fails, and
  // DcsQvCull_OffPartName names each bit as the Engine page does.
  {
    Sleep(50);
    const bool started = LoadPayload(fake) == kLoadOk;
    const bool published = DcsQvCull_OffParts() == ((1ull << 3) | (1ull << 20));
    Sleep(50);
    g_startResult = 1;
    const bool failed = LoadPayload(fake) == kLoadFailed;
    g_startResult = 0;
    const bool zero = DcsQvCull_OffParts() == 0;
    Check(started && published && failed && zero,
          "GitHub #73 loader: the payload's parts-off word is read through DcsQvCull_OffParts, 0 after a failed start");
    Check(DcsQvCull_OffPartName(3) && strcmp(DcsQvCull_OffPartName(3), "Lock-free statistics counter") == 0 &&
              DcsQvCull_OffPartName(20) && strcmp(DcsQvCull_OffPartName(20), "Skip unused effects") == 0 &&
              DcsQvCull_OffPartName(qvstatus::kOffPartCount) == nullptr,
          "GitHub #73 loader: DcsQvCull_OffPartName gives the Engine page's names, nullptr past the last bit");
  }

  // D5 / F4: the registry's slot writes. A restore writes the original back only over the hook it wrote; another
  // value there (a hook on top of ours) stays. A slot write that faults returns false and leaves the registry usable.
  {
    void* slots[3] = {reinterpret_cast<void*>(0x1000), reinterpret_cast<void*>(0x2000), nullptr};
    void* const hookA = reinterpret_cast<void*>(0xA0A0);
    void* const foreign = reinterpret_cast<void*>(0xF0F0);
    void* orig = nullptr;
    const bool patched = ApiPatch(&slots[0], hookA, &orig) && slots[0] == hookA && orig == reinterpret_cast<void*>(0x1000);
    ApiRestore(&slots[0]);
    const bool restored = slots[0] == reinterpret_cast<void*>(0x1000);
    ApiPatch(&slots[1], hookA, &orig);
    slots[1] = foreign;  // another program hooked over ours
    ApiRestore(&slots[1]);
    const bool leftOnTop = slots[1] == foreign;
    // stale generation: the same rule
    ApiPatch(&slots[0], hookA, &orig);
    slots[0] = foreign;
    ++g_generation;
    RestoreStale();
    const bool staleLeft = slots[0] == foreign;
    // a slot that cannot be written (reserved, not committed): false; the registry lock is free afterwards
    void* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE, PAGE_NOACCESS);
    const bool faultRefused = page && !WriteSlot(static_cast<void**>(page), hookA);
    bool lockFree = g_regMutex.try_lock();
    if (lockFree) g_regMutex.unlock();
    if (page) VirtualFree(page, 0, MEM_RELEASE);
    Check(patched && restored && leftOnTop && staleLeft && lockFree && faultRefused,
          "D5 / F4 loader registry: restore only over our own hook; slot writes guarded, the registry lock never held "
          "after a fault");
  }

  // Unload menu hangar (menu_scene.h): the scene's pointer and path found in a small image shaped like DCS's, refused
  // when the code differs; the swap against a stand-in scene.
  {
    std::vector<uint64_t> mem(0x4000 / 8);
    auto* im = reinterpret_cast<uint8_t*>(mem.data());
    auto build = [&] {
      memset(im, 0, 0x4000);
      reinterpret_cast<IMAGE_DOS_HEADER*>(im)->e_lfanew = 0x80;
      auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(im + 0x80);
      nt->FileHeader.NumberOfSections = 3, nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
      nt->OptionalHeader.SizeOfImage = 0x4000;
      auto* sec = IMAGE_FIRST_SECTION(nt);
      const DWORD flags[3] = {IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_READ, IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE};
      for (int i = 0; i < 3; ++i) sec[i].VirtualAddress = 0x1000 * (i + 1), sec[i].Misc.VirtualSize = 0x1000, sec[i].Characteristics = flags[i];
      const uint8_t change[] = {0x48, 0x8B, 0xF9, 0x48, 0x81, 0xC1, 0x30, 0x03, 0, 0, 0xE8, 0, 0, 0, 0};
      memcpy(im + 0x1100, change, sizeof(change));
      uint8_t call[] = {0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0x4C, 0x8D, 0x05, 0, 0, 0, 0, 0x48, 0x8B, 0xD0, 0xE8, 0, 0, 0, 0};
      const int32_t scene = 0x3010 - (0x1200 + 7), name = 0x2020 - (0x1200 + 14), fn = 0x1100 - (0x1200 + 22);
      memcpy(call + 3, &scene, 4), memcpy(call + 10, &name, 4), memcpy(call + 18, &fn, 4);
      memcpy(im + 0x1200, call, sizeof(call));
      strcpy_s(reinterpret_cast<char*>(im + 0x2020), 16, "loadScene");
      const uint8_t reset[] = {0x48, 0x8B, 0x99, 0x50, 0x03, 0, 0};
      memcpy(im + 0x1400, reset, sizeof(reset));
      for (int i = 0; i < 2; ++i) {
        uint8_t shorten[] = {0x48, 0x8D, 0x8E, static_cast<uint8_t>(0x50 + 0x18 * i), 0x03, 0, 0, 0xE8, 0, 0, 0, 0};
        const int32_t to = 0x1800 - (0x1540 + 0x40 * i + 12);
        memcpy(shorten + 8, &to, 4), memcpy(im + 0x1540 + 0x40 * i, shorten, sizeof(shorten));
      }
    };
    menuscene::Target t;
    const char* why = nullptr;
    const menuscene::Exports dcs{im + 0x1100, im + 0x1400, im + 0x1500};
    build();
    const bool found = menuscene::Resolve(im, dcs, t, why) && t.beams == 0x368 && t.scene == reinterpret_cast<void**>(im + 0x3010) && t.path == 0x330;
    int refused = 0;
    const auto no = [&] { menuscene::Target x; refused += !menuscene::Resolve(im, dcs, x, why) && !x.scene && *why; };
    build(), im[0x2020] = 'x', no();                        // another function name
    build(), im[0x1106] = 4, no();                          // another path offset
    build(), memcpy(im + 0x1300, im + 0x1200, 22), im[0x1312] -= 0, *reinterpret_cast<int32_t*>(im + 0x1312) -= 0x100, no();  // two callers
    build(), im[0x1200] = 0x90, no();                       // another load of the scene
    build(), im[0x1403] = 0x58, no();                       // the controllers' list elsewhere
    build(), im[0x1583] = 0x70, no();                       // the beams' list elsewhere
    build(), im[0x1580] = 0x90, no();                       // one list only
    { menuscene::Target x; refused += !menuscene::Resolve(im, {nullptr, dcs.reset, dcs.update}, x, why); }  // not exported
    Check(found && refused == 8, "menu hangar: DCS's scene, its path and its beam list found by the code around them; eight differences refused");

    static std::vector<std::string> calls;
    // As DCS's: a new scene deletes the objects of both lists and empties only the first.
    struct Scene { uint8_t head[0x330]; std::string path; void* models[3]; void** beams[3]; };
    static_assert(offsetof(Scene, path) == 0x330 && sizeof(std::string) == 32 && offsetof(Scene, beams) == 0x368);
    static size_t staleBeams = 0;
    void* beam[2] = {beam, beam};
    Scene sc{};
    const auto point = [&] { sc.beams[0] = beam, sc.beams[1] = sc.beams[2] = beam + 2; };  // both controllers point at the menu
    point();
    void* ptr = &sc;
    menuscene::Swap w;
    w.t.scene = &ptr, w.t.path = 0x330, w.t.beams = 0x368;
    w.t.change = [](void* s, const char* p, const char* f) { calls.push_back(std::string(p) + "|" + f), static_cast<Scene*>(s)->path = p, staleBeams += static_cast<Scene*>(s)->beams[1] - static_cast<Scene*>(s)->beams[0]; };
    const char* empty = "C:/Saved Games/DCS/Scripts/DcsQvCull/empty-menu-scene.lua";
    bool o1 = false, o2 = false, o3 = true, o4 = true, o5 = false, o6 = false;
    sc.path = "Scripts/DemoScenes/sceneVR.lua";
    w.Out(empty, o1);
    const bool out = o1 && sc.path == empty;
    point();
    w.Back(empty, o2);
    const bool back = o2 && sc.path == "Scripts/DemoScenes/sceneVR.lua" && calls.size() == 2 && calls[1] == sc.path + "|loadScene";
    w.Back(empty, o3);  // nothing is out
    sc.path.clear(), w.Out(empty, o4);  // the path is not known
    sc.path = "s.lua", w.Out(empty, o5), sc.path = "theme/sceneVR.lua", w.Back(empty, o6);  // a theme chosen meanwhile stays
    const bool theme = o5 && o6 && sc.path == "theme/sceneVR.lua" && calls.size() == 3;
    ptr = nullptr;
    bool o7 = true, o8 = true;
    w.Out(empty, o7);  // no VR menu
    ptr = &sc, sc.beams[1] = beam - 1, w.Out(empty, o8);  // no list of pointers there
    Check(staleBeams == 0 && !o8 && calls.size() == 3 && sc.beams[1] == beam - 1,
          "menu hangar: no pointer beam of the old scene is left when it changes, out and back; an odd list: kept");
    Check(out && back && !o3 && !o4 && theme && !o7 && calls.size() == 3,
          "menu hangar: out and back once each, the menu's own path; unknown path or no VR menu: kept; a theme chosen meanwhile stays");
    wchar_t vis[MAX_PATH];  // by hand: QV_VISUALIZER = DCS's Visualizer.dll (mapped, none of its code runs)
    if (GetEnvironmentVariableW(L"QV_VISUALIZER", vis, MAX_PATH)) {
      HMODULE m = LoadLibraryExW(vis, nullptr, DONT_RESOLVE_DLL_REFERENCES);
      menuscene::Target r;
      const bool okR = m && menuscene::Resolve(reinterpret_cast<const uint8_t*>(m), menuscene::FindExports(m), r, why);
      printf("     Visualizer.dll: scene +0x%llx, path +0x%x, beams +0x%x, %s\n", okR ? static_cast<unsigned long long>(reinterpret_cast<uint8_t*>(r.scene) - reinterpret_cast<uint8_t*>(m)) : 0ull, r.path, r.beams, why);
      Check(okR, "menu hangar: found in the installed Visualizer.dll");
    }
  }

  // A mission event that comes before a payload runs (DCS started straight into a mission).
  {
    static std::vector<uint32_t> got;
    MissionRelay r;
    const MissionRelay::Fn take = [](uint32_t e) { got.push_back(e); };
    r.Event(2);
    const bool told = r.Set(take) && got == std::vector<uint32_t>{2};
    r.Event(1), r.Event(3);
    const bool straight = got == std::vector<uint32_t>{2, 1, 3};
    r.Set(nullptr), r.Event(2), r.Event(1), r.Event(3);  // during a payload swap: the newest one counts, a slot change does not
    const bool newest = r.Set(take) && got.size() == 4 && got.back() == 1;
    r.Set(nullptr);
    const bool once = !r.Set(take) && got.size() == 4;
    // The event and the start at the same moment: told exactly once.
    static std::atomic<int> told2{0};
    int lost = 0;
    for (int i = 0; i < 2000; ++i) {
      MissionRelay q;
      told2 = 0;
      std::atomic<bool> go{false};
      std::thread dcs([&] { while (!go.load()) {} q.Event(2); });
      go = true;
      q.Set([](uint32_t) { told2.fetch_add(1); });
      dcs.join();
      lost += told2.load() != 1;
    }
    Check(told && straight && newest && once && !lost, "mission events: one that came before the payload is told to it once, also when both come together");
  }

  printf("%d failure(s)\n", g_fail);
  g_log = nullptr;
  return g_fail;
}
