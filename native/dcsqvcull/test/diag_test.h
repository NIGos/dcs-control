// Field instruments of the Fable audit ([Diag] keys; diag_kit.h, terrain_items.h, terrain_phases.h, main/diag.inc):
// the pass classifier on the 2026-11-18 GPU map's pass kinds, the cadence grid, the black box's CPU and GPU accounting
// (synthetic TSC; WARP timestamps), its line, the frame marks' TSV, B1's empty count and verdict, G6's sample read on a
// synthetic terrain object, the fold and its lines, and on the installed DCS: every byte and vtable the two terrain
// instruments rely on, their install / uninstall on the inspected image, and that none of their addresses is in the
// zone check or the decoder-adjacent functions. QV_DIAG_ONLY=1: only these. QV_BBOX_PERF=1: the black box's own cost
// per frame (synthetic pass sequence; a timing run: quiet lock, no DCS).
#pragma once

namespace diagtest {

// A fake pass object: vtable pointer (its [-1] points at zeros: no RTTI), the inline name's length at +8, the name at
// +0x10 (pass constructor layout, pass_kind.h).
struct FakePass {
  void** vt;
  uint64_t len;
  char name[40];
};
uint8_t g_zeros[64] = {};
void* g_fakeVt[4] = {g_zeros, nullptr, nullptr, nullptr};
FakePass MakePass(const char* n) {
  FakePass p{};
  p.vt = &g_fakeVt[1];
  p.len = strlen(n);
  memcpy(p.name, n, p.len);
  return p;
}

void Classifier() {
  struct Row {
    const char* rtti;
    const char* inl;
    int want;
  };
  using namespace dpass;
  const Row rows[] = {
      {"GBufferPassData", "", kGBuffer},
      {"PassData:DLSSPass", "", kDlss},
      {"CascadeShadowPassData", "", kCascade},
      {"SimplePassData:SimpleFlatShadowPass", "", kFlat},
      {"TerrainModule", "", kTerrain},
      {"SSAOPassData", "", kForward},
      {"PassData:WaterWaveMaskPass", "", kForward},
      {"SimplePassData:TransparentCockpitPass", "", kTransparent},
      {"SimplePassData:TransparentPass", "", kTransparent},
      {"LightsPrePassData", "", kForward},
      {"LightingPassData", "", kForward},
      {"SimplePassData:TransparentDecalPass", "", kTransparent},
      {"HeightMapPassData", "", kTerrain},
      {"SSLRPassData", "", kForward},
      {"ResolverPassData", "", kPost},
      {"SeaPassData", "", kForward},
      {"TerrainShadowPassData", "", kTerrain},
      {"PassData:SSSPass", "", kPost},
      {"SimplePassData:AuxColorPass3", "", kPost},
      {"ToneMappingModule", "", kPost},
      {"PassData:DepthResolverPass", "", kPost},
      {"HotAirModule", "", kTransparent},
      {"RefractionPassData", "", kForward},
      {"GeneratorPassData", "", kTerrain},
      {"SimplePassData:LightMapPass", "", kForward},
      {"SimplePassData:OverlayLDRPass", "", kPost},
      {"?1??addCopyWithResolveForHMDPass", "", kPost},
      {"RiversPassData", "", kForward},
      {"SunGlarePassData", "", kPost},
      {"ReflectionPassData", "", kForward},
      {"SkyPassData", "", kForward},
      {"PassData:OverlayHDRPass", "", kPost},
      {"GBufferLightingPassData", "", kForward},
      {"", "DepthPass", kGBuffer},
      {"", "", kOther},
      {"SomethingNew", "", kOther},
  };
  int bad = 0;
  for (const Row& r : rows)
    if (Classify(r.rtti, r.inl) != r.want) {
      ++bad;
      printf("  classify %s / %s -> %s, want %s\n", r.rtti, r.inl, kNames[Classify(r.rtti, r.inl)], kNames[r.want]);
    }
  Check(bad == 0, "diag: pass classifier puts the 33 pass kinds of the 2026-11-18 GPU map in their buckets");
}

void Cadence() {
  std::vector<float> ms;
  for (int i = 0; i < 70; ++i) ms.push_back(11.11f + (i % 3) * 0.3f);
  for (int i = 0; i < 25; ++i) ms.push_back(22.2f);
  for (int i = 0; i < 5; ++i) ms.push_back(16.0f);  // 1.44 periods: off the grid
  const diagkit::Cadence c = diagkit::CadenceOf(ms);
  Check(c.hz == 90 && std::fabs(c.pct[1] - 70) < 0.01 && std::fabs(c.pct[2] - 25) < 0.01 && std::fabs(c.pct[0] - 5) < 0.01,
        "diag: cadence: 70 % at one 90 Hz period, 25 % at two, 5 % off the grid");
  std::vector<float> m72(100, 13.9f);
  Check(diagkit::CadenceOf(m72).hz == 72 && diagkit::CadenceOf(m72).pct[1] > 99,
        "diag: cadence: a 72 Hz stream is found on the 72 Hz grid");
  const std::vector<float> m60(100, 16.67f);
  Check(diagkit::CadenceOf(m60).hz == 120 && diagkit::CadenceOf(m60, 90).hz == 90 && diagkit::CadenceOf(m60, 90).pct[0] > 99,
        "diag: cadence: 60 fps with the headset known to run at 90 Hz is off its grid, not 120 Hz / 2");
  Check(diagkit::CadenceOf({}).hz == 0, "diag: cadence: no frames, no rate");
}

void Rings() {
  static diagkit::Spsc<int, 4> r;
  int ok = 0;
  for (int i = 0; i < 6; ++i) ok += r.Push(i);
  int v = -1, n = 0, first = -1;
  while (r.Pop(&v)) first = n++ ? first : v;
  Check(ok == 4 && n == 4 && first == 0 && r.dropped.load() == 2,
        "diag: ring keeps the first 4, counts 2 dropped, never blocks the producer");
}

// The black box's CPU accounting on a synthetic TSC: frame interval, per-bucket time, passes, the tail to the next frame.
void BoxCpu() {
  bbox::FrameRec r;
  while (bbox::g_frames.Pop(&r)) {
  }
  bbox::g_on = true;
  dpass::g_cur = dpass::kOutside;
  bbox::OnFrame(1000, 1);
  bbox::OnTransition(dpass::kOutside, dpass::kGBuffer, 1100);
  dpass::g_cur = dpass::kGBuffer;
  bbox::OnTransition(dpass::kGBuffer, dpass::kCascade, 1500);
  dpass::g_cur = dpass::kCascade;
  bbox::OnTransition(dpass::kCascade, dpass::kOutside, 1700);
  dpass::g_cur = dpass::kOutside;
  bbox::OnTransition(dpass::kOutside, dpass::kXr, 1800);
  dpass::g_cur = dpass::kXr;
  bbox::OnFrame(2000, 2);  // the tail (200) is the xr bucket's
  bbox::g_on = false;
  bbox::OnFrame(3000, 3);  // off: the open frame is dropped
  const bool got = bbox::g_frames.Pop(&r);
  bbox::FrameRec extra;
  const bool more = bbox::g_frames.Pop(&extra);
  Check(got && !more && r.frame == 1 && r.dur == 1000 && r.cpu[dpass::kOutside] == 200 &&
            r.cpu[dpass::kGBuffer] == 400 && r.cpu[dpass::kCascade] == 200 && r.cpu[dpass::kXr] == 200 && r.passes == 1,
        "diag: black box: per-bucket ticks of a synthetic frame (outside 200, gbuffer 400, cascades 200, xr tail 200), "
        "one pass group, interval 1000; nothing pushed once off");
  dpass::g_cur = dpass::kOutside;

  bbox::Window w;
  bbox::FrameRec a;
  a.dur = 11'000'000;  // 11 ms at 1 GHz
  a.cpu[dpass::kGBuffer] = 4'000'000;
  a.cpu[dpass::kOutside] = 7'000'000;
  a.cyc = 10'000'000;
  a.self = 5'000;
  a.passes = 3;
  for (int i = 0; i < 9; ++i) bbox::AddFrame(w, a, 1e9);
  a.dur = 22'200'000;
  bbox::AddFrame(w, a, 1e9);
  bbox::GpuRec g;
  g.freq = 1'000'000;
  g.ticks[dpass::kGBuffer] = 6'000;
  g.ticks[dpass::kDlss] = 5'000;
  bbox::AddGpu(w, g);
  w.sec = 0.12;
  const std::string line = bbox::FormatLine(w);
  Check(line.rfind("blackbox: sec=0.1 frames=10 fps=83.3 ft_p50=11.00 ft_p95=22.20 rt_busy=10.00 cad_hz=90 "
                   "cad=90/10/0/0/0 | rt outside=7.000 gbuffer=4.000 ",
                   0) == 0 &&
            line.find(" passes=4.000 | gpu n=1 outside=0.000 gbuffer=6.000 ") != std::string::npos &&
            line.find(" dlss=5.000 other=0.000 xr=0.000 sum=11.000 | self_us=5.00 drop=0") != std::string::npos,
        "diag: black box line: frames, fps, frame-time quantiles, render-thread busy, cadence, per-bucket render-thread "
        "and GPU ms per frame, self cost");
  printf("  %s\n", line.c_str());
}

// GPU stamps on WARP: queries made on the worker, a sampled frame opened at a frame boundary, a stamp per bucket change,
// read back without waiting, the queries released when the stamps are no longer wanted.
void BoxGpuWarp() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    QvSkip("diag: black box GPU stamps: no WARP device\n");
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 512;
  td.MipLevels = td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  dev->CreateTexture2D(&td, nullptr, &tex);
  dev->CreateRenderTargetView(tex, nullptr, &rtv);
  bbox::FrameRec fr;
  while (bbox::g_frames.Pop(&fr)) {
  }
  bbox::GpuRec gr;
  while (bbox::g_gpu.Pop(&gr)) {
  }
  bbox::g_dev = dev;
  bbox::g_ctx = ctx;
  bbox::g_createOnRt = false;
  const uint64_t tog0 = bbox::g_gpuToggled.load(), left0 = bbox::g_gpuToggleLeft.load();
  const bool made = bbox::CreateQueries(-1);
  bbox::g_gpuEvery = 1;
  bbox::g_gpuWant = true;
  bbox::g_on = true;
  dpass::g_cur = dpass::kOutside;
  const float c[4] = {0.2f, 0.3f, 0.4f, 1};
  uint64_t t = 1000;
  int read = 0;
  bbox::GpuRec last;
  for (uint64_t f = 1; f <= 40 && read < 3; ++f) {
    bbox::OnFrame(t, f);
    bbox::OnTransition(dpass::kOutside, dpass::kGBuffer, t += 10);
    dpass::g_cur = dpass::kGBuffer;
    for (int k = 0; k < 20; ++k) ctx->ClearRenderTargetView(rtv, c);
    bbox::OnTransition(dpass::kGBuffer, dpass::kPost, t += 10);
    dpass::g_cur = dpass::kPost;
    ctx->ClearRenderTargetView(rtv, c);
    bbox::OnTransition(dpass::kPost, dpass::kOutside, t += 10);
    dpass::g_cur = dpass::kOutside;
    if (f % 2) ctx->Flush();  // even frames: the next poll follows recorded work (its GetData toggles the table)
    Sleep(5);
    while (bbox::g_gpu.Pop(&gr)) ++read, last = gr;
    t += 100;
  }
  bbox::g_gpuWant = false;
  bbox::g_on = false;
  const uint64_t togPolls = bbox::g_gpuToggled.load() - tog0;
  bbox::OnFrame(t, 1000);  // off: the render thread releases the queries
  uint64_t sum = 0;
  for (uint64_t v : last.ticks) sum += v;
  Check(made && read >= 1 && last.freq > 0 && last.stamps == 5 && sum > 0 && bbox::g_gpuReleased.load() &&
            !bbox::g_gpuReady.load() && bbox::g_slots[0].dj == nullptr,
        "diag: black box GPU stamps (WARP): sampled frames read back without waiting (5 stamps: frame start, gbuffer, "
        "post, outside, next frame's start), ticks attributed, queries released by the render thread once off");
  printf("     (polls that toggled the table %llu, left toggled %llu)\n", static_cast<unsigned long long>(togPolls),
         static_cast<unsigned long long>(bbox::g_gpuToggleLeft.load() - left0));
  Check(bbox::g_gpuToggleLeft.load() == left0, "diag: black box GPU stamps (WARP): every poll that toggled the context "
                                               "table put it back (gtogleft 0)");
  bbox::g_dev = nullptr;
  bbox::g_ctx = nullptr;
  bbox::g_gpuEvery = 16;
  while (bbox::g_frames.Pop(&fr)) {
  }
  rtv->Release();
  tex->Release();
  ctx->Release();
  dev->Release();

  uint64_t out[dpass::kBuckets] = {};
  const uint64_t ts[] = {100, 150, 400, 410, 405};
  const uint8_t b[] = {dpass::kGBuffer, dpass::kCascade, dpass::kGBuffer, dpass::kPost, dpass::kOutside};
  bbox::Attribute(ts, b, 5, out);
  Check(out[dpass::kGBuffer] == 60 && out[dpass::kCascade] == 250 && out[dpass::kPost] == 0,
        "diag: GPU attribution: stamp i's bucket owns [t_i, t_i+1); a backwards pair counts nothing");
}

// Review 3: the black box reads its stamps with GetData (DONOTFLUSH) on DCS's immediate context. On WARP that is a
// d3d11 table toggle point all the same: the first GetData after recorded work writes the "after flush" variants into
// 24 entries (a Flush right after changes nothing more; the next clear writes the normal ones back). The poll puts the
// table back at once (RepairToggle: a getter and a private 16-byte upload): the table equals the copy again.
void BoxToggle() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    QvSkip("diag: black box table toggle: no WARP device\n");
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 256;
  td.MipLevels = td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  dev->CreateTexture2D(&td, nullptr, &tex);
  dev->CreateRenderTargetView(tex, nullptr, &rtv);
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP, 0};
  ID3D11Query* q = nullptr;
  dev->CreateQuery(&qd, &q);
  D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  ID3D11Buffer* tiny = nullptr;
  dev->CreateBuffer(&bd, nullptr, &tiny);
  void** const vt = *reinterpret_cast<void***>(ctx);
  const int n = bbox::TableCount();
  const float c[4] = {0.1f, 0.2f, 0.3f, 1};
  ID3D11DeviceContext* const saveCtx = bbox::g_ctx;
  ID3D11Buffer* const saveTiny = bbox::g_tiny;
  bbox::g_ctx = ctx;
  bbox::g_tiny = tiny;
  const uint64_t tog0 = bbox::g_gpuToggled.load(), left0 = bbox::g_gpuToggleLeft.load();
  int toggledByGetData = 0, repaired = 0, flushAfter = 0, clearAfterRepair = 0;
  UINT64 ts = 0;
  // Up to 24 rounds for 6 toggles: on WARP a round whose recorded work already finished does not toggle (timing: 5 of 6
  // once, 2026-12-12), so the check counts toggles, not rounds.
  int rounds = 0;
  for (; rounds < 24 && toggledByGetData < 6; ++rounds) {
    ctx->ClearRenderTargetView(rtv, c);  // the table normal, work recorded
    for (int k = 0; k < 20; ++k) ctx->ClearRenderTargetView(rtv, c);
    ctx->End(q);
    void* before[bbox::kTableMax];
    for (int i = 0; i < n; ++i) before[i] = vt[i];
    ctx->GetData(q, &ts, sizeof(ts), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (!bbox::TableChanged(vt, before, n)) continue;
    ++toggledByGetData;
    if (bbox::RepairToggle(before, n)) ++repaired;
    ctx->Flush();  // the table is normal again: d3d11 toggles here as at any Flush
    flushAfter += bbox::TableChanged(vt, before, n) ? 1 : 0;
    ctx->ClearRenderTargetView(rtv, c);  // back to normal
    void* norm[bbox::kTableMax];
    for (int i = 0; i < n; ++i) norm[i] = vt[i];
    ctx->ClearRenderTargetView(rtv, c);
    clearAfterRepair += bbox::TableChanged(vt, norm, n) ? 1 : 0;
  }
  printf("     (GetData DONOTFLUSH toggled the table in %d of %d rounds; repaired %d; a Flush after the repair toggled %d)\n",
         toggledByGetData, rounds, repaired, flushAfter);
  Check(toggledByGetData == 6, "diag: black box (review 3 finding): GetData DONOTFLUSH after recorded work toggles "
                               "d3d11's context table on WARP");
  Check(repaired == toggledByGetData && clearAfterRepair == 0 && bbox::g_gpuToggled.load() - tog0 == 6 &&
            bbox::g_gpuToggleLeft.load() == left0,
        "diag: black box: each toggle is put back at once (getter + private upload): the table equals the copy taken "
        "before the read-back, counted as gtog, gtogleft 0");
  bbox::g_ctx = saveCtx;
  bbox::g_tiny = saveTiny;
  tiny->Release();
  q->Release();
  rtv->Release();
  tex->Release();
  ctx->Release();
  dev->Release();
}

// dpass on fake pass objects: render thread latched, frame boundary when perfgov's counter moved, nesting, the inline
// name classifier, the pass cache, xr only on the render thread.
void PassStack() {
  FakePass gb = MakePass("DepthPass"), other = MakePass("Whatever");
  dpass::g_rt = 0;
  dpass::g_sp = 0;
  dpass::g_cur = dpass::kOutside;
  const uint64_t seq0 = dpass::g_frameSeq;
  perfgov::g_frames.fetch_add(1);
  dpass::OnBoundary(&other, true, 0);
  const bool latched = dpass::g_rt.load() == GetCurrentThreadId() && dpass::g_frameSeq == seq0 + 1;
  const int c1 = dpass::g_cur;
  dpass::OnBoundary(&gb, true, 1);
  const int c2 = dpass::g_cur;
  dpass::OnBoundary(&gb, false, 1);
  const int c3 = dpass::g_cur;
  dpass::OnBoundary(&other, false, 0);
  const int c4 = dpass::g_cur;
  dpass::OnBoundary(&other, true, 0);  // same frame counter: no new frame
  dpass::OnBoundary(&other, false, 0);
  const uint64_t classified = dpass::g_classified;
  dpass::OnBoundary(&gb, true, 0);
  dpass::OnBoundary(&gb, false, 0);
  dpass::g_users = dpass::kUserBox;
  dpass::OnXr(true, GetCurrentThreadId());
  const int x1 = dpass::g_cur;
  dpass::OnXr(false, GetCurrentThreadId());
  const int x2 = dpass::g_cur;
  dpass::OnXr(true, GetCurrentThreadId() + 1);  // another thread: ignored
  const int x3 = dpass::g_cur;
  dpass::g_users = 0;
  Check(latched && c1 == dpass::kOther && c2 == dpass::kGBuffer && c3 == dpass::kOther && c4 == dpass::kOutside &&
            dpass::g_frameSeq == seq0 + 1 && dpass::g_classified == classified && x1 == dpass::kXr &&
            x2 == dpass::kOutside && x3 == dpass::kOutside,
        "diag: pass stack: render thread latched at a top-level start, one frame per counter move, innermost pass owns "
        "the time, cached classification, xr bucket from the render thread only");
  dpass::g_rt = 0;
}

// 2026-12-14 (flights 20261214-0750 / -0841): the classification cache is keyed by kind (vtable + inline name), not by
// address: objects of one kind share one classification, bytes past the name's length do not matter, and an address
// reused by another kind gets that kind's bucket at once.
void KindCache() {
  const uint64_t c0 = dpass::g_classified;
  FakePass a = MakePass("TransparentKC1"), b = MakePass("TransparentKC1");
  b.name[20] = 'x';  // past the length: not part of the key
  const int ba = dpass::BucketOf(&a), bb = dpass::BucketOf(&b);
  const uint64_t c1 = dpass::g_classified;
  FakePass r = MakePass("DLSSPassKC");  // the same object later reused as another kind
  const int r1 = dpass::BucketOf(&r);
  r = MakePass("GBufferKC");
  const int r2 = dpass::BucketOf(&r);
  r = MakePass("DLSSPassKC");
  const int r3 = dpass::BucketOf(&r);
  const uint64_t c2 = dpass::g_classified;
  FakePass longName{};  // length over 32: no inline name, keyed by the vtable alone
  longName.vt = &g_fakeVt[1];
  longName.len = 99;
  memcpy(longName.name, "GBufferIgnored", 14);
  const int l1 = dpass::BucketOf(&longName);
  uint64_t w[4] = {~0ull, ~0ull, ~0ull, ~0ull};
  dpass::MaskName(9, w);
  Check(ba == dpass::kTransparent && bb == ba && c1 == c0 + 1 && r1 == dpass::kDlss && r2 == dpass::kGBuffer &&
            r3 == dpass::kDlss && c2 == c0 + 3 && l1 == dpass::kOther && w[0] == ~0ull &&
            w[1] == 0xffull && w[2] == 0 && w[3] == 0,
        "diag: pass cache keyed by kind: one classification per kind, bytes past the name ignored, a reused address "
        "takes its new kind's bucket, no inline name above 32 bytes");
}

void Marks() {
  fmark::Mark m{123456789, 42, 7, 8, 3, 2, 1, true, true};
  Check(fmark::TsvHeader() == "qpc\ttsc\tframe\tquad\trun\tcycle\tarm\tcounted\tblock\n" &&
            fmark::TsvRow(m) == "123456789\t42\t7\t8\t3\t2\t1\t1\t1\n",
        "diag: frame marks TSV header and row");
  // Render-thread side without a listener: ETW writes are free when no session listens; the ring gets the marks.
  fmark::Mark x;
  while (fmark::g_ring.Pop(&x)) {
  }
  const bool reg = fmarkp::Register();
  fmark::g_mode = 2;
  fmark::g_prevArm = -1;
  fmark::OnFrame(1000, 5);
  fmark::OnFrame(2000, 6);
  fmark::g_mode = 0;
  fmark::OnFrame(3000, 7);
  int n = 0;
  bool block0 = false, block1 = true;
  while (fmark::g_ring.Pop(&x)) {
    if (n == 0) block0 = x.block;
    if (n == 1) block1 = x.block;
    ++n;
  }
  if (reg) fmarkp::Unregister();
  // Without a frame-block run the arm is -1: no block change after the first mark (g_prevArm starts at -1).
  Check(reg && n == 2 && !block0 && !block1, "diag: frame marks: provider registers, one mark per frame while on, none "
                                             "while off; arm -1 without an A/B run, no block events");
}

// ---------------------------------------------------------------------------
// B1
// ---------------------------------------------------------------------------
void ItemsPure() {
  using namespace titem;
  // Frame: item 1 (gbuffer view 2, inst) two draws 0 and 5; item 2 (same) one draw 0; item 3 (cascades, inst) one
  // draw 7.
  const uint32_t meta[] = {PackMeta(0, 2, 1, 1), PackMeta(0, 2, 1, 1), PackMeta(0, 2, 1, 2), PackMeta(1, 0, 1, 3)};
  const uint32_t inst[] = {0, 5, 0, 7};
  Acc a;
  CountEmpty(meta, inst, 4, a);
  const Cell& g = a.c[0][2][1];
  const Cell& s = a.c[1][0][1];
  Check(g.drawnItems == 2 && g.emptyItems == 1 && g.draws == 3 && g.emptyDraws == 2 && s.drawnItems == 1 &&
            s.emptyItems == 0,
        "diag: terrain items: an item is empty when all its indirect draws had 0 instances; draws and items counted per "
        "pass and view");
  // Verdict at 1 GHz with a 20-tick timer floor: G-buffer items 2.02 us raw (2.0 net), focus loops 1.8 + 1.7 ms per frame.
  Acc v;
  v.frames = v.timedFrames = 100;
  v.c[0][0][0].timedItems = v.c[0][0][0].items = 1000;
  v.c[0][0][0].ticks = 1000 * 2020;
  v.c[0][2][1].timedItems = v.c[0][2][1].items = 1000;
  v.c[0][2][1].ticks = 1000 * 2020;
  v.v[0][2].calls = v.v[0][2].timedCalls = 100;
  v.v[0][2].ticks = 100 * 1'800'000ull;
  v.v[0][3].calls = v.v[0][3].timedCalls = 100;
  v.v[0][3].ticks = 100 * 1'700'000ull;
  const Verdict r = Decide(v, 1e9, 20);
  Check(std::fabs(r.gbItemUs - 2.0) < 1e-9 && r.recorderGo && std::fabs(r.focusMs - 3.5) < 1e-9 && r.twinReopen,
        "diag: B1 verdict: G-buffer item 2.0 us (floor off) >= 1.6 -> recorder GO; focus loops 3.5 ms >= 3.0 -> FocusTwin "
        "reopens");
  v.c[0][0][0].ticks = v.c[0][2][1].ticks = 1000 * 1500;
  v.v[0][3].ticks = 0;
  const Verdict r2 = Decide(v, 1e9, 20);
  Check(!r2.recorderGo && !r2.twinReopen, "diag: B1 verdict: 1.48 us and 1.8 ms -> both NO-GO");
  uint64_t h[kBins] = {};
  h[3] = 50, h[7] = 40, h[31] = 10;
  Check(HistQ(h, 0.5) == 1.0 && HistQ(h, 0.9) == 2.0 && HistQ(h, 0.95) == 8.0, "diag: item histogram quantiles");
  for (int k = 0; k < kBins; ++k) v.c[0][2][1].hist[k] = h[k];
  v.c[0][2][1].drawnItems = 10, v.c[0][2][1].emptyItems = 4, v.c[0][2][1].draws = 12, v.c[0][2][1].emptyDraws = 6;
  v.sampledFrames = 12, v.readFrames = 11;
  const std::vector<std::string> lines = FormatLines(v, 10.0, 1e9, 20);
  bool viewLine = false;
  for (const std::string& l : lines)
    viewLine |= l.rfind("terrain items view: group=gbuffer view=2(focus-L) calls=1.00 loop_ms=1.800 loop_net_ms=1.800 "
                        "patch_n=0.0 ", 0) == 0 &&
                l.find(" inst_n=10.0 inst_us=1.500 inst_us_net=1.480 inst_p50=1.00 inst_p90=2.00 inst_ms=0.015 "
                       "inst_drawn=10 inst_empty_items_pct=40.0 inst_draws=12 inst_empty_draws_pct=50.0") !=
                    std::string::npos;
  Check(lines.size() == 4 && lines[0].rfind("terrain items: sec=10.0 frames=100 timed=100 sampled=12 read=11 ", 0) == 0 &&
            viewLine && lines.back().find("gbuffer recorder NO-GO") != std::string::npos,
        "diag: terrain items lines: header, one line per view with items, the B1 verdict");
  for (const std::string& l : lines) printf("  %s\n", l.c_str());

  // Review 3: the focus loop net of the instrument's per-item work. 1000 more items per frame in focus-R at 1 us of
  // overhead each take 1.0 ms off: raw 3.5 ms (REOPEN before) -> 2.5 ms net -> stays closed.
  v.c[0][0][0].ticks = v.c[0][2][1].ticks = 1000 * 2020;
  v.v[0][3].ticks = 100 * 1'700'000ull;
  v.c[0][3][0].timedItems = v.c[0][3][0].items = 100 * 990;
  const Verdict r3 = Decide(v, 1e9, 20, 1000);
  Check(std::fabs(r3.focusRawMs - 3.5) < 1e-9 && std::fabs(r3.focusItems - 1000) < 1e-9 &&
            std::fabs(r3.focusMs - 2.5) < 1e-9 && !r3.twinReopen && Decide(v, 1e9, 20, 0).twinReopen,
        "diag: B1 verdict: the focus loop is judged net of the per-item overhead (3.5 ms raw, 1000 items x 1 us -> 2.5 ms "
        "net, stays closed; with no overhead it would reopen)");
  const std::vector<std::string> l3 = FormatLines(v, 10.0, 1e9, 20, 1000);
  Check(l3[0].find(" item_ovh_ns=1000.0") != std::string::npos &&
            l3.back().find("focus_loop_ms=3.500 focus_items=1000.0 focus_loop_net_ms=2.500 -> FocusTwin stays closed") !=
                std::string::npos,
        "diag: terrain items lines: item overhead in the header, raw and net focus loop in the verdict");
  const double ovh = ItemOverheadTicks(3e9);
  printf("     (item overhead measured here: %.1f ticks)\n", ovh);
  Check(ovh >= 0 && ovh < 3000, "diag: B1 item overhead calibration gives a small non-negative figure");
}

// Review 3: the view is the depth texture's identity, learnt from a clean four-view frame. A frame that skips a view
// (periphery R missing) keeps focus L / R as views 2 / 3 (the old first-seen ordinal made them 1 / 2: focus L counted
// as periphery R and only focus R in the focus pair, so the FocusTwin verdict could flip); MFD sensor views (F1) are
// "other" and never relearn; a resize relearns.
void ItemsViewMap() {
  using namespace titem;
  int t[10];
  const void* pL = &t[0];
  const void* pR = &t[1];
  const void* fL = &t[2];
  const void* fR = &t[3];
  const void* sensor = &t[4];
  ViewMap m;
  const void* f1[4] = {pL, pR, fL, fR};
  const uint32_t w1[4] = {476, 476, 1176, 1176};
  const bool before = m.Lookup(fL) == 4;
  const bool learnt = m.Learn(f1, w1, 4);
  // skipped view: pL, fL, fR seen; not a learning frame
  const void* f2[3] = {pL, fL, fR};
  const uint32_t w2[3] = {476, 1176, 1176};
  const bool noLearn3 = !m.Learn(f2, w2, 3);
  const bool skipOk = m.Lookup(pL) == 0 && m.Lookup(fL) == 2 && m.Lookup(fR) == 3;
  // a sensor view first (F1): five targets, no relearn, the sensor is other
  const void* f3[5] = {sensor, pL, pR, fL, fR};
  const uint32_t w3[5] = {512, 476, 476, 1176, 1176};
  const bool noLearn5 = !m.Learn(f3, w3, 5);
  const bool sensorOk = m.Lookup(sensor) == 4 && m.Lookup(pR) == 1 && m.learns == 1;
  // the learnt pairs exchanged (a frame cut between its views): refused, however often, once many frames agreed
  bool again = true;
  for (int i = 0; i < 40; ++i) again = m.Learn(f1, w1, 4) && m.learns == 1 && again;
  const uint64_t quad0 = g_quadFrame.load();
  const void* f4[4] = {fL, fR, pL, pR};
  const uint32_t w4[4] = {1176, 1176, 476, 476};
  bool noShape = true;
  for (int i = 0; i < 200; ++i) ++g_quadFrame, noShape = !m.Learn(f4, w4, 4) && noShape;
  noShape = noShape && m.Lookup(fL) == 2 && m.learns == 1;
  // resize: four new textures relearn
  const void* f5[4] = {&t[5], &t[6], &t[7], &t[8]};
  const uint32_t w5[4] = {500, 500, 1200, 1200};
  const bool relearn = m.Learn(f5, w5, 4) && m.learns == 2 && m.Lookup(&t[7]) == 2 && m.Lookup(fL) == 4;
  Check(before && learnt && noLearn3 && skipOk && noLearn5 && sensorOk && again && noShape && relearn,
        "diag: B1 views by depth texture identity: a skipped periphery view leaves focus L / R as views 2 / 3; a sensor "
        "view is other and does not relearn; the pairs exchanged are refused; a resize relearns");

  // Eyes of different widths (eye_layouts.h; GitHub #78: 1826 / 1700 and 1960 / 1824): the two widths of each pair are in
  // the same ratio. Learnt with small and large focus views; the shapes of other frames stay refused.
  int bad = 0, n = 0;
  auto learn = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    ViewMap q;
    const uint32_t w[4] = {a, b, c, d};
    return q.Learn(f1, w, 4) && q.Lookup(pL) == 0 && q.Lookup(pR) == 1 && q.Lookup(fL) == 2 && q.Lookup(fR) == 3;
  };
  for (const eyelay::Layout& y : eyelay::kLayouts)
    for (const double section : {0.35, 0.5, 0.7, 0.9})
      for (const double scale : {1.0, 0.667, 0.5}) {  // DLSS render sizes: rounded once more
        uint32_t w[4];
        eyelay::Widths(y, section, 520, 1.12 * 520 / section, w);
        for (uint32_t& x : w) x = static_cast<uint32_t>(x * scale + 0.5);
        if (!learn(w[0], w[1], w[2], w[3])) {
          if (!bad++) printf("     layout %s: %u %u %u %u not learnt\n", y.name, w[0], w[1], w[2], w[3]);
        }
        ++n;
      }
  Check(!bad && learn(1826, 1700, 1960, 1824), "diag: B1 views by depth texture identity: eyes of different widths are learnt");

  // A focus view narrower than the periphery (Pimax Play's Performance: 1452 against 1628). One such frame proves nothing (a
  // wide one cut between its views, or stereo with two sensor pages behind the eyes, looks the same): learnt from the same
  // order in many Quad Views frames running.
  const auto narrow = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d, int frames, bool quad, ViewMap& q) {
    const uint32_t w[4] = {a, b, c, d};
    for (int i = 0; i < frames; ++i) {
      if (quad) ++g_quadFrame;
      if (q.Learn(f1, w, 4)) return i + 1;
    }
    return 0;
  };
  ViewMap q1, q2, q3, q4, q5, q6, q7;
  const int at = narrow(1628, 1628, 1452, 1452, 200, true, q1);
  const bool roles = q1.Lookup(pL) == 0 && q1.Lookup(pR) == 1 && q1.Lookup(fL) == 2 && q1.Lookup(fR) == 3;
  const bool uneven = narrow(1960, 1824, 1826, 1700, 200, true, q2) > 0 && q2.Lookup(fR) == 3;
  const bool refused = !narrow(900, 900, 900, 900, 200, true, q3) && !narrow(1628, 1628, 1452, 1000, 200, true, q3) && !q3.learnt;
  const bool stereo = !narrow(2000, 2000, 512, 512, 200, false, q4) && !q4.learnt;  // no Quad Views frame was culled
  // An ordinary flight: a few frames cut between their views before the first whole one.
  const uint32_t whole[4] = {476, 476, 1176, 1176};
  const void* cut[4] = {fL, fR, pL, pR};
  const uint32_t wc[4] = {1176, 1176, 476, 476};
  bool few = true;
  for (int i = 0; i < 5; ++i) ++g_quadFrame, few = !q5.Learn(cut, wc, 4) && few;
  few = few && q5.Learn(f1, whole, 4) && q5.Lookup(fL) == 2 && q5.learns == 1;
  // The narrow one, learnt: a frame cut between its views (the wide shape) teaches nothing either.
  const uint32_t wn[4] = {1452, 1452, 1628, 1628};
  narrow(1628, 1628, 1452, 1452, 200, true, q6);
  const bool kept = q6.learnt && !q6.Learn(cut, wn, 4) && q6.Lookup(pL) == 0 && q6.Lookup(fL) == 2 && q6.learns == 1;
  // One cut frame before the narrow one is learnt: taken for a wide one, the pairs the wrong way round, until as many
  // frames in the right order, also with another cut one between them. A later one changes nothing.
  narrow(1628, 1628, 1452, 1452, 10, true, q7);
  const bool wrong = q7.Learn(cut, wn, 4) && !narrow(1628, 1628, 1452, 1452, 10, true, q7) && q7.Learn(cut, wn, 4) && q7.Lookup(pL) == 2;
  const int back = narrow(1628, 1628, 1452, 1452, 200, true, q7);
  const bool righted = back > 10 && !q7.Learn(cut, wn, 4) && q7.Lookup(pL) == 0 && q7.Lookup(fR) == 3 && q7.learns == 2;
  // The same with a cut frame now and then, many in all: they never make the wrong order final. Nor do they turn a wide one round.
  ViewMap q8, q9;
  bool stays = q9.Learn(f1, whole, 4);
  q8.Learn(cut, wn, 4);
  for (int i = 0; i < 50; ++i) {
    narrow(1628, 1628, 1452, 1452, 9, true, q8);
    ++g_quadFrame, q8.Learn(cut, wn, 4);
    for (int k = 0; k < 9; ++k) ++g_quadFrame, stays = !q9.Learn(cut, wc, 4) && stays;
    ++g_quadFrame, stays = q9.Learn(f1, whole, 4) && stays;
  }
  const bool contested = narrow(1628, 1628, 1452, 1452, 200, true, q8) > 0 && q8.Lookup(pL) == 0 && q8.Lookup(fR) == 3;
  stays = stays && q9.learns == 1 && q9.Lookup(pL) == 0 && q9.Lookup(fR) == 3;
  g_quadFrame = quad0;
  Check(contested && stays, "diag: B1 views by depth texture identity: cut frames now and then, many in all, make no wrong order final and turn no right one round");
  Check(at > 10 && roles && uneven && refused && stereo && few && kept,
        "diag: B1 views by depth texture identity: focus views narrower than the periphery are learnt after some Quad Views "
        "frames in the same order; four equal widths and stereo are not, and a frame cut between its views changes nothing");
  Check(wrong && righted, "diag: B1 views by depth texture identity: pairs learnt from one cut frame are put right by the frames after it");
  Check(!learn(1826, 1960, 1700, 1824) && !learn(1960, 1824, 1826, 1700) && !learn(1826, 512, 1960, 1824) &&
            !learn(1826, 1700, 1824, 1960) && !learn(1700, 1700, 1960, 1824) && !learn(1826, 1700, 1960, 1960) &&
            !learn(1700, 1824, 1960, 512) && !learn(0, 0, 0, 0),
        "diag: B1 views by depth texture identity: views in another order, a sensor view in a skipped view's place and "
        "pairs of different shapes are refused");

  // The same on the render path (WARP): depth targets bound, ViewOfDsv per render call, NewFrame learns.
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    QvSkip("diag: B1 views on WARP: no WARP device\n");
    return;
  }
  ID3D11Texture2D* tex[5] = {};
  ID3D11DepthStencilView* dsv[5] = {};
  const UINT wd[5] = {476, 476, 1176, 1176, 512};
  for (int i = 0; i < 5; ++i) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = wd[i];
    td.Height = wd[i];
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_D32_FLOAT;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    dev->CreateTexture2D(&td, nullptr, &tex[i]);
    dev->CreateDepthStencilView(tex[i], nullptr, &dsv[i]);
  }
  ID3D11DeviceContext* const saveCtx = g_ctx;
  const int saveEvery = g_emptyEvery.load();
  g_ctx = ctx;
  g_emptyEvery = 0;
  g_map = ViewMap{};
  g_nf = 0;
  auto view = [&](int i) {
    ctx->OMSetRenderTargets(0, nullptr, dsv[i]);
    return ViewOfDsv();
  };
  int got[3][5] = {};
  NewFrame(1);
  for (int i = 0; i < 4; ++i) got[0][i] = view(i);  // not learnt yet: other
  NewFrame(2);                                         // learns
  got[1][0] = view(0), got[1][1] = view(2), got[1][2] = view(3);  // periphery R skipped
  NewFrame(3);
  got[2][0] = view(4), got[2][1] = view(0), got[2][2] = view(1), got[2][3] = view(2), got[2][4] = view(3);
  NewFrame(4);
  ctx->OMSetRenderTargets(0, nullptr, nullptr);
  const bool none = ViewOfDsv() == 4;
  Check(got[0][0] == 4 && got[0][3] == 4 && got[1][0] == 0 && got[1][1] == 2 && got[1][2] == 3 && got[2][0] == 4 &&
            got[2][1] == 0 && got[2][2] == 1 && got[2][3] == 2 && got[2][4] == 3 && none && g_map.learns == 1,
        "diag: B1 views on the render path (WARP): first frame other, then learnt; a skipped view and a sensor view do not "
        "shift the focus views; no depth bound is other");
  g_ctx = saveCtx;
  g_emptyEvery = saveEvery;
  g_map = ViewMap{};
  g_nf = 0;
  g_frame = ~0ull;
  g_acc = Acc{};
  for (int i = 0; i < 5; ++i) dsv[i]->Release(), tex[i]->Release();
  ctx->Release();
  dev->Release();
}

// The instance count that the hook of DCS's indirect draw copies. The places, counts and buckets are 21 draws of a cascade as DCS drew them
// (recording of flight 20261216-2105, 2.9.33; the place is the D3D call's, in bytes). DCS hands its own draw function the same place in
// 4-byte words.
uint64_t __fastcall NoDraw(void*, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t) { return 77; }
void ItemsArgsPlace() {
  using namespace titem;
  struct D {
    uint32_t place, count, bucket;
  };
  const D draws[] = {
      {2784, 1, 139}, {5152, 0, 209}, {5280, 1, 219}, {5408, 1, 219}, {5600, 0, 227}, {8736, 11, 327}, {10848, 6,
      393}, {64800, 0, 2085}, {146144, 1, 4821}, {147040, 0, 4849}, {155680, 0, 5117}, {157920, 0, 5189}, {188608,
      2, 6148}, {188736, 0, 6152}, {188800, 4, 6154}, {191232, 0, 6230}, {606720, 7, 19304}, {610304, 0, 19416},
      {610624, 0, 19426}, {611264, 0, 19446}, {616960, 0, 19624}};
  constexpr UINT n = static_cast<UINT>(std::size(draws));
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    QvSkip("diag: terrain items, the place of the arguments: no WARP device\n");
    return;
  }
  std::vector<uint32_t> a((1u << 20) / 4);
  for (const D& d : draws) a[d.place / 4] = 36, a[d.place / 4 + 1] = d.count, a[d.place / 4 + 7] = d.bucket;
  D3D11_BUFFER_DESC bd{1u << 20, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
  const D3D11_SUBRESOURCE_DATA init{a.data(), 0, 0};
  struct Obj {  // DCS's argument object: the buffer at +0x20
    uint8_t pad[0x20] = {};
    ID3D11Buffer* b = nullptr;
  } obj;
  dev->CreateBuffer(&bd, &init, &obj.b);
  bd = {n * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  ID3D11Buffer* back = nullptr;
  dev->CreateBuffer(&bd, nullptr, &back);
  ID3D11Device* const wasDev = g_dev;
  ID3D11DeviceContext* const wasCtx = g_ctx;
  const DrawFn wasDraw = g_indOrig;
  const DWORD wasRt = dpass::g_rt.load();
  g_dev = dev, g_ctx = ctx, g_indOrig = &NoDraw, dpass::g_rt = GetCurrentThreadId();
  const bool made = MakeBuffers();
  g_curMeta.clear();
  g_sampled = g_inItem = true, g_itemCls = 1, g_on = true;
  bool through = true;
  uint32_t ok = 0, filled = 0;
  size_t kept = 0;
  if (made && obj.b && back) {
    for (const D& d : draws) through = IndHook(nullptr, 1, 2, 3, reinterpret_cast<uint64_t>(&obj), d.place / 4, 4, 5) == 77 && through;
    kept = g_curMeta.size();
    IndHook(nullptr, 1, 2, 3, reinterpret_cast<uint64_t>(&obj), (1u << 20) / 4, 4, 5);  // past the end
    const D3D11_BOX box{0, 0, 0, n * 4, 1, 1};
    ctx->CopySubresourceRegion(back, 0, 0, 0, 0, g_gather, 0, &box);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(ctx->Map(back, 0, D3D11_MAP_READ, 0, &m))) {
      for (UINT i = 0; i < n; ++i) ok += static_cast<const uint32_t*>(m.pData)[i] == draws[i].count, filled += draws[i].count != 0;
      ctx->Unmap(back, 0);
    }
  }
  Check(through && kept == n && ok == n && filled && filled < n,
        "diag: terrain items: the count read is the one DCS's draw uses (DCS gives the place in 4-byte words)");
  Check(g_curMeta.size() == kept, "diag: terrain items: arguments past the buffer's end are not counted");
  g_on = g_sampled = g_inItem = false, g_itemCls = 0;
  ReleaseBuffers();
  g_dev = wasDev, g_ctx = wasCtx, g_indOrig = wasDraw, dpass::g_rt = wasRt, g_acc = Acc{};
  if (back) back->Release();
  if (obj.b) obj.b->Release();
  ctx->Release();
  dev->Release();
}

// ---------------------------------------------------------------------------
// G6
// ---------------------------------------------------------------------------
void PutD(uint8_t* t, uint32_t off, double v) { memcpy(t + off, &v, 8); }

void PhasesPure() {
  using namespace tphase;
  std::vector<uint8_t> obj(0x2000, 0);
  uint8_t* t = obj.data();
  struct Layer {
    void* vt;
  } layers[3] = {{g_fakeVt + 1}, {g_fakeVt + 1}, {g_fakeVt + 1}};
  void* lp[3] = {&layers[0], &layers[1], &layers[2]};
  void* b = lp;
  void* e = lp + 3;
  memcpy(t + kLayerBegin, &b, 8);
  memcpy(t + kLayerEnd, &e, 8);
  const int64_t inl = INT64_MIN | 3;
  memcpy(t + kPerLayerFlags, &inl, 8);
  const double v1[kPhases] = {0.0035, 0.0002, 0.0012, 0.0001, 0.0003, 0.0004, 0.0005, 0.0006};
  for (int k = 0; k < kPhases; ++k) PutD(t, kOff[k], v1[k]);
  PutD(t, kPerLayer + 0, 0.0005);
  PutD(t, kPerLayer + 8, 0.0004);
  PutD(t, kPerLayer + 16, 0.0003);
  Sample s1, s2;
  const bool r1 = ReadSampleRaw(t, &s1);
  // Second call: A skipped (unchanged bits), G left as a start time (1234 s: never turned into a duration), layer 2 not run.
  PutD(t, kOff[0], 0.0040);
  PutD(t, kOff[7], 1234.5);
  PutD(t, kOff[2], 0.0013);
  PutD(t, kPerLayer + 0, 0.0006);
  PutD(t, kPerLayer + 8, 0.0004 + 1e-9);
  const bool r2 = ReadSampleRaw(t, &s2);
  Acc a;
  Sample none;
  Fold(a, s1, none, false);
  Fold(a, s2, s1, true);
  Check(r1 && r2 && s1.layers == 3 && s1.layerVt[0] == g_fakeVt + 1 && std::fabs(s1.layer[1] - 0.0004) < 1e-12,
        "diag: terrain phases: fields, layer vector and the inline per-layer array read from a synthetic terrain object");
  Check(a.calls == 2 && a.n[0] == 2 && std::fabs(a.ms[0] - 7.5) < 1e-9 && a.n[1] == 1 && a.n[2] == 2 && a.n[7] == 1 &&
            std::fabs(a.maxMs[0] - 4.0) < 1e-9 && a.ln[0] == 2 && a.ln[1] == 2 && a.ln[2] == 1,
        "diag: terrain phases fold: a phase counts when its field changed and holds 0..10 s (skipped, stale and start-time "
        "values left out)");
  // rest: call 1 = 3.5 - (0.2+1.2+0.1+0.3+0.4+0.5+0.6) = 0.2; call 2 = 4.0 - (1.3+0.1... only fresh: B 1.3) = 2.7
  Check(a.restN == 2 && std::fabs(a.restMs - (0.2 + 2.7)) < 1e-6, "diag: terrain phases: rest = total minus the phases "
                                                                    "that ran");
  const std::vector<std::string> l = FormatLines(a, 10.0, {"LayerA", "Layer B", ""});
  Check(l.size() == 2 && l[0].rfind("terrain phases: sec=10.0 calls=2 per_sec=0.2 total=3.750(2) "
                                     "A_setup=0.200(1) B_layers50=1.250(2) ",
                                     0) == 0 &&
            l[0].find(" rest=1.450 | max total=4.000 ") != std::string::npos &&
            l[1] == "terrain phases B: 0:LayerA=0.550(2) 1:Layer_B=0.400(2) 2:?=0.300(1)",
        "diag: terrain phases lines");
  for (const std::string& x : l) printf("  %s\n", x.c_str());
  // A heap array (inline flag clear) and an unreadable object.
  double heap[3] = {0.001, 0.002, 0.003};
  void* hp = heap;
  memcpy(t + kPerLayer, &hp, 8);
  const int64_t notInline = 3;
  memcpy(t + kPerLayerFlags, &notInline, 8);
  Sample s3;
  const bool r3 = ReadSampleRaw(t, &s3);
  Sample s4;
  const bool r4 = ReadSampleRaw(reinterpret_cast<const uint8_t*>(16), &s4);
  Check(r3 && s3.layers == 3 && s3.layer[2] == 0.003 && !r4,
        "diag: terrain phases: heap per-layer array followed; an unreadable object is a read failure, not a crash");
}

// ---------------------------------------------------------------------------
// The installed DCS: bytes, vtables, install / uninstall on the inspected image, forbidden ranges
// ---------------------------------------------------------------------------
// S7c: every slot B1 and G6 hook is found by the resolver; none lies in, or calls into, the terrain zone check (the
// generator's zone_guard refused it otherwise; forbid.h refuses it at run time). Here: the resolved functions on the
// installed build against the zone's code (the hard ranges of the analysed builds and the decoder-adjacent functions).
void Forbidden() {
  struct R {
    uint32_t a, b;
  };
  const R bad[] = {{0x6e050, 0x72f80}, {0x61050, 0x613a3}, {0x61d50, 0x620e6}, {0x62586, 0x626a2}, {0x5f475, 0x5f4cd}};
  namespace rg = resolve::gen;
  int hits = 0, n = 0;
  for (uint16_t d : {rg::ETG_terrRender, rg::ETG_metaMaterialRender, rg::ETG_instancerRender, rg::ETG_terrainUpdate,
                     rg::ETG_terrainUpdateBody, rg::ETG_terrainUpdateTail}) {
    const uint32_t b = rg::kDeps[d].hint, e = b + rg::kDeps[d].sig.len;
    ++n;
    for (const R& r : bad) hits += b < r.b && r.a < e;
  }
  Check(n == 6 && hits == 0, "diag: no function B1 or G6 hooks or hashes lies in the terrain zone check or the "
                             "decoder-adjacent functions (their extents on the analysed build)");
}

// The research observers and censuses with their keys as they are by default, on the installed modules: the worker's ticks leave every
// byte of the images as it was, take no observer point and log nothing. Then the same look with one key on at a time, which must see it.
void KeysAtZero() {
  HMODULE mods[3] = {dcsinstall::LoadBinary(L"edterrainGraphics41.dll"), dcsinstall::LoadBinary(L"metaShader.dll"), dcsinstall::LoadBinary(L"dx11backend.dll")};
  auto drop = [&] {
    for (HMODULE m : mods)
      if (m) FreeLibrary(m);
  };
  if (!mods[0] || !mods[1] || !mods[2]) return drop(), dcsinstall::Skip("diag: research keys at 0 on the installed modules");
  auto look = [&] {  // FNV-1a over every section of the three images, and the points an observer could sit in
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const uint8_t* p, size_t n) {
      for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8), h = (h ^ v) * 1099511628211ull, h ^= h >> 29;
      }
    };
    for (HMODULE m : mods) {
      auto* p = reinterpret_cast<const uint8_t*>(m);
      auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(p + reinterpret_cast<const IMAGE_DOS_HEADER*>(p)->e_lfanew);
      const IMAGE_SECTION_HEADER* x = IMAGE_FIRST_SECTION(nt);
      for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) mix(p + x[i].VirtualAddress, x[i].Misc.VirtualSize);
    }
    const uint64_t at[] = {reinterpret_cast<uint64_t>(sfilt::g_afterEclProbe.load()), reinterpret_cast<uint64_t>(tslots::g_obs.load()),
                           dpass::g_users.load(), g_hookFlags.tap.load(), town::g_on.load(), thold::g_on.load(), cbshare::g_on.load(),
                           static_cast<uint64_t>(gbpass::g_state)};
    mix(reinterpret_cast<const uint8_t*>(at), sizeof(at));
    return h;
  };
  const Config keep = g_cfg;
  const uint64_t frames = perfgov::g_frames.load();
  const DWORD rt = dpass::g_rt.load(), top = ptiming::g_topTid.load();
  const ULONGLONG first = diagw::g_s.firstFrameTick;
  g_cfg = Config{}, perfgov::g_frames = 1000, dpass::g_rt = ptiming::g_topTid = GetCurrentThreadId();
  diagw::g_s.firstFrameTick = GetTickCount64() - 2 * diagw::kStartDelayMs;
  auto ticks = [&] {  // what the worker runs for them once a second (worker.inc)
    StartReportCapture();
    for (int i = 0; i < 4; ++i) {
      TickDiag(false);
      tslots::Tick(g_cfg.terrainPrefetchSpanSec, 3e9);
      cbshare::Tick(g_cfg.suiteCbShareCount, 3e9);
    }
    return StopReportCapture();
  };
  const bool zero = !g_cfg.terrainPrefetchSpanSec && !g_cfg.ownCensusOn && !g_cfg.tholdOn &&
                    !g_cfg.suiteCbShareCount && !g_cfg.diagTerrainItems;
  const uint64_t before = look();
  const std::string said = ticks();
  const bool same = look() == before;
  Check(zero && same && said.empty(), "diag: research keys at 0: the ticks change no byte of DCS's three modules, take no observer point and log nothing");
  if (!said.empty()) printf("  %s\n", said.c_str());
  int seen = 0, n = 0;
  bool back = true;
  auto with = [&](auto&& set) {
    set(g_cfg);
    const std::string on = ticks();
    const bool moved = look() != before;
    g_cfg = Config{};
    ticks();
    const bool b = look() == before;
    if (!moved || on.empty() || !b) printf("  key %d: moved=%d back=%d: %s\n", n, moved, b, on.c_str());
    ++n, seen += moved && !on.empty(), back = back && b;
  };
  with([](Config& k) { k.terrainPrefetchSpanSec = 5; });
  with([](Config& k) { k.suiteCbShareCount = true; });
  Check(seen == 2 && back, "diag: the same look sees each key that is on, and the images are as before once it is off");
  g_cfg = keep, perfgov::g_frames = frames, dpass::g_rt = rt, ptiming::g_topTid = top, diagw::g_s.firstFrameTick = first;
  drop();
}

void Installed() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll");
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  if (!etg || !dx) {
    if (etg) FreeLibrary(etg);
    if (dx) FreeLibrary(dx);
    dcsinstall::Skip("diag: terrain instruments on the installed edterrainGraphics41 / dx11backend");
    return;
  }
  auto* base = reinterpret_cast<uint8_t*>(etg);
  auto* dxb = reinterpret_cast<uint8_t*>(dx);
  namespace rg = resolve::gen;
  titem::Slots sl;
  slotres::Slot ps;
  std::string wr, pr;
  {
    resolve::Engine e(rg::kManifest);
    wr = titem::ResolveIn(e, base, dxb, true, &sl);
    pr = tphase::ResolveIn(e, base, &ps);
  }
  if (!wr.empty()) printf("  %s\n", wr.c_str());
  if (!pr.empty()) printf("  %s\n", pr.c_str());
  Check(wr.empty() && pr.empty() && sl.terr.fn == base + rg::kDeps[rg::ETG_terrRender].hint &&
            sl.mat.fn == base + rg::kDeps[rg::ETG_metaMaterialRender].hint &&
            sl.inst.fn == base + rg::kDeps[rg::ETG_instancerRender].hint &&
            sl.ind.fn == dxb + rg::kDeps[rg::DX_rendererIndirect].hint &&
            ps.fn == base + rg::kDeps[rg::ETG_terrainUpdate].hint,
        "diag: B1 / G6 (S7c): TerrainRenderable vt[6], MetaMaterial vt[8], MetaMaterial_Instancer2 vt[8], DX11Renderer "
        "vt[37] and ITerrainGraphicsImpl4 vt[2] found by RTTI and masked hash on the installed build");
  // Install / uninstall on the inspected images (the payload's resolver, the loader registry's write path).
  void* const tOrig = sl.terr.slot ? *sl.terr.slot : nullptr;
  void* const pOrig = ps.slot ? *ps.slot : nullptr;
  titem::g_emptyEvery = 8;
  const std::string wi = titem::Install(3e9);
  const bool hookedI = sl.terr.slot && *sl.terr.slot == tslots::kHooks[0];
  titem::Slots again;
  std::string refused;
  static const tslots::Observer other = {"other", &titem::Render, &titem::Item};
  const std::string second = tslots::SetObserver(&other);
  tslots::Tick(5, 3e9);  // [D3D] TerrainPrefetchSpanSec beside it, on the same hook
  const bool both = tslots::g_want.load() && sl.terr.slot && *sl.terr.slot == tslots::kHooks[0];
  titem::Uninstall();
  const bool stays = tslots::Installed() && sl.mat.slot && *sl.mat.slot == tslots::kHooks[1];
  void* const hooked = sl.terr.slot ? *sl.terr.slot : nullptr;
  tslots::Tick(0, 3e9);
  const bool gone = !tslots::Installed() && sl.mat.slot && *sl.mat.slot == sl.mat.fn && *sl.inst.slot == sl.inst.fn;
  if (sl.terr.slot) {  // another part's hook in the slot: refused
    DWORD old;
    VirtualProtect(sl.terr.slot, 8, PAGE_READWRITE, &old);
    *sl.terr.slot = reinterpret_cast<void*>(&titem::Render);
    resolve::Engine e(rg::kManifest);
    refused = titem::ResolveIn(e, base, dxb, true, &again);
    *sl.terr.slot = tOrig;
    VirtualProtect(sl.terr.slot, 8, old, &old);
  }
  Check(both && stays && gone && hooked == tslots::kHooks[0] && second == "the terrain item slots are watched by terrain items",
        "diag: B1 and [D3D] TerrainPrefetchSpanSec share one hook on the installed build: each leaves without the other, the last takes it out");
  {  // [Diag] TerrainItems through the worker's tick, a slot taken by another part while it runs
    diagw::State& ds = diagw::g_s;
    ds.items = false, ds.itemsRetry = 0;
    diagw::ItemsTick(true);
    const bool in = ds.items && tslots::g_obs.load() == &titem::kObserver && tslots::Held();
    DWORD old;
    VirtualProtect(sl.mat.slot, 8, PAGE_READWRITE, &old);
    *sl.mat.slot = reinterpret_cast<void*>(&titem::Render);
    StartReportCapture();
    diagw::ItemsTick(true);
    const std::string said = StopReportCapture();
    const bool out = !ds.items && ds.itemsRetry && !tslots::g_obs.load() && !tslots::Installed() && *sl.mat.slot == reinterpret_cast<void*>(&titem::Render) && *sl.terr.slot == tOrig;
    *sl.mat.slot = sl.mat.fn;
    VirtualProtect(sl.mat.slot, 8, old, &old);
    ds.itemsRetry = 0;
    diagw::ItemsTick(true);
    const bool again2 = ds.items && tslots::Held();
    // The indirect draw's slot alone (it is hooked only with a D3D device; here it is said to be a slot of ours that holds another hook).
    static void* ind[1] = {reinterpret_cast<void*>(&titem::Render)};
    void** const was = titem::g_indSlot;
    titem::g_indSlot = ind;
    diagw::ItemsTick(true);
    const bool indOut = !ds.items && !tslots::g_obs.load() && ind[0] == reinterpret_cast<void*>(&titem::Render) && !titem::g_indSlot;
    if (was && tslots::Holds(was, reinterpret_cast<void*>(&titem::IndHook))) UnhookSlot(was, reinterpret_cast<void*>(titem::g_indOrig));
    Check(indOut, "diag: terrain items: the indirect draw's slot lost alone is seen too");
    diagw::ItemsTick(false);
    Check(in && out && again2 && !ds.items && said.find("taken by another part") != std::string::npos && *sl.mat.slot == sl.mat.fn,
          "diag: terrain items: a slot taken by another part: seen at the next tick, that part's hook left alone, ours out, in again later");
  }
  const std::string wp = tphase::Install();
  const bool hookedP = ps.slot && *ps.slot == reinterpret_cast<void*>(&tphase::Hook);
  tphase::Uninstall();
  Check(wi.empty() && hookedI && !refused.empty() && sl.terr.slot && *sl.terr.slot == tOrig && !titem::g_indSlot &&
            !titem::g_dev && wp.empty() && hookedP && *ps.slot == pOrig,
        "diag: B1 and G6 install on the inspected images, refuse a slot already hooked, uninstall to the original "
        "(hooks out, device reference dropped)");
  if (!wi.empty()) printf("  items: %s\n", wi.c_str());
  if (!wp.empty()) printf("  phases: %s\n", wp.c_str());
  FreeLibrary(dx);
  // The terrain module itself unloaded under the hook, as at DCS's exit.
  tslots::Tick(5, 3e9);
  const bool in = tslots::Installed() && tslots::Held();
  FreeLibrary(etg);
  if (GetModuleHandleW(L"edterrainGraphics41.dll")) {
    tslots::Tick(0, 3e9);
    QvSkip("diag: the installed terrain module unloaded under the hook: another test still holds it\n");
    return;
  }
  const bool held = tslots::Held();
  tslots::Tick(0, 3e9);
  tslots::Uninstall();
  Check(in && !held && !tslots::Installed(), "diag: the installed terrain module unloaded under the hook: its slots are given up without a fault");
}

// Sources: the boundary chain's fast path knows the new callback; keys and defaults.
void Sources() {
  const std::string pt = invtest::ReadText(invtest::SrcDir() + L"pass_timing.h");
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  Check(pt.find("&& !ab && !dg") != std::string::npos && pt.find("if (dg) dg(pass, true, t_depth);") != std::string::npos &&
            pt.find("if (dg) dg(pass, false, d);") != std::string::npos,
        "diag: pass_timing.h: g_diagBoundary in the fast path's test and on both paths");
  Check(kBlackBoxDefault == 0 && cl.find("clampKey(L\"BlackBox\", kBlackBoxDefault, 0, 1)") != std::string::npos &&
            cl.find("clampKey(L\"TerrainItems\", 0, 0, 1)") != std::string::npos &&
            cl.find("clampKey(L\"TerrainPhases\", 0, 0, 1)") != std::string::npos &&
            cl.find("clampKey(L\"FrameMarks\", 0, 0, 2)") != std::string::npos,
        "diag: [Diag] keys: every instrument off by default (BlackBox until its cost is measured)");
  Config c;
  Check(c.diagBlackBox == kBlackBoxDefault && c.diagTerrainItems == 0 && c.diagTerrainPhases == 0 && c.diagFrameMarks == 0 &&
            c.diagBlackBoxSec == 10 && c.diagBlackBoxGpuEvery == 16 && c.diagTerrainItemsEmptyEvery == 8,
        "diag: Config defaults equal the ini fallbacks");
}

// QV_BBOX_PERF=1: the black box's render-thread cost per frame on a synthetic pass sequence (GPU stamps off; the
// stamps' cost is their D3D11 End calls on sampled frames, measured live by self_us). A timing run: quiet lock, no DCS.
void Perf() {
  const int passesPerFrame = getenv("QV_BBOX_PASSES") ? atoi(getenv("QV_BBOX_PASSES")) : 160;
  std::vector<FakePass> kinds;
  const char* names[] = {"DepthPass", "Shadow", "Forward", "Post", "Thing", "Other"};
  for (const char* n : names) kinds.push_back(MakePass(n));
  std::vector<FakePass> passes(passesPerFrame);
  for (int i = 0; i < passesPerFrame; ++i) passes[i] = kinds[i % kinds.size()];
  auto run = [&](bool on, int frames) {
    bbox::g_on = on;
    dpass::g_rt = 0;
    dpass::g_sp = 0;
    bbox::FrameRec r;
    const uint64_t t0 = __rdtsc();
    for (int f = 0; f < frames; ++f) {
      perfgov::g_frames.fetch_add(1);
      for (int p = 0; p < passesPerFrame; p += 2) {
        dpass::OnBoundary(&passes[p], true, 0);
        dpass::OnBoundary(&passes[p + 1 < passesPerFrame ? p + 1 : p], true, 1);
        dpass::OnBoundary(&passes[p + 1 < passesPerFrame ? p + 1 : p], false, 1);
        dpass::OnBoundary(&passes[p], false, 0);
      }
      while (bbox::g_frames.Pop(&r)) {
      }
    }
    return static_cast<double>(__rdtsc() - t0) / frames;
  };
  run(true, 200);
  double best = 1e30, bestOff = 1e30;
  for (int rep = 0; rep < 7; ++rep) {
    best = std::min(best, run(true, 2000));
    bestOff = std::min(bestOff, run(false, 2000));
  }
  bbox::g_on = false;
  const double ms = g_tscHz > 0 ? best * 1000.0 / g_tscHz : 0, msOff = g_tscHz > 0 ? bestOff * 1000.0 / g_tscHz : 0;
  printf("  black box cost: %d pass boundaries per frame: %.4f ms per frame on (classifier + accounting), %.4f ms with "
         "only the classifier (frame marks / items); threshold 0.02 ms\n",
         passesPerFrame * 2, ms, msOff);
  Check(ms > 0, "diag: black box cost measured (QV_BBOX_PERF)");
}

void Run() {
  if (!g_tscHz) {
    LARGE_INTEGER f, q0, q1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&q0);
    const uint64_t t0 = __rdtsc();
    Sleep(50);
    QueryPerformanceCounter(&q1);
    g_tscHz = (__rdtsc() - t0) * static_cast<double>(f.QuadPart) / static_cast<double>(q1.QuadPart - q0.QuadPart);
  }
  Classifier();
  Cadence();
  Rings();
  BoxCpu();
  BoxGpuWarp();
  BoxToggle();
  PassStack();
  KindCache();
  Marks();
  ItemsPure();
  ItemsViewMap();
  ItemsArgsPlace();
  PhasesPure();
  Forbidden();
  KeysAtZero();
  Installed();
  Sources();
  if (getenv("QV_BBOX_PERF")) Perf();
}

}  // namespace diagtest
