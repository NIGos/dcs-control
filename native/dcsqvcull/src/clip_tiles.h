// DCS's ground texture arrays with memory only where something was written (research r1223-n, lead E1). NOT WIRED: no key and no
// hook yet, only the part a hook would call, with its test (test/clip_tiles_test.h). Who writes the arrays, and whether a hook
// sees every write, is what gap_plan.txt's "zero" line counts first (zero_tiles.h: unseen, written_by).
//
// Exact by construction, as long as every write is announced:
//  - All empty tiles share one real tile of zeros, so they read as DCS's own zeros do in every format (an unmapped tile does not: a zero
//    block of BC1 is opaque, an unmapped one reads alpha 0) and on tiled resources tier 1. WARP has tier 1 at feature level 11_0.
//  - BeforeWrite gives a write's tiles memory first, and zeros where the write does not cover the whole tile.
//  - Zeros written from the CPU into a tile without memory need none.
// A write that is not announced is LOST (it lands in the shared tile and shows in every empty one). Nothing can repair that
// afterwards: DCS writes a tile once. So the lever may only run where the count shows no such write.
//
// Time: a mapping call costs 0.07 to 0.15 ms of CPU however many tiles it has (card bench, one slice of 512: 0.25 to 0.31 with
// the pool's growth), so calls are limited, not tiles: from the kMaxCalls-th call of a frame on, the whole slice is mapped at once.
// A write never waits. The pool grows ahead in Frame, by at most one step a frame; in BeforeWrite only when it is empty.
#pragma once

#include <d3d11_2.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace cliptiles {

constexpr UINT kTile = 65536, kGrow = 512, kAhead = 256;  // tiles
constexpr UINT kMaxCalls = 8;                                             // mapping calls a frame before a slice is mapped whole

inline UINT BlockBytes(DXGI_FORMAT f) {  // 0: not one of the formats handled
  const int v = f;
  if ((v >= 70 && v <= 72) || (v >= 79 && v <= 81)) return 8;
  if ((v >= 73 && v <= 78) || (v >= 82 && v <= 84) || (v >= 97 && v <= 99)) return 16;
  return 0;
}

// Only what DCS's arrays are: shader input alone, default usage, no mips, no first content, whole tiles.
inline bool Fits(const D3D11_TEXTURE2D_DESC& d, const D3D11_SUBRESOURCE_DATA* first, UINT minMb) {
  const UINT bb = BlockBytes(d.Format);
  if (!bb || first || d.Usage != D3D11_USAGE_DEFAULT || d.BindFlags != D3D11_BIND_SHADER_RESOURCE || d.CPUAccessFlags || d.MiscFlags) return false;
  if (d.MipLevels != 1 || d.ArraySize < 2 || d.SampleDesc.Count != 1) return false;
  const UINT tw = bb == 8 ? 512 : 256, th = 256;  // texels
  if (d.Width % tw || d.Height % th) return false;
  return (static_cast<uint64_t>(d.Width) * d.Height / 16 * bb * d.ArraySize >> 20) >= minMb;
}

template <class T>
inline void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}

struct Array {
  ID3D11Device2* dev = nullptr;
  ID3D11Texture2D* tex = nullptr;  // the caller's (DCS's): not referenced here
  ID3D11Buffer* pool = nullptr;
  ID3D11Texture2D* zeros = nullptr;  // one row of tiles
  UINT tw = 0, th = 256, tx = 0, ty = 0, slices = 0, bb = 0;
  UINT poolTiles = 0, used = 0;  // `used`: handed out, never given back; pool tile 0 is the shared one
  bool failed = false;           // a tile could not get memory: a write was lost
  std::vector<uint8_t> has;      // per tile: memory of its own
  UINT frameCalls = 0;
  // for the log
  uint64_t calls = 0, wholeSlices = 0, zeroWrites = 0, lateGrows = 0;
  UINT mostCalls = 0;

  ~Array() { Rel(pool), Rel(zeros), Rel(dev); }
  UINT PerSlice() const { return tx * ty; }
  UINT Backed() const { return static_cast<UINT>(std::count(has.begin(), has.end(), uint8_t{1})); }

  bool Grow(UINT tiles, ID3D11DeviceContext2* c) {
    if (FAILED(c->ResizeTilePool(pool, static_cast<UINT64>(poolTiles + tiles) * kTile))) return false;
    poolTiles += tiles;
    return true;
  }
  // Zeros into n tiles of a row. An ordinary copy from a texture of zeros, not CopyTiles: on WARP an UpdateSubresource that follows a
  // CopyTiles into the same tiles can be overwritten by its zeros, flush and barrier or not (found by the test, 2026-12-23).
  void Clear(ID3D11DeviceContext2* c, UINT slice, UINT x, UINT y, UINT n) {
    const D3D11_BOX b{0, 0, 0, n * tw, th, 1};
    c->CopySubresourceRegion(tex, slice, x * tw, y * th, 0, zeros, 0, &b);
  }
  bool Map(ID3D11DeviceContext2* c, const std::vector<D3D11_TILED_RESOURCE_COORDINATE>& at) {
    const UINT n = static_cast<UINT>(at.size());
    if (!n) return true;
    if (poolTiles - used < n) {
      ++lateGrows;
      if (!Grow((std::max)(kGrow, n - (poolTiles - used)), c)) return false;
    }
    std::vector<D3D11_TILE_REGION_SIZE> one(n, {1, FALSE, 0, 0, 0});
    const UINT start = used;
    if (FAILED(c->UpdateTileMappings(tex, n, at.data(), one.data(), pool, 1, nullptr, &start, &n, 0))) return false;
    used += n, ++calls, mostCalls = (std::max)(mostCalls, ++frameCalls);
    for (const auto& t : at) has[t.Subresource * PerSlice() + t.Y * tx + t.X] = 1;
    return true;
  }

  // Before a write into slice `sub`, texels [x0, x1) x [y0, y1); whole subresource: 0, 0, ~0u, ~0u. data: what UpdateSubresource
  // writes, or null when it is not in our hands. False: the write will be lost (no memory), `failed` stays set.
  bool BeforeWrite(ID3D11DeviceContext2* c, UINT sub, UINT x0, UINT y0, UINT x1, UINT y1, const void* data = nullptr, UINT pitch = 0) {
    if (sub >= slices) return true;
    x1 = (std::min)(x1, tx * tw), y1 = (std::min)(y1, ty * th);
    if (x0 >= x1 || y0 >= y1) return true;
    const UINT a = x0 / tw, b = (x1 - 1) / tw, e = y0 / th, f = (y1 - 1) / th;
    std::vector<D3D11_TILED_RESOURCE_COORDINATE> need;
    for (UINT y = e; y <= f; ++y)
      for (UINT x = a; x <= b; ++x)
        if (!has[sub * PerSlice() + y * tx + x]) need.push_back({x, y, 0, sub});
    if (need.empty()) return true;
    if (data && AllZero(data, pitch, (x1 - x0 + 3) / 4 * bb, (y1 - y0 + 3) / 4)) return ++zeroWrites, true;
    if (frameCalls + 1 >= kMaxCalls) {  // the rest of this slice in one call: it makes none again
      need.clear();
      for (UINT y = 0; y < ty; ++y)
        for (UINT x = 0; x < tx; ++x)
          if (!has[sub * PerSlice() + y * tx + x]) need.push_back({x, y, 0, sub});
      ++wholeSlices;
    }
    if (!Map(c, need)) return failed = true, false;
    // zeros where the write leaves some of a new tile as it is: pool memory holds anything
    for (size_t i = 0; i < need.size();) {
      const auto& t = need[i];
      size_t n = 1;
      auto open = [&](const D3D11_TILED_RESOURCE_COORDINATE& q) { return q.X * tw < x0 || q.Y * th < y0 || (q.X + 1) * tw > x1 || (q.Y + 1) * th > y1; };
      if (!open(t)) {
        ++i;
        continue;
      }
      while (i + n < need.size() && need[i + n].Y == t.Y && need[i + n].X == t.X + n && open(need[i + n])) ++n;
      Clear(c, sub, t.X, t.Y, static_cast<UINT>(n));
      i += n;
    }
    return true;
  }
  static bool AllZero(const void* p, UINT pitch, UINT bytes, UINT rows) {
    for (UINT r = 0; r < rows; ++r) {
      const auto* q = static_cast<const uint8_t*>(p) + static_cast<size_t>(r) * pitch;
      if (q[0] || (bytes > 1 && memcmp(q, q + 1, bytes - 1))) return false;
    }
    return true;
  }
  // Every tile gets memory (in doubt: a command list, an entry of the context lost). What was lost before stays lost.
  bool MapAll(ID3D11DeviceContext2* c) {
    std::vector<D3D11_TILED_RESOURCE_COORDINATE> need;
    for (UINT s = 0; s < slices; ++s)
      for (UINT y = 0; y < ty; ++y)
        for (UINT x = 0; x < tx; ++x)
          if (!has[s * PerSlice() + y * tx + x]) need.push_back({x, y, 0, s});
    if (!Map(c, need)) return failed = true, false;
    for (size_t i = 0, n; i < need.size(); i += n) {
      for (n = 1; i + n < need.size() && need[i + n].Subresource == need[i].Subresource && need[i + n].Y == need[i].Y && need[i + n].X == need[i].X + n; ++n) {}
      Clear(c, need[i].Subresource, need[i].X, need[i].Y, static_cast<UINT>(n));
    }
    return true;
  }
  void Frame(ID3D11DeviceContext2* c) {
    frameCalls = 0;
    if (poolTiles - used < kAhead && poolTiles - 1 < has.size()) Grow(kGrow, c);  // a failure here is met again in Map
  }
};

// The array in place of DCS's: a texture with DCS's own description plus the tiled flag, or null: then DCS's create goes on unchanged.
inline std::unique_ptr<Array> Make(ID3D11Device* device, ID3D11DeviceContext2* c, const D3D11_TEXTURE2D_DESC& d, UINT minMb, ID3D11Texture2D** out) {
  *out = nullptr;
  if (!device || !c || !Fits(d, nullptr, minMb)) return nullptr;
  auto a = std::make_unique<Array>();
  D3D11_FEATURE_DATA_D3D11_OPTIONS1 o{};
  if (FAILED(device->QueryInterface(__uuidof(ID3D11Device2), reinterpret_cast<void**>(&a->dev))) ||
      FAILED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1, &o, sizeof(o))) || o.TiledResourcesTier < D3D11_TILED_RESOURCES_TIER_1)
    return nullptr;
  a->bb = BlockBytes(d.Format), a->tw = a->bb == 8 ? 512 : 256;
  a->tx = d.Width / a->tw, a->ty = d.Height / a->th, a->slices = d.ArraySize;
  a->has.assign(static_cast<size_t>(a->PerSlice()) * a->slices, 0);
  D3D11_TEXTURE2D_DESC t = d;
  t.MiscFlags |= D3D11_RESOURCE_MISC_TILED;
  D3D11_BUFFER_DESC p{kGrow * kTile, D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_TILE_POOL, 0};
  D3D11_TEXTURE2D_DESC z = d;
  z.Height = a->th, z.ArraySize = 1;
  const std::vector<uint8_t> none(static_cast<size_t>(a->tx) * kTile, 0);
  const D3D11_SUBRESOURCE_DATA s{none.data(), d.Width / 4 * a->bb, 0};
  ID3D11Texture2D* x = nullptr;
  if (FAILED(device->CreateTexture2D(&t, nullptr, &x)) || FAILED(device->CreateBuffer(&p, nullptr, &a->pool)) || FAILED(device->CreateTexture2D(&z, &s, &a->zeros))) {
    Rel(x);
    return nullptr;
  }
  a->tex = x, a->poolTiles = kGrow;
  UINT tiles = 0;  // the layout must be the one counted here
  D3D11_PACKED_MIP_DESC pk{};
  D3D11_TILE_SHAPE sh{};
  UINT subs = 1;
  D3D11_SUBRESOURCE_TILING st{};
  a->dev->GetResourceTiling(x, &tiles, &pk, &sh, &subs, 0, &st);
  bool ok = tiles == a->has.size() && sh.WidthInTexels == a->tw && sh.HeightInTexels == a->th && st.WidthInTiles == a->tx && st.HeightInTiles == a->ty;
  if (ok) {  // pool tile 0: zeros, in the place of every tile
    a->used = 1;
    const UINT flag = D3D11_TILE_RANGE_REUSE_SINGLE_TILE, start = 0, n = tiles;
    const D3D11_TILED_RESOURCE_COORDINATE k{0, 0, 0, 0};
    const D3D11_TILE_REGION_SIZE r{n, FALSE, 0, 0, 0};
    ok = SUCCEEDED(c->UpdateTileMappings(x, 1, &k, &r, a->pool, 1, &flag, &start, &n, 0));
    if (ok) a->Clear(c, 0, 0, 0, 1);
  }
  if (!ok) {
    Rel(x);
    return nullptr;
  }
  *out = x;
  return a;
}

}  // namespace cliptiles
