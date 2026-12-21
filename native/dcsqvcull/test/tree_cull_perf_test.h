// QV_TCULL_PERF=1: what the tree cull observer calls the cost of its checks, on the GPU's own driver, in the shape of a frame of the
// Germany ramp (flight 2026-12-15): four G-buffer passes of 17 billboard draws, 2 no trees, 13 small batches, 2 large ones. Warm, and
// cold (256 MB of other memory before every view). =15: without the two that are no trees, so that versions 1 and 2 count the same work. Needs the exclusive quiet lock; no verdict of its own.
#pragma once

namespace tcullperf {
using namespace tcull;

void Run() {
  tculltest::Keep keep;
  estest::g_hardware = true;
  tculltest::Rig g;
  const bool made = g.Make();
  estest::g_hardware = false;
  if (!made) return (void)printf("tcull perf: no hardware device\n");
  vbsp::ReleaseAll();
  ID3D11DeviceContext* c = g.r.w.c;
  ID3D11Device* d = g.r.w.d;
  std::vector<uint32_t> a(17 * 5);
  for (int k = 0; k < 17; ++k) a[k * 5] = 18, a[k * 5 + 1] = k < 2 ? 300 : k < 15 ? 900 : 165000;
  D3D11_BUFFER_DESC bd{340, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS};
  D3D11_SUBRESOURCE_DATA sd{a.data()};
  ID3D11Buffer *args = nullptr, *smallCb = nullptr, *cb[15] = {};
  d->CreateBuffer(&bd, &sd, &args);
  uint32_t c0[140] = {};
  c0[31 * 4 + 2] = 5;
  bd = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}, sd.pSysMem = c0;
  d->CreateBuffer(&bd, &sd, &smallCb);
  bd.ByteWidth = 560;
  for (ID3D11Buffer*& b : cb) d->CreateBuffer(&bd, &sd, &b);
  {
    bbpk::Mesh m;
    g.vb5->AddRef();
    m.vb = g.vb5, m.usage = D3D11_USAGE_IMMUTABLE, m.state = 2, m.cards = 1;
    bbpk::g_meshes_.push_back(m);
  }
  const int from = atoi(getenv("QV_TCULL_PERF")) == 15 ? 2 : 0;
  LARGE_INTEGER f, q0, q1;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&q0);
  const uint64_t r0 = __rdtsc();
  Sleep(200);
  QueryPerformanceCounter(&q1);
  const double hz = static_cast<double>(__rdtsc() - r0) * static_cast<double>(f.QuadPart) / static_cast<double>(q1.QuadPart - q0.QuadPart);
  std::vector<uint64_t> junk(32u << 20, 1);
  const auto frame = [&](bool cold) {
    tcull::FrameStep(c, g.f++);
    for (int v = 0; v < 4; ++v) {
      g.State(v);
      if (cold && g_timed)
        for (size_t k = 0; k < junk.size(); k += 8) ++junk[k];
      tcull::PassBegin();
      ID3D11ShaderResourceView* none = nullptr;
      for (int k = from; k < 17; ++k) {
        c->VSSetConstantBuffers(0, 1, k < 2 ? &smallCb : &cb[k - 2]);
        c->VSSetShaderResources(7, 1, k < 2 ? &none : &g.cnt);
        tcull::OnTree(c, d, g.vb5, args, k * 20, k >= 2);
      }
    }
    c->Flush();
    if (tculltest::Waits()) Sleep(1);
  };
  g_acc = Acc{}, g_frame = ~0ull, g_seq = 0;
  bbpk::g_rt.cullVs = {4, 7};
  Start();
  for (int cold = 0; cold < 2; ++cold)
    for (int run = 0; run < 3; ++run) {
      for (int i = 0; i < 400; ++i) frame(false);
      g_acc = Acc{};
      for (int i = 0; i < (cold ? 1600 : 6400); ++i) frame(cold != 0);
      printf("tcull perf: %s run %d: cost_ms=%.5f read_ms=%.5f cost_max_ms=%.4f timed_frames=%llu served a view %.2f, lost %llu, state off %.0f %%\n", cold ? "cold" : "warm", run, CostMs(g_acc, hz), ReadMs(g_acc, hz),
             g_acc.maxTicks * 1000 / hz, static_cast<unsigned long long>(g_acc.timedFrames), Served(g_acc), static_cast<unsigned long long>(g_acc.lost), StateOff(g_acc));
    }
  Stop();
  for (ID3D11Buffer* b : {args, smallCb}) b->Release();
  for (ID3D11Buffer* b : cb) b->Release();
}
}  // namespace tcullperf
