// f7 vram-engine item H: [Dev] TrimAfterFlySec's trigger (dxgi_trim.h Gate) on synthetic timelines, and one real
// IDXGIDevice3::Trim on a test device (hardware, WARP fallback) through Fire.
#pragma once

namespace dttest {

using fixdepth::dxtrim::Gate;

// Frames every `stepMs` from t0 for `ms`, all flight (or none); returns the frame times at which the gate fired.
std::vector<uint64_t> Run(Gate& g, uint64_t& t, uint64_t ms, uint32_t stepMs, bool flight, uint32_t afterSec) {
  std::vector<uint64_t> fired;
  for (uint64_t end = t + ms; t < end; t += stepMs)
    if (g.Step(t, flight, afterSec)) fired.push_back(t);
  return fired;
}

void Pure() {
  {  // key 0: never
    Gate g;
    uint64_t t = 1000;
    Check(Run(g, t, 600000, 11, true, 0).empty(), "dxgi trim: TrimAfterFlySec=0 never fires");
  }
  {  // a load (no frames), then steady flight: one fire at +70 s, none after
    Gate g;
    uint64_t t = 1000;
    Run(g, t, 30000, 50, false, 70);  // menu / loading frames, no flight
    const uint64_t flyAt = t;
    const auto f = Run(g, t, 300000, 11, true, 70);
    Check(f.size() == 1 && f[0] >= flyAt + 70000 && f[0] < flyAt + 70000 + 22,
          "dxgi trim: one fire after 70 s of steady flight frames, none later in the same flight");
  }
  {  // a hitch (>= 250 ms gap) restarts the steady clock
    Gate g;
    uint64_t t = 1000;
    Run(g, t, 60000, 11, true, 70);
    t += 400;  // one 400 ms frame
    const uint64_t after = t;
    const auto f = Run(g, t, 100000, 11, true, 70);
    Check(f.size() == 1 && f[0] >= after + 70000, "dxgi trim: a 400 ms gap restarts the 70 s of steady flight");
  }
  {  // flight, fire, then a load (non-flight frames >= 1 s), then flight: fires again; a short non-flight blip does not
     // re-arm
    Gate g;
    uint64_t t = 1000;
    auto a = Run(g, t, 80000, 11, true, 70);
    Run(g, t, 500, 11, false, 70);  // 0.5 s F10 blip
    auto b = Run(g, t, 80000, 11, true, 70);
    Run(g, t, 20000, 100, false, 70);  // a mission restart
    auto c = Run(g, t, 80000, 11, true, 70);
    Check(a.size() == 1 && b.empty() && c.size() == 1,
          "dxgi trim: re-armed by a load (>= 1 s without flight frames), not by a 0.5 s blip");
  }
  {  // a load with no frames at all (the render thread stops) also re-arms
    Gate g;
    uint64_t t = 1000;
    auto a = Run(g, t, 80000, 11, true, 70);
    t += 30000;
    auto b = Run(g, t, 80000, 11, true, 70);
    Check(a.size() == 1 && b.size() == 1, "dxgi trim: a 30 s stretch without frames re-arms");
  }
  {  // at most kMaxFires per process
    Gate g;
    uint64_t t = 1000;
    size_t n = 0;
    for (int k = 0; k < 12; ++k) {
      n += Run(g, t, 12000, 11, true, 10).size();
      Run(g, t, 2000, 100, false, 10);
    }
    Check(n == static_cast<size_t>(fixdepth::dxtrim::kMaxFires), "dxgi trim: at most 8 fires per process");
  }
}

void Device() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev,
                                 nullptr, &ctx);
  if (FAILED(hr))
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr,
                           &ctx);
  if (FAILED(hr) || !dev) {
    Check(false, "dxgi trim: a test device");
    return;
  }
  const uint64_t f0 = fixdepth::dxtrim::g_fires.load(), e0 = fixdepth::dxtrim::g_failed.load();
  fixdepth::dxtrim::Fire(dev);
  const bool adapter = fixdepth::dxtrim::g_adapter != nullptr;
  // The follow-ups read at +2 s / +10 s of the fire: pretend they are due.
  fixdepth::dxtrim::g_fireMs -= 11000;
  const int saved = fixdepth::dxtrim::g_afterSec.load();
  fixdepth::dxtrim::g_afterSec = 0;
  fixdepth::dxtrim::OnFrameEnd(dev, 0);
  fixdepth::dxtrim::OnFrameEnd(dev, 0);
  fixdepth::dxtrim::g_afterSec = saved;
  Check(fixdepth::dxtrim::g_fires.load() == f0 + 1 && fixdepth::dxtrim::g_failed.load() == e0 && adapter &&
            fixdepth::dxtrim::g_followed == 2 && !fixdepth::dxtrim::g_adapter,
        "dxgi trim: Trim called on a real device, DXGI read before / after, both follow-ups logged, adapter released");
  ctx->Release();
  dev->Release();
}

void Run() {
  printf("-- dxgi trim ([Dev] TrimAfterFlySec, f7 item H)\n");
  Pure();
  Device();
}

}  // namespace dttest
