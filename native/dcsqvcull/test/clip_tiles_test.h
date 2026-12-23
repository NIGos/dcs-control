// clip_tiles.h on WARP: the tiled array against a plain one after the same writes, byte for byte. Run alone: --shard only:cliptiles. No hardware GPU.
#pragma once

#include "../src/clip_tiles.h"

namespace cliptilestest {

using cliptiles::Rel;

// All slices of both, through staging copies.
size_t Differ(ID3D11Device* dev, ID3D11DeviceContext* c, ID3D11Texture2D* a, ID3D11Texture2D* b, UINT bb, size_t* data) {
  D3D11_TEXTURE2D_DESC d;
  b->GetDesc(&d);
  const UINT slices = d.ArraySize;
  d.ArraySize = 1, d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
  ID3D11Texture2D* s[2] = {};
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &s[0])) || FAILED(dev->CreateTexture2D(&d, nullptr, &s[1]))) return ~size_t{0};
  size_t diff = 0;
  *data = 0;
  for (UINT i = 0; i < slices; ++i) {
    c->CopySubresourceRegion(s[0], 0, 0, 0, 0, a, i, nullptr), c->CopySubresourceRegion(s[1], 0, 0, 0, 0, b, i, nullptr);
    D3D11_MAPPED_SUBRESOURCE m[2]{};
    if (FAILED(c->Map(s[0], 0, D3D11_MAP_READ, 0, &m[0])) || FAILED(c->Map(s[1], 0, D3D11_MAP_READ, 0, &m[1]))) return ~size_t{0};
    for (UINT y = 0; y < d.Height / 4; ++y) {
      const auto *p = static_cast<const uint8_t*>(m[0].pData) + y * m[0].RowPitch, *q = static_cast<const uint8_t*>(m[1].pData) + y * m[1].RowPitch;
      for (UINT x = 0; x < d.Width / 4 * bb; ++x) diff += p[x] != q[x], *data += q[x] != 0;
    }
    c->Unmap(s[0], 0), c->Unmap(s[1], 0);
  }
  Rel(s[0]), Rel(s[1]);
  return diff;
}

void One(ID3D11Device* dev, ID3D11DeviceContext* c, ID3D11DeviceContext2* c2, DXGI_FORMAT fmt, const char* name) {
  char m[220];
  const UINT bb = cliptiles::BlockBytes(fmt), side = 4096, tw = bb == 8 ? 512 : 256;
  D3D11_TEXTURE2D_DESC d{side, side, 1, 3, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  std::vector<uint8_t> none(static_cast<size_t>(side) / 4 * bb * (side / 4), 0);
  std::vector<D3D11_SUBRESOURCE_DATA> first(3, {none.data(), side / 4 * bb, 0});
  ID3D11Texture2D *plain = nullptr, *tiled = nullptr, *src = nullptr;
  dev->CreateTexture2D(&d, first.data(), &plain);
  auto a = cliptiles::Make(dev, c2, d, 8, &tiled);
  snprintf(m, sizeof(m), "clip tiles %s: made", name);
  Check(a && tiled && plain, m);
  if (!a || !tiled || !plain) return Rel(plain), Rel(tiled);
  // a source of noise for copies
  D3D11_TEXTURE2D_DESC sd = d;
  sd.Width = sd.Height = 1024, sd.ArraySize = 1;
  std::vector<uint8_t> noise(static_cast<size_t>(256) * bb * 256);
  uint32_t rnd = 12345;
  auto next = [&] { return rnd = rnd * 1664525u + 1013904223u, rnd >> 8; };
  for (auto& b : noise) b = static_cast<uint8_t>(next() | 1);
  const D3D11_SUBRESOURCE_DATA ns{noise.data(), 256 * bb, 0};
  dev->CreateTexture2D(&sd, &ns, &src);
  size_t data = 0;
  Check(Differ(dev, c, tiled, plain, bb, &data) == 0 && data == 0 && !a->Backed(), (std::string("clip tiles ") + name + ": empty, no tile has memory, reads as zeros").c_str());

  auto upload = [&](UINT sub, UINT x, UINT y, UINT w, UINT h, const uint8_t* from) {
    const D3D11_BOX b{x, y, 0, x + w, y + h, 1};
    const bool ok = a->BeforeWrite(c2, sub, x, y, x + w, y + h, from, 256 * bb);
    c->UpdateSubresource(tiled, sub, &b, from, 256 * bb, 0), c->UpdateSubresource(plain, sub, &b, from, 256 * bb, 0);
    return ok;
  };
  auto copy = [&](UINT sub, UINT x, UINT y, UINT w, UINT h) {
    const D3D11_BOX b{0, 0, 0, w, h, 1};
    const bool ok = a->BeforeWrite(c2, sub, x, y, x + w, y + h);
    c->CopySubresourceRegion(tiled, sub, x, y, 0, src, 0, &b), c->CopySubresourceRegion(plain, sub, x, y, 0, src, 0, &b);
    return ok;
  };
  // zeros into an empty tile, one block, a box across four tiles, a whole tile
  bool ok = upload(0, 0, 0, 64, 64, none.data());
  Check(ok && !a->Backed() && a->zeroWrites == 1, (std::string("clip tiles ") + name + ": zeros into an empty tile need no memory").c_str());
  ok = upload(0, tw + 4, 4, 4, 4, noise.data()) && copy(1, tw - 4, 252, 8, 8) && copy(2, 2 * tw, 512, tw, 256);
  Check(ok && a->Backed() == 6, (std::string("clip tiles ") + name + ": one block takes one tile, a box across a corner four, a whole tile one").c_str());
  size_t bad = Differ(dev, c, tiled, plain, bb, &data);
  snprintf(m, sizeof(m), "clip tiles %s: the same bytes after them (%zu differ, %zu not zero)", name, bad, data);
  Check(!bad && data, m);
  ok = upload(0, tw + 4, 4, 4, 4, none.data());
  Check(ok && !Differ(dev, c, tiled, plain, bb, &data), (std::string("clip tiles ") + name + ": zeros over data are written").c_str());

  // many frames of random writes, few a frame: the calls stay under the limit and no slice is mapped whole
  for (int f = 0; f < 60 && ok; ++f) {
    a->Frame(c2);
    for (int i = 0; i < 3; ++i) {
      const UINT w = 4 * (1 + next() % 100), h = 4 * (1 + next() % 100), x = next() % ((side - w) / 4) * 4, y = next() % ((side - h) / 4) * 4;
      ok = ok && (i & 1 ? upload(next() % 2, x, y, w, h, noise.data()) : copy(next() % 2, x, y, w, h));
    }
  }
  bad = Differ(dev, c, tiled, plain, bb, &data);
  const UINT before = a->Backed();
  snprintf(m, sizeof(m), "clip tiles %s: 180 random writes: %zu bytes differ, %u of %zu tiles have memory, most calls a frame %u", name, bad, before, a->has.size(), a->mostCalls);
  Check(ok && !bad && !a->wholeSlices && a->mostCalls < cliptiles::kMaxCalls && before < a->has.size(), m);

  // a burst into one slice: after the limit the slice is mapped whole, once
  a->Frame(c2);
  const uint64_t c0 = a->calls;
  for (UINT i = 0; i < a->PerSlice() && ok; ++i) ok = copy(2, i % a->tx * tw + 4, i / a->tx * 256 + 4, 4, 4);
  bad = Differ(dev, c, tiled, plain, bb, &data);
  snprintf(m, sizeof(m), "clip tiles %s: a burst of %u writes: %llu mapping calls, %zu bytes differ", name, a->PerSlice(), static_cast<unsigned long long>(a->calls - c0), bad);
  Check(ok && !bad && a->wholeSlices == 1 && a->calls - c0 <= cliptiles::kMaxCalls, m);

  a->Frame(c2);
  ok = a->MapAll(c2);
  bad = Differ(dev, c, tiled, plain, bb, &data);
  Check(ok && !bad && a->Backed() == a->has.size() && !a->failed, (std::string("clip tiles ") + name + ": everything mapped, the same bytes").c_str());
  // the test can see a lost write
  const D3D11_BOX b{0, 0, 0, 64, 64, 1};
  c->CopySubresourceRegion(plain, 2, 0, 0, 0, src, 0, &b);
  Check(Differ(dev, c, tiled, plain, bb, &data) > 0, (std::string("clip tiles ") + name + ": a write into one of them only is seen").c_str());
  a.reset();  // DCS's texture outlives our part of it: the pool stays alive through it
  c->Flush();
  Rel(src), Rel(tiled), Rel(plain);
}

void Run() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11DeviceContext2* c2 = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c)) ||
      FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext2), reinterpret_cast<void**>(&c2))))
    return Check(false, "clip tiles: WARP device");
  D3D11_TEXTURE2D_DESC d{4096, 4096, 1, 12, DXGI_FORMAT_BC3_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  Check(cliptiles::Fits(d, nullptr, 100), "clip tiles: DCS's array fits");
  const D3D11_SUBRESOURCE_DATA some{};
  auto no = [&](auto change) {
    auto x = d;
    change(x);
    return !cliptiles::Fits(x, nullptr, 100);
  };
  Check(!cliptiles::Fits(d, &some, 100) && !cliptiles::Fits(d, nullptr, 1000) && no([](auto& x) { x.MipLevels = 10; }) && no([](auto& x) { x.Usage = D3D11_USAGE_IMMUTABLE; }) &&
            no([](auto& x) { x.BindFlags |= D3D11_BIND_RENDER_TARGET; }) && no([](auto& x) { x.Width = 4100; }) && no([](auto& x) { x.Format = DXGI_FORMAT_R8G8B8A8_UNORM; }) &&
            no([](auto& x) { x.MiscFlags = D3D11_RESOURCE_MISC_SHARED; }),
        "clip tiles: first content, mips, other uses, sizes and formats are left to DCS");
  One(dev, c, c2, DXGI_FORMAT_BC3_UNORM, "BC3");
  One(dev, c, c2, DXGI_FORMAT_BC1_UNORM, "BC1");
  c2->Release(), c->ClearState(), c->Release(), dev->Release();
}

}  // namespace cliptilestest
