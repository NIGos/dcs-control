// Billboard VB pinned at creation on the GPU (QV_VBPIN_HW=1; NVIDIA adapter, default adapter): the k1ppin bench's
// criterion (backlog-20261208-0157 row 9) repeated with the payload's own code (vb_pin.h: the real NVAPI address
// queries, the real hook in d3d11's device table).
//   Stock: 64 IMMUTABLE 720-byte VBs created back to back with the hook out (as DCS gets them today).
//   Pinned: 64 more through the hook, mode 1.
// Every VB is timed with the k1ppin probe VS (the 8 billboard attributes fetched, empty scissor; k1ppin: it classifies
// like DCS's speedtree G-buffer shader 64 of 64) at the periphery's instance count (355,629 x 18 indices), median of
// kReps after kWarm, interleaved; then again after allocator churn (4,000 buffers created, half kept).
// PASS when (1) the stock set shows the lottery: slow - fast timed median >= 0.2 ms with both classes present (if
// every stock VB is fast the lottery is absent on this adapter: reported, (1) fails), (2) the address class agrees with
// the timed class in >= 95 % of the 128 VBs, (3) >= 95 % of the pinned VBs are timed fast, in both rounds, and every
// pinned VB was pinned (no fallback), (4) 0 bytes differ (all 128 read back), (5) no leak: in flight 0, extra live 0,
// every freed candidate held by nobody. Prints the medians, the per-VB probe time and the hook's totals.
#pragma once

namespace vbpinhw {
using namespace vbpin;

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

constexpr int kVbs = 64, kWarm = 5, kReps = 25;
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
    D3D11_BUFFER_DESC d{72, D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA s{idx, 0, 0};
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
  InstallOn(dev);
  g_mode = 1;
  for (int i = kVbs; i < 2 * kVbs; ++i) make(i);
  const Totals tot = ReadTotals();
  // information: the same with every loser freed at once (does the driver hand a freed slot out again first?)
  {
    g_parkOn = false;
    const Totals a = ReadTotals();
    std::vector<ID3D11Buffer*> extra(kVbs, nullptr);
    for (int i = 0; i < kVbs; ++i) {
      D3D11_BUFFER_DESC d{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
      D3D11_SUBRESOURCE_DATA s{data[i].data(), 0, 0};
      dev->CreateBuffer(&d, &s, &extra[i]);
    }
    const Totals b = Diff(ReadTotals(), a);
    uint64_t fb = 0;
    for (int i = 1; i < kOutcomes; ++i) fb += b.fallback[i];
    printf("     vbpin hw: losers freed at once (information): %llu of %d pinned, %llu fallback, %llu candidates\n",
           static_cast<unsigned long long>(b.pinned), kVbs, static_cast<unsigned long long>(fb),
           static_cast<unsigned long long>(b.created));
    for (ID3D11Buffer*& x : extra) Rel(x);
    g_parkOn = true;
  }
  g_mode = 0;
  Uninstall();
  Check(ParkedNow() == 0, "vbpin hw: the parked candidates released at Uninstall");
  Check(vt[kSlotCreateBuffer] == d3d11Entry, "vbpin hw: d3d11's CreateBuffer entry back after the test");
  printf("     vbpin hw: %s\n", LoadLine(tot, 1, CoversNow(), false).c_str());
  Check(tot.seen == kVbs && tot.pinned == kVbs, "vbpin hw: every VB created through the hook pinned (no fallback)");
  Check(g_inFlight.load() == 0 && ExtraLive(tot) == 0 && tot.releasedLive == 0,
        "vbpin hw: no leak (in flight 0, extra live 0, every freed candidate held by nobody)");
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

  // timing: one round = kWarm + kReps passes over all 128 VBs, each draw between two timestamps
  ID3D11Query* dj = nullptr;
  std::vector<ID3D11Query*> ts(4 * kVbs, nullptr);
  {
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &dj);
    q.Query = D3D11_QUERY_TIMESTAMP;
    for (ID3D11Query*& t : ts) dev->CreateQuery(&q, &t);
  }
  auto round = [&](std::vector<double>& med) {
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
        c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 0);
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
    med.assign(2 * kVbs, 0.0);
    for (int i = 0; i < 2 * kVbs; ++i) med[i] = Median(ms[i]);
  };
  // the timed class: split at the midpoint of the fastest and slowest median
  auto classes = [&](const std::vector<double>& med, std::vector<int>& cls, double* fastMed, double* slowMed) {
    const double lo = *std::min_element(med.begin(), med.end()), hi = *std::max_element(med.begin(), med.end());
    const double mid = 0.5 * (lo + hi);
    cls.assign(med.size(), kSlow);
    std::vector<double> f, s;
    for (size_t i = 0; i < med.size(); ++i) {
      cls[i] = med[i] <= mid ? kFast : kSlow;
      (cls[i] == kFast ? f : s).push_back(med[i]);
    }
    *fastMed = Median(f), *slowMed = Median(s);
  };
  std::vector<double> med0, med1;
  round(med0);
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
    round(med1);
    for (ID3D11Buffer*& b : keep) Rel(b);
  }
  std::vector<int> cls0, cls1;
  double f0 = 0, s0 = 0, f1 = 0, s1 = 0;
  classes(med0, cls0, &f0, &s0);
  classes(med1, cls1, &f1, &s1);
  // stock lottery (the first 64), agreement (all 128), pinned fast (the last 64), both rounds
  std::vector<double> sf, ss;
  int agree = 0, pinnedFast0 = 0, pinnedFast1 = 0, stable = 0;
  for (int i = 0; i < 2 * kVbs; ++i) {
    if (i < kVbs) (cls0[i] == kFast ? sf : ss).push_back(med0[i]);
    agree += vaCls[i] == cls0[i];
    stable += cls0[i] == cls1[i];
    if (i >= kVbs) pinnedFast0 += cls0[i] == kFast, pinnedFast1 += cls1[i] == kFast;
  }
  for (int i = 0; i < 2 * kVbs; ++i)
    printf("     vbpin hw: %s%02d va %llx (%s) timed %.3f / %.3f ms\n", i < kVbs ? "stock " : "pinned", i % kVbs,
           static_cast<unsigned long long>(vas[i]), vaCls[i] == kFast ? "fast" : vaCls[i] == kSlow ? "slow" : "fail", med0[i],
           med1[i]);
  const double gap = (!sf.empty() && !ss.empty()) ? Median(ss) - Median(sf) : 0.0;
  printf("     vbpin hw: stock fast %zu slow %zu, median fast %.3f slow %.3f ms (gap %.3f); round 0 classes fast %.3f "
         "slow %.3f, after churn fast %.3f slow %.3f; address = timed %d/128; pinned timed fast %d/64, after churn "
         "%d/64; same class after churn %d/128; probe %.3f ms for 64 VBs, max %.1f us per VB\n",
         sf.size(), ss.size(), Median(sf), Median(ss), gap, f0, s0, f1, s1, agree, pinnedFast0, pinnedFast1, stable,
         tot.probeMs, tot.maxUs);
  Check(!sf.empty() && !ss.empty() && gap >= 0.2,
        "vbpin hw: (1) the stock VBs show the lottery: slow - fast probe median >= 0.2 ms");
  Check(agree * 100 >= 95 * 2 * kVbs, "vbpin hw: (2) the address class agrees with the timed class in >= 95 %");
  Check(pinnedFast0 * 100 >= 95 * kVbs && pinnedFast1 * 100 >= 95 * kVbs,
        "vbpin hw: (3) >= 95 % of the pinned VBs timed fast, before and after allocator churn");
  Check(stable * 100 >= 95 * 2 * kVbs, "vbpin hw: classes stable over the churn in >= 95 %");
  Rel(dj);
  for (ID3D11Query*& t : ts) Rel(t);
  for (ID3D11Buffer*& b : vbs) Rel(b);
  Rel(il), Rel(ib), Rel(rs), Rel(vs), Rel(c), Rel(dev);
  ResetForTests();
}

}  // namespace vbpinhw
