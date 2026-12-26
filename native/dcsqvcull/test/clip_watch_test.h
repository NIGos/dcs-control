// clip_watch.h on WARP: an array noted at its creation through the CreateTexture2D hook, its writes through the empty skip's write
// watch, and the tile scan's cross-check. Run alone: --shard only:clipwatch. No hardware GPU.
#pragma once

namespace clipwatchtest {

void Run() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) return Check(false, "clip watch: WARP device");
  clipwatch::ResetForTests();
  D3D11_TEXTURE2D_DESC d{4096, 4096, 1, 6, DXGI_FORMAT_BC3_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  void** const vt = *reinterpret_cast<void***>(dev);
  void* const before = vt[clipwatch::kSlotCreateTexture2D];
  Check(clipwatch::InstallOn(dev) && vt[clipwatch::kSlotCreateTexture2D] == reinterpret_cast<void*>(&clipwatch::H_CreateTexture2D), "clip watch: the device hook is in");
  eswatch::g_onGap2 = &clipwatch::OnGap, eswatch::g_onTexture = &clipwatch::FromWatch, clipwatch::g_on = true;
  const bool in = eswatch::Install(c);
  Check(in && eswatch::Check(c), "clip watch: the write watch is in and covered");

  ID3D11Texture2D *a = nullptr, *other = nullptr, *src = nullptr;
  dev->CreateTexture2D(&d, nullptr, &a);
  auto lesser = d;
  lesser.ArraySize = 2;  // 32 MB: not a ground array
  dev->CreateTexture2D(&lesser, nullptr, &other);
  lesser.ArraySize = 1;
  dev->CreateTexture2D(&lesser, nullptr, &src);
  if (!a || !other || !src) return Check(false, "clip watch: textures");
  Check(clipwatch::g_n == 1 && clipwatch::Find(a) == 0 && clipwatch::Find(other) < 0 && clipwatch::g_a[0].hooked && !clipwatch::g_a[0].first, "clip watch: only the large array is noted, with the write watch in");
  std::vector<uint8_t> ones(1 << 20, 1);
  auto wrote = [&] { return std::count(clipwatch::g_a[0].wrote.begin(), clipwatch::g_a[0].wrote.end(), uint8_t{1}); };
  D3D11_BOX b{252, 252, 0, 260, 260, 1};  // a corner of four tiles
  c->UpdateSubresource(a, 1, &b, ones.data(), 4096, 0);
  Check(wrote() == 4 && clipwatch::Wrote(0, 256) && clipwatch::Wrote(0, 256 + 17), "clip watch: an upload over a corner marks four tiles of its slice");
  b = {0, 0, 0, 256, 256, 1};
  c->CopySubresourceRegion(a, 2, 512, 0, 0, src, 0, &b);
  Check(wrote() == 5 && clipwatch::Wrote(0, 512 + 2), "clip watch: a copied tile is marked");
  c->CopySubresourceRegion(a, 3, 0, 0, 0, src, 0, nullptr);
  Check(wrote() == 5 + 256, "clip watch: a whole slice is marked");
  c->UpdateSubresource(other, 0, &b, ones.data(), 4096, 0);
  Check(wrote() == 5 + 256 && clipwatch::g_a[0].updates == 1 && clipwatch::g_a[0].copies == 2, "clip watch: other textures do not count");

  // DCS uploads its slices whole while the terrain loads (round 20261224-0539: 12 uploads, every tile marked): a count from the creation on can never show a missed write
  const std::vector<uint8_t> none(16u << 20, 0);
  c->UpdateSubresource(a, 5, nullptr, none.data(), 16384, 0);
  Check(wrote() == 5 + 512 && clipwatch::Wrote(0, 5 * 256 + 4 * 16 + 2), "clip watch: a slice uploaded whole marks all its tiles");
  // the scan's cross-check, from its first look on: a write past the watch (its hook out for one call) into such a slice is data nobody explains
  ID3D11ShaderResourceView* v = nullptr;
  dev->CreateShaderResourceView(a, nullptr, &v);
  c->CSSetShaderResources(0, 1, &v);
  zerotiles::Settings s;
  s.every = 6, s.minMb = 8;
  Check(zerotiles::Start(s, false), "clip watch: the scan starts");
  auto scan = [&](uint32_t n) {
    for (int i = 0; i < 3000 && (zerotiles::g_res.empty() || zerotiles::g_res[0].scans < n); ++i) zerotiles::Frame(c), zerotiles::OnDispatch(c, 0), Sleep(1);
    return !zerotiles::g_res.empty() && zerotiles::g_res[0].scans >= n;
  };
  Check(scan(1) && zerotiles::g_res[0].watch == 0 && zerotiles::g_res[0].unexplained == 0, "clip watch: what the first scan finds needs no write");
  Check(wrote() == 0 && clipwatch::g_a[0].updates == 0 && clipwatch::g_a[0].copies == 0, "clip watch: the count starts afresh at the first scan");
  eswatch::Check(c), eswatch::Check(c);  // the scan makes d3d11 change its entries on WARP: the second look finds them put back
  b = {0, 0, 0, 256, 256, 1};
  c->UpdateSubresource(a, 4, &b, ones.data(), 4096, 0);
  Check(wrote() == 1 && clipwatch::g_a[0].updates == 1, "clip watch: a write behind the first scan counts");
  eswatch::g_onTexture = nullptr;
  b = {1024, 1024, 0, 1028, 1028, 1};
  c->UpdateSubresource(a, 5, &b, ones.data(), 4096, 0);
  eswatch::g_onTexture = &clipwatch::FromWatch;
  // the readings of up to kReadRing scans are still on their way on a loaded PC, all of them from before the write
  Check(scan(zerotiles::g_res[0].scans + zerotiles::kReadRing + 1) && zerotiles::g_res[0].unexplained == 1, "clip watch: a write that was not seen leaves one tile unexplained");
  if (zerotiles::g_res[0].unexplained != 1) printf("   unexplained %u scans %u watch %d gaps %llu wrote %lld last %s\n", zerotiles::g_res[0].unexplained, zerotiles::g_res[0].scans, zerotiles::g_res[0].watch, static_cast<unsigned long long>(clipwatch::g_a[0].gaps), static_cast<long long>(wrote()), eswatch::g_lastGap ? eswatch::g_lastGap : "-");
  zerotiles::g_stop = true;
  for (int i = 0; i < 30000 && !zerotiles::g_idle.load(); ++i) zerotiles::Frame(c), Sleep(1);
  zerotiles::g_res.clear();
  const uint64_t gaps = clipwatch::g_a[0].gaps;  // some already: the scan makes d3d11 change its entries on WARP
  eswatch::Gap("test");
  Check(clipwatch::g_a[0].gaps == gaps + 1, "clip watch: a gap of the write watch counts for a living array");
  int lines = 0;
  clipwatch::Report([&](const char*) { ++lines; }, true, "test");
  Check(lines == 2, "clip watch: a line for the watch and one for the array");

  ID3D11ShaderResourceView* no = nullptr;
  c->CSSetShaderResources(0, 1, &no);
  v->Release(), a->Release(), c->ClearState(), c->Flush();
  for (int i = 0; i < 6000 && clipwatch::g_a[0].tex.load(); ++i) c->Flush(), Sleep(5);
  Check(!clipwatch::g_a[0].tex.load(), "clip watch: a destroyed array is let go");
  clipwatch::Uninstall();
  Check(vt[clipwatch::kSlotCreateTexture2D] == before && !eswatch::g_onTexture.load(), "clip watch: the hook is out");
  eskiplive::g_v2UninstallReq = false;
  eswatch::Uninstall();
  clipwatch::ResetForTests();
  other->Release(), src->Release(), c->Release(), dev->Release();
}

}  // namespace clipwatchtest
