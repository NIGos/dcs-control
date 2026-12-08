// Payload hygiene (2026-12-07, artifacts\final-audit-2026-12-06\PAYLOAD_HYGIENE.md; P_EFFICIENCY.md P11 / P16): each
// lever against the code it replaced (P11's inline mesh hash was measured here and dropped: PAYLOAD_HYGIENE.md).
// WaitPhase (recorder pool): a phase moved within the spin, after it (the event wait) and never (the bound) gives the
//      same return as before.
// LoadScope (recorder pool): counted only inside a LoadMeasureScope (the yaw profile), never half a region.
// 16384 kSr4LogKick: an idle writer is woken by a queued line (written well before the idle period ends), the lines
//      keep their order, Stop drains a writer caught idle; with the bit set the writer never goes idle (the 10 ms poll).
// Audio ini (P16): EffectiveIniCached gives EffectiveIni's ini and folder at every call while reading [Dev] IniPath only
//      when the deployed ini's write time, size or presence changed; the dev file's presence is checked every time.
// Module scan (P16): after a scan that found nothing, the 5-s check scans again only after a module load or the 60-s
//      safety rescan; without the notification every 5 s as before.
// QV_PHYG_ONLY=1: only these.
#pragma once

namespace phygtest {

// ==== WaitPhase: the clock read every 32 pauses ======================================================================
void WaitPhaseTests() {
  shrec::Job* j = new shrec::Job;
  j->helperGo[1] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  auto run = [&](DWORD moveAfterUs, int to, double* tookMs) {
    j->recPhase.store(shrec::kRpWait);
    std::atomic<int> got{-1};
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    std::thread h([&] { got = shrec::WaitPhase(*j, 1, shrec::kRpWait, defrec::Qpc()); });
    if (moveAfterUs != INFINITE) {
      const int64_t until = a.QuadPart + static_cast<int64_t>(moveAfterUs) * f.QuadPart / 1000000;
      for (LARGE_INTEGER n{}; QueryPerformanceCounter(&n), n.QuadPart < until;) _mm_pause();
      j->recPhase.store(to, std::memory_order_seq_cst);
      SetEvent(j->helperGo[1]);
    }
    h.join();
    QueryPerformanceCounter(&b);
    *tookMs = (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
    return got.load();
  };
  double inSpin = 0, afterSpin = 0, never = 0;
  const int r1 = run(10, shrec::kRpUntex, &inSpin);      // inside the 40 us spin
  const int r2 = run(20000, shrec::kRpTex, &afterSpin);  // after it: the event wait
  const int r3 = run(INFINITE, 0, &never);               // never: bounded
  const double limit = shrec::kStartWaitMs + shrec::kGoWaitMs + 50;
  printf("     (WaitPhase: in the spin %.3f ms, after it %.1f ms, never %.0f ms (bound %.0f ms))\n", inSpin, afterSpin, never,
         limit);
  Check(r1 == shrec::kRpUntex && r2 == shrec::kRpTex && r3 == shrec::kRpEnd && afterSpin < 200 && never >= limit - 20 &&
            never < limit + 500,
        "payload hygiene: WaitPhase (clock every 32 pauses) returns a phase moved within its spin and after it, and "
        "kRpEnd at its bound");
  CloseHandle(j->helperGo[1]);
  j->helperGo[1] = nullptr;
  delete j;
}

// ==== LoadScope: measured only for the yaw profile ===================================================================
void LoadScopeTests() {
  shrec::WorkLoad l;
  const int active0 = shrec::g_activeRegions.load();
  { shrec::LoadScope s(l); }
  const bool idle = l.regions.load() == 0 && l.wallNs.load() == 0 && l.cycles.load() == 0 && l.concSum.load() == 0 &&
                    shrec::g_activeRegions.load() == active0;
  bool measured = false, half = false;
  {
    const shrec::LoadMeasureScope on;
    {
      shrec::LoadScope s(l);
      for (volatile int i = 0; i < 100000; i = i + 1) {
      }
    }
    measured = l.regions.load() == 1 && l.wallNs.load() > 0 && l.cycles.load() > 0 && l.concSum.load() >= 1 &&
               shrec::g_activeRegions.load() == active0;
    // A region that starts outside and ends inside a measured window counts nothing (and the reverse fully).
    shrec::WorkLoad l2;
    shrec::LoadScope* outer = nullptr;
    {
      shrec::g_loadMeasure.fetch_sub(1);
      outer = new shrec::LoadScope(l2);
      shrec::g_loadMeasure.fetch_add(1);
    }
    delete outer;
    half = l2.regions.load() == 0 && l2.wallNs.load() == 0 && shrec::g_activeRegions.load() == active0;
  }
  const bool off = shrec::g_loadMeasure.load() == 0;
  Check(idle && measured && half && off,
        "payload hygiene: a recorder worker region is measured only inside a LoadMeasureScope (the yaw profile), "
        "decided at its entry; the active-region count stays balanced");
  // The yaw profile holds the scope.
  const std::string vp = invtest::ReadText(invtest::SrcDir() + L"view_profile.h");
  const size_t yaw = vp.find("void RunYawProfile(");
  const size_t scope = vp.find("const shrec::LoadMeasureScope loadMeasure;", yaw);
  const size_t stock = vp.find("shrec::StockText(", yaw);
  Check(yaw != std::string::npos && scope != std::string::npos && scope < stock,
        "payload hygiene: RunYawProfile measures the worker regions for its \"drawn stock\" lines (the only reader)");
}

// ==== 16384: the idle log writer =====================================================================================
void LogKick() {
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring path = std::wstring(tmp) + L"phyg_log_" + std::to_wstring(GetCurrentProcessId()) + L".log";
  FILE* f = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
  if (!f) {
    Check(false, "payload hygiene 16384: temp log file");
    return;
  }
  FILE* const saved = g_log;
  {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_log = f;
  }
  const bool want0 = qvalog::g_want.load(), kick0 = qvalog::g_kickOn.load();
  qvalog::g_want = true;
  qvalog::g_kickOn = true;
  qvalog::g_dropped = 0;
  qvalog::g_queued = 0;
  qvalog::g_written = 0;
  StartAsyncLog();
  const bool on = qvalog::g_on.load();
  auto waitIdle = [] {
    for (int i = 0; i < 200 && !qvalog::g_writerIdle.load(); ++i) Sleep(5);
    return qvalog::g_writerIdle.load();
  };
  auto dcsLine = [](const char* text) { std::thread([text] { Log("%s", text); }).join(); };
  // 1. Idle, then one line: written at once (well before the 250 ms idle wait ends), by a kick.
  const bool idle1 = waitIdle();
  Sleep(20);  // well inside the idle wait
  const uint64_t k0 = qvalog::g_kicks.load(), w0 = qvalog::g_written.load();
  LARGE_INTEGER fq, a, b;
  QueryPerformanceFrequency(&fq);
  QueryPerformanceCounter(&a);
  dcsLine("phyg kick 1");
  while (qvalog::g_written.load() == w0) {
    QueryPerformanceCounter(&b);
    if ((b.QuadPart - a.QuadPart) * 1000 / fq.QuadPart > 2000) break;
    Sleep(0);
  }
  QueryPerformanceCounter(&b);
  const double kickMs = (b.QuadPart - a.QuadPart) * 1000.0 / fq.QuadPart;
  const bool kicked = qvalog::g_kicks.load() > k0 && qvalog::g_written.load() > w0;
  // 2. A paced stream of 300 lines from 3 DCS-like threads: every line written, in each thread's order.
  {
    std::vector<std::thread> th;
    for (int t = 0; t < 3; ++t)
      th.emplace_back([t] {
        for (int i = 0; i < 100; ++i) {
          Log("phyg stream t=%d n=%d", t, i);
          if (i % 7 == 6) Sleep(1 + (i % 3) * 15);  // gaps shorter and longer than the 10 ms poll
        }
      });
    for (auto& x : th) x.join();
  }
  // 3. Caught idle, then lines and Stop at once: Stop drains them.
  const bool idle3 = waitIdle();
  std::thread([] {
    for (int i = 0; i < 50; ++i) Log("phyg stop n=%d", i);
  }).join();
  StopAsyncLog();
  const uint64_t queued = qvalog::g_queued.load(), written = qvalog::g_written.load(), dropped = qvalog::g_dropped.load();
  // 4. The bit set (kick off): the writer never goes idle (the old 10 ms poll).
  qvalog::g_kickOn = false;
  StartAsyncLog();
  bool everIdle = false;
  for (int i = 0; i < 40; ++i) {
    everIdle = everIdle || qvalog::g_writerIdle.load();
    Sleep(5);
  }
  dcsLine("phyg poll line");
  StopAsyncLog();
  const uint64_t kicksOff = qvalog::g_kicks.load();
  {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_log = saved;
  }
  fclose(f);
  qvalog::g_want = want0;
  qvalog::g_kickOn = kick0;
  // The file: every line, each thread's lines in order.
  std::string text;
  {
    FILE* r = _wfopen(path.c_str(), L"rb");
    if (r) {
      char buf[65536];
      size_t n;
      while ((n = fread(buf, 1, sizeof(buf), r)) > 0) text.append(buf, n);
      fclose(r);
    }
  }
  DeleteFileW(path.c_str());
  bool order = text.find("phyg kick 1") != std::string::npos && text.find("phyg poll line") != std::string::npos;
  for (int t = 0; t < 3 && order; ++t) {
    size_t at = 0;
    for (int i = 0; i < 100 && order; ++i) {
      char want[64];
      snprintf(want, sizeof(want), "phyg stream t=%d n=%d\r\n", t, i);  // the test log is a text-mode FILE
      const size_t p = text.find(want, at);
      order = p != std::string::npos;
      at = p;
    }
  }
  size_t at = 0;
  for (int i = 0; i < 50 && order; ++i) {
    char want[48];
    snprintf(want, sizeof(want), "phyg stop n=%d\r\n", i);
    const size_t p = text.find(want, at);
    order = p != std::string::npos;
    at = p;
  }
  printf("     (log writer: idle before the line %d, written %.1f ms after it (idle wait %u ms); %llu queued, %llu "
         "written, %llu dropped; bit set: idle %d)\n",
         idle1 ? 1 : 0, kickMs, qvalog::kWriterIdleMs, static_cast<unsigned long long>(queued),
         static_cast<unsigned long long>(written), static_cast<unsigned long long>(dropped), everIdle ? 1 : 0);
  Check(on && idle1 && kicked && kickMs < 100, "payload hygiene 16384: an idle log writer is woken by a queued line (written long before its idle wait ends)");
  Check(idle3 && written == queued && dropped == 0 && order,
        "payload hygiene 16384: every queued line written, each thread's lines in order, the lines queued while the "
        "writer idles drained by Stop");
  Check(!everIdle && kicksOff == qvalog::g_kicks.load(), "payload hygiene 16384: with the bit set the writer polls every 10 ms (never idle)");
}

// ==== audio: [Dev] IniPath kept while the deployed ini is unchanged ==================================================
void AudioIni() {
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = std::wstring(tmp) + L"phyg_ini_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring dev = dir + L"devcopy\\";
  CreateDirectoryW(dev.c_str(), nullptr);
  const std::wstring devIni = dev + L"DcsQvCull.ini";
  const std::wstring deployed = dir + L"DcsQvCull.ini";
  auto write = [](const std::wstring& p, const std::string& s) {
    FILE* f = _wfopen(p.c_str(), L"wb");
    if (f) fwrite(s.data(), 1, s.size(), f), fclose(f);
  };
  // Write times are set exactly: base + sec, base taken once. Before 2026-12-08 each bump read the clock again, and the
  // "cleared" and "size" steps (both +2 s) differed only by the time between them; the clock ticks every 0.5-15.6 ms, so
  // in about 1 run in 5 both read the same tick and, the two files being the same size, nothing told them apart.
  FILETIME base;
  GetSystemTimeAsFileTime(&base);
  auto bump = [&base](const std::wstring& p, int sec) {  // write time base + sec
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    ULARGE_INTEGER u{base.dwLowDateTime, base.dwHighDateTime};
    u.QuadPart += static_cast<uint64_t>(sec) * 10000000ull;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart, ft.dwHighDateTime = u.HighPart;
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
  };
  write(devIni, "[Audio]\r\nBinaural=0\r\n");
  std::string utf8Dev;
  for (wchar_t c : devIni) utf8Dev += static_cast<char>(c);  // ASCII temp path
  const std::wstring dir0 = g_dir;
  g_dir = dir;
  audio::g_devIniCache = audio::DevIniCache{};
  bool same = true;
  uint64_t reads = 0;
  auto step = [&](const char* what) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    const bool present = GetFileAttributesExW(deployed.c_str(), GetFileExInfoStandard, &d) != FALSE;
    std::wstring dirA, dirB;
    const uint64_t r0 = audio::g_devIniReads.load();
    const std::wstring a = audio::EffectiveIniCached(&dirA, deployed, present, d);
    reads = audio::g_devIniReads.load() - r0;
    const std::wstring b = audio::EffectiveIni(&dirB);
    const bool ok = a == b && dirA == dirB;
    if (!ok) printf("     %s: cached %ls (%ls), read %ls (%ls)\n", what, a.c_str(), dirA.c_str(), b.c_str(), dirB.c_str());
    same = same && ok;
    return a;
  };
  // No deployed ini yet: the deployed path, one read.
  step("missing");
  const bool r0 = reads == 1;
  // Deployed ini naming the dev copy: read once (changed), then kept.
  write(deployed, "[Dev]\r\nIniPath=" + utf8Dev + "\r\n");
  bump(deployed, 1);
  const std::wstring e1 = step("dev");
  const bool r1 = reads == 1 && e1 == devIni;
  step("dev again");
  const bool r2 = reads == 0;
  // The dev copy gone: the deployed ini again at once, no read (the key did not change).
  DeleteFileW(devIni.c_str());
  const std::wstring e3 = step("dev missing");
  const bool r3 = reads == 0 && e3 == deployed;
  write(devIni, "[Audio]\r\nBinaural=0\r\n");
  const std::wstring e4 = step("dev back");
  const bool r4 = reads == 0 && e4 == devIni;
  // The key cleared (same size, other time): read again.
  std::string blank = "[Dev]\r\nIniPath=" + std::string(utf8Dev.size(), ' ') + "\r\n";
  write(deployed, blank);
  bump(deployed, 2);
  const std::wstring e5 = step("cleared");
  const bool r5 = reads == 1 && e5 == deployed;
  // Another size, the same time: read again. (The key line alone would be exactly the cleared file's size: a section
  // after it makes the size differ, and the time is the cleared step's own.)
  const std::string sized = "[Dev]\r\nIniPath=" + utf8Dev + "\r\n[Other]\r\nX=1\r\n";
  write(deployed, sized);
  bump(deployed, 2);
  WIN32_FILE_ATTRIBUTE_DATA sz{};
  GetFileAttributesExW(deployed.c_str(), GetFileExInfoStandard, &sz);
  const bool otherSize = sz.nFileSizeLow == sized.size() && sized.size() != blank.size();
  const std::wstring e6 = step("size");
  const bool r6 = reads == 1 && e6 == devIni;
  // Deleted: the deployed path, read again.
  DeleteFileW(deployed.c_str());
  const std::wstring e7 = step("deleted");
  const bool r7 = reads == 1 && e7 == deployed;
  g_dir = dir0;
  audio::g_devIniCache = audio::DevIniCache{};
  DeleteFileW(devIni.c_str());
  RemoveDirectoryW(dev.c_str());
  RemoveDirectoryW(dir.c_str());
  if (!(same && r0 && r1 && r2 && r3 && r4 && r5 && r6 && r7 && otherSize))
    printf("     (audio ini steps: r0..r7 %d%d%d%d%d%d%d%d, size step other size %d)\n", r0, r1, r2, r3, r4, r5, r6, r7,
           otherSize ? 1 : 0);
  Check(same && r0 && r1 && r2 && r3 && r4 && r5 && r6 && r7 && otherSize,
        "payload hygiene: the audio thread's effective ini equals EffectiveIni at every step, [Dev] IniPath read only "
        "when the deployed ini's time, size or presence changed, the dev copy's presence checked every time");
  const std::string au = invtest::ReadText(invtest::SrcDir() + L"main\\audio.inc");
  Check(au.find("const std::wstring ini = EffectiveIniCached(&devDir, deployed, present, d);") != std::string::npos,
        "payload hygiene: ReadConfig (every 250 ms) goes through EffectiveIniCached");
}

// ==== module scan: again only after a load ===========================================================================
void ModuleScan() {
  const bool stopped0 = d3dproxy::g_modStopped.load(), tried0 = d3dproxy::g_modNotifyTried;
  d3dproxy::g_modStopped = false;  // an earlier test's Stop
  d3dproxy::g_modNotifyTried = false;
  d3dproxy::ResetForTest();
  const ULONGLONG t = 1000000;
  const uint64_t s0 = d3dproxy::g_modScans.load(), k0 = d3dproxy::g_modSkips.load();
  const bool f1 = d3dproxy::ModuleWrapperFound(t);                  // first: scans
  const bool registered = d3dproxy::g_modCookie.load() != nullptr;
  const bool f2 = d3dproxy::ModuleWrapperFound(t + 1000);           // inside 5 s: nothing
  const bool f3 = d3dproxy::ModuleWrapperFound(t + 5000);           // 5 s, nothing loaded: skipped
  const uint64_t scans3 = d3dproxy::g_modScans.load() - s0, skips3 = d3dproxy::g_modSkips.load() - k0;
  // A module load: scanned at the next 5-s check.
  const wchar_t* cands[] = {L"msimg32.dll", L"winmm.dll", L"wtsapi32.dll", L"dwmapi.dll", L"uxtheme.dll", L"netapi32.dll"};
  HMODULE loaded = nullptr;
  for (const wchar_t* c : cands)
    if (!GetModuleHandleW(c) && (loaded = LoadLibraryW(c)) != nullptr) break;
  const bool f4 = d3dproxy::ModuleWrapperFound(t + 10000);
  const uint64_t scans4 = d3dproxy::g_modScans.load() - s0;
  const bool f5 = d3dproxy::ModuleWrapperFound(t + 15000);          // nothing new: skipped
  const uint64_t scans5 = d3dproxy::g_modScans.load() - s0;
  const bool f6 = d3dproxy::ModuleWrapperFound(t + 10000 + d3dproxy::kModFullRescanMs);  // the safety rescan
  const uint64_t scans6 = d3dproxy::g_modScans.load() - s0;
  // Without the notification (Stop took it): every 5 s, as before.
  d3dproxy::ModNotifyStop();
  const bool f7 = d3dproxy::ModuleWrapperFound(t + 80000);
  const bool f8 = d3dproxy::ModuleWrapperFound(t + 85000);
  const uint64_t scans8 = d3dproxy::g_modScans.load() - s0;
  if (loaded) FreeLibrary(loaded);
  printf("     (module scan: notification %s, scans %llu / %llu / %llu / %llu / %llu, skipped %llu, loaded a module %d)\n",
         registered ? "registered" : "NOT registered", static_cast<unsigned long long>(scans3),
         static_cast<unsigned long long>(scans4), static_cast<unsigned long long>(scans5),
         static_cast<unsigned long long>(scans6), static_cast<unsigned long long>(scans8),
         static_cast<unsigned long long>(skips3), loaded ? 1 : 0);
  const bool none = !f1 && !f2 && !f3 && !f4 && !f5 && !f6 && !f7 && !f8;
  Check(registered && none && scans3 == 1 && skips3 == 1 && loaded && scans4 == 2 && scans5 == 2 && scans6 == 3 && scans8 == 5,
        "payload hygiene: without a wrapper the module scan runs again only after a module load or the 60-s safety "
        "rescan; without the load notification every 5 s as before");
  d3dproxy::ResetForTest();
  // Left stopped (later tests scan every 5 s, as before this lever); stopped0 / tried0 only say what was found.
  (void)stopped0, (void)tried0;
  d3dproxy::g_modStopped = true;
  d3dproxy::g_modNotifyTried = true;
  const std::string ex = invtest::ReadText(invtest::SrcDir() + L"main\\exports.inc");
  Check(ex.find("d3dproxy::ModNotifyStop();") != std::string::npos,
        "payload hygiene: DcsQvPayload_Stop takes the module scan's load notification out");
}

void Run() {
  printf("-- payload hygiene (P11 / P16, RtLeanOff 16384) --\n");
  WaitPhaseTests();
  LoadScopeTests();
  LogKick();
  AudioIni();
  ModuleScan();
  // The key: the bit above every earlier round's, kept by the key's mask, holding only its own lever off.
  const uint32_t earlier = 1u | 2u | 4u | 8u | 16u | kSrAll | kSr2All | kSr3All;
  const uint32_t b = kSr4LogKick;
  const bool distinct = b && !(b & (b - 1)) && !(b & earlier);
  const uint32_t all = b;
  const uint32_t off0 = g_smallRtOff.load();
  SetSmallRtOff(kSr4LogKick);
  bool each = !SmallRt(kSr4LogKick) && SmallRt(kSr3MaskReplay) && SmallRt(kSr2TexFlags);
  SetSmallRtOff(kSr3MaskReplay);
  each = each && SmallRt(kSr4LogKick);
  SetSmallRtOff(kRtLeanOffMask);
  each = each && !SmallRt(kSr4LogKick);
  g_smallRtOff = off0;
  const std::string pt = invtest::ReadText(invtest::SrcDir() + L"main\\perception_tick.inc");
  const bool wired = pt.find("qvalog::g_kickOn.store(SmallRt(kSr4LogKick)") != std::string::npos &&
                     (kRtLeanOffDefault & kSr4All) == 0;
  Check(distinct && all == kSr4All && (earlier | kSr4All | kSr5All) == kRtLeanOffMask && each && wired,
        "payload hygiene: RtLeanOff bit 16384 distinct from the earlier rounds, kept by the key's mask, holding only "
        "its own lever off, on by default, wired from the key");
}

}  // namespace phygtest
