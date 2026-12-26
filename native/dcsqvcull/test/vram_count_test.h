// Offline test for vram_count.h: format sizes and texture bytes, the
// orphan/pinned classification, the per-second summary, then a real D3D11
// device (hardware, WARP fallback): the device create hooks count and forward
// and are removed again, a resource's bytes from its description, and the
// refcount rules ResolveViews/Pinned rely on (a view whose texture the
// "owner" released is kept alive by our reference alone; one whose owner
// still holds the texture is not).
#pragma once

namespace vctest {

void Pure() {
  uint32_t bits = 0, block = 0;
  vramc::FormatInfo(DXGI_FORMAT_R8G8B8A8_UNORM, &bits, &block);
  Check(bits == 32 && block == 1, "vram count: RGBA8 is 32 bits per texel");
  vramc::FormatInfo(DXGI_FORMAT_BC1_UNORM_SRGB, &bits, &block);
  Check(bits == 64 && block == 4, "vram count: BC1 is 64 bits per 4x4 block");
  vramc::FormatInfo(DXGI_FORMAT_BC7_UNORM, &bits, &block);
  Check(bits == 128 && block == 4, "vram count: BC7 is 128 bits per 4x4 block");
  vramc::FormatInfo(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, &bits, &block);
  Check(bits == 64, "vram count: D32S8X24 is 64 bits");
  vramc::FormatInfo(DXGI_FORMAT_YUY2, &bits, &block);
  Check(bits == 16, "vram count: YUY2 is 16 bits");
  // 4096^2 BC7, full chain: 16 MB * 4/3 (+ the 4x4 floor of the small mips).
  const uint64_t bc7 = vramc::TextureBytes(DXGI_FORMAT_BC7_UNORM, 4096, 4096, 1, 0, 1, 1);
  uint64_t want = 0;
  for (uint32_t m = 0; m < 13; ++m) {
    const uint64_t w = std::max(1u, 4096u >> m);
    want += ((w + 3) / 4) * ((w + 3) / 4) * 16;
  }
  Check(bc7 == want && vramc::FullMips(4096, 4096, 1) == 13, "vram count: BC7 4096^2 full mip chain bytes");
  Check(vramc::TextureBytes(DXGI_FORMAT_R16G16B16A16_FLOAT, 100, 50, 1, 1, 6, 4) == 100ull * 50 * 8 * 6 * 4,
        "vram count: array and sample count multiply");
  Check(vramc::TextureBytes(DXGI_FORMAT_R8_UNORM, 8, 8, 8, 0, 1, 1) == 512 + 64 + 8 + 1,
        "vram count: 3D texture mips halve the depth too");
  Check(vramc::TextureBytes(DXGI_FORMAT_UNKNOWN, 8, 8, 1, 1, 1, 1) == 0, "vram count: unknown format counts 0");

  // Orphans and pinning: v1/v2 on r1 (both only ours, nobody holds r1 itself): pinned;
  // v3 on r2 (only ours, but someone holds r2 directly): not pinned;
  // v4 on r3 (someone else holds the view): not an orphan, not pinned; v5 stale on r4 (ours only).
  int a, b, c, d, e, r1, r2, r3, r4;
  std::vector<vramc::ViewInfo> v = {
      {&a, &r1, 1, 1, 0, 1000, false}, {&b, &r1, 1, 1, 0, 1000, false}, {&c, &r2, 1, 1, 1, 300, false},
      {&d, &r3, 1, 3, 0, 70, false},  {&e, &r4, 2, 2, 0, 5, true}};
  const vramc::PinResult p = vramc::Pinned(v);
  Check(p.uniqueViews == 5 && p.orphanViews == 4 && p.staleViews == 1, "vram count: orphan and stale views");
  Check(p.uniqueRes == 4 && p.resBytes == 1375 && p.staleRes == 1 && p.staleBytes == 5,
        "vram count: resources and stale bytes");
  Check(p.pinnedRes == 2 && p.pinnedBytes == 1005, "vram count: resources kept alive by us alone");

  // Summary: budget 10 GB; usage 8, 9.5, 10.2 GB; one hitch with 100 MB created and one near the budget.
  std::vector<vramc::Sample> s(5);
  const uint64_t G = 1ull << 30;
  const double use[5] = {8.0, 8.0, 9.5, 10.2, 8.0};
  const double worst[5] = {12, 12, 40, 13, 50};
  for (int i = 0; i < 5; ++i) {
    s[i].local.budget = 10 * G;
    s[i].local.usage = static_cast<uint64_t>(use[i] * G);
    s[i].worstMs = worst[i];
  }
  s[4].texBytes = 100ull << 20;
  s[2].local.usage = static_cast<uint64_t>(9.6 * G);
  const vramc::Summary sm = vramc::Summarize(s);
  Check(sm.n == 5 && sm.secAbove90 == 2 && sm.secAbove100 == 1 && std::fabs(sm.maxUsePct - 102.0) < 0.01,
        "vram count: seconds at and above the budget");
  Check(sm.medianWorstMs == 13 && sm.hitchSecs == 2 && sm.hitchWithCreates == 1 && sm.hitchNearBudget == 1,
        "vram count: hitches against creates and budget");
  Check(std::fabs(sm.growthMb) < 1e-6, "vram count: change over the phase");
}

void Device() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev,
                               nullptr, &ctx)) &&
      FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr,
                               &ctx))) {
    Check(false, "vram count: create a D3D11 device");
    return;
  }
  // Budget and usage through the adapter.
  Check(vramc::OpenAdapter(dev), "vram count: IDXGIAdapter3 from the device");
  vramc::Sample x;
  vramc::ReadMem(x);
  printf("     local usage %.1f MB of a %.1f MB budget, non-local %.1f MB\n", x.local.usage / 1048576.0,
         x.local.budget / 1048576.0, x.nonLocal.usage / 1048576.0);
  Check(x.local.budget > 0 || x.nonLocal.budget > 0, "vram count: QueryVideoMemoryInfo gives a budget");

  // Create hooks: counted on this device, forwarded, removed.
  void** vt = *reinterpret_cast<void***>(dev);
  void* before = vt[vramc::kSlotTex2D];
  void* beforeBuf = vt[vramc::kSlotBuffer];
  Check(vramc::HookCreates(dev) && vt[vramc::kSlotTex2D] != before, "vram count: device create hooks in");
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 256;
  td.MipLevels = 0;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* tex = nullptr;
  ID3D11Texture2D* tex2 = nullptr;
  HRESULT hr = dev->CreateTexture2D(&td, nullptr, &tex);
  td.MipLevels = 1;
  std::vector<uint32_t> pixels(256 * 256, 0x12345678u);
  D3D11_SUBRESOURCE_DATA init{pixels.data(), 256 * 4, 0};
  ID3D11Texture2D* dupA = nullptr;
  ID3D11Texture2D* dupB = nullptr;
  dev->CreateTexture2D(&td, &init, &dupA);
  dev->CreateTexture2D(&td, &init, &dupB);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4096;
  bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  ID3D11Buffer* buf = nullptr;
  dev->CreateBuffer(&bd, nullptr, &buf);
  const uint64_t full = vramc::TextureBytes(DXGI_FORMAT_R8G8B8A8_UNORM, 256, 256, 1, 0, 1, 1);
  const uint64_t one = 256ull * 256 * 4;
  Check(SUCCEEDED(hr) && tex && dupA && dupB && buf && vramc::g_texCreates.load() == 3 &&
            vramc::g_texBytes.load() == full + 2 * one && vramc::g_bufCreates.load() == 1 &&
            vramc::g_bufBytes.load() == 4096,
        "vram count: creates counted with their bytes and forwarded");
  Check(vramc::g_dupCreates == 1 && vramc::g_dupBytes == one, "vram count: same description and data counted once");
  Check(vramc::ResourceBytes(tex) == full && vramc::ResourceBytes(buf) == 4096,
        "vram count: resource bytes from the description");
  vramc::UnhookCreates();
  Check(vt[vramc::kSlotTex2D] == before && vt[vramc::kSlotBuffer] == beforeBuf && !vramc::g_counting.load(),
        "vram count: device table restored");
  dev->CreateTexture2D(&td, nullptr, &tex2);
  Check(tex2 && vramc::g_texCreates.load() == 3, "vram count: nothing counted after the phase");

  // Refcount rules on real views: "DCS" holds tex2 and its view; we add a table reference to each view.
  ID3D11ShaderResourceView* held = nullptr;  // owner still holds tex2
  ID3D11ShaderResourceView* gone = nullptr;  // owner releases dupA and its view
  ID3D11ShaderResourceView* kept = nullptr;  // owner releases the view but keeps dupB (a mip-set view swap)
  dev->CreateShaderResourceView(tex2, nullptr, &held);
  dev->CreateShaderResourceView(dupA, nullptr, &gone);
  dev->CreateShaderResourceView(dupB, nullptr, &kept);
  if (!held || !gone || !kept) {
    Check(false, "vram count: test views");
  } else {
    held->AddRef();  // the table's reference
    gone->AddRef();
    kept->AddRef();
    gone->Release();  // the owner's view reference
    kept->Release();
    dupA->Release();  // the owner's texture reference
    dupA = nullptr;
    std::unordered_map<const void*, vramc::ViewInfo> views;
    views[held] = {held, nullptr, 1, 0, 0, 0, false};
    views[gone] = {gone, nullptr, 1, 0, 0, 0, true};
    views[kept] = {kept, nullptr, 1, 0, 0, 0, false};
    std::vector<vramc::ViewInfo> out;
    vramc::ResolveViews(views, out);
    for (const vramc::ViewInfo& vi : out)
      printf("     %s view: refs %u (ours %u), resource refs %u, %llu bytes\n", vi.view == held ? "held" : vi.view == gone ? "gone" : "kept",
             vi.refs, vi.ours, vi.resRefs, static_cast<unsigned long long>(vi.bytes));
    const vramc::PinResult p = vramc::Pinned(out);
    Check(p.uniqueViews == 3 && p.orphanViews == 2 && p.uniqueRes == 3,
          "vram count: released views are orphans, the held one is not");
    Check(p.pinnedRes == 1 && p.pinnedBytes == one && p.staleBytes == one,
          "vram count: only the released texture counts as kept alive by us");
    held->Release();
    held->Release();
    gone->Release();  // the table's reference: the texture goes now
    kept->Release();
  }
  if (dupB) dupB->Release();
  if (tex2) tex2->Release();
  if (tex) tex->Release();
  if (buf) buf->Release();
  vramc::g_texCreates = vramc::g_texBytes = vramc::g_bufCreates = vramc::g_bufBytes = 0;
  vramc::g_dupCreates = vramc::g_dupBytes = 0;
  vramc::ResetTracking();
  vramc::g_seen.clear();
  if (vramc::g_adapter) {
    vramc::g_adapter->Release();
    vramc::g_adapter = nullptr;
  }
  ctx->Release();
  dev->Release();
}

// G4: the load split (pure) and the load mark.
void G4Pure() {
  // usage 10000, load at second 2 (index 1), peaks at 13000 (index 3), ends at 11000; tracked 500 -> 2500 -> 900.
  const std::vector<double> use = {10000, 9000, 12000, 13000, 12500, 11000};
  const std::vector<double> trk = {500, 400, 2000, 2500, 1800, 900};
  const vramc::LoadSplit ls = vramc::SplitAfterLoad(use, trk, 1);
  Check(ls.ok && ls.peakIdx == 3 && ls.endIdx == 5 && ls.usageDropMb() == 2000 && ls.trackedDropMb() == 1600,
        "vram count G4: post-load peak and end, usage and tracked drops");
  // A peak before the load does not count: the peak is searched from the load's second on.
  const std::vector<double> use2 = {20000, 9000, 9500, 9200};
  const vramc::LoadSplit l2 = vramc::SplitAfterLoad(use2, trk, 1);
  Check(l2.ok && l2.peakIdx == 2 && l2.endIdx == 3, "vram count G4: the peak is after the load (the last of 4 seconds ends it)");
  Check(!vramc::SplitAfterLoad(use, trk, -1).ok && !vramc::SplitAfterLoad(use, trk, 6).ok,
        "vram count G4: no load, no split");
  Check(vramc::LifeBin(0.2) == 0 && vramc::LifeBin(1.0) == 1 && vramc::LifeBin(59.9) == 2 && vramc::LifeBin(600) == 3,
        "vram count G4: lifetime bins");
  const int64_t before = vramc::g_loadQpc.load();
  vramc::NoteMissionEvent(3);  // a slot change is not a load
  vramc::NoteMissionEvent(1);  // nor a simulation stop
  const bool unchanged = vramc::g_loadQpc.load() == before;
  vramc::NoteMissionEvent(2);
  Check(unchanged && vramc::g_loadQpc.load() > before, "vram count G4: only a mission load begin is marked");
}

// GitHub #92: the recorders' small buffers on emulated command lists, by number (a card gives each one memory of its own).
void OwnSmallBuffers() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext *ctx = nullptr, *dc = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) ||
      FAILED(dev->CreateDeferredContext(0, &dc))) {
    Check(false, "vram count: a WARP device with a deferred context");
    return;
  }
  auto own = [](uint64_t* bytes) {
    uint32_t n = 0;
    *bytes = 0;
    for (const vramc::OwnRow& r : vramc::OwnCensus()) n += r.objects, *bytes += r.bytes;
    return n;
  };
  uint64_t b0 = 0, b1 = 0, b2 = 0;
  const uint32_t n0 = own(&b0);
  defrec::CbConfig cc;
  cc.mode = defrec::CbMode::kUpdatePlain;
  cc.plainReserve = 64;
  defrec::CbRing ring;
  const bool ok = ring.Init(dev, dc, defrec::QueryCaps(dev), cc);
  const uint32_t n1 = own(&b1);
  ring.Release();
  const uint32_t n2 = own(&b2);
  Check(ok && n1 == n0 + 64 && b1 == b0 + 64 * 512 && n2 == n0 && b2 == b0,
        "vram count: DcsQvCull's own buffers include the small ones of emulated command lists, by number and bytes");
  dc->Release();
  ctx->Release();
  dev->Release();
}

// G4 on a real device: sentinels count the phase's destructions by category, with their bytes; a texture kept alive
// by a view is freed when the view goes; a resource still alive is not freed; a sentinel of an older phase and frees
// after the phase are not counted.
void G4Device() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr,
                               &ctx))) {
    Check(false, "vram count G4: create a WARP device");
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 128, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  const uint64_t tb = 128ull * 128 * 4;
  // Phase 1: one texture made, kept past the phase (its sentinel is phase 1's).
  vramc::ResetTracking();
  Check(vramc::HookCreates(dev), "vram count G4: hooks in (phase 1)");
  ID3D11Texture2D* old = nullptr;
  dev->CreateTexture2D(&td, nullptr, &old);
  vramc::UnhookCreates();
  const uint64_t s1 = vramc::g_sentinels.load();
  // Phase 2.
  vramc::ResetTracking();
  Check(vramc::HookCreates(dev), "vram count G4: hooks in (phase 2)");
  const int64_t alive0 = vramc::g_sentinelsAlive.load();
  ID3D11Texture2D* a = nullptr;
  ID3D11Texture2D* b = nullptr;
  ID3D11Texture2D* keep = nullptr;
  ID3D11Buffer* buf = nullptr;
  dev->CreateTexture2D(&td, nullptr, &a);
  dev->CreateTexture2D(&td, nullptr, &b);
  dev->CreateTexture2D(&td, nullptr, &keep);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 65536, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  dev->CreateBuffer(&bd, nullptr, &buf);
  Check(s1 == 1 && vramc::g_sentinels.load() == 4 && vramc::g_sentinelFail.load() == 0 &&
            vramc::g_sentinelsAlive.load() == alive0 + 4,
        "vram count G4: a sentinel on every counted create");
  ID3D11ShaderResourceView* v = nullptr;
  dev->CreateShaderResourceView(b, nullptr, &v);
  a->Release();          // destroyed now
  b->Release();          // its view keeps it
  old->Release();        // phase 1's sentinel: not counted in phase 2
  const bool viewHolds = vramc::g_freedTex.load() == 1 && vramc::g_freedTexBytes.load() == tb;
  if (v) v->Release();   // b goes with its view
  ctx->Flush();
  buf->Release();
  uint64_t alive[vramc::kCats];
  const uint64_t sum = vramc::AliveByCat(alive);
  int texCat = -1, bufCat = -1;
  for (int i = 0; i < vramc::kCats; ++i) {
    if (vramc::g_catName[i].rfind("tex2d", 0) == 0) texCat = i;
    if (vramc::g_catName[i].rfind("buffer", 0) == 0) bufCat = i;
  }
  printf("     G4: freed %llu tex %llu B, %llu buf %llu B; tracked alive %llu B; lifetime < 1 s %llu\n",
         static_cast<unsigned long long>(vramc::g_freedTex.load()),
         static_cast<unsigned long long>(vramc::g_freedTexBytes.load()),
         static_cast<unsigned long long>(vramc::g_freedBuf.load()),
         static_cast<unsigned long long>(vramc::g_freedBufBytes.load()), static_cast<unsigned long long>(sum),
         static_cast<unsigned long long>(vramc::g_lifeN[0].load()));
  Check(viewHolds, "vram count G4: a texture held by a view is not freed until the view goes");
  Check(vramc::g_freedTex.load() == 2 && vramc::g_freedTexBytes.load() == 2 * tb && vramc::g_freedBuf.load() == 1 &&
            vramc::g_freedBufBytes.load() == 65536,
        "vram count G4: destructions counted with their bytes (the older phase's texture not)");
  Check(texCat >= 0 && bufCat >= 0 && vramc::g_cat[texCat].creates.load() == 3 && vramc::g_cat[texCat].frees.load() == 2 &&
            alive[texCat] == tb && alive[bufCat] == 0 && sum == tb,
        "vram count G4: per category created - freed = the texture still alive");
  Check(vramc::g_lifeN[0].load() == 3 && vramc::g_lifeBytes[0].load() == 2 * tb + 65536,
        "vram count G4: lifetimes (all under 1 s)");
  vramc::UnhookCreates();
  keep->Release();  // after the phase: not counted
  Check(vramc::g_freedTex.load() == 2 && vramc::g_sentinelsAlive.load() == alive0 - 1,
        "vram count G4: frees after the phase are not counted; every sentinel freed itself");
  vramc::ResetTracking();
  vramc::g_texCreates = vramc::g_texBytes = vramc::g_bufCreates = vramc::g_bufBytes = 0;
  vramc::g_dupCreates = vramc::g_dupBytes = 0;
  vramc::g_seen.clear();
  ctx->Release();
  dev->Release();
}

void Run() {
  Pure();
  Device();
  OwnSmallBuffers();
  G4Pure();
  G4Device();
}

}  // namespace vctest
