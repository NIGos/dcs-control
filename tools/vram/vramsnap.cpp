// vramsnap: who holds video memory, from outside every process (VRAM audit 2026-12-07, gaps G1 and G2). Read only.
//
//   vramsnap.exe [--once] [--interval-ms N] [--duration-s S] [--full-every K] [--focus DCS.exe[,name...]]
//                [--out file.jsonl] [--stop-file F] [--parent-pid P] [--min-mb M]
//
// Per sample one JSON line (format "vramsnap/1", fields in bytes; vramsnap.py reads it):
//  - adapter: every hardware adapter DXGI lists (WARP / Basic Render skipped), its segments from
//    D3DKMTQueryStatistics(SEGMENT): commit limit, committed, resident, aperture (1 = system memory seen through the
//    GPU's aperture, 0 = local VRAM); sums of the local ones.
//  - dxgi: this tool's own IDXGIAdapter3::QueryVideoMemoryInfo (a background process: its budget is what VidMm would
//    give one more process now) and the adapter's DedicatedVideoMemory.
//  - procs: per process D3DKMTQueryStatistics(PROCESS_SEGMENT_GROUP) for the local and the non-local group: Budget,
//    Requested, Usage (what DXGI QueryVideoMemoryInfo returns inside that process: Usage = resident bytes charged to it)
//    and Demoted per priority class; plus PROCESS_SEGMENT committed bytes summed over local / aperture segments.
//    A "full" sample lists every process with a GPU footprint (>= --min-mb, default 1 MB, in either group); a "focus"
//    sample only the --focus processes (cheap: the rig's 1 s rate for DCS's budget and usage).
//  - deniedNames (full samples): processes that could not be opened (PROCESS_QUERY_INFORMATION is needed: without
//    elevation, other users' processes such as dwm.exe and services); "elevated" says how the tool ran.
//  - uncharged = local resident of the adapter minus the sum of every process's local Usage (full samples only): memory
//    resident in VRAM that no process is charged for (driver / kernel allocations, freed-but-not-yet-released, shared
//    allocations charged elsewhere). Gap G1 asks what it is; this gives its size over time.
//
// --once: one full sample to stdout (or --out) and exit. Otherwise every --interval-ms (default 1000) a focus sample,
// every --full-every samples (default 10) a full one, until --duration-s (default 3600, at most 6 h), the stop file
// exists, or --parent-pid has exited. The process runs at below-normal priority. Exit 0 ok, 1 no adapter, 2 arguments.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <dxgi1_4.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <share.h>
#include <string>
#include <vector>

#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "advapi32.lib")

using Microsoft::WRL::ComPtr;

namespace {

bool g_debugPriv = false;

struct Seg {
  uint32_t id = 0;
  uint32_t aperture = 0;
  uint64_t limit = 0, committed = 0, resident = 0;
};

struct Group {
  bool ok = false;
  uint64_t budget = 0, requested = 0, usage = 0;
  uint64_t demoted[D3DKMT_QUERYSTATISTICS_ALLOCATION_PRIORITY_CLASS_MAX] = {};
};

struct Proc {
  DWORD pid = 0;
  std::string name;
  Group local, nonLocal;
  uint64_t committedLocal = 0, committedAperture = 0;
};

struct Adapter {
  LUID luid{};
  std::string name;
  uint64_t dedicated = 0;
  ComPtr<IDXGIAdapter3> dxgi;
  uint32_t nbSegments = 0;
};

std::string Narrow(const wchar_t* w) {
  if (!w) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
  return s;
}

std::string Json(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') o += '\\', o += static_cast<char>(c);
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += static_cast<char>(c);
  }
  return o + "\"";
}

std::string Lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return s;
}

// Elevated runs: SeDebugPrivilege (held by administrators, disabled by default) enabled in this process's own token,
// so that other users' and service processes (dwm.exe, the Pimax and NVIDIA services) can be opened for the query.
// Changes nothing outside this process.
bool EnableDebugPrivilege() {
  HANDLE t = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) return false;
  TOKEN_PRIVILEGES tp{};
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  const bool ok = LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid) &&
                  AdjustTokenPrivileges(t, FALSE, &tp, sizeof(tp), nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
  CloseHandle(t);
  return ok;
}

bool Query(D3DKMT_QUERYSTATISTICS& q) { return D3DKMTQueryStatistics(&q) >= 0; }

bool Elevated() {
  static int v = -1;
  if (v < 0) {
    v = 0;
    HANDLE t = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
      TOKEN_ELEVATION e{};
      DWORD n = 0;
      if (GetTokenInformation(t, TokenElevation, &e, sizeof(e), &n)) v = e.TokenIsElevated ? 1 : 0;
      CloseHandle(t);
    }
  }
  return v == 1;
}

std::vector<Adapter> Adapters() {
  std::vector<Adapter> out;
  ComPtr<IDXGIFactory1> f;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return out;
  ComPtr<IDXGIAdapter1> a;
  for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
    DXGI_ADAPTER_DESC1 d{};
    a->GetDesc1(&d);
    if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
    if (d.VendorId == 0x1414 && d.DeviceId == 0x8c) continue;  // Microsoft Basic Render Driver
    Adapter x;
    x.luid = d.AdapterLuid;
    x.name = Narrow(d.Description);
    x.dedicated = d.DedicatedVideoMemory;
    a.As(&x.dxgi);
    D3DKMT_QUERYSTATISTICS q{};
    q.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    q.AdapterLuid = x.luid;
    if (Query(q)) x.nbSegments = q.QueryResult.AdapterInformation.NbSegments;
    out.push_back(std::move(x));
  }
  return out;
}

std::vector<Seg> Segments(const Adapter& a) {
  std::vector<Seg> s;
  for (uint32_t i = 0; i < a.nbSegments; ++i) {
    D3DKMT_QUERYSTATISTICS q{};
    q.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
    q.AdapterLuid = a.luid;
    q.QuerySegment.SegmentId = i;
    if (!Query(q)) continue;
    const auto& r = q.QueryResult.SegmentInformation;
    Seg x;
    x.id = i;
    x.aperture = r.Aperture ? 1 : 0;
    x.limit = r.CommitLimit;
    x.committed = r.BytesCommitted;
    x.resident = r.BytesResident;
    s.push_back(x);
  }
  return s;
}

void ReadGroup(const Adapter& a, HANDLE h, D3DKMT_MEMORY_SEGMENT_GROUP g, Group& out) {
  D3DKMT_QUERYSTATISTICS q{};
  q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT_GROUP;
  q.AdapterLuid = a.luid;
  q.hProcess = h;
  q.QueryProcessSegmentGroup = g;
  if (!Query(q)) return;
  const auto& r = q.QueryResult.ProcessSegmentGroupInformation;
  out.ok = true;
  out.budget = r.Budget;
  out.requested = r.Requested;
  out.usage = r.Usage;
  for (int i = 0; i < D3DKMT_QUERYSTATISTICS_ALLOCATION_PRIORITY_CLASS_MAX; ++i) out.demoted[i] = r.Demoted[i];
}

// false: the process could not be opened (another user's or a protected process without elevation, or gone).
// D3DKMTQueryStatistics needs PROCESS_QUERY_INFORMATION: a PROCESS_QUERY_LIMITED_INFORMATION handle gives
// STATUS_INVALID_PARAMETER (checked on this PC, 2026-12-07).
bool ReadProc(const Adapter& a, const std::vector<Seg>& segs, DWORD pid, Proc& p) {
  HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
  if (!h) return false;
  p.pid = pid;
  ReadGroup(a, h, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, p.local);
  ReadGroup(a, h, D3DKMT_MEMORY_SEGMENT_GROUP_NON_LOCAL, p.nonLocal);
  if (p.local.ok || p.nonLocal.ok) {
    for (const Seg& s : segs) {
      D3DKMT_QUERYSTATISTICS q{};
      q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;
      q.AdapterLuid = a.luid;
      q.hProcess = h;
      q.QueryProcessSegment.SegmentId = s.id;
      if (!Query(q)) continue;
      (s.aperture ? p.committedAperture : p.committedLocal) += q.QueryResult.ProcessSegmentInformation.BytesCommitted;
    }
  }
  CloseHandle(h);
  return true;
}

struct Opts {
  bool once = false;
  int intervalMs = 1000;
  int durationS = 3600;
  int fullEvery = 10;
  std::vector<std::string> focus;  // lower-case exe names
  std::wstring out, stopFile;
  DWORD parentPid = 0;
  uint64_t minBytes = 1ull << 20;
};

std::string GroupJson(const Group& g) {
  if (!g.ok) return "null";
  char b[512];
  snprintf(b, sizeof(b), "{\"budget\":%llu,\"requested\":%llu,\"usage\":%llu,\"demoted\":[", (unsigned long long)g.budget,
           (unsigned long long)g.requested, (unsigned long long)g.usage);
  std::string s = b;
  for (int i = 0; i < D3DKMT_QUERYSTATISTICS_ALLOCATION_PRIORITY_CLASS_MAX; ++i) {
    snprintf(b, sizeof(b), "%s%llu", i ? "," : "", (unsigned long long)g.demoted[i]);
    s += b;
  }
  return s + "]}";
}

std::string Now() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  TIME_ZONE_INFORMATION tz;
  const DWORD r = GetTimeZoneInformation(&tz);
  long bias = -(tz.Bias + (r == TIME_ZONE_ID_DAYLIGHT ? tz.DaylightBias : r == TIME_ZONE_ID_STANDARD ? tz.StandardBias : 0));
  char b[64];
  snprintf(b, sizeof(b), "%04u-%02u-%02uT%02u:%02u:%02u.%03u%c%02ld:%02ld", st.wYear, st.wMonth, st.wDay, st.wHour,
           st.wMinute, st.wSecond, st.wMilliseconds, bias < 0 ? '-' : '+', labs(bias) / 60, labs(bias) % 60);
  return b;
}

std::string Sample(std::vector<Adapter>& adapters, const Opts& o, bool full, int seq) {
  LARGE_INTEGER qpc;
  QueryPerformanceCounter(&qpc);
  std::string line = "{\"format\":\"vramsnap/1\",\"t\":" + Json(Now()) + ",\"qpc\":" + std::to_string(qpc.QuadPart) +
                     ",\"seq\":" + std::to_string(seq) + ",\"kind\":\"" + (full ? "full" : "focus") +
                     "\",\"elevated\":" + (Elevated() ? "true" : "false") + ",\"debugPrivilege\":" +
                     (g_debugPriv ? "true" : "false") + ",\"adapters\":[";
  // one process list for all adapters
  std::vector<std::pair<DWORD, std::string>> plist;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      if (pe.th32ProcessID == 0) continue;
      std::string n = Narrow(pe.szExeFile);
      if (!full && std::find(o.focus.begin(), o.focus.end(), Lower(n)) == o.focus.end()) continue;
      plist.emplace_back(pe.th32ProcessID, n);
    }
    CloseHandle(snap);
  }
  for (size_t ai = 0; ai < adapters.size(); ++ai) {
    Adapter& a = adapters[ai];
    const std::vector<Seg> segs = Segments(a);
    uint64_t locRes = 0, locCom = 0, locLim = 0, apRes = 0, apCom = 0;
    std::string sj;
    for (const Seg& s : segs) {
      (s.aperture ? apRes : locRes) += s.resident;
      (s.aperture ? apCom : locCom) += s.committed;
      if (!s.aperture) locLim += s.limit;
      char b[256];
      snprintf(b, sizeof(b), "%s{\"id\":%u,\"aperture\":%u,\"limit\":%llu,\"committed\":%llu,\"resident\":%llu}",
               sj.empty() ? "" : ",", s.id, s.aperture, (unsigned long long)s.limit, (unsigned long long)s.committed,
               (unsigned long long)s.resident);
      sj += b;
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO li{}, ni{};
    const bool dx = a.dxgi && SUCCEEDED(a.dxgi->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &li)) &&
                    SUCCEEDED(a.dxgi->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &ni));
    std::vector<Proc> procs;
    int denied = 0, scanned = 0;
    std::vector<std::string> deniedNames;
    uint64_t chargedLocal = 0, chargedNonLocal = 0;
    for (const auto& pn : plist) {
      if (pn.first == GetCurrentProcessId()) continue;
      Proc p;
      p.name = pn.second;
      ++scanned;
      if (!ReadProc(a, segs, pn.first, p)) {
        ++denied;
        if (full) deniedNames.push_back(p.name);
        continue;
      }
      chargedLocal += p.local.usage;
      chargedNonLocal += p.nonLocal.usage;
      const bool focus = std::find(o.focus.begin(), o.focus.end(), Lower(p.name)) != o.focus.end();
      if (focus || p.local.usage >= o.minBytes || p.nonLocal.usage >= o.minBytes || p.committedLocal >= o.minBytes)
        procs.push_back(std::move(p));
    }
    std::sort(procs.begin(), procs.end(), [](const Proc& x, const Proc& y) { return x.local.usage > y.local.usage; });
    char b[1024];
    snprintf(b, sizeof(b), "%s{\"luid\":\"%08lx:%08lx\",\"name\":", ai ? "," : "", (unsigned long)a.luid.HighPart,
             (unsigned long)a.luid.LowPart);
    line += b + Json(a.name) + ",\"segments\":[" + sj + "],";
    snprintf(b, sizeof(b),
             "\"dedicated\":%llu,\"localLimit\":%llu,\"localCommitted\":%llu,\"localResident\":%llu,"
             "\"apertureCommitted\":%llu,\"apertureResident\":%llu,",
             (unsigned long long)a.dedicated, (unsigned long long)locLim, (unsigned long long)locCom,
             (unsigned long long)locRes, (unsigned long long)apCom, (unsigned long long)apRes);
    line += b;
    if (dx)
      snprintf(b, sizeof(b),
               "\"dxgiSelf\":{\"localBudget\":%llu,\"localUsage\":%llu,\"localAvailForReservation\":%llu,"
               "\"nonLocalBudget\":%llu,\"nonLocalUsage\":%llu},",
               (unsigned long long)li.Budget, (unsigned long long)li.CurrentUsage,
               (unsigned long long)li.AvailableForReservation, (unsigned long long)ni.Budget,
               (unsigned long long)ni.CurrentUsage);
    else
      snprintf(b, sizeof(b), "\"dxgiSelf\":null,");
    line += b;
    if (full)
      snprintf(b, sizeof(b),
               "\"scanned\":%d,\"denied\":%d,\"chargedLocal\":%llu,\"chargedNonLocal\":%llu,\"uncharged\":%lld,", scanned,
               denied, (unsigned long long)chargedLocal, (unsigned long long)chargedNonLocal,
               (long long)locRes - (long long)chargedLocal);
    else
      snprintf(b, sizeof(b), "\"scanned\":%d,\"denied\":%d,", scanned, denied);
    line += b;
    if (full) {  // the processes not readable (without elevation: other users' and protected ones), unique names
      std::sort(deniedNames.begin(), deniedNames.end());
      deniedNames.erase(std::unique(deniedNames.begin(), deniedNames.end()), deniedNames.end());
      line += "\"deniedNames\":[";
      for (size_t i = 0; i < deniedNames.size(); ++i) line += (i ? "," : "") + Json(deniedNames[i]);
      line += "],";
    }
    line += "\"procs\":[";
    for (size_t i = 0; i < procs.size(); ++i) {
      const Proc& p = procs[i];
      snprintf(b, sizeof(b), "%s{\"pid\":%lu,\"name\":%s,\"local\":", i ? "," : "", (unsigned long)p.pid,
               Json(p.name).c_str());
      line += b + GroupJson(p.local) + ",\"nonLocal\":" + GroupJson(p.nonLocal);
      snprintf(b, sizeof(b), ",\"committedLocal\":%llu,\"committedAperture\":%llu}", (unsigned long long)p.committedLocal,
               (unsigned long long)p.committedAperture);
      line += b;
    }
    line += "]}";
  }
  return line + "]}";
}

bool ParseArgs(int argc, wchar_t** argv, Opts& o) {
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    auto next = [&](std::wstring& v) {
      if (i + 1 >= argc) return false;
      v = argv[++i];
      return true;
    };
    std::wstring v;
    if (a == L"--once") o.once = true;
    else if (a == L"--interval-ms" && next(v)) o.intervalMs = std::max(100, _wtoi(v.c_str()));
    else if (a == L"--duration-s" && next(v)) o.durationS = std::min(6 * 3600, std::max(1, _wtoi(v.c_str())));
    else if (a == L"--full-every" && next(v)) o.fullEvery = std::max(1, _wtoi(v.c_str()));
    else if (a == L"--min-mb" && next(v)) o.minBytes = static_cast<uint64_t>(std::max(0, _wtoi(v.c_str()))) << 20;
    else if (a == L"--out" && next(v)) o.out = v;
    else if (a == L"--stop-file" && next(v)) o.stopFile = v;
    else if (a == L"--parent-pid" && next(v)) o.parentPid = static_cast<DWORD>(_wtoi(v.c_str()));
    else if (a == L"--focus" && next(v)) {
      std::string s = Lower(Narrow(v.c_str()));
      size_t p = 0;
      while (p <= s.size()) {
        size_t q = s.find(',', p);
        if (q == std::string::npos) q = s.size();
        if (q > p) o.focus.push_back(s.substr(p, q - p));
        p = q + 1;
      }
    } else {
      fwprintf(stderr, L"vramsnap: unknown or incomplete argument %s\n", a.c_str());
      return false;
    }
  }
  return true;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Opts o;
  if (!ParseArgs(argc, argv, o)) return 2;
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  g_debugPriv = EnableDebugPrivilege();
  std::vector<Adapter> adapters = Adapters();
  if (adapters.empty()) {
    fprintf(stderr, "vramsnap: no hardware adapter\n");
    return 1;
  }
  FILE* f = stdout;
  if (!o.out.empty()) {
    f = _wfsopen(o.out.c_str(), L"ab", _SH_DENYWR);
    if (!f) {
      fwprintf(stderr, L"vramsnap: cannot open %s\n", o.out.c_str());
      return 2;
    }
  }
  HANDLE parent = o.parentPid ? OpenProcess(SYNCHRONIZE, FALSE, o.parentPid) : nullptr;
  const ULONGLONG t0 = GetTickCount64();
  for (int seq = 0;; ++seq) {
    const ULONGLONG tick = GetTickCount64();
    const bool full = o.once || seq % o.fullEvery == 0;
    LARGE_INTEGER q0, q1, fr;
    QueryPerformanceCounter(&q0);
    std::string line = Sample(adapters, o, full, seq);
    QueryPerformanceCounter(&q1);
    QueryPerformanceFrequency(&fr);
    char ms[48];
    snprintf(ms, sizeof(ms), ",\"sampleMs\":%.2f}", (q1.QuadPart - q0.QuadPart) * 1000.0 / fr.QuadPart);
    line.pop_back();  // the closing brace: the sample's own cost goes in last
    line += ms;
    fputs(line.c_str(), f);
    fputc('\n', f);
    fflush(f);
    if (o.once) break;
    if (tick - t0 >= static_cast<ULONGLONG>(o.durationS) * 1000) break;
    if (!o.stopFile.empty() && GetFileAttributesW(o.stopFile.c_str()) != INVALID_FILE_ATTRIBUTES) break;
    if (parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) break;
    const ULONGLONG spent = GetTickCount64() - tick;
    Sleep(spent >= static_cast<ULONGLONG>(o.intervalMs) ? 1 : static_cast<DWORD>(o.intervalMs - spent));
  }
  if (parent) CloseHandle(parent);
  if (f != stdout) fclose(f);
  return 0;
}
