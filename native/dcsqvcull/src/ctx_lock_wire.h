// [D3D] CtxLockWait (default 0, measure only, read at start; dev ini): the payload's side of ctx_lock_wait.h.
// The worker installs it once DCS's immediate context is known (the split filter's capture, the perception device's
// or the submit proxy's), retrying every 10 s while d3d11's lock cannot be identified yet; then ticks the election
// and writes one "ctx lock:" line per 10 s. The engine kill switch, the key read at 0 at start, or payload stop: every
// import slot back, off for the session. Included from main/features.inc after d3d11_submit_wire.h.
#pragma once

namespace ctxlockw {

constexpr int kLogSec = 10;
constexpr uint64_t kRetryMs = 10000;
std::atomic<int> g_state{0};   // 0 waiting for a context, 1 installed, -1 off for the session
uint64_t g_nextTry = 0;
int g_tries = 0;

ID3D11DeviceContext* DcsContext() {
  if (ID3D11DeviceContext* c = sfilt::g_ctx.load()) return c;
  if (ID3D11DeviceContext* c = pdev::g_ctx.load()) return c;
  if (d3dsub::Installed() && d3dsub::g_ctx) return d3dsub::g_ctx;
  return nullptr;
}

void Emit(const char* line) { Log("%s", line); }

// Worker loop (every ~50 ms) while the key was 1 at start.
void Tick(bool engineOff, double tscHz) {
  const int st = g_state.load();
  if (st < 0) return;
  if (engineOff) {
    if (st == 1) { ctxlock::Uninstall(); Log("ctx lock: engine kill switch: d3d11's import slots restored, off for the session"); }
    g_state = -1;
    return;
  }
  const uint64_t now = GetTickCount64();
  if (st == 0) {
    if (now < g_nextTry) return;
    g_nextTry = now + kRetryMs;
    ID3D11DeviceContext* ctx = DcsContext();
    if (!ctx) {
      if (g_tries++ % 6 == 0) Log("ctx lock: [D3D] CtxLockWait 1: waiting for DCS's D3D11 context (split filter, perception device or submit proxy)");
      return;
    }
    const char* why = nullptr;
    if (!ctxlock::Install(ctx, &HookSlot, &UnhookSlot, now, &why)) {
      // the lock not identified yet (protection may come on with the OpenXR session): retried; a missing import is final
      const bool final = why && strstr(why, "does not import") != nullptr;
      if (final || g_tries++ % 6 == 0)
        Log("ctx lock: not installed: %s%s", why ? why : "?", final ? "; off for the session" : "; retried every 10 s");
      if (final) g_state = -1;
      return;
    }
    g_state = 1;
    Log("ctx lock: installed on d3d11.dll's lock imports; context lock %p found by ID3D11Multithread::Enter (protection "
        "%s at install); electing the render thread (%llu ms)",
        static_cast<void*>(ctxlock::g_lock.load()), ctxlock::g_protectedAtInstall ? "on" : "off",
        static_cast<unsigned long long>(ctxlock::kBootMs));
    return;
  }
  ctxlock::Tick(now, perfgov::g_frames.load(std::memory_order_relaxed), kLogSec, tscHz, BenchRenderTid(), DcsContext(), &Emit);
}

// Payload stop (DcsQvPayload_Stop): every slot back.
void Stop() {
  if (g_state.load() == 1) { ctxlock::Uninstall(); Log("ctx lock: payload stop: d3d11's import slots restored"); }
  g_state = -1;
}

}  // namespace ctxlockw
