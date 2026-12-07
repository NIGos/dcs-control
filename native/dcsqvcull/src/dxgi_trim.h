// DCS Control: one IDXGIDevice3::Trim on DCS's device after a load, once flight is steady (f7 vram-engine, VRAM
// audit item H). [Dev] TrimAfterFlySec = N (default 0: off, nothing runs): after N seconds of uninterrupted flight
// frames (each frame end saw a Quad Views world frame culled since the previous one, and no frame-to-frame gap of
// kGapMs or more: no load, no F10 map, no menu, no hitch), Trim is called once on DCS's device at fixation_depth.h's
// frame end (render thread, after xrEndFrame, outside every pass). Re-armed by a break of at least kRearmMs without
// flight frames (the next load), at most kMaxFires per process. ClearState is never called (DCS's bindings stay):
// Trim then frees only what the driver holds for objects that are not bound (its own temporaries).
//
// Log: "dxgi trim: #k at flight +N s: local usage A MB -> B MB (budget C MB), non-local D -> E MB, Trim x us", then
// "dxgi trim: #k +2 s: usage F MB (G MB vs before)" and the same at +10 s (DXGI QueryVideoMemoryInfo of DCS's
// adapter, node 0). Live check only (LIVE_PLAN): the image is not touched; the possible cost is one hitch at the call.
// Needs fixation_depth.h installed (any perception output: Far depth, colour, exports) and the engine's cull hook
// counting Quad Views world frames (g_quadFrame; not with [General] PerceptionOnly=1); otherwise nothing fires.
// Included from fixation_depth.h inside namespace fixdepth (before EndFrame).
#pragma once
// IDXGIDevice3 / IDXGIAdapter3: <dxgi1_4.h>, included by main.cpp at global scope (perf_mon.h uses them too).

namespace dxtrim {

constexpr uint32_t kGapMs = 250;     // a frame-to-frame gap this long breaks "steady"
constexpr uint32_t kRearmMs = 1000;  // this long without flight frames re-arms (a load, menu or F10 stretch)
constexpr int kMaxFires = 8;

std::atomic<int> g_afterSec{0};  // [Dev] TrimAfterFlySec (0 off)
std::atomic<uint64_t> g_fires{0}, g_failed{0};

// The trigger, pure (tests drive it with a synthetic timeline). Step once per frame end.
struct Gate {
  bool armed = true;
  uint64_t steadySince = 0;  // ms of the first frame of the current steady stretch (0: none)
  uint64_t lastFrame = 0;    // ms of the previous frame end
  uint64_t lastFlight = 0;   // ms of the last flight frame end
  int fires = 0;
  // now: ms; flight: this frame culled a Quad Views world frame. True: call Trim now.
  bool Step(uint64_t now, bool flight, uint32_t afterSec) {
    const bool gap = lastFrame && now - lastFrame >= kGapMs;
    lastFrame = now;
    if (!flight) {
      steadySince = 0;
      if (!armed && lastFlight && now - lastFlight >= kRearmMs) armed = true;
      return false;
    }
    if (!armed && lastFlight && now - lastFlight >= kRearmMs) armed = true;  // the break had no frames at all
    lastFlight = now;
    if (gap || !steadySince) steadySince = now;
    if (!afterSec || !armed || fires >= kMaxFires) return false;
    if (now - steadySince < static_cast<uint64_t>(afterSec) * 1000u) return false;
    armed = false;
    steadySince = 0;
    ++fires;
    return true;
  }
};
Gate g_gate;

struct Mem {
  bool ok = false;
  uint64_t usage = 0, budget = 0, nl = 0;
};
Mem Read(IDXGIAdapter3* a) {
  Mem m;
  DXGI_QUERY_VIDEO_MEMORY_INFO i{};
  if (a && SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i))) {
    m.ok = true;
    m.usage = i.CurrentUsage;
    m.budget = i.Budget;
  }
  if (a && SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &i))) m.nl = i.CurrentUsage;
  return m;
}
inline double Mb(uint64_t b) { return static_cast<double>(b) / (1024.0 * 1024.0); }

// After a fire: the follow-up reads at +2 s and +10 s (render thread).
IDXGIAdapter3* g_adapter = nullptr;  // referenced from the fire until the last follow-up
uint64_t g_fireMs = 0, g_before = 0;
int g_followed = 0, g_fireNo = 0;
uint32_t g_fireSec = 0;

// Calls Trim on dev now; logs before / after. Render thread.
void Fire(ID3D11Device* dev) {
  IDXGIDevice3* d3 = nullptr;
  if (!dev || FAILED(dev->QueryInterface(__uuidof(IDXGIDevice3), reinterpret_cast<void**>(&d3))) || !d3) {
    g_failed++;
    Log("dxgi trim: DCS's device has no IDXGIDevice3: not called");
    return;
  }
  IDXGIAdapter* a = nullptr;
  if (g_adapter) g_adapter->Release(), g_adapter = nullptr;
  if (SUCCEEDED(d3->GetAdapter(&a)) && a) {
    a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&g_adapter));
    a->Release();
  }
  const Mem b = Read(g_adapter);
  LARGE_INTEGER q0, q1, f;
  QueryPerformanceCounter(&q0);
  d3->Trim();
  QueryPerformanceCounter(&q1);
  QueryPerformanceFrequency(&f);
  d3->Release();
  const Mem e = Read(g_adapter);
  g_fireNo = static_cast<int>(++g_fires);
  g_fireMs = GetTickCount64();
  g_before = b.usage;
  g_followed = 0;
  Log("dxgi trim: #%d at flight +%u s: local usage %.0f MB -> %.0f MB (budget %.0f MB), non-local %.0f -> %.0f MB, "
      "Trim %.0f us%s",
      g_fireNo, g_fireSec, Mb(b.usage), Mb(e.usage), Mb(b.budget), Mb(b.nl), Mb(e.nl),
      1e6 * static_cast<double>(q1.QuadPart - q0.QuadPart) / static_cast<double>(f.QuadPart),
      b.ok && e.ok ? "" : " (DXGI read failed)");
}

// fixation_depth.h's EndFrame: dev = DCS's device, quadFrame = main.cpp's g_quadFrame now.
void OnFrameEnd(ID3D11Device* dev, uint64_t quadFrame) {
  static uint64_t lastQuad = 0;
  const uint64_t now = GetTickCount64();
  const bool flight = quadFrame != lastQuad;
  lastQuad = quadFrame;
  if (g_adapter && g_followed < 2) {
    const uint64_t at = g_followed == 0 ? 2000u : 10000u;
    if (now - g_fireMs >= at) {
      const Mem m = Read(g_adapter);
      ++g_followed;
      Log("dxgi trim: #%d +%llu s: local usage %.0f MB (%+.0f MB vs before the call)", g_fireNo,
          static_cast<unsigned long long>(at / 1000u), Mb(m.usage), Mb(m.usage) - Mb(g_before));
      if (g_followed == 2) g_adapter->Release(), g_adapter = nullptr;
    }
  }
  const int after = g_afterSec.load(std::memory_order_relaxed);
  if (after <= 0) return;
  const uint64_t since = g_gate.steadySince;
  if (g_gate.Step(now, flight, static_cast<uint32_t>(after))) {
    g_fireSec = since ? static_cast<uint32_t>((now - since) / 1000u) : 0;
    Fire(dev);
  }
}

}  // namespace dxtrim
