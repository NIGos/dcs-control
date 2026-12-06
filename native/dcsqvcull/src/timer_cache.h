// Timer cache. dx11backend.dll calls edCore!ED_get_time (and through it
// QueryPerformanceCounter) on every texture bind (DX11Texture vtable slot 23,
// RVA 0x49e90), only to timestamp texture-streaming usage; these are its only
// two calls. Tens of thousands of timer reads per frame cost several percent of
// the render thread. The import is redirected to a function that returns a
// value refreshed by a helper thread every `cacheUs` microseconds, so the hot
// path is a single memory load. Only dx11backend.dll's import is patched;
// nothing else in DCS sees the cached clock.
// Included once from main.cpp after the globals it uses (Log).
#pragma once

namespace timercache {

using GetTimeFn = double (*)();
std::atomic<GetTimeFn> g_orig{nullptr};
std::atomic<bool>& g_on = g_hookFlags.timerCache;  // a byte of config.inc's g_hookFlags word (small RT 2, tex_bind.h)
std::atomic<int> g_periodUs{1000};
std::atomic<double> g_cached{0.0};
std::atomic<uint64_t> g_refreshes{0};  // monotonic (R63): tex_bind.h's dedupe tick; never reset
// R63: refreshes since *prev (the stats line's refresh/s), without resetting the counter: tex_bind.h's fast path
// keys its same-tick test on it, and a reset every stats interval repeated the tick sequence (a stale entry could
// match a bind ~2 s later).
inline uint64_t RefreshesSince(uint64_t* prev) {
  const uint64_t now = g_refreshes.load(std::memory_order_relaxed);
  const uint64_t d = now >= *prev ? now - *prev : now;
  *prev = now;
  return d;
}
std::atomic<bool> g_stopUpdater{false};
// edtime.h's stub (patched once per process) reads the g_cached of the payload
// that wrote it. After a hot reload that payload's updater is stopped, so this
// payload's updater also refreshes that copy (null when the stub is ours).
std::atomic<std::atomic<double>*> g_mirror{nullptr};

double Hook() {
  if (!g_on.load(std::memory_order_relaxed)) return g_orig.load(std::memory_order_acquire)();
  return g_cached.load(std::memory_order_relaxed);
}

// Refreshes the cached time. Always runs once installed, so switching the
// cache on never returns a stale value.
DWORD WINAPI Updater(void*) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_ALL_ACCESS);
  while (!g_stopUpdater.load()) {
    const double now = g_orig.load(std::memory_order_acquire)();
    g_cached.store(now, std::memory_order_relaxed);
    if (std::atomic<double>* m = g_mirror.load(std::memory_order_relaxed)) m->store(now, std::memory_order_relaxed);
    g_refreshes.fetch_add(1, std::memory_order_relaxed);
    int us = std::max(100, g_periodUs.load());
    if (timer) {
      LARGE_INTEGER due;
      due.QuadPart = -10LL * us;
      SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      WaitForSingleObject(timer, 100);
    } else {
      Sleep(1);
    }
  }
  if (timer) CloseHandle(timer);
  return 0;
}

// Finds the IAT slot of `dll!func` in `module` (nullptr: not imported). Through sigscan::ImportSlotRva, which checks
// every pointer against the image and falls back to FirstThunk when OriginalFirstThunk is 0 (third-party images,
// e.g. the Pimax PVR client in frame_start.h).
void** FindImport(HMODULE module, const char* dll, const char* func) {
  auto* base = reinterpret_cast<uint8_t*>(module);
  if (!base) return nullptr;
  const uint32_t rva = sigscan::ImportSlotRva(base, dll, func);
  return rva ? reinterpret_cast<void**>(base + rva) : nullptr;
}

// An install that started the updater and then could not patch the slot (review L6): the updater stops (it calls
// g_orig, so it ends before g_orig is cleared), and the next Install starts from scratch.
bool AbandonInstall(HANDLE updater) {
  g_stopUpdater.store(true);
  const bool ended = WaitForSingleObject(updater, 2000) == WAIT_OBJECT_0;
  CloseHandle(updater);
  if (ended) {
    g_orig.store(nullptr, std::memory_order_release);
    g_stopUpdater.store(false);
  }
  return ended;
}

// Installs the hook (cache disabled until g_on is set). Returns false if unavailable.
bool Install(int periodUs) {
  static std::mutex installLock;
  std::lock_guard<std::mutex> lock(installLock);
  if (g_orig) return true;
  HMODULE dx = GetModuleHandleW(L"dx11backend.dll");
  if (!dx) {
    Log("timer cache: dx11backend.dll not loaded");
    return false;
  }
  void** slot = FindImport(dx, "edCore.dll", "ED_get_time");
  if (!slot) {
    Log("timer cache: ED_get_time import not found in dx11backend.dll");
    return false;
  }
  g_periodUs = periodUs;
  GetTimeFn orig = reinterpret_cast<GetTimeFn>(SlotOriginal(slot));
  if (!orig) return false;
  g_orig = orig;
  g_cached = orig();
  HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<Updater>, nullptr, 0, nullptr);
  if (!t) {
    g_orig = nullptr;
    return false;
  }
  if (!HookSlot(slot, reinterpret_cast<void*>(&Hook), nullptr)) {
    const bool ended = AbandonInstall(t);
    Log("timer cache: ED_get_time import could not be patched; updater %s", ended ? "stopped" : "did not stop in 2 s");
    return false;
  }
  CloseHandle(t);
  Log("timer cache: dx11backend!ED_get_time redirected (refresh every %d us)", periodUs);
  return true;
}

}  // namespace timercache
