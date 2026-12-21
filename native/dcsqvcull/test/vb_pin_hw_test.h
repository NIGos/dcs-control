// Billboard VB pinned at creation on the GPU (QV_VBPIN_HW=1; NVIDIA adapter, default adapter): the k1ppin bench's
// criterion (backlog-20261208-0157 row 9) repeated with the payload's own code (vb_pin.h: the real NVAPI address
// queries, the real hook in d3d11's device table).
//   Stock: 64 IMMUTABLE 720-byte VBs created back to back with the hook out (as DCS gets them today).
//   Pinned: 64 more from another thread, on the places the pin prepared (mode 1).
// Every VB is timed with the k1ppin probe VS (the 8 billboard attributes fetched, empty scissor; k1ppin: it classifies
// like DCS's speedtree G-buffer shader 64 of 64) at the periphery's instance count (355,629 x 18 indices), median of
// kReps after kWarm, interleaved; then again after allocator churn (4,000 buffers created, half kept).
// Each VB is timed with the index data in kIbs = 3 places (1 KB blocks next to each other) and counts with its best one.
// Why (2026-12-17, 160 VBs on fast addresses x 16 places, one layout timed twice, artifacts/bsod-2026-12-16/half-fast): with a given place
// 3-10 % of the VBs on a fast address take 0.67-0.72 ms instead of 0.45, other ones for every place, the same ones each
// time, and each reaches 0.45 with most places; a VB on a slow address never goes below 0.81. Which ones changes with
// the place of the index data within a process, and between processes with something else not found (the bench and the ten
// runs have the index data and 58 of these VBs at the same addresses; 8 of the 58 differ). So (3) below failed with one place
// in 6 of the 7 recorded runs (all seven with the same VB addresses; recorded-*.txt / .log in that folder). The seventh had
// four such VBs too and passed only because one VB at 0.999 ms had moved the midpoint between the classes to 0.722.
// DCS's own index buffers were not timed.
// PASS when (1) the stock set shows the lottery: slow - fast timed median >= 0.2 ms with both classes present (if
// every stock VB is fast the lottery is absent on this adapter: reported, (1) fails), (2) the address class agrees with
// the timed class in >= 95 % of the 128 VBs, (3) >= 95 % of the pinned VBs are timed fast, in both rounds, and every
// pinned VB was pinned (no fallback), (4) 0 bytes differ (all 128 read back), (5) every reference
// given back, and the two controls hold (else (3) proves nothing):
//   (6) under the same best of three at most 75 % of the 64 stock VBs (48) are timed fast, and at most 5 % of the VBs on a
//       slow address (at least 8 of them), in both rounds; (3) needs 61 of 64.
//   (7) 64 VBs on a fast address that are fast with the first place alone are timed fast again with that place in the
//       second round, >= 95 %: the timing repeats. It says nothing about the pin.
// Written 2026-12-17 before the first run of this form. Prints the medians, the checks' time and the hook's totals.
#pragma once

namespace vbpinhw {
using namespace vbpin;

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

constexpr int kVbs = 64, kWarm = 5, kReps = 25, kIbs = 3;
constexpr UINT kIbStep = 1024, kIbBytes = 16384;  // the bench's buffer, its first places
constexpr UINT kInstances = 355629;
const char kProbeVs[] = R"(
struct VI { float3 a : TEXCOORD0; float3 b : TEXCOORD1; int c : TEXCOORD2; float2 d : TEXCOORD3; float4 e : TEXCOORD4; float f : TEXCOORD5; float3 g : TEXCOORD6; int h : TEXCOORD7; };
float4 main(VI v, uint iid : SV_InstanceID) : SV_Position {
  float s = v.a.x + v.b.y + (float)v.c + v.d.x + v.e.w + v.f + v.g.z + (float)v.h + (float)(iid & 1u) * 1e-30;
  return float4(s * 1e-30, 0.0, 0.5, 1.0);
})";

double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// DCS's mix in one load (2026-12-16, 0947: 230 billboard VBs among 2,900 others of 513-768 bytes, 16 threads, no draw and
// no Flush by the render thread from the load's start to its end), then a load that makes few. beforeHook: others of the
// class made before the places are prepared and released during the load (a mission started from the menus).
struct Mix {
  const char* name;
  int others, beforeHook;
  bool must;  // else only reported
  bool fullSecond = false;  // the second load is another mission as large as the first, not a restart with few creates
  bool refill = false;      // ... with the places filled up in the menus before it
};
void RunMix(const Mix& m) {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) return;
  ResetForTests();
  char why[192] = "";
  if (Bind(SystemQuery(), why, sizeof(why)) != 0) {
    Check(false, "vbpin hw mix: NVAPI's address queries bound");
    Rel(c), Rel(dev);
    return;
  }
  g_bound = 1;
  const std::vector<uint8_t> bytes(768, 7);
  auto make = [&](uint32_t r, bool tree) {
    const bool ib = !tree && (r & 1), def = !tree && (r & 2);
    UINT size = tree ? 720u : 516u + (r >> 8) % 64 * 4;
    if (!tree && size == 720) size = 724;  // an immutable VB of 720 bytes would count as a billboard VB
    const D3D11_BUFFER_DESC d{size, def ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE,
                              UINT(ib ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_VERTEX_BUFFER), 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA s{bytes.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    dev->CreateBuffer(&d, &s, &b);
    return b;
  };
  uint64_t rng = 20261216;
  auto next = [&] { return static_cast<uint32_t>((rng = rng * 6364136223846793005ull + 1442695040888963407ull) >> 32); };
  std::vector<ID3D11Buffer*> old(m.beforeHook), made;
  for (auto*& b : old) b = make(next(), false);
  g_mode = 1;
  InstallOn(dev);
  g_prepareWant = true;
  RenderWork(c);
  // one load: the creates in a mixed order from 16 threads; every 10th other buffer released again at once
  auto load = [&](int trees, int others) {
    std::vector<uint32_t> order(trees + others);
    for (size_t i = 0; i < order.size(); ++i) order[i] = next() << 1 | uint32_t(i < size_t(trees));
    for (size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[next() % i]);
    std::vector<ID3D11Buffer*> got(order.size());
    std::atomic<size_t> at{0};
    std::vector<std::thread> th;
    for (int t = 0; t < 16; ++t)
      th.emplace_back([&] {
        for (size_t i; (i = at.fetch_add(1)) < order.size();) {
          got[i] = make(order[i] >> 1, order[i] & 1);
          if (!(order[i] & 1) && i % 10 == 0) Rel(got[i]);
        }
      });
    std::thread freeing([&] {  // the buffers from before the hook, spread over the load
      for (size_t i = 0; i < old.size(); ++i) {
        Rel(old[i]);
        if (i % 16 == 0) Sleep(1);
      }
    });
    for (auto& t : th) t.join();
    freeing.join();
    old.clear();
    made.insert(made.end(), got.begin(), got.end());
  };
  NoteMissionEvent(2);
  load(230, m.others);
  RenderWork(c);  // the first draw after the load
  const Totals one = ReadTotals();
  for (size_t i = 0; i < made.size(); i += 2) Rel(made[i]);  // the mission ends: half of it goes, the next load is short
  c->Flush();
  g_flown = true;
  NoteMissionEvent(1);
  g_stopWaited = g_stopNo.load();  // as after the three seconds
  if (m.refill) g_prepareWant = true, RenderWork(c);
  NoteMissionEvent(2);
  const int trees2 = m.fullSecond ? 230 : 6;
  load(trees2, m.fullSecond ? m.others : 30);
  RenderWork(c);
  const Totals two = Diff(ReadTotals(), one);
  printf("     vbpin hw mix: %s: %d places in %.1f ms (%d made, %d parked); load 1: %llu of %llu fast; load 2: %llu of %llu fast\n", m.name,
         g_prepared.fast, g_prepared.ms, g_prepared.made, g_prepared.parked, static_cast<unsigned long long>(one.fast),
         static_cast<unsigned long long>(one.seen), static_cast<unsigned long long>(two.fast), static_cast<unsigned long long>(two.seen));
  if (m.must)
    Check(one.seen == 230 && one.fast == 230 && two.seen == uint64_t(trees2) && two.fast == two.seen && CoversNow(),
          "vbpin hw mix: every billboard VB of both loads on a fast address");
  Uninstall();
  for (auto*& b : made) Rel(b);
  ResetForTests();
  Rel(c), Rel(dev);
}

void Run() {
  const char* e = getenv("QV_VBPIN_HW");
  if (!e || atoi(e) == 0) {
    printf("     (vbpin: set QV_VBPIN_HW=1 for the GPU criterion)\n");
    return;
  }
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) {
    Check(false, "vbpin hw: a hardware device (QV_VBPIN_HW=1)");
    return;
  }
  {
    IDXGIDevice* dx = nullptr;
    IDXGIAdapter* ad = nullptr;
    DXGI_ADAPTER_DESC d{};
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && dx &&
        SUCCEEDED(dx->GetAdapter(&ad)) && ad)
      ad->GetDesc(&d);
    Rel(ad), Rel(dx);
    printf("     vbpin hw: adapter %ls [%04X]\n", d.Description, d.VendorId);
    Check(d.VendorId == 0x10DE, "vbpin hw: an NVIDIA adapter (the address probe is NVAPI's)");
  }
  ResetForTests();
  char why[192] = "";
  const int bind = Bind(SystemQuery(), why, sizeof(why));
  printf("     vbpin hw: %s\n", why);
  Check(bind == 0, "vbpin hw: NVAPI's address queries bound");
  if (bind != 0 || !chainfast::LoadCompiler()) {
    Rel(c), Rel(dev);
    return;
  }
  g_bound = 1;
  // the probe pipeline (k1ppin's VSPin, empty scissor, no pixel shader)
  ID3DBlob* vsb = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11InputLayout* il = nullptr;
  if (FAILED(chainfast::g_compile(kProbeVs, strlen(kProbeVs), "vbpin_probe", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, nullptr)) ||
      !vsb || FAILED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs))) {
    Check(false, "vbpin hw: probe VS compiled");
    Rel(vsb), Rel(c), Rel(dev);
    return;
  }
  const D3D11_INPUT_ELEMENT_DESC el[8] = {
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 2, DXGI_FORMAT_R32_SINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 6, DXGI_FORMAT_R32G32B32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 7, DXGI_FORMAT_R32_SINT, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  dev->CreateInputLayout(el, 8, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il);
  Rel(vsb);
  const uint32_t idx[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
  ID3D11Buffer* ib = nullptr;
  {
    std::vector<uint8_t> places(kIbBytes, 0);  // the same indices once per place
    for (int k = 0; k < kIbs; ++k) memcpy(&places[k * kIbStep], idx, sizeof(idx));
    D3D11_BUFFER_DESC d{UINT(places.size()), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA s{places.data(), 0, 0};
    dev->CreateBuffer(&d, &s, &ib);
  }
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE, rd.ScissorEnable = TRUE;
  ID3D11RasterizerState* rs = nullptr;
  dev->CreateRasterizerState(&rd, &rs);

  // 128 VBs: 64 stock (hook out), 64 pinned (hook in); each with its own bytes
  std::vector<std::vector<uint8_t>> data(2 * kVbs, std::vector<uint8_t>(720));
  for (int i = 0; i < 2 * kVbs; ++i)
    for (int k = 0; k < 10; ++k) {
      float f[18];
      for (int j = 0; j < 18; ++j) f[j] = 0.001f * float((i * 131 + k * 17 + j * 7) % 997);
      memcpy(&data[i][k * 72], f, 72);
    }
  std::vector<ID3D11Buffer*> vbs(2 * kVbs, nullptr);
  auto make = [&](int i) {
    D3D11_BUFFER_DESC d{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA s{data[i].data(), 0, 0};
    dev->CreateBuffer(&d, &s, &vbs[i]);
  };
  for (int i = 0; i < kVbs; ++i) make(i);
  void** const vt = *reinterpret_cast<void***>(dev);
  void* const d3d11Entry = vt[kSlotCreateBuffer];
  // the pin as in DCS: places prepared on this thread (it owns the immediate context), the VBs made on another, checked here
  g_mode = 1;
  InstallOn(dev);
  g_prepareWant = true;
  RenderWork(c);
  printf("     vbpin hw: %d fast places, %d parked, %.2f ms, first query %.3f ms\n", g_prepared.fast, g_prepared.parked, g_prepared.ms, g_prepared.firstMs);
  std::thread([&] {
    for (int i = kVbs; i < 2 * kVbs; ++i) make(i);
  }).join();
  RenderWork(c);
  const Totals tot = ReadTotals();
  Uninstall();
  Check(ParkedNow() == 0 && PendingNow() == 0, "vbpin hw: every reference given back at Uninstall");
  Check(vt[kSlotCreateBuffer] == d3d11Entry, "vbpin hw: d3d11's CreateBuffer entry back after the test");
  printf("     vbpin hw: %s\n", LoadLine(tot, 1, CoversNow(), false).c_str());
  Check(tot.seen == kVbs && tot.fast == kVbs, "vbpin hw: every VB created through the hook on a fast address");
  int made = 0;
  for (ID3D11Buffer* b : vbs) made += b != nullptr;
  if (made != 2 * kVbs || !il || !ib || !rs) {
    Check(false, "vbpin hw: 128 VBs, layout, IB, rasterizer state created");
    for (ID3D11Buffer*& b : vbs) Rel(b);
    Rel(il), Rel(ib), Rel(rs), Rel(vs), Rel(c), Rel(dev);
    return;
  }
  // address classes (NVAPI, after the fact)
  std::vector<int> vaCls(2 * kVbs);
  std::vector<uint64_t> vas(2 * kVbs);
  for (int i = 0; i < 2 * kVbs; ++i) {
    nvva::Handle h = nullptr;
    uint64_t a = 0;
    vaCls[i] = g_getHandle(dev, vbs[i], &h) == 0 && h && g_getVa(dev, h, &a) == 0 ? ClassOfVa(a, 720) : kFail;
    vas[i] = a;
  }
  {
    nvva::Handle h = nullptr;
    uint64_t a = 0;
    if (g_getHandle(dev, ib, &h) != 0 || !h || g_getVa(dev, h, &a) != 0) a = 0;
    printf("     vbpin hw: index data at va %llx, %d places of %u bytes\n", static_cast<unsigned long long>(a), kIbs, kIbStep);
    Check(a != 0 && a % kIbStep + 72 <= kIbStep, "vbpin hw: the index data of each place inside one 1 KB block");
  }
  // bytes
  size_t diff = 0;
  {
    D3D11_BUFFER_DESC sd{720, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    ID3D11Buffer* st = nullptr;
    dev->CreateBuffer(&sd, nullptr, &st);
    for (int i = 0; st && i < 2 * kVbs; ++i) {
      c->CopyResource(st, vbs[i]);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
        diff += 720;
        continue;
      }
      for (int k = 0; k < 720; ++k) diff += static_cast<const uint8_t*>(m.pData)[k] != data[i][k];
      c->Unmap(st, 0);
    }
    if (!st) diff = ~size_t(0);
    Rel(st);
  }
  Check(diff == 0, "vbpin hw: 0 bytes differ over the 128 VBs (stock and pinned, read back)");

  // timing: one round = for each place of the index data kWarm + kReps passes over all 128 VBs, each draw between two timestamps
  ID3D11Query* dj = nullptr;
  std::vector<ID3D11Query*> ts(4 * kVbs, nullptr);
  {
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &dj);
    q.Query = D3D11_QUERY_TIMESTAMP;
    for (ID3D11Query*& t : ts) dev->CreateQuery(&q, &t);
  }
  auto timeWith = [&](UINT ibOffset) {
    std::vector<std::vector<double>> ms(2 * kVbs);
    const D3D11_VIEWPORT vp{0, 0, 624, 616, 0, 1};
    const D3D11_RECT sc{0, 0, 0, 0};
    for (int rep = 0; rep < kWarm + kReps; ++rep) {
      c->Begin(dj);
      for (int i = 0; i < 2 * kVbs; ++i) {
        c->IASetInputLayout(il);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const UINT stride = 72, off = 0;
        c->IASetVertexBuffers(0, 1, &vbs[i], &stride, &off);
        c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, ibOffset);
        c->VSSetShader(vs, nullptr, 0);
        c->PSSetShader(nullptr, nullptr, 0);
        c->RSSetState(rs);
        c->RSSetViewports(1, &vp);
        c->RSSetScissorRects(1, &sc);
        c->OMSetRenderTargets(0, nullptr, nullptr);
        c->End(ts[2 * i]);
        c->DrawIndexedInstanced(18, kInstances, 0, 0, 0);
        c->End(ts[2 * i + 1]);
      }
      c->End(dj);
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
      while (c->GetData(dj, &d, sizeof(d), 0) == S_FALSE) Sleep(0);
      if (d.Disjoint || rep < kWarm) continue;
      for (int i = 0; i < 2 * kVbs; ++i) {
        UINT64 a = 0, b = 0;
        while (c->GetData(ts[2 * i], &a, sizeof(a), 0) == S_FALSE) Sleep(0);
        while (c->GetData(ts[2 * i + 1], &b, sizeof(b), 0) == S_FALSE) Sleep(0);
        ms[i].push_back(double(b - a) * 1e3 / double(d.Frequency));
      }
    }
    std::vector<double> med(2 * kVbs, 0.0);
    for (int i = 0; i < 2 * kVbs; ++i) med[i] = Median(ms[i]);
    return med;
  };
  auto round = [&](std::vector<double>& best, std::vector<double>& first) {
    best = first = timeWith(0);
    for (int k = 1; k < kIbs; ++k) {
      const std::vector<double> m = timeWith(k * kIbStep);
      for (int i = 0; i < 2 * kVbs; ++i) best[i] = (std::min)(best[i], m[i]);
    }
  };
  // the timed class: split at the midpoint of the 10th and 90th percentile (one outlier must not move it)
  auto classes = [&](const std::vector<double>& med, std::vector<int>& cls, double* fastMed, double* slowMed, double* split = nullptr) {
    std::vector<double> o = med;
    std::sort(o.begin(), o.end());
    const double mid = 0.5 * (o[o.size() / 10] + o[o.size() - 1 - o.size() / 10]);
    if (split) *split = mid;
    cls.assign(med.size(), kSlow);
    std::vector<double> f, s;
    for (size_t i = 0; i < med.size(); ++i) {
      cls[i] = med[i] <= mid ? kFast : kSlow;
      (cls[i] == kFast ? f : s).push_back(med[i]);
    }
    *fastMed = Median(f), *slowMed = Median(s);
  };
  std::vector<double> med0, med1, one0, one1;  // best of the places, the first place alone
  round(med0, one0);
  {  // allocator churn (k1ppin's round 2): 4,000 buffers of 64 B - 256 KB, every other one kept during the next round
    std::vector<ID3D11Buffer*> keep;
    uint64_t rng = 4711;
    for (int k = 0; k < 4000; ++k) {
      rng = rng * 6364136223846793005ull + 1442695040888963407ull;
      D3D11_BUFFER_DESC d{};
      d.ByteWidth = 64u << ((rng >> 33) % 13);
      d.Usage = (k % 3) ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
      d.BindFlags = (k % 2) ? D3D11_BIND_VERTEX_BUFFER : D3D11_BIND_SHADER_RESOURCE;
      std::vector<uint8_t> z(d.ByteWidth, 0);
      D3D11_SUBRESOURCE_DATA sd{z.data(), 0, 0};
      ID3D11Buffer* b = nullptr;
      if (SUCCEEDED(dev->CreateBuffer(&d, &sd, &b)) && b) {
        if (k & 1) keep.push_back(b);
        else b->Release();
      }
    }
    round(med1, one1);
    for (ID3D11Buffer*& b : keep) Rel(b);
  }
  std::vector<int> cls0, cls1;
  double f0 = 0, s0 = 0, f1 = 0, s1 = 0, split = 0;
  classes(med0, cls0, &f0, &s0, &split);
  classes(med1, cls1, &f1, &s1);
  // stock lottery (the first 64), agreement (all 128), pinned fast (the last 64), both rounds
  std::vector<double> sf, ss;
  int agree = 0, pinnedFast0 = 0, pinnedFast1 = 0, stable = 0, stockFast0 = 0, stockFast1 = 0, stockOne = 0, pinnedOne = 0;
  int good = 0, goodAgain = 0, slowVa = 0, slowVaFast0 = 0, slowVaFast1 = 0;
  for (int i = 0; i < 2 * kVbs; ++i) {
    if (i < kVbs) (cls0[i] == kFast ? sf : ss).push_back(med0[i]);
    agree += vaCls[i] == cls0[i];
    stable += cls0[i] == cls1[i];
    (i < kVbs ? stockFast0 : pinnedFast0) += cls0[i] == kFast;
    (i < kVbs ? stockFast1 : pinnedFast1) += cls1[i] == kFast;
    (i < kVbs ? stockOne : pinnedOne) += one0[i] <= split;
    if (vaCls[i] == kSlow) ++slowVa, slowVaFast0 += cls0[i] == kFast, slowVaFast1 += cls1[i] == kFast;
    if (vaCls[i] == kFast && one0[i] <= split && good < kVbs) ++good, goodAgain += one1[i] <= split;
  }
  for (int i = 0; i < 2 * kVbs; ++i)
    printf("     vbpin hw: %s%02d va %llx (%s) timed %.3f / %.3f ms, first place %.3f / %.3f\n", i < kVbs ? "stock " : "pinned", i % kVbs,
           static_cast<unsigned long long>(vas[i]), vaCls[i] == kFast ? "fast" : vaCls[i] == kSlow ? "slow" : "fail", med0[i],
           med1[i], one0[i], one1[i]);
  const double gap = (!sf.empty() && !ss.empty()) ? Median(ss) - Median(sf) : 0.0;
  printf("     vbpin hw: stock fast %zu slow %zu, median fast %.3f slow %.3f ms (gap %.3f); round 0 classes fast %.3f "
         "slow %.3f, after churn fast %.3f slow %.3f; address = timed %d/128; pinned timed fast %d/64, after churn "
         "%d/64; same class after churn %d/128; checks %.3f ms for 64 VBs\n",
         sf.size(), ss.size(), Median(sf), Median(ss), gap, f0, s0, f1, s1, agree, pinnedFast0, pinnedFast1, stable,
         tot.checkMs);
  printf("     vbpin hw: best of %d index places: pinned fast %d / %d, stock fast %d / %d of 64; first place alone: pinned %d, stock "
         "%d; slow address timed fast %d / %d of %d; fast with the first place, again fast %d of %d\n",
         kIbs, pinnedFast0, pinnedFast1, stockFast0, stockFast1, pinnedOne, stockOne, slowVaFast0, slowVaFast1, slowVa, goodAgain, good);
  Check(!sf.empty() && !ss.empty() && gap >= 0.2,
        "vbpin hw: (1) the stock VBs show the lottery: slow - fast probe median >= 0.2 ms");
  Check(agree * 100 >= 95 * 2 * kVbs, "vbpin hw: (2) the address class agrees with the timed class in >= 95 %");
  Check(pinnedFast0 * 100 >= 95 * kVbs && pinnedFast1 * 100 >= 95 * kVbs,
        "vbpin hw: (3) >= 95 % of the pinned VBs timed fast, before and after allocator churn");
  Check(stockFast0 * 100 <= 75 * kVbs && stockFast1 * 100 <= 75 * kVbs,
        "vbpin hw: (6) control: at most 75 % of the stock VBs timed fast the same way (else (3) proves nothing)");
  Check(slowVa >= 8 && slowVaFast0 * 100 <= 5 * slowVa && slowVaFast1 * 100 <= 5 * slowVa,
        "vbpin hw: (6) control: at most 5 % of the VBs on a slow address timed fast the same way");
  Check(good == kVbs && goodAgain * 100 >= 95 * kVbs, "vbpin hw: (7) control: 64 VBs fast with the first place timed fast with it again in >= 95 %");
  Check(stable * 100 >= 95 * 2 * kVbs, "vbpin hw: classes stable over the churn in >= 95 %");
  Rel(dj);
  for (ID3D11Query*& t : ts) Rel(t);
  for (ID3D11Buffer*& b : vbs) Rel(b);
  Rel(il), Rel(ib), Rel(rs), Rel(vs), Rel(c), Rel(dev);
  ResetForTests();
  RunMix({"DCS's mix (230 + 2,900, 16 threads)", 2900, 0, true});
  RunMix({"twice the others (230 + 5,800)", 5800, 0, true});
  RunMix({"more than prepared (230 + 12,000)", 12000, 0, false});
  RunMix({"DCS's mix, 300 others from before the pin released meanwhile", 2900, 300, false});
  RunMix({"300 from before, then a second full mission", 2900, 300, false, true});
  RunMix({"1,000 from before, then a second full mission", 2900, 1000, false, true});
  RunMix({"1,000 from before, refilled in the menus, a second full mission", 2900, 1000, true, true, true});
  RunMix({"none from before, a second full mission, not refilled", 2900, 0, true, true});
}

}  // namespace vbpinhw
