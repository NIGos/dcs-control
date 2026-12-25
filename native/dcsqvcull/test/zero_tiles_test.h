// zero_tiles.h on WARP, through gap_ablate.h's draw hook: resources with a known set of used 64 KiB tiles.
// Run alone: --shard only:zerotiles. No hardware GPU.
#pragma once

namespace zerotilestest {

// Structured buffers whose stride does not divide the 16 MB step (DCS has 92, 96, 100, 1536), writes and who made them.
void Strides(ID3D11Device* dev, ID3D11DeviceContext* c) {
  for (UINT stride : {92u, 96u, 100u, 1536u, 2048u}) {
    const UINT bytes = (40u << 20) / stride * stride;
    std::vector<uint8_t> none(bytes, 0), ones(stride, 1);
    D3D11_BUFFER_DESC d{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
    D3D11_SUBRESOURCE_DATA sd{none.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    dev->CreateBuffer(&d, &sd, &b);
    ID3D11ShaderResourceView* v = nullptr;
    if (b) dev->CreateShaderResourceView(b, nullptr, &v);
    if (!v) return Check(false, "zero: strides: buffer");
    auto put = [&](UINT at) {
      const D3D11_BOX x{at, 0, 0, at + stride, 1, 1};
      c->UpdateSubresource(b, 0, &x, ones.data(), 0, 0);
      return at;
    };
    std::set<UINT> want;
    auto used = [&](UINT at) { want.insert(at / 65536), want.insert((at + stride - 1) / 65536); };
    used(put(0)), used(put((16u << 20) / stride * stride)), used(put(bytes - stride));  // the second lies across the step
    c->CSSetShaderResources(3, 1, &v);  // bound to compute alone
    zerotiles::Settings s;
    s.every = 6, s.minMb = 8;
    bool ok = zerotiles::Start(s, false);
    zerotiles::Res* r = nullptr;
    auto run = [&](uint32_t scans) {
      for (int i = 0; i < 2000 && (!r || r->scans < scans); ++i) {
        zerotiles::Frame(c), zerotiles::OnDispatch(c, 0), Sleep(1);
        for (auto& x : zerotiles::g_res)
          if (x.buffer && x.stride == stride) r = &x;
      }
    };
    run(1);
    ok = ok && r && r->tiles - zerotiles::NeverUsed(*r) == want.size();
    for (UINT t : want) ok = ok && r->ever[t];
    const UINT seen = 20u * 65536 / stride * stride, missed = 40u * 65536 / stride * stride;
    if (r) {
      zerotiles::OnWrite(c, b, 0, seen, 0, stride, 1, false, reinterpret_cast<const void*>(&GetTickCount));
      put(seen), put(missed);
      run(r->scans + zerotiles::kReadRing + 1);  // on a loaded PC every copy of the ring can be from before these writes
      ok = ok && r->writes == 1 && r->from.size() == 1;
      const UINT lost = (missed + stride - 1) / 65536 - missed / 65536 + 1;
      ok = ok && r->unseen == lost;
    }
    char m[160];
    snprintf(m, sizeof(m), "zero: stride %u, bound to compute: used tiles found, a write seen is not 'unseen', one past the hooks is", stride);
    Check(ok, m);
    zerotiles::g_stop = true;
    for (int i = 0; i < 30000 && !zerotiles::g_idle.load(); ++i) zerotiles::Frame(c), Sleep(1);
    zerotiles::g_res.clear();
    ID3D11ShaderResourceView* no = nullptr;
    c->CSSetShaderResources(3, 1, &no);
    v->Release(), b->Release();
  }
}

void Run() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c)))
    return Check(false, "zero: WARP device");
  std::vector<IUnknown*> own;
  auto view = [&](ID3D11Resource* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* d) {
    ID3D11ShaderResourceView* v = nullptr;
    dev->CreateShaderResourceView(r, d, &v);
    if (v) own.push_back(v);
    return v;
  };
  // 1. a structured buffer as the instance pool: 32 MB, stride 32; tiles 3, 4 (a write across the edge) and 511 used
  D3D11_BUFFER_DESC bd{32u << 20, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 32};
  ID3D11Buffer *pool = nullptr, *tiny = nullptr;
  std::vector<uint8_t> none(32u << 20, 0);
  D3D11_SUBRESOURCE_DATA sd{none.data(), 0, 0};
  dev->CreateBuffer(&bd, &sd, &pool), own.push_back(pool);
  bd.ByteWidth = 1u << 20;
  dev->CreateBuffer(&bd, &sd, &tiny), own.push_back(tiny);
  std::vector<uint8_t> ones(65536, 1);
  D3D11_BOX b{4 * 65536 - 32, 0, 0, 4 * 65536 + 32, 1, 1};
  c->UpdateSubresource(pool, 0, &b, ones.data(), 0, 0);
  b = {(32u << 20) - 32, 0, 0, 32u << 20, 1, 1};  // the very last element (a box off the stride is dropped)
  c->UpdateSubresource(pool, 0, &b, ones.data(), 0, 0);
  // 2. a block-compressed array as the terrain clipmap: BC3 4096, 2 slices, 2 mips; two tiles of slice 1 used, one in mip 1
  D3D11_TEXTURE2D_DESC td{4096, 4096, 2, 2, DXGI_FORMAT_BC3_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  std::vector<D3D11_SUBRESOURCE_DATA> ts(4, {none.data(), 4096 * 4, 0});
  ID3D11Texture2D *clip = nullptr, *depth = nullptr, *r11 = nullptr, *hdr = nullptr, *pair = nullptr, *bc1 = nullptr;
  dev->CreateTexture2D(&td, ts.data(), &clip), own.push_back(clip);
  b = {4092, 4092, 0, 4096, 4096, 1};  // the last block of mip 0
  c->UpdateSubresource(clip, D3D11CalcSubresource(0, 1, 2), &b, ones.data(), 4096, 0);
  b = {252, 0, 0, 260, 4, 1};  // across two tiles of mip 1
  c->UpdateSubresource(clip, D3D11CalcSubresource(1, 1, 2), &b, ones.data(), 4096, 0);
  // 3. a depth array as the secondary shadow maps: slice 2 of 4 is cleared to 1 in the second round only
  td = {2048, 2048, 1, 4, DXGI_FORMAT_R16_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL, 0, 0};
  dev->CreateTexture2D(&td, nullptr, &depth), own.push_back(depth);
  // All of it is cleared to 0 first: without initial data its content is undefined, and on WARP a few tiles then held an earlier
  // test's bytes (376 of 512, 12-24). A missing alpha that counts as used still shows here as "0 of 512".
  D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
  dd.Format = DXGI_FORMAT_D16_UNORM, dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY, dd.Texture2DArray = {0, 2, 1};
  ID3D11DepthStencilView* dsv = nullptr;
  dev->CreateDepthStencilView(depth, &dd, &dsv), own.push_back(dsv);
  D3D11_DEPTH_STENCIL_VIEW_DESC all = dd;
  all.Texture2DArray = {0, 0, 4};
  ID3D11DepthStencilView* whole = nullptr;
  if (SUCCEEDED(dev->CreateDepthStencilView(depth, &all, &whole))) c->ClearDepthStencilView(whole, D3D11_CLEAR_DEPTH, 0, 0), whole->Release();
  // 4. a format without an unsigned twin
  td = {2048, 2048, 1, 2, DXGI_FORMAT_R11G11B10_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  dev->CreateTexture2D(&td, nullptr, &r11), own.push_back(r11);
  // 5. BC1, read through a two-channel format: 256 tiles, one used
  td = {4096, 4096, 1, 2, DXGI_FORMAT_BC1_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  for (auto& d : ts) d.SysMemPitch = 4096 * 2;
  dev->CreateTexture2D(&td, ts.data(), &bc1), own.push_back(bc1);
  b = {512, 256, 0, 516, 260, 1};  // the first block of tile 9
  c->UpdateSubresource(bc1, 0, &b, ones.data(), 4096, 0);
  D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
  vd.Format = DXGI_FORMAT_R16_UNORM, vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY, vd.Texture2DArray = {0, 1, 0, 4};
  ID3D11ShaderResourceView *vPool = view(pool, nullptr), *vSmall = view(tiny, nullptr), *vClip = view(clip, nullptr), *vDepth = view(depth, &vd),
                           *vR11 = view(r11, nullptr), *vBc1 = view(bc1, nullptr);
  if (!vPool || !vSmall || !vClip || !vDepth || !vR11 || !vBc1 || !dsv) return Check(false, "zero: test resources");

  void** vt = *reinterpret_cast<void***>(c);
  for (int s = 0; s < gap::kSlotCount; ++s) gap::g_orig[s] = vt[DcsQv_ContextSlot(gap::kSlotNames[s])];
  ID3D11DeviceContext* const oldCtx = gap::g_ctx;
  gap::g_ctx = c, gap::g_on = true;
  gap::BoundaryKind(gap::RegisterKind("zerotilestest:Pass"), true);
  c->VSSetShaderResources(120, 1, &vPool), c->VSSetShaderResources(1, 1, &vSmall);
  c->PSSetShaderResources(0, 1, &vClip), c->PSSetShaderResources(121, 1, &vDepth), c->PSSetShaderResources(126, 1, &vR11);
  c->PSSetShaderResources(127, 1, &vBc1);
  ID3D11ShaderResourceView* mine = vSmall;
  c->CSSetShaderResources(0, 1, &mine);
  auto frame = [&] { zerotiles::Frame(c), gap::H_kDraw(c, 0, 0); };
  frame();
  Check(zerotiles::g_res.empty() && !zerotiles::Wanted(), "zero: with no run nothing is looked at");
  zerotiles::Settings s;
  s.every = 12, s.minMb = 8;
  Check(zerotiles::Start(s, false), "zero: the shaders compile");
  auto settle = [&](uint32_t scans) {
    for (int i = 0; i < 4000 && (zerotiles::g_res.size() < 5 || zerotiles::g_res[4].scans < scans || zerotiles::g_res[0].scans < scans || zerotiles::g_res[1].scans < scans ||
                                 zerotiles::g_res[2].scans < scans); ++i)
      frame(), Sleep(1);
  };
  settle(1);
  c->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
  const uint32_t at = zerotiles::g_res.empty() ? 0 : zerotiles::g_res[0].scans;
  settle(at + 2);
  ID3D11ShaderResourceView* got = nullptr;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  c->CSGetShaderResources(0, 1, &got), c->CSGetShader(&cs, nullptr, nullptr), c->CSGetUnorderedAccessViews(0, 1, &uav);
  Check(got == vSmall && !cs && !uav, "zero: the compute bindings are put back");
  zerotiles::Rel(got), zerotiles::Rel(cs), zerotiles::Rel(uav);
  zerotiles::g_stop = true;
  for (int i = 0; i < 30000 && !zerotiles::g_idle.load(); ++i) zerotiles::Frame(c), Sleep(1);
  Check(zerotiles::g_idle.load() && !zerotiles::g_uav && zerotiles::g_todo.empty(), "zero: the run ends and frees its objects");
  Check(zerotiles::g_res.size() == 5, "zero: the small buffer is left out, the other five are listed");
  if (zerotiles::g_res.size() == 5) {
    const zerotiles::Res &p = zerotiles::g_res[0], &t = zerotiles::g_res[1], &d = zerotiles::g_res[2], &x = zerotiles::g_res[3], &y = zerotiles::g_res[4];
    char m[200];
    snprintf(m, sizeof(m), "zero: buffer: %u of %u tiles never used (expected 509 of 512)", zerotiles::NeverUsed(p), p.tiles);
    Check(p.buffer && p.tiles == 512 && zerotiles::NeverUsed(p) == 509 && p.ever[3] && p.ever[4] && p.ever[511], m);
    snprintf(m, sizeof(m), "zero: BC3 array: %u of %u tiles never used (expected 637 of 640)", zerotiles::NeverUsed(t), t.tiles);
    Check(t.tiles == 640 && zerotiles::NeverUsed(t) == 637 && t.lastZero.size() == 2 && t.lastZero[0] == 320 && t.lastZero[1] == 317, m);
    snprintf(m, sizeof(m), "zero: depth array: %u of %u tiles never used (expected 384 of 512)", zerotiles::NeverUsed(d), d.tiles);
    Check(d.tiles == 512 && zerotiles::NeverUsed(d) == 384 && d.firstZero[2] == 128 && d.lastZero[2] == 0 && d.lastZero[0] == 128, m);
    Check(x.skipped && !x.scans, "zero: a format that cannot be read is counted, not guessed");
    snprintf(m, sizeof(m), "zero: BC1 array: %u of %u tiles never used (expected 255 of 256)", zerotiles::NeverUsed(y), y.tiles);
    Check(y.tiles == 256 && zerotiles::NeverUsed(y) == 255 && y.ever[9], m);
    int lines = 0;
    zerotiles::Report(nullptr, [&](const char*) { ++lines; }, {});
    Check(lines == 6 && zerotiles::g_tier >= 1, "zero: four lines for the resources with 10 MB never used, the sum, the device");
  }

  Strides(dev, c);
  // hdr: a pair texture whose right half is a copy of a box of the source; then one texel of the source changes
  td = {256, 128, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  std::vector<uint32_t> noise(256 * 128 * 2);
  for (size_t i = 0; i < noise.size(); ++i) noise[i] = static_cast<uint32_t>(i * 2654435761u);
  D3D11_SUBRESOURCE_DATA hs{noise.data(), 256 * 8, 0};
  dev->CreateTexture2D(&td, &hs, &hdr), own.push_back(hdr);
  td.Width = 400, td.Height = 100, td.Format = DXGI_FORMAT_R16G16B16A16_TYPELESS;
  dev->CreateTexture2D(&td, nullptr, &pair), own.push_back(pair);
  const D3D11_BOX box{10, 5, 0, 210, 105, 1};
  auto copy = [&] {
    c->CopySubresourceRegion(pair, 0, 200, 0, 0, hdr, 0, &box);
    zerotiles::NoteHdr(1, pair, 200, hdr, 0, box);
  };
  copy();
  Check(!zerotiles::g_twin[1].src, "hdr: with no run nothing is kept");
  Check(zerotiles::Start(s, true), "hdr: started");
  zerotiles::Frame(c);
  auto drain = [&](uint64_t n) {
    for (int i = 0; i < 30000 && zerotiles::g_hdrPairs < n; ++i) zerotiles::Frame(c), Sleep(1);
  };
  copy(), zerotiles::HdrEnd(c), drain(1);
  Check(zerotiles::g_hdrPairs == 1 && zerotiles::g_hdrDiffPairs == 0, "hdr: an untouched source is the same as the copy");
  copy();
  const D3D11_BOX one{209, 104, 0, 210, 105, 1}, out{210, 104, 0, 211, 105, 1};
  const uint32_t w[2] = {1, 2};
  c->UpdateSubresource(hdr, 0, &out, w, 8, 0);  // outside the box: not the copy's business
  zerotiles::HdrEnd(c), drain(2);
  Check(zerotiles::g_hdrPairs == 2 && zerotiles::g_hdrDiffPairs == 0, "hdr: a write outside the box does not count");
  copy(), c->UpdateSubresource(hdr, 0, &one, w, 8, 0), zerotiles::HdrEnd(c), drain(3);
  Check(zerotiles::g_hdrPairs == 3 && zerotiles::g_hdrDiffPairs == 1 && zerotiles::g_hdrDiffTexels == 1, "hdr: one texel written later is found");
  zerotiles::g_hdrStop = true;
  for (int i = 0; i < 30000 && !zerotiles::g_hdrIdle.load(); ++i) zerotiles::Frame(c), Sleep(1);
  Check(zerotiles::g_hdrIdle.load() && !zerotiles::g_twin[1].src, "hdr: the run ends");
  // without the pass timer: HdrEnd alone drives it, from the first frame to the end
  Check(zerotiles::Start(s, true, true), "hdr alone: started");
  for (int i = 0; i < 30000 && zerotiles::g_hdrPairs < 5; ++i) copy(), zerotiles::HdrEnd(c), Sleep(1);
  Check(zerotiles::g_hdrPairs >= 5 && !zerotiles::g_hdrDiffPairs && zerotiles::HdrFrames() >= 5, "hdr alone: compared without a frame open of the pass timer");
  zerotiles::g_hdrStop = true;
  for (int i = 0; i < 30000 && !zerotiles::g_hdrIdle.load(); ++i) zerotiles::HdrEnd(c), Sleep(1);
  Check(zerotiles::g_hdrIdle.load(), "hdr alone: the run ends");
  zerotiles::g_res.clear();
  gap::BoundaryKind(0, false);
  gap::g_on = false, gap::g_ctx = oldCtx;
  c->ClearState();
  for (auto it = own.rbegin(); it != own.rend(); ++it)
    if (*it) (*it)->Release();
  c->Release(), dev->Release();
}

}  // namespace zerotilestest
