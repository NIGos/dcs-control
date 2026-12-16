// vb_pin_stress: a DCS-like start-up load with and without the billboard pin, to provoke the 0x139 of 2026-12-16 outside
// DCS and to read the longest DPC of every run (dpc_meter.h; with dpc_etw.ps1 around it, the driver and routine too).
// IT MAY BLUE-SCREEN THE PC: it refuses to run the load without --i-have-the-pc, and while DCS runs.
//
//   vb_pin_stress --smoke                                   48 buffers, no load: does the bench itself work? Harmless.
//   vb_pin_stress --i-have-the-pc --log FILE [--rounds 10] [--arms none,creates,old,new] [--threads 12] [--sec 40]
//                 [--amp 1] [--seed 1]
//
// Every run is a process of its own (like a DCS start): device, optional hook, then --sec seconds of --threads loader
// threads creating meshes and textures with initial data (--amp 1: about what a load makes: 200 billboard VBs, 12,000
// other buffers, 3,000 textures, ~3 GB), while the main thread works on the immediate context at 90 Hz. Arms:
//   none     no hook
//   creates  the pin's extra creates and parking, the address class guessed from the slot pattern: no NVAPI at all
//   old      cand-r12g..k: the hook counts from the start, NVAPI is bound 0.9 s INSIDE the load, then pins (shipped code)
//   new      fix/vb-pin-safe: NVAPI bound and the hook in before the load (shipped code, vb_pin.h AtStart)
// --amp N multiplies the billboard VBs only, so a dose effect of the pin shows; the rest of the load stays as it is.
// The log is written through to the disk line by line: after a blue screen its last line names the arm that ran.
// What it is not: no drawing, no presentation, no headset compositor and no overlay, and the create mix is made up. So a
// clean run clears nothing; only a difference between arms says something. Run it with the headset on (the driver's queue
// fills at the display's rate), dpc_etw.ps1 around it, and the programs open that were open at the crashes.
// Arms are shuffled inside every round and share the round's seed. An arm is convicted by a blue screen or by its longest DPC, not by one run.
#include <d3d11.h>
#include <dxgi.h>
#include <tlhelp32.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "dpc_meter.h"

// --- what vb_pin.h uses of the payload, so that the bench runs the shipped hook ---
static HANDLE g_log = INVALID_HANDLE_VALUE;
static void Log(const char* fmt, ...) {
  char b[1200];
  SYSTEMTIME t;
  GetLocalTime(&t);
  int n = snprintf(b, sizeof b, "%02d:%02d:%02d.%03d [%lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId());
  va_list a;
  va_start(a, fmt);
  n += vsnprintf(b + n, sizeof b - n - 2, fmt, a);
  va_end(a);
  n = (std::min)(n, int(sizeof b) - 2);
  b[n++] = '\n', b[n] = 0;
  fputs(b, stdout);
  DWORD w;
  if (g_log != INVALID_HANDLE_VALUE) WriteFile(g_log, b, DWORD(n), &w, nullptr);
}
namespace vbsp {
constexpr UINT kSrcBytes = 720;
inline int Blocks1K(uint64_t va, UINT bytes) { return int(((va + bytes - 1) >> 10) - (va >> 10)) + 1; }
inline int PackKFromKey(int key) { return key & 255; }
}  // namespace vbsp
namespace chainfast {
ID3D11Device* g_privDev = nullptr;
bool AcquirePrivate() { return g_privDev != nullptr; }
}  // namespace chainfast
namespace shadowinst {
ID3D11Device* g_device = nullptr;
}
namespace sfilt {
using Ctx = ID3D11DeviceContext;
std::atomic<Ctx*> g_ctx{nullptr};
}  // namespace sfilt
namespace d3ds {
bool InPayload(void*) { return false; }
void WriteTablePointer(void** slot, void* p) {
  DWORD old;
  VirtualProtect(slot, sizeof p, PAGE_READWRITE, &old);
  InterlockedExchangePointer(slot, p);
  VirtualProtect(slot, sizeof p, old, &old);
}
}  // namespace d3ds
namespace defrec {
int64_t Qpc() { return dpcmeter::Meter::Qpc(); }
}  // namespace defrec
#include "../../src/trees_by_limit.h"
#include "../../src/vb_pin.h"

struct Opt {
  int threads = 12, rounds = 10, amp = 1;
  double sec = 40;
  unsigned seed = 1;
  bool smoke = false, consent = false;
  std::string arms = "none,creates,old,new", log, one;
};

// Arm "creates": the class from the slot order the driver was seen to use (slow fast fast slow), no query.
static std::atomic<uint32_t> g_guess{0};
static int Guess(ID3D11Device*, ID3D11Buffer*, uint64_t* va) {
  static const uint64_t k[4] = {0x000, 0x300, 0x600, 0x900};
  *va = 0x200000 + k[g_guess.fetch_add(1) & 3];
  return vbpin::ClassOfVa(*va, 720);
}

static bool DcsRuns() {
  HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W e{sizeof e};
  bool yes = false;
  for (BOOL ok = Process32FirstW(s, &e); ok && !yes; ok = Process32NextW(s, &e)) yes = !_wcsicmp(e.szExeFile, L"DCS.exe");
  CloseHandle(s);
  return yes;
}

static int RunOne(const Opt& o) {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &c))) return 5;
  chainfast::g_privDev = dev;
  dpcmeter::Meter m;
  if (!m.Open()) return 4;
  const bool old = o.one == "old", neu = o.one == "new", creates = o.one == "creates";
  Log("run: arm %s, %d threads, %.0f s, amp %d%s", o.one.c_str(), o.threads, o.sec, o.amp, o.smoke ? ", smoke" : "");
  if (creates) vbpin::g_classifyOverride = &Guess, vbpin::InstallOn(dev), vbpin::g_mode = 1;
  if (neu) vbpin::AtStart(1, 0);
  if (old) vbpin::InstallOn(dev);  // counting (mode 0)
  vbpin::NoteMissionEvent(2);
  const int perThreadVb = o.smoke ? 24 : 200 * o.amp / o.threads + 1, others = o.smoke ? 0 : 12000 / o.threads, tex = o.smoke ? 0 : 3000 / o.threads;
  std::atomic<int> left{o.threads}, failed{0};
  std::vector<std::vector<IUnknown*>> keep(o.threads);
  std::vector<std::thread> th;
  const int64_t t0 = defrec::Qpc();
  const double f = double(vbpin::Freq());
  for (int t = 0; t < o.threads; ++t)
    th.emplace_back([&, t] {
      std::mt19937 r(o.seed * 977 + t);
      std::vector<uint8_t> bytes(1 << 20);
      for (auto& b : bytes) b = uint8_t(r());
      const int steps = perThreadVb + others + tex;
      int vb = perThreadVb, ot = others, tx = tex;
      for (int i = 0; i < steps; ++i) {
        if (!o.smoke)  // eight waves over the load, each as fast as the driver takes it
          while (double(defrec::Qpc() - t0) / f < o.sec * (i * 8 / steps) / 8) Sleep(1);
        const int pick = int(r() % unsigned(vb + ot + tx));
        IUnknown* u = nullptr;
        HRESULT hr;
        if (pick < tx) {
          --tx;
          D3D11_TEXTURE2D_DESC d{512, 512, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
          D3D11_SUBRESOURCE_DATA s{bytes.data(), 2048, 0};
          ID3D11Texture2D* x = nullptr;
          hr = dev->CreateTexture2D(&d, &s, &x), u = x;
        } else {
          const bool bb = pick < tx + vb;
          bb ? --vb : --ot;
          const UINT n = bb ? 720 : 72 * (1 + r() % 900);
          D3D11_BUFFER_DESC d{n, D3D11_USAGE_IMMUTABLE, UINT(bb || (r() & 1) ? D3D11_BIND_VERTEX_BUFFER : D3D11_BIND_INDEX_BUFFER), 0, 0, 0};
          D3D11_SUBRESOURCE_DATA s{bytes.data(), 0, 0};
          ID3D11Buffer* x = nullptr;
          hr = dev->CreateBuffer(&d, &s, &x), u = x;
        }
        if (FAILED(hr)) ++failed;
        else if (u) keep[t].push_back(u);
      }
      --left;
    });
  // the render thread: the immediate context at 90 Hz, the worker's second in between
  ID3D11Buffer* a = nullptr;
  ID3D11Buffer* b = nullptr;
  const D3D11_BUFFER_DESC dd{1 << 20, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  dev->CreateBuffer(&dd, nullptr, &a), dev->CreateBuffer(&dd, nullptr, &b);
  int64_t tick = t0;
  std::atomic<bool> over{false};
  std::thread worker([&] {  // what the first worker tick did until 2026-12-16
    if (!old) return;
    if (!o.smoke) Sleep(900);
    vbpin::BindNow("INSIDE the load, as cand-r12g..k");
    vbpin::g_mode = vbpin::g_bound.load() == 1 ? 1 : 0;
  });
  std::thread watch([&] {  // until after the releases
    dpcmeter::PlaceWatcher();
    std::vector<dpcmeter::Burst> ended, run;
    while (!over.load()) {
      Sleep(20);
      ended.clear(), run.clear();
      m.Sample(&ended, &run);
      for (const auto& x : run) Log("  DPC burst RUNNING for %.0f ms now on CPU %d, %.1f s into the load", x.ms, x.cpu, double(x.endQpc - t0) / f);
      for (const auto& x : ended)
        if (x.ms >= 45) Log("  DPC burst ended after %.0f ms on CPU %d", x.ms, x.cpu);
    }
  });
  while (left.load() > 0) {
    if (a && b) c->CopyResource(a, b), c->Flush();
    Sleep(11);
    if (double(defrec::Qpc() - tick) / f >= 1.0) tick = defrec::Qpc(), Log("  %.0f s", double(tick - t0) / f);
  }
  for (auto& t : th) t.join();
  worker.join();
  const vbpin::Totals t = vbpin::ReadTotals();
  for (auto& v : keep)
    for (IUnknown* u : v) u->Release();
  c->Flush();
  if (!o.smoke) Sleep(1000);
  over = true;
  watch.join();
  Log("done: arm %s: longest DPC burst %.0f ms (CPU %d); billboard VBs through the hook %llu pinned of %llu (%llu unseen), %llu creates, %llu NVAPI "
      "queries, at most %d at once, %d threads; failed creates %d, device %s",
      o.one.c_str(), m.longest.ms, m.longest.cpu, static_cast<unsigned long long>(t.pinned), static_cast<unsigned long long>(t.seen),
      static_cast<unsigned long long>(vbpin::c_unseen.load()), static_cast<unsigned long long>(t.created),
      static_cast<unsigned long long>(vbpin::c_queries.load()), vbpin::g_mostRunning.load(), vbpin::g_threads.Count(), failed.load(),
      dev->GetDeviceRemovedReason() == S_OK ? "ok" : "REMOVED");
  vbpin::Uninstall();
  if (a) a->Release();
  if (b) b->Release();
  c->Release(), dev->Release();
  return failed.load() ? 6 : m.longest.ms >= 100 ? 10 : 0;
}

int main(int argc, char** argv) {
  Opt o;
  for (int i = 1; i < argc; ++i) {
    const std::string k = argv[i];
    auto val = [&] { return i + 1 < argc ? argv[++i] : ""; };
    if (k == "--smoke") o.smoke = true;
    else if (k == "--i-have-the-pc") o.consent = true;
    else if (k == "--threads") o.threads = (std::max)(1, atoi(val()));
    else if (k == "--rounds") o.rounds = atoi(val());
    else if (k == "--amp") o.amp = (std::max)(1, atoi(val()));
    else if (k == "--sec") o.sec = atof(val());
    else if (k == "--seed") o.seed = unsigned(strtoul(val(), nullptr, 10));
    else if (k == "--arms") o.arms = val();
    else if (k == "--log") o.log = val();
    else if (k == "--one") o.one = val();
    else return fprintf(stderr, "unknown argument %s\n", argv[i]), 2;
  }
  if (!o.smoke && !o.consent)
    return fprintf(stderr, "This load may blue-screen the PC. Only with the PC free and everything saved: --i-have-the-pc. (--smoke is harmless.)\n"), 2;
  if (!o.smoke && o.log.empty()) return fprintf(stderr, "--log FILE is required: after a blue screen only the file tells which arm ran\n"), 2;
  if (DcsRuns()) return fprintf(stderr, "DCS runs: not started\n"), 3;
  if (!o.log.empty()) {
    g_log = CreateFileA(o.log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (g_log == INVALID_HANDLE_VALUE) return 2;
  }
  if (o.smoke) o.threads = 2, o.rounds = 1;
  if (!o.one.empty()) return RunOne(o);
  std::vector<std::string> arms;
  for (size_t p = 0; p < o.arms.size();) {
    const size_t e = (std::min)(o.arms.find(',', p), o.arms.size());
    arms.push_back(o.arms.substr(p, e - p)), p = e + 1;
  }
  std::mt19937 r(o.seed);
  char self[MAX_PATH];
  GetModuleFileNameA(nullptr, self, MAX_PATH);
  int bad = 0;
  for (int n = 0; n < o.rounds; ++n) {
    const unsigned seed = r();
    std::shuffle(arms.begin(), arms.end(), r);
    for (const std::string& arm : arms) {
      if (DcsRuns()) return Log("DCS was started: stopped"), 3;
      std::string cmd = "\"" + std::string(self) + "\" --one " + arm + " --threads " + std::to_string(o.threads) + " --sec " + std::to_string(o.sec) +
                        " --amp " + std::to_string(o.amp) + " --seed " + std::to_string(seed) + (o.smoke ? " --smoke" : " --i-have-the-pc") +
                        (o.log.empty() ? "" : " --log \"" + o.log + "\"");
      STARTUPINFOA si{sizeof si};
      PROCESS_INFORMATION pi{};
      if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 2;
      WaitForSingleObject(pi.hProcess, INFINITE);
      DWORD code = 0;
      GetExitCodeProcess(pi.hProcess, &code);
      CloseHandle(pi.hProcess), CloseHandle(pi.hThread);
      Log("round %d of %d, arm %s: exit %lu", n + 1, o.rounds, arm.c_str(), code);
      bad += code != 0;
    }
  }
  Log("all rounds done: %d run(s) with a failed create, a lost device or a DPC burst of 100 ms and more", bad);
  return bad ? 10 : 0;
}
