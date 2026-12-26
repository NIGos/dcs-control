// main() of every part of the suite (part_<name>.cpp): the setup its groups expect, then the part's switch or its groups.
namespace {

// R60: QV_TEST_LOAD=<n> (off by default): n busy threads of normal priority inside this process for the whole run.
// An in-process stand-in for a machine loaded by another program (as DCS loading a mission); never an external load
// process. The threads are detached and end with the process.
void StartTestLoad() {
  const char* e = getenv("QV_TEST_LOAD");
  const int n = e ? atoi(e) : 0;
  if (n <= 0) return;
  printf("     (QV_TEST_LOAD: %d busy threads during the whole run)\n", n);
  for (int i = 0; i < n && i < 256; ++i)
    std::thread([] {
      volatile uint64_t v = 1;
      for (;;) v = v * 6364136223846793005ull + 1;
    }).detach();
}

// R107 (R106 F28): the run's files (bench_*.csv, report_*.txt, profile_*.txt, the test inis) go to
// %TEMP%\qv_test_<pid>\ instead of test\ (509 bench files had piled up there). Paths next to the binary
// (..\src, ..\lua) are taken from the exe's path, not the current directory, so they are unaffected.
// The folder is removed at exit when no check failed (kept for inspection otherwise).
std::wstring g_testOutDir;
void RemoveTree(const std::wstring& dir) {  // a link inside is removed itself, never followed
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring path = dir + L"\\" + fd.cFileName;
      if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(path.c_str());
      else if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(path.c_str());
      else RemoveTree(path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir.c_str());
}
void CleanTestOutDir() {
  if (g_testOutDir.empty() || g_fail) return;
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  SetCurrentDirectoryW(tmp);
  RemoveTree(g_testOutDir);
}
void UseTempOutputDir() {
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  // A new folder every time. Windows gives a process ID again: on 2026-12-16 a run got the folder of one from the day
  // before, found its resolve_cache entry and failed "a full scan writes the module's entry".
  for (int i = 0; i < 1000; ++i) {
    g_testOutDir = std::wstring(tmp) + L"qv_test_" + std::to_wstring(GetCurrentProcessId()) + (i ? L"_" + std::to_wstring(i) : L"");
    if (CreateDirectoryW(g_testOutDir.c_str(), nullptr) || GetLastError() != ERROR_ALREADY_EXISTS) break;
  }
  if (!SetCurrentDirectoryW(g_testOutDir.c_str())) {
    printf("     (test output: %ls not usable; files go to the current folder)\n", g_testOutDir.c_str());
    g_testOutDir.clear();
    return;
  }
  printf("     (test output folder: %ls)\n", g_testOutDir.c_str());
  atexit(&CleanTestOutDir);
}

namespace qvmain {
struct Part {
  const qvshard::Cost* costs = nullptr;
  int nCosts = 0;
  int (*early)(int, char**) = nullptr;  // before the output folder: >= 0 ends the process with it
  bool (*switches)() = nullptr;         // QV_*_ONLY and the like: true when one ran
  std::vector<const char*> addOns;      // variables that only change what one of its groups does
  void (*groups)() = nullptr;
  bool devices = true;                  // false: no group creates a D3D11 device
  template <int N>
  void Costs(const qvshard::Cost (&c)[N]) { costs = c, nCosts = N; }
};

int Run(int argc, char** argv, const Part& p) {
  if (!Wired()) return printf("FAIL the module's connections (qv_test.h Wired) were not made\n"), 1;
  qvshard::g_costs = p.costs, qvshard::g_nCosts = p.nCosts;
  if (argc == 2 && strcmp(argv[1], "--list") == 0) {
    qvshard::g_list = true;
    p.groups();
    return 0;
  }
  qvcost::g_testForce = true;
  qvcost::g_on = true;  // the tests of the cost lines, timers and counters run with [Log] CostTiming=1 (their default off is ohtest::Run)
  if (getenv("QV_UNBUFFERED")) setvbuf(stdout, nullptr, _IONBF, 0);  // R97: the order of lines around a crash
  resolve::cache::g_disabled = true;  // update-robust: no resolver cache in the user's folder from the tests
  g_log = stdout;
  g_mute = true;
  if (p.early)
    if (const int rc = p.early(argc, argv); rc >= 0) return rc;
  UseTempOutputDir();
  qvshard::Init(argc, argv);  // --shard / QV_SHARD (qv_shard.h), before the first switch that runs a part only
  if (qvshard::g_bad) {  // no valid shard, or a part's switch beside --shard: nothing runs
    printf("%d failure(s), nothing ran\n", g_fail);
    return 1;
  }
  // The clock factor and the ini folder the groups expect ("benchmark" used to leave them for every group after it; now
  // no group may run before or after it). "./", not empty: the profile API looks for a bare name in the Windows folder.
  LARGE_INTEGER qpf;
  QueryPerformanceFrequency(&qpf);
  g_qpcToUs = 1e6 / static_cast<double>(qpf.QuadPart);
  g_dir = L"./";
  g_testGazeReader = 1;  // FixationDepth's cone runs as if the pupil shift layer published a gaze
  if (const char* v = getenv("QV_PAYLOAD_LEAN")) g_cfg.payloadLean = atoi(v), SetPayloadLean(PayloadLeanBits(g_cfg.payloadLean));  // every group on the paths of that [D3D] PayloadLean
  if (const char* v = getenv("QV_HOOK_LEAN")) g_cfg.hookLean = atoi(v), SetHookLean(HookLeanBits(g_cfg.hookLean));  // ... of that [D3D] HookLean
  cpass::g_idAssumeForTests = true;  // update-robust F3: the colour rigs' stand-in DCS shader is not a tone map
  StartTestLoad();
  gpuguard::Start(p.devices);  // hardware devices: only outside the shards, one process at a time
  if (p.switches()) {
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // Another part's switch: without this the whole part would run, and pass, in place of what was asked for.
  if (const std::string other = qvshard::Subset(p.addOns); !other.empty()) {
    printf("FAIL switch: %s is not one of %s (look for it in test/part_*.cpp): nothing ran\n", other.c_str(), ExeNameA().c_str());
    ++g_fail;
    PrintSummary();
    return 1;
  }
  // The cache prewarm compiles on the workers whenever they idle: off for the suite (counts of D3DCompile calls
  // would depend on timing); "sitest prewarm" turns it on for its own worker.
  shadowinst::g_prewarmOn = false;
  p.groups();
  qvshard::Report();
  PrintSummary();
  return g_fail;
}
}  // namespace qvmain

}  // namespace
