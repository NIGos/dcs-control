// Review 2026-12-22, engine-core #1 and #2, each in a process of its own (test_main.exe --child <what>, before any group
// runs): what is tested there can end in a process whose threads are all suspended, or latches the engine off for good.
//   writers    two threads that write code sites with the other threads suspended, at the same time: patch_threads.h
//              against itself (both PatchModes), the pacer's own suspension, the profiler's. Two of them that suspend each
//              other never run again: the parent, another process, sees the child not end.
//   workerdead the worker's thread dies (worker.inc OnPayloadThreadFault): every lever's own flag is off afterwards.
#pragma once

namespace writerstest {

constexpr int kModes = 4;
const char* const kModeNames[kModes] = {"PatchMode 1 against itself", "PatchMode 0 against PatchMode 1",
                                        "the pacer's site against a write of the Main thread",
                                        "the profiler against writes"};
constexpr DWORD kRunMs = 2500, kHangMs = 60000;

struct Shared {
  uint8_t* page = nullptr;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> writes[2]{}, refused[2]{};
} g_sh;

// Site i: eight NOPs, or eight other one-byte ones; nothing runs them.
void OneWrite(int i, uint64_t n, bool toolhelp) {
  uint8_t bytes[8];
  memset(bytes, n & 1 ? 0x90 : 0xF8, sizeof(bytes));
  const qvpatch::Site s{g_sh.page + 64 * i, bytes, 8};
  const bool ok = toolhelp ? qvpatch::WriteSuspendedToolhelp(&s, 1, 20) : qvpatch::WriteSuspendedProcess(&s, 1, 20, true);
  (ok ? g_sh.writes : g_sh.refused)[i].fetch_add(1);
}
DWORD WINAPI WriterMain(void* pause) {
  SetThreadDescription(GetCurrentThread(), L"Main");  // how pacer.h finds DCS's main thread
  for (uint64_t n = 0; !g_sh.stop.load(); ++n) {
    OneWrite(0, n, false);
    if (pause) Sleep(1);  // the other one is slow: it would hardly run between two of these writes
  }
  return 0;
}
DWORD WINAPI WriterOther(void* mode) {
  const int m = static_cast<int>(reinterpret_cast<intptr_t>(mode));
  uint8_t bytes[8];
  for (uint64_t n = 0; !g_sh.stop.load(); ++n) {
    if (m < 2) {
      OneWrite(1, n, m == 1);
      continue;
    }
    memset(bytes, n & 1 ? 0x90 : 0xF8, sizeof(bytes));
    (pacer::PatchSite(resolve::GrantMaker::Make(g_sh.page + 64, 8, "test"), bytes) ? g_sh.writes : g_sh.refused)[1].fetch_add(1);
  }
  return 0;
}

int ChildWriters(int mode) {
  g_sh.page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READ));
  if (!g_sh.page) return 2;
  HANDLE t[2] = {CreateThread(nullptr, 0, &WriterMain, mode == 1 || mode == 2 ? &g_sh : nullptr, 0, nullptr), nullptr};
  if (mode == 3) {
    prof::RunBody(3, 8, 1, "test");
    g_sh.writes[1] = 1;
  } else {
    t[1] = CreateThread(nullptr, 0, &WriterOther, reinterpret_cast<void*>(static_cast<intptr_t>(mode)), 0, nullptr);
    Sleep(kRunMs);
  }
  g_sh.stop = true;
  for (HANDLE h : t)
    if (h) WaitForSingleObject(h, INFINITE);
  printf("     (%s: %llu and %llu writes, %llu and %llu refused)\n", kModeNames[mode],
         static_cast<unsigned long long>(g_sh.writes[0].load()), static_cast<unsigned long long>(g_sh.writes[1].load()),
         static_cast<unsigned long long>(g_sh.refused[0].load()), static_cast<unsigned long long>(g_sh.refused[1].load()));
  fflush(stdout);
  return g_sh.writes[0].load() && g_sh.writes[1].load() ? 0 : 3;
}

int ChildWorkerDead() {
  laterun::g_mode = 1;
  eskiplive::g_on = eskiplive::g_hookLive = eskiplive::g_v2 = true;
  ccull::g_want = true;
  tslots::g_want = true;
  const bool liveBefore = !spst::g_dead.load() && !d3dsub::g_killReq.load();
  OnPayloadThreadFault(reinterpret_cast<const void*>(&WorkerThread));
  const struct {
    const char* name;
    bool on;
  } levers[] = {
      {"LateDrawRuns", laterun::g_mode.load() != 0},
      {"EmptySkip", eskiplive::g_on.load() || eskiplive::g_hookLive.load() || eskiplive::g_v2.load()},
      {"ComputeCull", ccull::g_want.load()},
      {"StereoTerrain", !spst::g_dead.load()},
      {"TerrainPrefetchSpanSec", tslots::g_want.load()},
      {"SubmitThread", !d3dsub::g_killReq.load()},
  };
  int left = 0;
  for (const auto& l : levers)
    if (l.on) ++left, printf("     still on after the worker died: %s\n", l.name);
  fflush(stdout);
  return !liveBefore ? 90 : !g_engineOff.load() ? 91 : left;
}

// The child's exit code; -1: it did not end within `ms` (ended here); -2: not started.
int RunChild(const wchar_t* what, DWORD ms) {
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --child " + what;
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  fflush(stdout);
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return -2;
  DWORD code = static_cast<DWORD>(-1);
  if (WaitForSingleObject(pi.hProcess, ms) == WAIT_OBJECT_0) {
    GetExitCodeProcess(pi.hProcess, &code);
  } else {
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 10000);
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return static_cast<int>(code);
}

// main() of a child; -1: this process is not one.
int Child(int argc, char** argv) {
  if (argc < 3 || strcmp(argv[1], "--child") != 0) return -1;
  if (!strcmp(argv[2], "workerdead")) return ChildWorkerDead();
  if (!strncmp(argv[2], "writers", 7) && argv[2][7] >= '0' && argv[2][7] < '0' + kModes) return ChildWriters(argv[2][7] - '0');
  return 99;
}

// Another thread holds the writers' lock: the write is refused in time, nothing written or suspended; once that thread
// has ended with the lock held, the next writer takes it.
HANDLE g_held = nullptr, g_letGo = nullptr;
DWORD WINAPI Holder(void*) {
  SetThreadDescription(GetCurrentThread(), L"Main");  // the thread pacer::PatchSite suspends
  auto* lock = new qvpatch::WriterLock;  // never freed: the thread ends as a faulted one does, without giving it back
  if (lock->Take()) SetEvent(g_held);
  WaitForSingleObject(g_letGo, INFINITE);
  return 0;
}
void Busy() {
  g_held = CreateEventW(nullptr, TRUE, FALSE, nullptr), g_letGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  HANDLE t = CreateThread(nullptr, 0, &Holder, nullptr, 0, nullptr);
  if (!page || !t || WaitForSingleObject(g_held, 10000) != WAIT_OBJECT_0) {
    Check(false, "code writers: the lock's holder started");
    return;
  }
  const uint8_t bytes[2] = {0x12, 0x34};
  const qvpatch::Site s{page, bytes, 2};
  const uint32_t wait0 = qvpatch::g_writerWaitMs.exchange(50);
  const uint64_t writes0 = qvpatch::g_writes.load();
  qvpatch::Failure f;
  const bool refused = !qvpatch::WriteSuspendedProcess(&s, 1, 2, true, &f) && !qvpatch::WriteSuspendedToolhelp(&s, 1, 2) &&
                       f.kind == qvpatch::kWriterBusy && f.error == WAIT_TIMEOUT && !page[0] &&
                       qvpatch::g_writes.load() == writes0;
  const uint8_t eight[8] = {0x56, 0x56, 0x56, 0x56, 0x56, 0x56, 0x56, 0x56};
  const resolve::Grant grant = resolve::GrantMaker::Make(page + 64, 8, "test");
  const bool pacerRefused = !pacer::PatchSite(grant, eight) && !page[64];
  SetEvent(g_letGo);
  WaitForSingleObject(t, 10000);
  const bool taken = qvpatch::WriteSuspendedProcess(&s, 1, 20, true, &f) && page[0] == 0x12;
  qvpatch::g_writerWaitMs = wait0;
  CloseHandle(t), CloseHandle(g_held), CloseHandle(g_letGo);
  VirtualFree(page, 0, MEM_RELEASE);
  Check(refused, "code writers: a write while another one does not end is refused in time, with its reason");
  Check(pacerRefused, "code writers: the pacer's site waits for the same lock");
  Check(taken, "code writers: a writer that died with the lock does not keep the next one out");
}

void Run() {
  Busy();
  for (int m = 0; m < kModes; ++m) {
    const int rc = RunChild((L"writers" + std::to_wstring(m)).c_str(), kHangMs);
    char msg[200];
    snprintf(msg, sizeof(msg), "code writers: %s: two threads that suspend the process at the same time both go on (exit %d%s)",
             kModeNames[m], rc, rc == -1 ? ": the process hung" : "");
    Check(rc == 0, msg);
  }
  Check(RunChild(L"workerdead", kHangMs) == 0, "worker's death: every lever's own flag is off (late draw runs, empty skip, compute "
                                               "cull, stereo terrain, terrain loop timer, submission thread)");
}

}  // namespace writerstest
