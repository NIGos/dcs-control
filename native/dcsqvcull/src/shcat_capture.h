// [Diag] ShaderCatalog (f7 `shaders` round, 2026-12-07; measure only, default 0): every shader DCS creates after the
// payload starts is written once, as the bytes DCS handed to ID3D11Device::Create*Shader, to a folder for the offline
// catalog (tools\shaders\catalog.py: hash, stage, reflection, disassembly, joined with the measured GPU cost).
//
// Why: the captures of earlier rounds (artifacts\gpu-review\live\shaders, gap\shaders) are DCS 2.9.31 bytes from a
// scratch build that was never merged; the catalog needs the current build's, from the shipped payload, all six stages.
//
// Keys, read once at payload start (creation hooks must be in before DCS creates the mission's shaders):
//   [Diag] ShaderCatalog=1      on. 0 (default): nothing is installed, no observer, no thread: zero cost.
//   [Diag] ShaderCatalogDir=X   absolute output folder (created if missing). Empty or relative: <module dir>\shaders\.
//                               The flight step points it at <repo>\.cache\shaders\capture (gitignored): DCS's bytecode is
//                               ED's and never goes into git or a package.
// Output: <id>.dxbc per unique container (<id> = the container's own checksum, bytes 4..19 as hex: the id early_shaders.h,
// the GPU map and the catalog use) and one index.tsv line per unique shader: id, stage, bytes, shex_fnv (FNV-1a 64 of the
// SHEX/SHDR payload: chain_fast.h's pin), ms since the catalog started, creations of it so far (always 1 here; repeats are
// counted in the log line). A file already on disk (an earlier flight) is not written again ("on disk" in the log).
// Log: "shader catalog: on (...)" at start, then at most every 30 s while something changed and at shutdown:
// "shader catalog: N unique (vs a ps b gs c hs d ds e cs f), M creations, W written, D on disk, Q dropped, B not DXBC".
//
// Hooks: PS / VS / GS through early_shaders.h's creation record (eshd::g_createObs), CS through chain_fast.h's creation
// hook (chainfast::g_createObs; one hook per slot, the loader registry keeps only the last), HS / DS hooks of its own.
// The creating thread only copies the bytes into a queue (one lock, a set lookup); a writer thread of this file writes
// them. Not seen: shaders created before the payload loads (DX11ShaderBinaries::loadCache, the first 40-70 s of a DCS
// start: deferred, post, sky, water, clouds). Their ids show up as bound-without-bytes in the census / GPU map.
//
// Included once from main.cpp (main/features.inc) after early_shaders.h (uses eshd, chainfast, HookSlot, Log).
#pragma once

#include <condition_variable>
#include <deque>
#include <thread>
#include <unordered_set>

namespace shcat {

enum Stage : int { kPs = 0, kVs = 1, kGs = 2, kHs = 3, kDs = 4, kCs = 5, kStages = 6 };  // SHEX program types
constexpr const char* kStageName[kStages] = {"ps", "vs", "gs", "hs", "ds", "cs"};
constexpr size_t kMaxQueueBytes = 64u << 20;  // pending bytes; beyond: dropped (counted)
constexpr size_t kMaxUnique = 100000;

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
// The stage of a DXBC container from its SHEX/SHDR version token; -1 if malformed or not a shader.
inline int StageOf(const void* code, size_t n) {
  const uint8_t* p = nullptr;
  uint32_t len = 0;
  if (!chainfast::ShexChunk(code, n, &p, &len) || len < 4) return -1;
  uint32_t tok;
  memcpy(&tok, p, 4);
  const uint32_t type = tok >> 16;
  return type < kStages ? static_cast<int>(type) : -1;
}
// A container we keep: "DXBC", a size field that fits, a code chunk.
inline bool Valid(const void* code, size_t n) {
  if (!code || n < 32 || memcmp(code, "DXBC", 4) != 0) return false;
  uint32_t total;
  memcpy(&total, static_cast<const uint8_t*>(code) + 24, 4);
  return total <= n && StageOf(code, n) >= 0;
}
inline std::string IdHex(const void* code) {
  static const char* hex = "0123456789abcdef";
  std::string s(32, '0');
  const uint8_t* b = static_cast<const uint8_t*>(code) + 4;
  for (int i = 0; i < 16; ++i) s[2 * i] = hex[b[i] >> 4], s[2 * i + 1] = hex[b[i] & 15];
  return s;
}
inline uint64_t ShexFnv(const void* code, size_t n) {
  const uint8_t* p = nullptr;
  uint32_t len = 0;
  return chainfast::ShexChunk(code, n, &p, &len) ? chainfast::Fnv64(p, len) : 0;
}
// One index.tsv line (no newline).
inline std::string IndexLine(const std::string& id, int stage, size_t bytes, uint64_t fnv, double ms) {
  char b[160];
  snprintf(b, sizeof(b), "%s\t%s\t%zu\t%016llx\t%.0f\t1", id.c_str(), stage >= 0 && stage < kStages ? kStageName[stage] : "?",
           bytes, static_cast<unsigned long long>(fnv), ms);
  return b;
}
// Output folder from the key: absolute (drive or UNC) and not too long, else <moduleDir>shaders\ ; always ends in '\'.
inline std::wstring ResolveDir(const std::wstring& key, const std::wstring& moduleDir) {
  const bool abs = key.size() >= 3 && ((key[1] == L':' && (key[2] == L'\\' || key[2] == L'/')) ||
                                       (key[0] == L'\\' && key[1] == L'\\'));
  std::wstring d = abs && key.size() < 200 ? key : moduleDir + L"shaders";
  for (wchar_t& c : d)
    if (c == L'/') c = L'\\';
  if (d.empty() || d.back() != L'\\') d += L'\\';
  return d;
}
inline bool MakeDirs(const std::wstring& dir) {
  for (size_t i = 3; i <= dir.size(); ++i)
    if (i == dir.size() || dir[i] == L'\\') {
      const std::wstring part = dir.substr(0, i);
      if (!CreateDirectoryW(part.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
  return true;
}

// ===========================================================================
// State
// ===========================================================================
struct Item {
  std::string id;
  int stage;
  std::vector<uint8_t> bytes;
  double ms;
};
std::atomic<bool> g_on{false};
std::mutex g_mu;
std::condition_variable g_cv;
std::unordered_set<std::string> g_seen;
std::deque<Item> g_queue;
size_t g_queueBytes = 0;
std::atomic<uint64_t> g_calls{0}, g_unique{0}, g_written{0}, g_onDisk{0}, g_dropped{0}, g_bad{0};
std::atomic<uint64_t> g_perStage[kStages];
std::wstring g_outDir;
// D1: a pointer, never destroyed at process exit (as cockpit_ipd.h's g_dumpWorker): a joinable std::thread static
// destructed by the CRT at ExitProcess calls std::terminate. Joined and deleted in Shutdown.
std::thread* g_writer = nullptr;
bool g_stop = false;  // under g_mu
LARGE_INTEGER g_t0{}, g_freq{};

// Every creation of DCS's (any thread). Cheap: validity, one lock, a set lookup; a new shader's bytes are copied.
void Note(const void* code, SIZE_T n) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  g_calls.fetch_add(1, std::memory_order_relaxed);
  if (!Valid(code, n)) {
    g_bad.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  std::string id = IdHex(code);
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_seen.count(id)) return;
    if (g_seen.size() >= kMaxUnique || g_queueBytes + n > kMaxQueueBytes) {
      g_dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    g_seen.insert(id);
    const int st = StageOf(code, n);
    const double ms = g_freq.QuadPart ? 1000.0 * static_cast<double>(now.QuadPart - g_t0.QuadPart) / g_freq.QuadPart : 0;
    g_queue.push_back(Item{std::move(id), st, std::vector<uint8_t>(static_cast<const uint8_t*>(code),
                                                                    static_cast<const uint8_t*>(code) + n), ms});
    g_queueBytes += n;
    g_unique.fetch_add(1, std::memory_order_relaxed);
    if (st >= 0) g_perStage[st].fetch_add(1, std::memory_order_relaxed);
  }
  g_cv.notify_one();
}

std::string Summary() {
  char b[320];
  snprintf(b, sizeof(b),
           "shader catalog: %llu unique (vs %llu ps %llu gs %llu hs %llu ds %llu cs %llu), %llu creations, %llu written, "
           "%llu on disk, %llu dropped, %llu not DXBC",
           static_cast<unsigned long long>(g_unique.load()), static_cast<unsigned long long>(g_perStage[kVs].load()),
           static_cast<unsigned long long>(g_perStage[kPs].load()), static_cast<unsigned long long>(g_perStage[kGs].load()),
           static_cast<unsigned long long>(g_perStage[kHs].load()), static_cast<unsigned long long>(g_perStage[kDs].load()),
           static_cast<unsigned long long>(g_perStage[kCs].load()), static_cast<unsigned long long>(g_calls.load()),
           static_cast<unsigned long long>(g_written.load()), static_cast<unsigned long long>(g_onDisk.load()),
           static_cast<unsigned long long>(g_dropped.load()), static_cast<unsigned long long>(g_bad.load()));
  return b;
}

// One item to disk: <id>.dxbc (not overwritten when an earlier flight left it) and its index line.
void WriteItem(const Item& it) {
  const std::wstring path = g_outDir + std::wstring(it.id.begin(), it.id.end()) + L".dxbc";
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    if (GetLastError() == ERROR_FILE_EXISTS) g_onDisk.fetch_add(1, std::memory_order_relaxed);
    else g_dropped.fetch_add(1, std::memory_order_relaxed);
  } else {
    DWORD w = 0;
    const BOOL ok = WriteFile(h, it.bytes.data(), static_cast<DWORD>(it.bytes.size()), &w, nullptr);
    CloseHandle(h);
    if (ok && w == it.bytes.size()) g_written.fetch_add(1, std::memory_order_relaxed);
    else g_dropped.fetch_add(1, std::memory_order_relaxed);
  }
  const std::string line = IndexLine(it.id, it.stage, it.bytes.size(), ShexFnv(it.bytes.data(), it.bytes.size()), it.ms) + "\n";
  HANDLE x = CreateFileW((g_outDir + L"index.tsv").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (x != INVALID_HANDLE_VALUE) {
    DWORD w = 0;
    WriteFile(x, line.data(), static_cast<DWORD>(line.size()), &w, nullptr);
    CloseHandle(x);
  }
}

void WriterLoop() {
  ULONGLONG lastLog = GetTickCount64();
  uint64_t loggedUnique = 0;
  for (;;) {
    std::deque<Item> batch;
    bool stop;
    {
      std::unique_lock<std::mutex> lock(g_mu);
      g_cv.wait_for(lock, std::chrono::milliseconds(500), [] { return g_stop || !g_queue.empty(); });
      batch.swap(g_queue);
      g_queueBytes = 0;
      stop = g_stop;
    }
    for (const Item& it : batch) WriteItem(it);
    const ULONGLONG now = GetTickCount64();
    if (stop || (g_unique.load() != loggedUnique && now - lastLog >= 30000)) {
      loggedUnique = g_unique.load();
      lastLog = now;
      Log("%s", Summary().c_str());
    }
    if (stop) return;
  }
}

// --- HS / DS creation hooks (nobody else hooks these slots) ---
using CreateHsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11HullShader**);
using CreateDsFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11DomainShader**);
CreateHsFn g_createHs = nullptr;
CreateDsFn g_createDs = nullptr;
void** g_slotHs = nullptr;
void** g_slotDs = nullptr;
HRESULT STDMETHODCALLTYPE H_CreateHs(ID3D11Device* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11HullShader** o) {
  const HRESULT hr = g_createHs(d, c, n, l, o);
  if (SUCCEEDED(hr) && o && *o) Note(c, n);
  return hr;
}
HRESULT STDMETHODCALLTYPE H_CreateDs(ID3D11Device* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11DomainShader** o) {
  const HRESULT hr = g_createDs(d, c, n, l, o);
  if (SUCCEEDED(hr) && o && *o) Note(c, n);
  return hr;
}
bool InstallTessHooks() {
  ID3D11Device* dev = nullptr;
  if (!chainfast::AcquirePrivate(&dev) || !dev) return false;
  void** vt = *reinterpret_cast<void***>(dev);
  const int sh = DcsQv_DeviceSlot("CreateHullShader"), sd = DcsQv_DeviceSlot("CreateDomainShader");
  void* oh = nullptr;
  void* od = nullptr;
  if (sh < 0 || sd < 0 || !HookSlot(&vt[sh], reinterpret_cast<void*>(&H_CreateHs), &oh) || !oh) return false;
  g_createHs = reinterpret_cast<CreateHsFn>(oh);
  g_slotHs = &vt[sh];
  if (!HookSlot(&vt[sd], reinterpret_cast<void*>(&H_CreateDs), &od) || !od) {
    UnhookSlot(g_slotHs, oh);
    g_slotHs = nullptr;
    return false;
  }
  g_createDs = reinterpret_cast<CreateDsFn>(od);
  g_slotDs = &vt[sd];
  return true;
}

// Worker, payload start (main/worker.inc ChainFastAtStart): only with the key on; false = nothing installed.
bool AtStart(int key, const std::wstring& dirKey, const std::wstring& moduleDir) {
  if (!key || g_on.load()) return false;
  g_outDir = ResolveDir(dirKey, moduleDir);
  if (!MakeDirs(g_outDir)) {
    Log("shader catalog: NOT on (folder %ls not creatable)", g_outDir.c_str());
    return false;
  }
  QueryPerformanceFrequency(&g_freq);
  QueryPerformanceCounter(&g_t0);
  g_stop = false;
  g_on = true;
  const bool rec = eshd::InstallCreateRecord();  // PS / VS / GS
  if (rec) eshd::g_createObs.store(&Note);
  const bool cs = chainfast::InstallCreate();  // CS
  if (cs) chainfast::g_createObs.store(&Note);
  const bool tess = InstallTessHooks();
  g_writer = new std::thread(&WriterLoop);  // (Shutdown joined and cleared any earlier one: g_on was false)
  Log("shader catalog: on (%ls; PS/VS/GS %s, CS %s, HS/DS %s; shaders created before the payload loaded are not seen)",
      g_outDir.c_str(), rec ? "hooked" : "NOT hooked", cs ? "hooked" : "NOT hooked", tess ? "hooked" : "NOT hooked");
  return true;
}

void Shutdown() {
  if (!g_on.exchange(false)) return;
  eshd::g_createObs.store(nullptr);
  chainfast::g_createObs.store(nullptr);
  if (g_slotHs) UnhookSlot(g_slotHs, reinterpret_cast<void*>(g_createHs));
  if (g_slotDs) UnhookSlot(g_slotDs, reinterpret_cast<void*>(g_createDs));
  g_slotHs = g_slotDs = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_stop = true;
  }
  g_cv.notify_one();
  if (std::thread* w = g_writer) {
    g_writer = nullptr;
    if (w->joinable()) w->join();
    delete w;
  }
}

}  // namespace shcat
