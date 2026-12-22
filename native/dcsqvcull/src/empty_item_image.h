// [D3D] EmptyItemSkip's check (empty_item_skip.h Check): two images of a call's targets against each other, to the bit, without a wait for the GPU.
//
// Before (rounds 20261222-1215 and -1254) the check mapped its copies at once: the render thread waited for everything the GPU still had before them, 7 ms for a
// checked call on an RTX 5090 whose frame takes 5.5 ms, at 33 calls a list: 8 to 10 lost frames every 8 s. Now each image is copied into a texture of our own on the GPU
// (a pool, bounded, kept from one list to the next), a strip of both goes into staging textures a frame, and is mapped with DO_NOT_WAIT some frames later.
// A pair counts only when every strip of it was read. One that does not come (kLost frames), a Map that fails or a job let go: never an answer "equal".
//
// D3D11 drops a copy it does not allow without a word, and then two staging textures would be equal for ever. So each format is tried first (Probe): two small textures
// that differ in their last row go the same way, and nothing of a format counts before that difference was found.
//
// Render thread. No dependency on the lever. Included by empty_item_skip.h.
#pragma once

#include <d3d11.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace eiimg {

constexpr uint64_t kPoolMost = 384ull << 20;  // of our textures; one call larger than that alone may still be made when nothing else is held
constexpr uint32_t kStripBytes = 2u << 20;    // of one image in one copy
constexpr int kMakeMost = 2;                  // textures made in one frame (0.06 to 0.12 ms each)
constexpr uint64_t kBig = 8u << 20;           // a texture of more than that is the first one of its frame or waits
constexpr int kStrips = 12;                   // on their way at once
constexpr uint64_t kAhead = 2;                // frames before a strip is asked for the first time
constexpr int kLost = 240;                    // frames after which it is not waited for any more (as the counts' read-back)

struct Tex {
  ID3D11Texture2D* t = nullptr;
  D3D11_TEXTURE2D_DESC d{};
  uint64_t bytes = 0, used = 0;
  bool busy = false;
};
struct Pair {
  Tex *a = nullptr, *b = nullptr;
  int set = 0;    // 0: the lever's making against DCS's; 1: DCS's against DCS's
  UINT next = 0;  // the first row not copied yet
};
struct Job {
  std::vector<Pair> pairs;
  std::vector<Tex*> held;      // all of its textures
  size_t at = 0;               // the pair whose rows are copied
  int open = 0;                // strips on their way
  uint64_t rows[2] = {}, blind[2] = {}, bytes = 0;  // rows that differ; strips that were not read
  uint64_t frame = 0;          // submitted
  DXGI_FORMAT probe = DXGI_FORMAT_UNKNOWN;
  bool done = false;
  bool Blind() const { return blind[0] || blind[1]; }
};
struct Strip {
  Job* job = nullptr;
  int set = 0;
  Tex *a = nullptr, *b = nullptr;
  UINT rows = 0;
  uint64_t frame = 0;
};
enum Probed : int { kNew, kAsked, kGood, kBad };

std::vector<std::unique_ptr<Tex>> g_pool;
std::vector<std::unique_ptr<Job>> g_jobs;
std::vector<Strip> g_strips;
std::unordered_map<int, int> g_probe;  // by format
uint64_t g_held = 0, g_use = 0;        // bytes of the pool; the order of use
int g_madeNow = 0;                     // textures made in this frame
uint64_t g_made = 0;                   // ... in all
inline UINT Texel(DXGI_FORMAT f) { return gbverify::TexelBytes(f); }
template <class V, class F>
void EraseIf(V& v, F f) {
  v.erase(std::remove_if(v.begin(), v.end(), f), v.end());
}

HRESULT MapNow(ID3D11DeviceContext* c, ID3D11Resource* r, UINT flags, D3D11_MAPPED_SUBRESOURCE* m) { return c->Map(r, 0, D3D11_MAP_READ, flags, m); }
HRESULT (*g_map)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAPPED_SUBRESOURCE*) = &MapNow;  // the tests put their own in

inline bool Same(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b) { return a.Width == b.Width && a.Height == b.Height && a.Format == b.Format && a.Usage == b.Usage; }
inline D3D11_TEXTURE2D_DESC DescOf(UINT w, UINT h, DXGI_FORMAT f, bool staging) {
  return {w, h, 1, 1, f, {1, 0}, staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT, 0, staging ? static_cast<UINT>(D3D11_CPU_ACCESS_READ) : 0u, 0};
}
inline void Give(Tex* t) {
  if (t) t->busy = false, t->used = ++g_use;
}
// A free texture of this kind. any: also a new one past the frame's share and the pool's bound. nullptr: none now.
Tex* Take(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& d, bool any, const D3D11_SUBRESOURCE_DATA* init = nullptr) {
  if (!init)
    for (auto& t : g_pool)
      if (!t->busy && Same(t->d, d)) return t->busy = true, t.get();
  const uint64_t bytes = static_cast<uint64_t>(d.Width) * d.Height * Texel(d.Format);
  if (!dev || (!any && g_madeNow >= (bytes > kBig ? 1 : kMakeMost))) return nullptr;
  while (g_held + bytes > kPoolMost) {  // the free one used longest ago goes
    size_t old = g_pool.size();
    for (size_t i = 0; i < g_pool.size(); ++i)
      if (!g_pool[i]->busy && (old == g_pool.size() || g_pool[i]->used < g_pool[old]->used)) old = i;
    if (old == g_pool.size()) break;
    g_held -= g_pool[old]->bytes, g_pool[old]->t->Release();
    g_pool.erase(g_pool.begin() + static_cast<ptrdiff_t>(old));
  }
  if (!any && d.Usage != D3D11_USAGE_STAGING && g_held + bytes > kPoolMost && !g_jobs.empty()) return nullptr;  // the jobs give theirs back; a strip is what they wait for
  auto t = std::make_unique<Tex>();
  if (FAILED(dev->CreateTexture2D(&d, init, &t->t)) || !t->t) return nullptr;
  ++g_madeNow, ++g_made, g_held += bytes;
  t->d = d, t->bytes = bytes, t->busy = true;
  g_pool.push_back(std::move(t));
  return g_pool.back().get();
}
void Finish(Job& j) {
  if (j.done) return;
  j.done = true;
  for (Strip& s : g_strips)
    if (s.job == &j) Give(s.a), Give(s.b), s.job = nullptr;
  EraseIf(g_strips, [](const Strip& s) { return !s.job; });
  j.open = 0;
  for (Tex* t : j.held) Give(t);
  j.held.clear();
}
void Drop(Job* j) {  // its answer is not wanted, or was taken
  Finish(*j);
  EraseIf(g_jobs, [&](const std::unique_ptr<Job>& x) { return x.get() == j; });
}
Job* Submit(std::vector<Pair> pairs, std::vector<Tex*> held, uint64_t frame) {
  g_jobs.push_back(std::make_unique<Job>());
  Job& j = *g_jobs.back();
  j.pairs = std::move(pairs), j.held = std::move(held), j.frame = frame;
  return &j;
}
// Two textures of 16 x 8 that differ in the last texel of the last row; the copy takes the lower half of both.
void Probe(ID3D11Device* dev, DXGI_FORMAT f, uint64_t frame) {
  int& is = g_probe[static_cast<int>(f)];
  if (is != kNew) return;
  const UINT texel = Texel(f);
  std::vector<uint8_t> px(static_cast<size_t>(16) * 8 * texel, 0);
  const D3D11_SUBRESOURCE_DATA d{px.data(), 16 * texel, 0};
  Tex* const a = Take(dev, DescOf(16, 8, f, false), true, &d);
  px[px.size() - texel] = 1;  // the lowest byte: no unused bits there in any format
  Tex* const b = Take(dev, DescOf(16, 8, f, false), true, &d);
  is = a && b ? kAsked : kBad;
  if (is == kBad) return Give(a), Give(b);
  Job* const j = Submit({Pair{a, b, 0, 4}}, {a, b}, frame);
  j->probe = f;
}
inline bool X24(DXGI_FORMAT f) { return f >= DXGI_FORMAT_R32G8X24_TYPELESS && f <= DXGI_FORMAT_X32_TYPELESS_G8X24_UINT; }
// Rows that differ. The 24 unused bits beside a 32-bit depth with stencil do not count.
uint64_t RowsOther(const D3D11_MAPPED_SUBRESOURCE& a, const D3D11_MAPPED_SUBRESOURCE& b, size_t row, UINT rows, bool x24) {
  uint64_t n = 0;
  for (UINT y = 0; y < rows; ++y) {
    const auto* p = static_cast<const uint8_t*>(a.pData) + static_cast<size_t>(y) * a.RowPitch;
    const auto* q = static_cast<const uint8_t*>(b.pData) + static_cast<size_t>(y) * b.RowPitch;
    bool other = memcmp(p, q, row) != 0;
    if (other && x24) {
      other = false;
      for (size_t i = 0; i < row && !other; i += 8) {
        uint64_t u, v;
        memcpy(&u, p + i, 8), memcpy(&v, q + i, 8);
        other = (u ^ v) << 24 != 0;
      }
    }
    n += other;
  }
  return n;
}
// 1 read, 0 not there yet, -1 lost.
int Read(ID3D11DeviceContext* c, Strip& s, uint64_t frame, bool wait) {
  const UINT flags = wait ? 0u : static_cast<UINT>(D3D11_MAP_FLAG_DO_NOT_WAIT);
  D3D11_MAPPED_SUBRESOURCE m[2] = {};
  const auto late = [&](HRESULT hr) { return hr == DXGI_ERROR_WAS_STILL_DRAWING && !wait && frame - s.frame < static_cast<uint64_t>(kLost) ? 0 : -1; };
  if (const HRESULT hr = g_map(c, s.b->t, flags, &m[1]); FAILED(hr)) return late(hr);  // copied after the other: when it is there, both are
  if (const HRESULT hr = g_map(c, s.a->t, flags, &m[0]); FAILED(hr)) return c->Unmap(s.b->t, 0), late(hr);
  const size_t row = static_cast<size_t>(s.a->d.Width) * Texel(s.a->d.Format);
  const uint64_t n = RowsOther(m[0], m[1], row, s.rows, X24(s.a->d.Format));
  c->Unmap(s.a->t, 0), c->Unmap(s.b->t, 0);
  s.job->rows[s.set] += n, s.job->bytes += row * s.rows;
  return 1;
}
void Ended(Job& j) {
  if (j.done || j.open || (j.at < j.pairs.size() && !j.Blind())) return;
  if (j.probe != DXGI_FORMAT_UNKNOWN) g_probe[static_cast<int>(j.probe)] = !j.Blind() && j.rows[0] == 1 ? kGood : kBad;
  Finish(j);
}
// Once a frame: what has come is compared, and the next strips are copied, `most` bytes of an image each. wait: everything that is asked for, now.
void Pump(ID3D11DeviceContext* c, uint64_t frame, uint32_t most, bool wait = false) {
  g_madeNow = 0;
  if (g_jobs.empty()) return;
  ID3D11Device* dev = nullptr;
  c->GetDevice(&dev);
  for (;;) {
    uint64_t did = 0;
    for (size_t i = 0; i < g_strips.size() && (wait || did < most);) {
      Strip& s = g_strips[i];
      if (!wait && frame - s.frame < kAhead) break;  // in their order
      const uint64_t bytes = static_cast<uint64_t>(s.a->d.Width) * Texel(s.a->d.Format) * s.rows;
      const int r = Read(c, s, frame, wait);
      if (!r) break;
      did += bytes;
      Job* const j = s.job;
      if (r < 0) ++j->blind[s.set];
      --j->open, Give(s.a), Give(s.b);
      g_strips.erase(g_strips.begin() + static_cast<ptrdiff_t>(i));
    }
    for (auto& j : g_jobs) Ended(*j);
    uint32_t sent = 0;
    bool room = true;
    for (size_t k = 0; k < g_jobs.size() && room && (wait || sent < most); ++k) {
      Job& j = *g_jobs[k];
      while (!j.done && !j.Blind() && j.at < j.pairs.size() && room && (wait || sent < most)) {
        Pair& p = j.pairs[j.at];
        const D3D11_TEXTURE2D_DESC& d = p.a->d;
        if (j.probe == DXGI_FORMAT_UNKNOWN) {
          const int is = g_probe[static_cast<int>(d.Format)];
          if (is == kBad) ++j.blind[p.set];
          if (is == kBad || is == kAsked) break;
          if (is == kNew) {
            Probe(dev, d.Format, frame);
            break;  // g_jobs may have moved: the probe's own turn comes with the next round
          }
        }
        const uint32_t row = d.Width * Texel(d.Format);
        const UINT high = (std::min)(d.Height, (std::max)(1u, kStripBytes / row)), rows = (std::min)(high, d.Height - p.next);
        const D3D11_TEXTURE2D_DESC sd = DescOf(d.Width, high, d.Format, true);
        room = wait || static_cast<int>(g_strips.size()) < kStrips;
        Tex* const a = room ? Take(dev, sd, wait) : nullptr;
        Tex* const b = a ? Take(dev, sd, wait) : nullptr;
        if (!b) {
          Give(a), room = false;
          if (wait) ++j.blind[p.set];
          break;
        }
        const D3D11_BOX box{0, p.next, 0, d.Width, p.next + rows, 1};
        c->CopySubresourceRegion(a->t, 0, 0, 0, 0, p.a->t, 0, &box), c->CopySubresourceRegion(b->t, 0, 0, 0, 0, p.b->t, 0, &box);
        g_strips.push_back({&j, p.set, a, b, rows, frame});
        ++j.open, sent += row * rows, p.next += rows;
        if (p.next >= d.Height) ++j.at;
      }
    }
    for (auto& j : g_jobs) Ended(*j);
    EraseIf(g_jobs, [](const std::unique_ptr<Job>& j) { return j->done && j->probe != DXGI_FORMAT_UNKNOWN; });
    if (!wait || std::all_of(g_jobs.begin(), g_jobs.end(), [](const std::unique_ptr<Job>& j) { return j->done; })) break;
  }
  if (dev) dev->Release();
}
void Trim() {  // the free ones go
  EraseIf(g_pool, [](const std::unique_ptr<Tex>& t) {
    if (t->busy) return false;
    g_held -= t->bytes, t->t->Release();
    return true;
  });
}
void Clear() {  // all: nothing uses them any more
  for (auto& j : g_jobs) Finish(*j);
  g_jobs.clear(), g_strips.clear();
  for (auto& t : g_pool) t->busy = false;
  Trim();
  g_probe.clear(), g_madeNow = 0;
}

}  // namespace eiimg
