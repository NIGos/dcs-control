// Watch over DCS's ground texture arrays from their creation on (research r1223-n, lead E1; [D3D] TerrainTilesWatch, default 0 =
// nothing installed). Counts only; DCS gets its own texture and its own calls, unchanged.
//
// A lever that gives a tile memory at its first write (clip_tiles.h) loses every write it does not see, the ones made while the
// terrain loads above all. So this notes each such array when DCS creates it (first content given or not) and marks the tiles of
// every write seen since: UpdateSubresource(1), CopyResource, CopySubresourceRegion(1) on DCS's immediate context, through the
// empty skip's write watch (empty_skip_watch.h: a second set of hooks in those entries could close a hook cycle).
// The proof is the tile scan (zero_tiles.h, plan line "zero"). DCS uploads each slice whole while the terrain loads (round 20261224-0539),
// which marks every tile, so the count starts afresh at a run's first scan (Restart): a tile that was zero in a scan and holds data in a
// later one, with no write seen since the first, is "unexplained". One means no GO, unless the write watch had a gap while the array
// lived (a command list of DCS's, an entry lost): then the write may have gone past the watch alone.
//
// The write watch is put in by the first pass DCS draws with the key on, so before a mission's terrain when DCS shows its menu
// first; with a mission given at DCS's start it may come too late, and the line then says so (hooked=0 at creation).
// Included before zero_tiles.h; the device hook is in clip_watch_hook.h (needs d3ds, vbpin, eswatch).
#pragma once

#include <atomic>
#include <new>
#include <set>
#include <string>

#include "clip_tiles.h"

namespace clipwatch {

constexpr int kMax = 32;  // arrays a session


// DCS's own settings give a BC1 array of 80 MB beside two of 192 MB, so 64 is the line.
inline bool Wanted(const D3D11_TEXTURE2D_DESC& d) { return cliptiles::Fits(d, nullptr, 64) && d.Width == d.Height && d.Width >= 4096; }

struct Arr {
  std::atomic<const void*> tex{nullptr};  // a key only, null once DCS's texture is gone
  D3D11_TEXTURE2D_DESC d{};
  UINT tw = 0, tx = 0, ty = 0;
  bool first = false;    // DCS gave content at creation
  bool hooked = false;   // the write watch was in then
  std::vector<uint8_t> wrote;
  uint64_t updates = 0, copies = 0, discards = 0, gaps = 0;
  uint64_t frame = ~0ull;
  UINT frameTiles = 0, mostTiles = 0, frameCalls = 0, mostCalls = 0;  // tiles new in a frame, and calls
  DWORD madeBy = 0;
  std::set<const void*> from;  // return addresses, at most 16 (the report names their modules)
};
Arr g_a[kMax];
std::atomic<int> g_n{0};
std::atomic<int> g_missed{0};  // more arrays than places
SRWLOCK g_lock = SRWLOCK_INIT;  // g_a's counts: the render thread writes, a loader thread may, the worker reads
std::atomic<uint64_t> g_frameNo{0};

// d3d11 releases private data with the texture: the address may come back as another one.
struct Gone final : IUnknown {
  std::atomic<ULONG> n{1};
  int i;
  explicit Gone(int k) : i(k) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
    if (r != __uuidof(IUnknown)) return *o = nullptr, E_NOINTERFACE;
    return *o = this, AddRef(), S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++n; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG k = --n;
    if (!k) g_a[i].tex.store(nullptr), delete this;
    return k;
  }
};
constexpr GUID kGone = {0x5d1c7b0e, 0x3a52, 0x4f6b, {0x9e, 0x11, 0x62, 0x0c, 0x4b, 0x7f, 0xa8, 0x35}};

inline int Find(const void* t) {
  if (!t) return -1;
  for (int i = 0, n = g_n.load(std::memory_order_acquire); i < n; ++i)
    if (g_a[i].tex.load(std::memory_order_relaxed) == t) return i;
  return -1;
}
// A texture DCS has just been given.
inline void Created(ID3D11Texture2D* t, const D3D11_TEXTURE2D_DESC& d, bool first, bool hooked) {
  if (!t || !Wanted(d)) return;
  AcquireSRWLockExclusive(&g_lock);
  const int i = g_n.load();
  if (i < kMax) {
    Arr& a = g_a[i];
    const UINT bb = cliptiles::BlockBytes(d.Format);
    a.d = d, a.first = first, a.hooked = hooked, a.madeBy = GetCurrentThreadId();
    a.tw = bb == 8 ? 512 : 256, a.tx = d.Width / a.tw, a.ty = d.Height / 256;
    a.wrote.assign(static_cast<size_t>(a.tx) * a.ty * d.ArraySize, 0);
    if (Gone* g = new (std::nothrow) Gone(i)) {
      if (SUCCEEDED(t->SetPrivateDataInterface(kGone, g))) a.tex = t, g_n.store(i + 1, std::memory_order_release);
      g->Release();
    }
  } else {
    g_missed.fetch_add(1);
  }
  ReleaseSRWLockExclusive(&g_lock);
}
// Before a write of DCS's context. w == 0: the whole subresource; sub ~0u: the whole resource. discard: the content is given up.
inline void OnWrite(const void* res, UINT sub, UINT x, UINT y, UINT w, UINT h, bool copy, const void* caller, bool discard = false) {
  const int i = Find(res);
  if (i < 0) return;
  AcquireSRWLockExclusive(&g_lock);
  Arr& a = g_a[i];
  if (discard) {
    ++a.discards;
  } else {
    ++(copy ? a.copies : a.updates);
    if (a.from.size() < 16) a.from.insert(caller);
    const uint64_t f = g_frameNo.load(std::memory_order_relaxed);
    if (a.frame != f) a.frame = f, a.frameTiles = a.frameCalls = 0;
    a.mostCalls = (std::max)(a.mostCalls, ++a.frameCalls);
    if (!w) x = y = 0, w = a.d.Width, h = a.d.Height;
    const UINT x1 = (std::min)(x + w, a.d.Width), y1 = (std::min)(y + h, a.d.Height);
    if (x < x1 && y < y1)
      for (UINT s = sub == ~0u ? 0 : sub, e = sub == ~0u ? a.d.ArraySize : (std::min)(sub + 1, a.d.ArraySize); s < e; ++s)
        for (UINT ty = y / 256; ty <= (y1 - 1) / 256; ++ty)
          for (UINT tx = x / a.tw; tx <= (x1 - 1) / a.tw; ++tx) {
            uint8_t& b = a.wrote[(static_cast<size_t>(s) * a.ty + ty) * a.tx + tx];
            if (!b) b = 1, ++a.frameTiles;
          }
    a.mostTiles = (std::max)(a.mostTiles, a.frameTiles);
  }
  ReleaseSRWLockExclusive(&g_lock);
}
inline void OnGap(const char*) {
  AcquireSRWLockExclusive(&g_lock);
  for (int i = 0, n = g_n.load(); i < n; ++i)
    if (g_a[i].tex.load()) ++g_a[i].gaps;
  ReleaseSRWLockExclusive(&g_lock);
}
// The tile scan's first look at the array in a run: what was written before says nothing about a write that is missed from here on.
struct Before {
  size_t tiles = 0, all = 0;
  uint64_t writes = 0, gaps = 0;
};
inline Before Restart(int i) {
  AcquireSRWLockExclusive(&g_lock);
  Arr& a = g_a[i];
  const Before b{static_cast<size_t>(std::count(a.wrote.begin(), a.wrote.end(), uint8_t{1})), a.wrote.size(), a.updates + a.copies, a.gaps};
  std::fill(a.wrote.begin(), a.wrote.end(), uint8_t{0});
  a.from.clear(), a.updates = a.copies = a.discards = a.gaps = 0, a.frame = ~0ull, a.mostTiles = a.mostCalls = 0;
  ReleaseSRWLockExclusive(&g_lock);
  return b;
}
inline std::vector<uint8_t> Written(int i) {
  AcquireSRWLockShared(&g_lock);
  std::vector<uint8_t> w = g_a[i].wrote;
  ReleaseSRWLockShared(&g_lock);
  return w;
}
inline bool Wrote(int i, size_t tile) { return i >= 0 && tile < g_a[i].wrote.size() && g_a[i].wrote[tile]; }

template <class L>
void Report(L&& log, bool hookIn, const char* watch) {
  AcquireSRWLockShared(&g_lock);
  std::vector<std::string> out;
  char b[640];
  const int n = g_n.load();
  snprintf(b, sizeof(b), "terrain tiles watch: %d ground arrays seen at creation, %d past the list; device hook %s; %s", n, g_missed.load(), hookIn ? "in" : "NOT in", watch);
  out.push_back(b);
  for (int i = 0; i < n; ++i) {
    const Arr& a = g_a[i];
    std::set<std::string> by;
    for (const void* p : a.from) {
      HMODULE m = nullptr;
      char path[MAX_PATH] = {};
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(p), &m);
      if (m) GetModuleFileNameA(m, path, MAX_PATH);
      const char* const f = strrchr(path, '\\');
      by.insert(m ? (f ? f + 1 : path) : "?");
    }
    std::string who;
    for (const auto& s : by) who += (who.empty() ? "" : " ") + s;
    const size_t w = static_cast<size_t>(std::count(a.wrote.begin(), a.wrote.end(), uint8_t{1}));
    snprintf(b, sizeof(b),
             "terrain tiles watch: #%d %ux%u x%u fmt %d %s, content at creation %d, write watch in then %d, gaps since %llu; tiles written %zu of %zu, "
             "updates %llu, copies %llu, discards %llu; most in a frame: %u new tiles, %u calls; by %s",
             i, a.d.Width, a.d.Height, a.d.ArraySize, static_cast<int>(a.d.Format), a.tex.load() ? "alive" : "gone", a.first, a.hooked, static_cast<unsigned long long>(a.gaps), w, a.wrote.size(),
             static_cast<unsigned long long>(a.updates), static_cast<unsigned long long>(a.copies), static_cast<unsigned long long>(a.discards), a.mostTiles, a.mostCalls, who.empty() ? "nobody" : who.c_str());
    out.push_back(b);
  }
  ReleaseSRWLockShared(&g_lock);
  for (const auto& s : out) log(s.c_str());
}
inline void ResetForTests() {
  for (int i = 0; i < g_n.load(); ++i) {
    Arr& a = g_a[i];
    a.tex = nullptr, a.wrote.clear(), a.from.clear();
    a.updates = a.copies = a.discards = a.gaps = 0, a.frame = ~0ull, a.frameTiles = a.mostTiles = a.frameCalls = a.mostCalls = 0;
  }
  g_n = 0, g_missed = 0;
}

}  // namespace clipwatch
