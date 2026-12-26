// GPU map, part 4: what DCS's large resources really hold (research r1223-n, leads E1, E2, E7 and K2). DEVELOPMENT ONLY:
// runs from gap_plan.txt lines "zero <frames> [every N] [min MB]" and "hdr <frames>" ([GapDev] Enable, default 0).
// Measure only: DCS's resources and bindings are left as they were; a scanned frame is a hitch.
//
// zero: every N frames the resources of MB and above that DCS's draws bind to the vertex or pixel stage are listed, and
// over the next frames (one resource a frame) every 64 KiB tile of them is read: all zero or not. A tile that was zero in
// every scan is one a tiled resource (D3D11.2) need not back. D3D does not promise that a new texture is zero, so a tile
// that is not zero may still never have been written. "zero in every scan" is what the leads can save; "zero now" also
// counts tiles that were used and cleared.
// Writes: every copy, upload and depth clear of DCS's context into a listed resource (gpu_pass_timing.h's hooks call OnWrite
// and OnClear) marks its tiles, with the DCS module that made the call. A tile that held zeros in one scan and data in the next
// without a write seen in between is counted ("unseen"): a lever that gives tiles memory at their first write would lose it.
// Resources bound to compute are listed at a dispatch; what a shader writes through a UAV has no tile (uav_dispatches only).
// Not covered: draws replayed from command lists (recorders off for this), formats
// without an unsigned twin to copy into (counted), mips smaller than a tile (counted as used).
//
// hdr: Far depth's second copy of a focus view's HDR picture (fixation_depth.h, at the ToneMappingPass begin) against
// DCS's own texture after xrEndFrame: the number of texels that differ in any bit. 0 = nobody wrote it in between.
//
// Included once from main.cpp's anonymous namespace (features.inc) before gap_ablate.h, whose draw hooks call OnDraw.
#pragma once

namespace zerotiles {

using Ctx = ID3D11DeviceContext;
constexpr UINT kTile = 65536, kRegion = 2048, kChunk = 16u << 20;
constexpr UINT kMaxTiles = 1u << 17;  // 8 GB in one resource
constexpr UINT kMaxStride = 2048;  // D3D11's limit for a structured buffer
constexpr int kReadRing = 4;
// {5B0E7C1A-6D0B-4B6E-9C55-0E4A1223E100}: our number on a resource (a pointer can be reused after a release)
constexpr GUID kIdGuid = {0x5b0e7c1a, 0x6d0b, 0x4b6e, {0x9c, 0x55, 0x0e, 0x4a, 0x12, 0x23, 0xe1, 0x00}};

inline bool HasAlpha(DXGI_FORMAT f) {  // of the unsigned twins; a load fills a missing alpha with 1, not 0
  return f == DXGI_FORMAT_R32G32B32A32_UINT || f == DXGI_FORMAT_R16G16B16A16_UINT || f == DXGI_FORMAT_R10G10B10A2_UINT ||
         f == DXGI_FORMAT_R8G8B8A8_UINT;
}
struct Shape {  // how a format is read: `fmt` unsigned twin, `bits` per element, `block` texels per element side
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT bits = 0, block = 1;
};
inline Shape ShapeOf(DXGI_FORMAT f) {
  const int v = f;
  if ((v >= 70 && v <= 72) || (v >= 79 && v <= 81)) return {DXGI_FORMAT_R32G32_UINT, 64, 4};
  if ((v >= 73 && v <= 78) || (v >= 82 && v <= 84) || (v >= 94 && v <= 99)) return {DXGI_FORMAT_R32G32B32A32_UINT, 128, 4};
  if (v >= 1 && v <= 4) return {DXGI_FORMAT_R32G32B32A32_UINT, 128, 1};
  if (v >= 9 && v <= 14) return {DXGI_FORMAT_R16G16B16A16_UINT, 64, 1};
  if (v >= 15 && v <= 18) return {DXGI_FORMAT_R32G32_UINT, 64, 1};
  if (v >= 23 && v <= 25) return {DXGI_FORMAT_R10G10B10A2_UINT, 32, 1};
  if (v >= 27 && v <= 32) return {DXGI_FORMAT_R8G8B8A8_UINT, 32, 1};
  if (v >= 33 && v <= 38) return {DXGI_FORMAT_R16G16_UINT, 32, 1};
  if (v >= 39 && v <= 43) return {DXGI_FORMAT_R32_UINT, 32, 1};
  if (v >= 48 && v <= 52) return {DXGI_FORMAT_R8G8_UINT, 16, 1};
  if (v >= 53 && v <= 59) return {DXGI_FORMAT_R16_UINT, 16, 1};
  if (v >= 60 && v <= 64) return {DXGI_FORMAT_R8_UINT, 8, 1};
  return {};
}
// A 64 KiB tile in elements (D3D11's standard tile shapes).
inline void TileOf(UINT bits, UINT* w, UINT* h) {
  *w = bits <= 16 ? 256 : bits <= 64 ? 128 : 64;
  *h = kTile * 8 / bits / *w;
}

struct Part {  // a mip of a slice, or a buffer
  UINT sub, slice, w, h, tx, ty, first;  // elements, tiles, first tile
};
struct Res {
  bool buffer = false;
  UINT w = 0, h = 0, arr = 1, mips = 1, bind = 0, misc = 0, stride = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  Shape shape;
  uint64_t bytes = 0, tilesBytes = 0;
  UINT tiles = 0;
  std::vector<Part> parts;
  std::vector<uint8_t> ever;           // per tile: not zero in some scan
  std::vector<uint32_t> firstZero, lastZero;  // zero tiles per slice (buffers: one)
  uint32_t scans = 0, zeroNow = 0, draws = 0, lastFrame = ~0u;
  std::set<int> kinds;
  std::string name;
  int usage = 0, watch = -1;  // clip_watch.h's number of the array, seen since its creation
  bool counted = false;        // that count began afresh at this run's first scan
  uint32_t unexplained = 0;    // tiles that went from zero to data with no write seen by that watch since the first scan
  std::vector<uint8_t> wrote, since, zeroBefore;  // per tile: written in this run; since the last scan's copies; zero in the last result
  uint32_t writes = 0, clears = 0, clearsZero = 0, depthDraws = 0, uavs = 0, unseen = 0;
  uint32_t frame = ~0u, frameTiles = 0, frameCalls = 0, mostTiles = 0, mostCalls = 0, framesWritten = 0;  // fresh tiles (not written before in this run) and calls a frame
  std::set<std::string> from;  // the modules that wrote
  bool skipped = false;
};

struct Settings {
  int every = 600, minMb = 32;
};
Settings g_set;
std::atomic<uint32_t> g_hdrFrames{0};
inline uint32_t HdrFrames() { return g_hdrFrames.load(std::memory_order_relaxed); }
std::atomic<bool> g_run{false}, g_stop{false}, g_idle{true}, g_hdrRun{false}, g_hdrStop{false}, g_hdrIdle{true};
std::string g_error;
bool g_own = false;       // our own copies pass the same hooks
bool g_hdrAlone = false;  // hdr without the pass timer: its hooks keep Far depth from copying (round 20261223-0640). HdrEnd drives the frames
bool g_list = false;  // this frame's draws are looked at
uint32_t g_frame = 0, g_listed = 0, g_scans = 0, g_lost = 0, g_drain = 0;
uint64_t g_lists = 0;
std::vector<Res> g_res;
uint32_t g_run_no = 0;  // a number left on a resource counts for its own run only
std::vector<std::pair<uint32_t, ID3D11Resource*>> g_todo;  // referenced until scanned
ID3DBlob* g_code[3] = {};
ID3D11ComputeShader* g_cs[3] = {};
ID3D11Buffer *g_out = nullptr, *g_cb = nullptr, *g_raw = nullptr;
ID3D11UnorderedAccessView* g_uav = nullptr;
ID3D11ShaderResourceView* g_rawSrv = nullptr;
struct Read {
  ID3D11Buffer* b = nullptr;
  bool busy = false;
  uint32_t id = 0;  // the resource; ~0u: hdr
  uint64_t no = 0;  // its place in the order of the copies: results are taken in that order (a newer scan judged first counts writes as unseen)
  std::vector<uint8_t> judge;  // the resource's tiles written between the scan before and this one
  std::vector<uint8_t> watched;  // clip_watch.h: its tiles written between the first scan and this one
} g_read[kReadRing];
uint64_t g_readNo = 0;
int g_level = 0, g_tier = -1;  // what a tiled lever would have to work with
ID3D11Device* g_dev = nullptr;  // borrowed: alive while DCS renders
// hdr
struct Twin {
  ID3D11Texture2D *ours = nullptr, *src = nullptr;  // referenced for the frame
  UINT x = 0, sub = 0;
  D3D11_BOX box{};
} g_twin[2];
uint64_t g_hdrPairs = 0, g_hdrDiffPairs = 0, g_hdrDiffTexels = 0, g_hdrSkipped = 0;

template <class T>
inline void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}

const char kCs[] =
    "RWByteAddressBuffer o:register(u0);cbuffer k:register(b0){uint first;uint tx;uint tw;uint th;uint w;uint h;uint alpha;uint pad;}"
    "\n#if MODE==0\n"
    "Texture2D<uint4> A:register(t0);[numthreads(8,8,1)]void main(uint3 i:SV_DispatchThreadID){"
    "if(i.x<w&&i.y<h&&any(A[i.xy]*uint4(1,1,1,alpha))){uint x;o.InterlockedOr((first+i.y/th*tx+i.x/tw)*4,1,x);}}"
    "\n#elif MODE==1\n"
    "ByteAddressBuffer A:register(t0);[numthreads(64,1,1)]void main(uint3 i:SV_DispatchThreadID){"
    "uint a=i.x*16;if(a<w&&any(A.Load4(a+tx))){uint x;o.InterlockedOr((first+a/65536)*4,1,x);}}"  // tx: where the chunk starts in the copy
    "\n#else\n"
    "Texture2D<uint4> A:register(t0),B:register(t1);[numthreads(8,8,1)]void main(uint3 i:SV_DispatchThreadID){"
    "if(i.x<w&&i.y<h&&any(A[i.xy]!=B[i.xy])){uint x;o.InterlockedAdd(first*4,1,x);}}"
    "\n#endif\n";

// Plan thread: compiles only (objects are made on the render thread).
inline bool Compile() {
  HMODULE m = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  auto f = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!f) return g_error = "d3dcompiler_47.dll not available", false;
  for (int i = 0; i < 3; ++i) {
    if (g_code[i]) continue;
    const char* const mode[] = {"0", "1", "2"};
    const D3D_SHADER_MACRO def[] = {{"MODE", mode[i]}, {nullptr, nullptr}};
    ID3DBlob* e = nullptr;
    const HRESULT hr = f(kCs, sizeof(kCs) - 1, "zero_tiles", def, nullptr, "main", "cs_5_0", 0, 0, &g_code[i], &e);
    if (FAILED(hr)) g_error = e ? static_cast<const char*>(e->GetBufferPointer()) : "compile failed";
    Rel(e);
    if (FAILED(hr)) return false;
  }
  return true;
}

inline bool Prepare(Ctx* c) {
  if (g_uav) return true;
  c->GetDevice(&g_dev);
  if (!g_dev) return false;
  g_dev->Release();
  D3D11_FEATURE_DATA_D3D11_OPTIONS1 o1{};
  g_level = g_dev->GetFeatureLevel(), g_tier = SUCCEEDED(g_dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1, &o1, sizeof(o1))) ? o1.TiledResourcesTier : -1;
  bool ok = true;
  for (int i = 0; i < 3; ++i)
    ok = ok && SUCCEEDED(g_dev->CreateComputeShader(g_code[i]->GetBufferPointer(), g_code[i]->GetBufferSize(), nullptr, &g_cs[i]));
  D3D11_BUFFER_DESC d{kMaxTiles * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
  ok = ok && SUCCEEDED(g_dev->CreateBuffer(&d, nullptr, &g_out));
  D3D11_BUFFER_DESC s{kMaxTiles * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  for (Read& r : g_read) ok = ok && SUCCEEDED(g_dev->CreateBuffer(&s, nullptr, &r.b));
  D3D11_BUFFER_DESC k{32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  ok = ok && SUCCEEDED(g_dev->CreateBuffer(&k, nullptr, &g_cb));
  D3D11_BUFFER_DESC r{kChunk + 2 * kMaxStride + 16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
  ok = ok && SUCCEEDED(g_dev->CreateBuffer(&r, nullptr, &g_raw));
  D3D11_SHADER_RESOURCE_VIEW_DESC v{};
  v.Format = DXGI_FORMAT_R32_TYPELESS, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
  v.BufferEx.NumElements = (kChunk + 2 * kMaxStride + 16) / 4, v.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
  ok = ok && SUCCEEDED(g_dev->CreateShaderResourceView(g_raw, &v, &g_rawSrv));
  D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
  u.Format = DXGI_FORMAT_R32_TYPELESS, u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  u.Buffer.NumElements = kMaxTiles, u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
  ok = ok && SUCCEEDED(g_dev->CreateUnorderedAccessView(g_out, &u, &g_uav));
  if (!ok) g_error = "device objects not created";
  return ok;
}

inline void DropTwins() {
  for (Twin& t : g_twin) Rel(t.ours), Rel(t.src);
}
inline void FreeAll() {
  for (auto& t : g_todo) t.second->Release();
  g_todo.clear();
  DropTwins();
  for (Read& r : g_read) Rel(r.b), r.busy = false;
  for (auto*& p : g_cs) Rel(p);
  Rel(g_uav), Rel(g_out), Rel(g_cb), Rel(g_rawSrv), Rel(g_raw);
  g_dev = nullptr;
}

// Compute bindings and predication as they stand, put back at the end.
struct Keep {
  Ctx* c;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* ci[256];
  UINT nCi = 256;
  ID3D11ShaderResourceView* srv[2] = {};
  ID3D11UnorderedAccessView* uav = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11Predicate* pred = nullptr;
  BOOL pv = FALSE;
  explicit Keep(Ctx* x) : c(x) {
    c->CSGetShader(&cs, ci, &nCi);
    c->CSGetShaderResources(0, 2, srv);
    c->CSGetUnorderedAccessViews(0, 1, &uav);
    c->CSGetConstantBuffers(0, 1, &cb);
    c->GetPredication(&pred, &pv);
    if (pred) c->SetPredication(nullptr, FALSE);
  }
  ~Keep() {
    const UINT keep = ~0u;
    c->CSSetUnorderedAccessViews(0, 1, &uav, &keep);
    c->CSSetShaderResources(0, 2, srv);
    c->CSSetConstantBuffers(0, 1, &cb);
    c->CSSetShader(cs, nCi ? ci : nullptr, nCi);
    if (pred) c->SetPredication(pred, pv);
    Rel(cs), Rel(uav), Rel(cb), Rel(pred), Rel(srv[0]), Rel(srv[1]);
    for (UINT i = 0; i < nCi; ++i) ci[i]->Release();
  }
  Keep(const Keep&) = delete;
  Keep& operator=(const Keep&) = delete;
};

inline void Go(Ctx* c, int mode, ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b, const UINT (&k)[8], UINT gx, UINT gy) {
  ID3D11ShaderResourceView *v[2] = {a, b}, *none[2] = {};
  c->UpdateSubresource(g_cb, 0, nullptr, k, 0, 0);
  c->CSSetShader(g_cs[mode], nullptr, 0);
  c->CSSetConstantBuffers(0, 1, &g_cb);
  c->CSSetShaderResources(0, 2, v);
  c->CSSetUnorderedAccessViews(0, 1, &g_uav, nullptr);
  c->Dispatch(gx, gy, 1);
  ID3D11UnorderedAccessView* nu = nullptr;
  c->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
  c->CSSetShaderResources(0, 2, none);
}
inline bool Scratch(UINT w, UINT h, DXGI_FORMAT f, ID3D11Texture2D** t, ID3D11ShaderResourceView** v) {
  D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  return SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, t)) && SUCCEEDED(g_dev->CreateShaderResourceView(*t, nullptr, v));
}
inline Read* FreeRead() {
  for (Read& r : g_read)
    if (!r.busy) return &r;
  return nullptr;
}

struct Own {
  Own() { g_own = true; }
  ~Own() { g_own = false; }
};
inline bool Scan(Ctx* c, uint32_t id, ID3D11Resource* src) {
  Read* to = FreeRead();
  if (!to) return false;
  Res& r = g_res[id];
  const Own own;
  Keep keep(c);
  const UINT zero[4] = {};
  c->ClearUnorderedAccessViewUint(g_uav, zero);
  bool ok = true;
  if (r.buffer) {
    for (UINT at = 0; at < r.w; at += kChunk) {
      const UINT n = (std::min)(kChunk, r.w - at);
      // a box off a structured buffer's stride is dropped without a word: strides of 92, 96, 100 and 1536 read as all zero (round 20261223-0640)
      const UINT st = (r.misc & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && r.stride ? r.stride : 1, from = at / st * st;
      const UINT to2 = (std::min)((at + n + st - 1) / st * st, r.w);
      const D3D11_BOX b{from, 0, 0, to2, 1, 1};
      c->CopySubresourceRegion(g_raw, 0, 0, 0, 0, src, 0, &b);
      Go(c, 1, g_rawSrv, nullptr, {at / kTile, at - from, 0, 0, n, 0, 0, 0}, (n + 1023) / 1024, 1);
    }
  } else {
    UINT tw, th;
    TileOf(r.shape.bits, &tw, &th);
    const bool whole = (r.bind & D3D11_BIND_DEPTH_STENCIL) != 0;  // a depth resource copies only whole
    ID3D11Texture2D* t = nullptr;
    ID3D11ShaderResourceView* v = nullptr;
    UINT sw = 0, sh = 0;
    for (const Part& p : r.parts) {
      const UINT rw = whole ? p.w : kRegion, rh = whole ? p.h : kRegion;
      const UINT nw = whole ? p.w : (std::min)(kRegion, r.parts[0].w), nh = whole ? p.h : (std::min)(kRegion, r.parts[0].h);
      if (nw != sw || nh != sh) {
        Rel(v), Rel(t);
        if (!Scratch(nw, nh, r.shape.fmt, &t, &v)) {
          ok = false;
          break;
        }
        sw = nw, sh = nh;
      }
      for (UINT y = 0; y < p.h; y += rh)
        for (UINT x = 0; x < p.w; x += rw) {
          const UINT w = (std::min)(rw, p.w - x), h = (std::min)(rh, p.h - y), k = r.shape.block;
          // the box may not pass the mip's own edge where that is no multiple of a block
          const UINT mw = (std::max)(1u, r.w >> (p.sub % r.mips)), mh = (std::max)(1u, r.h >> (p.sub % r.mips));
          const UINT rx = (x + w) * k, ry = (y + h) * k;
          const D3D11_BOX b{x * k, y * k, 0, k > 1 ? rx : (std::min)(rx, mw), k > 1 ? ry : (std::min)(ry, mh), 1};
          c->CopySubresourceRegion(t, 0, 0, 0, 0, src, p.sub, whole ? nullptr : &b);
          Go(c, 0, v, nullptr, {p.first + y / th * p.tx + x / tw, p.tx, tw, th, w, h, HasAlpha(r.shape.fmt) ? 1u : 0u, 0}, (w + 7) / 8, (h + 7) / 8);
        }
    }
    Rel(v), Rel(t);
  }
  if (!ok) return r.skipped = true, true;
  c->CopyResource(to->b, g_out);
  to->busy = true, to->id = id, to->no = ++g_readNo;
  to->judge.swap(r.since), r.since.assign(r.tiles, 0);
  if (r.watch >= 0) {
    if (!r.counted) {
      const clipwatch::Before b = clipwatch::Restart(r.watch);
      r.counted = true;
      Log("terrain tiles watch: counted from the first scan: #%d, before it %zu of %zu tiles written in %llu writes, gaps %llu", r.watch, b.tiles, b.all,
          static_cast<unsigned long long>(b.writes), static_cast<unsigned long long>(b.gaps));
    }
    to->watched = clipwatch::Written(r.watch);
  }
  ++g_scans;
  return true;
}

inline void Take(const Read& rd, const uint32_t* v) {
  if (rd.id == ~0u) {
    for (int i = 0; i < 2; ++i) {
      if (v[i * 2] == 0) continue;  // no pair of this view
      ++g_hdrPairs;
      if (v[i * 2 + 1]) ++g_hdrDiffPairs, g_hdrDiffTexels += v[i * 2 + 1];
    }
    return;
  }
  Res& r = g_res[rd.id];
  std::vector<uint32_t> z(r.buffer ? 1 : r.arr, 0);
  r.zeroNow = 0;
  for (const Part& p : r.parts)
    for (UINT i = p.first; i < p.first + p.tx * p.ty; ++i)
      if (v[i]) {
        if (r.scans && r.zeroBefore[i]) r.unseen += !rd.judge[i], r.unexplained += r.watch >= 0 && !rd.watched[i];
        r.ever[i] = 1, r.zeroBefore[i] = 0;
      } else {
        ++z[p.slice], ++r.zeroNow, r.zeroBefore[i] = 1;
      }
  if (!r.scans++) r.firstZero = z;
  r.lastZero = z;
}
inline uint32_t NeverUsed(const Res& r) {
  return r.scans ? static_cast<uint32_t>(std::count(r.ever.begin(), r.ever.end(), uint8_t{0})) : 0;
}

inline uint32_t IdOf(ID3D11Resource* s, bool* fresh) {
  uint32_t tag[2] = {~0u, 0};
  UINT size = sizeof(tag);
  *fresh = false;
  if (SUCCEEDED(s->GetPrivateData(kIdGuid, &size, tag)) && tag[1] == g_run_no && tag[0] < g_res.size()) return tag[0];
  Res r;
  D3D11_RESOURCE_DIMENSION dim;
  s->GetType(&dim);
  const uint64_t least = static_cast<uint64_t>(g_set.minMb) << 20;
  if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
    D3D11_BUFFER_DESC d;
    static_cast<ID3D11Buffer*>(s)->GetDesc(&d);
    if (d.ByteWidth < least) return ~0u;
    r.buffer = true, r.usage = d.Usage, r.w = d.ByteWidth, r.h = 1, r.bind = d.BindFlags, r.misc = d.MiscFlags, r.stride = d.StructureByteStride, r.bytes = d.ByteWidth;
    r.tiles = (d.ByteWidth + kTile - 1) / kTile;
    r.parts.push_back({0, 0, d.ByteWidth, 1, r.tiles, 1, 0});
  } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    D3D11_TEXTURE2D_DESC d;
    static_cast<ID3D11Texture2D*>(s)->GetDesc(&d);
    if (static_cast<uint64_t>(d.Width) * d.Height * d.ArraySize * 16 < least) return ~0u;  // 128 bits a texel at most
    r.usage = d.Usage, r.w = d.Width, r.h = d.Height, r.arr = d.ArraySize, r.mips = d.MipLevels, r.fmt = d.Format, r.bind = d.BindFlags, r.misc = d.MiscFlags;
    r.shape = ShapeOf(d.Format);
    if (!r.shape.bits || d.SampleDesc.Count != 1) {
      r.skipped = true;
      r.bytes = static_cast<uint64_t>(d.Width) * d.Height * d.ArraySize * 4 * d.SampleDesc.Count;  // a guess, for the list
    } else {
      UINT tw, th;
      TileOf(r.shape.bits, &tw, &th);
      for (UINT a = 0; a < d.ArraySize; ++a)
        for (UINT m = 0; m < d.MipLevels; ++m) {
          const UINT k = r.shape.block, w = ((std::max)(1u, d.Width >> m) + k - 1) / k, h = ((std::max)(1u, d.Height >> m) + k - 1) / k;
          r.bytes += static_cast<uint64_t>(w) * h * r.shape.bits / 8;
          if (w < tw || h < th) continue;
          Part p{0, a, w, h, (w + tw - 1) / tw, (h + th - 1) / th, r.tiles};
          p.sub = D3D11CalcSubresource(m, a, d.MipLevels);
          r.tiles += p.tx * p.ty;
          r.parts.push_back(p);
        }
    }
    if (r.bytes < least) return ~0u;
  } else {
    return ~0u;
  }
  if (r.tiles > kMaxTiles || r.parts.empty()) r.skipped = true;
  char nm[256];
  UINT ns = sizeof(nm);
  static const GUID kName = {0x429b8c22, 0x9188, 0x4b0c, {0x87, 0x42, 0xac, 0xb0, 0xbf, 0x85, 0xc2, 0x00}};
  if (SUCCEEDED(s->GetPrivateData(kName, &ns, nm))) r.name.assign(nm, ns);
  if (r.skipped) r.tiles = 0, r.parts.clear();
  for (auto* m : {&r.ever, &r.wrote, &r.since, &r.zeroBefore}) m->assign(r.tiles, 0);
  r.watch = clipwatch::Find(s);
  const uint32_t id = static_cast<uint32_t>(g_res.size());
  g_res.push_back(std::move(r));
  tag[0] = id, tag[1] = g_run_no;
  s->SetPrivateData(kIdGuid, sizeof(tag), tag);
  *fresh = true;
  return id;
}

inline bool Wanted() { return g_list; }  // render thread
inline void MarkRect(Res& r, const Part& p, UINT x0, UINT y0, UINT x1, UINT y1) {  // elements of a part, ends not in
  UINT tw = kTile, th = 1;
  if (!r.buffer) TileOf(r.shape.bits, &tw, &th);
  x1 = (std::min)(x1, p.w), y1 = (std::min)(y1, p.h);
  if (x0 >= x1 || y0 >= y1) return;
  for (UINT y = y0 / th; y <= (y1 - 1) / th; ++y)
    for (UINT x = x0 / tw; x <= (x1 - 1) / tw; ++x) {
      const UINT i = p.first + y * p.tx + x;
      if (!r.wrote[i]) ++r.frameTiles;
      r.wrote[i] = r.since[i] = 1;
    }
  r.mostTiles = (std::max)(r.mostTiles, r.frameTiles);
}
inline Res* Written(ID3D11Resource* d, const void* caller) {
  if (!g_run.load(std::memory_order_relaxed) || g_own || !d || !g_uav) return nullptr;
  bool fresh;
  const uint32_t id = IdOf(d, &fresh);
  if (id == ~0u) return nullptr;
  Res& r = g_res[id];
  if (r.frame != g_frame) r.frame = g_frame, r.frameTiles = r.frameCalls = 0, ++r.framesWritten;
  r.mostCalls = (std::max)(r.mostCalls, ++r.frameCalls);
  static const void* last = nullptr;  // render thread
  static std::string name;
  if (caller != last || name.empty()) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = {};
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(caller), &m);
    if (m) GetModuleFileNameA(m, path, MAX_PATH);
    const char* const f = strrchr(path, '\\');
    name = m ? (f ? f + 1 : path) : "?", last = caller;
  }
  r.from.insert(name);
  return &r;
}
// A copy or an upload into (sub, x, y): w, h of the box in texels (bytes of a buffer), 0 = the whole subresource. all: CopyResource.
inline void OnWrite(Ctx*, ID3D11Resource* d, UINT sub, UINT x, UINT y, UINT w, UINT h, bool all, const void* caller) {
  Res* const r = Written(d, caller);
  if (!r) return;
  ++r->writes;
  for (const Part& p : r->parts) {
    if (!all && p.sub != sub) continue;
    const UINT k = r->shape.block;
    if (all || !w) MarkRect(*r, p, 0, 0, p.w, p.h);
    else MarkRect(*r, p, x / k, y / k, (x + w + k - 1) / k, (y + h + k - 1) / k);
  }
}
inline void MarkSlices(Res& r, const D3D11_DEPTH_STENCIL_VIEW_DESC& d) {
  const bool arr = d.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
  const UINT a = arr ? d.Texture2DArray.FirstArraySlice : 0, n = arr ? d.Texture2DArray.ArraySize : 1, mip = arr ? d.Texture2DArray.MipSlice : d.Texture2D.MipSlice;
  for (const Part& p : r.parts)
    if (p.slice >= a && p.slice - a < n && p.sub % r.mips == mip) MarkRect(r, p, 0, 0, p.w, p.h);
}
inline void OnClear(Ctx*, ID3D11DepthStencilView* v, float depth, const void* caller) {
  if (!v || !g_run.load(std::memory_order_relaxed) || g_own) return;
  ID3D11Resource* s = nullptr;
  v->GetResource(&s);
  if (Res* const r = Written(s, caller)) {
    D3D11_DEPTH_STENCIL_VIEW_DESC d;
    v->GetDesc(&d);
    ++r->clears, r->clearsZero += depth == 0.0f;
    MarkSlices(*r, d);
  }
  if (s) s->Release();
}

// One dispatch of DCS's context: what compute reads and writes is listed as a draw's textures are (kind: the pass).
inline void OnDispatch(Ctx* c, int kind);

inline void List(ID3D11View* const* v, int n, int kind, bool uav) {
  for (int i = 0; i < n; ++i) {
    ID3D11View* const p = v[i];
    if (!p) continue;
    ID3D11Resource* s = nullptr;
    p->GetResource(&s);
    p->Release();
    bool fresh;
    const uint32_t id = IdOf(s, &fresh);
    if (id != ~0u) {
      Res& r = g_res[id];
      ++r.draws, r.kinds.insert(kind), r.uavs += uav;
      if (r.lastFrame != g_frame) {
        r.lastFrame = g_frame;
        if (!r.skipped) g_todo.push_back({id, s}), s->AddRef();
      }
    }
    s->Release();
  }
}
inline void OnDraw(Ctx* c, int kind) {
  ID3D11ShaderResourceView* v[256] = {};
  c->VSGetShaderResources(0, 128, v);
  c->PSGetShaderResources(0, 128, v + 128);
  List(reinterpret_cast<ID3D11View* const*>(v), 256, kind, false);
  ID3D11DepthStencilView* z = nullptr;
  c->OMGetRenderTargets(0, nullptr, &z);
  if (!z) return;
  ID3D11Resource* s = nullptr;
  z->GetResource(&s);
  D3D11_DEPTH_STENCIL_VIEW_DESC d;
  z->GetDesc(&d);
  bool fresh;
  const uint32_t id = d.Flags & D3D11_DSV_READ_ONLY_DEPTH ? ~0u : IdOf(s, &fresh);
  if (id != ~0u) ++g_res[id].depthDraws, MarkSlices(g_res[id], d);
  s->Release(), z->Release();
}
inline void OnDispatch(Ctx* c, int kind) {
  if (!g_list || g_own) return;
  ID3D11ShaderResourceView* v[128] = {};
  ID3D11UnorderedAccessView* u[8] = {};
  c->CSGetShaderResources(0, 128, v);
  c->CSGetUnorderedAccessViews(0, 8, u);
  List(reinterpret_cast<ID3D11View* const*>(v), 128, kind, false);
  List(reinterpret_cast<ID3D11View* const*>(u), 8, kind, true);
}

// gap_ablate.h FrameOpen (render thread).
inline void Frame(Ctx* c) {
  if ((!g_run.load(std::memory_order_relaxed) && !g_hdrRun.load(std::memory_order_relaxed)) || !c) return;
  for (;;) {
    Read* old = nullptr;
    for (Read& r : g_read)
      if (r.busy && (!old || r.no < old->no)) old = &r;
    if (!old) break;
    Read& r = *old;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(r.b, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) break;
    if (SUCCEEDED(hr)) Take(r, static_cast<const uint32_t*>(m.pData)), c->Unmap(r.b, 0);
    else ++g_lost;
    r.busy = false;
  }
  g_list = false;
  ++g_frame;
  const bool stopZero = g_run.load() && g_stop.load(), stopHdr = g_hdrRun.load() && g_hdrStop.load();
  if (stopZero || stopHdr) {
    bool busy = false;
    for (Read& r : g_read) busy = busy || r.busy;
    if (busy && ++g_drain < 300) return;
    FreeAll();
    g_run = g_hdrRun = false;
    g_idle = g_hdrIdle = true;
    return;
  }
  if (!Prepare(c)) {
    g_stop = g_hdrStop = true;
    return;
  }
  if (!g_run.load()) return;
  if (!g_todo.empty()) {
    const auto t = g_todo.back();
    if (Scan(c, t.first, t.second)) t.second->Release(), g_todo.pop_back();
    return;
  }
  if (g_listed && g_frame - g_listed < static_cast<uint32_t>((std::max)(1, g_set.every))) return;
  g_list = true, g_listed = g_frame;
}

// fixation_depth.h, right after Far depth's second copy: `ours` holds the box of src's subresource at (x, 0).
inline void NoteHdr(int view, ID3D11Texture2D* ours, UINT x, ID3D11Resource* src, UINT sub, const D3D11_BOX& box) {
  if (!g_hdrRun.load(std::memory_order_relaxed) || view < 0 || view > 1 || !ours || !src) return;
  Twin& t = g_twin[view];
  Rel(t.ours), Rel(t.src);
  ours->AddRef(), src->AddRef();
  t.ours = ours, t.src = static_cast<ID3D11Texture2D*>(src), t.x = x, t.sub = sub, t.box = box;
}
// Far depth's EndFrame: after xrEndFrame, before the next frame's first pass writes anything.
inline void HdrEnd(Ctx* c) {
  if (!g_hdrRun.load(std::memory_order_relaxed)) return;
  if (g_hdrAlone) Frame(c), g_hdrFrames.fetch_add(1, std::memory_order_relaxed);
  if (!g_uav || !c || !(g_twin[0].src || g_twin[1].src)) return DropTwins();
  Read* to = FreeRead();
  if (!to) return ++g_hdrSkipped, DropTwins();
  const Own own;
  Keep keep(c);
  const UINT zero[4] = {};
  c->ClearUnorderedAccessViewUint(g_uav, zero);
  bool any = false;
  for (UINT i = 0; i < 2; ++i) {
    Twin& t = g_twin[i];
    if (!t.src) continue;
    D3D11_TEXTURE2D_DESC d;
    t.src->GetDesc(&d);
    const Shape s = ShapeOf(d.Format);
    const UINT w = t.box.right - t.box.left, h = t.box.bottom - t.box.top;
    ID3D11Texture2D* x[2] = {};
    ID3D11ShaderResourceView* v[2] = {};
    if (s.bits && s.block == 1 && d.SampleDesc.Count == 1 && Scratch(w, h, s.fmt, &x[0], &v[0]) && Scratch(w, h, s.fmt, &x[1], &v[1])) {
      const D3D11_BOX mine{t.x, 0, 0, t.x + w, h, 1};
      c->CopySubresourceRegion(x[0], 0, 0, 0, 0, t.ours, 0, &mine);
      c->CopySubresourceRegion(x[1], 0, 0, 0, 0, t.src, t.sub, &t.box);
      Go(c, 2, v[0], v[1], {i * 2 + 1, 0, 0, 0, w, h, 0, 0}, (w + 7) / 8, (h + 7) / 8);
      const UINT one[4] = {1, 1, 1, 1};
      // "this view was compared": a texture against nothing (t1 unbound reads 0) would depend on its content, so a flag
      const D3D11_BOX b{i * 8, 0, 0, i * 8 + 4, 1, 1};
      c->UpdateSubresource(g_out, 0, &b, one, 0, 0);
      any = true;
    } else {
      ++g_hdrSkipped;
    }
    for (auto*& p : v) Rel(p);
    for (auto*& p : x) Rel(p);
  }
  if (any) c->CopyResource(to->b, g_out), to->busy = true, to->id = ~0u, to->no = ++g_readNo;
  DropTwins();
}

inline bool Start(const Settings& s, bool hdr, bool alone = false) {
  if (g_run.load() || g_hdrRun.load()) return g_error = "still running", false;
  g_error.clear();
  if (!Compile()) return false;
  g_drain = g_lost = 0;
  g_stop = g_hdrStop = false;
  if (hdr) {
    g_hdrPairs = g_hdrDiffPairs = g_hdrDiffTexels = g_hdrSkipped = 0;
    g_frame = 0, g_hdrAlone = alone, g_hdrFrames = 0;
    g_hdrIdle = false, g_hdrRun = true;
  } else {
    g_set = s;
    g_res.clear();
    ++g_run_no;
    g_frame = g_listed = g_scans = 0;
    g_lists = 0;
    g_idle = false, g_run = true;
  }
  return true;
}
// Plan thread: the render thread frees its objects at a frame open. False: it did not come by (nothing renders).
inline bool Finish() {
  g_stop = g_hdrStop = true;
  for (int i = 0; i < 500 && !(g_idle.load() && g_hdrIdle.load()); ++i) Sleep(20);
  return g_idle.load() && g_hdrIdle.load();
}

inline std::string Slices(const std::vector<uint32_t>& z) {
  std::string s;
  for (uint32_t v : z) s += (s.empty() ? "" : " ") + std::to_string(v);
  return s;
}
template <class L>
void Report(FILE* csv, L&& log, const std::vector<std::string>& kinds) {
  if (csv) fprintf(csv, "id,kind,w,h,slices,mips,format,bind,misc,stride,mb,tiles,scans,zero_now,zero_always,zero_always_mb,draws,"
                        "zero_first_by_slice,zero_last_by_slice,passes,name,usage,writes,tiles_written,written_still_zero,unseen,clears,clears_zero,"
                        "depth_draws,uav_dispatches,frames_written,most_tiles_a_frame,most_calls_a_frame,written_by,watched,unexplained\n");
  double mb = 0, zero = 0;
  uint32_t skipped = 0;
  char b[640];
  for (size_t i = 0; i < g_res.size(); ++i) {
    const Res& r = g_res[i];
    const uint32_t never = NeverUsed(r);
    std::string ks;
    for (int k : r.kinds) ks += (ks.empty() ? "" : " | ") + (k >= 0 && k < static_cast<int>(kinds.size()) ? kinds[k] : std::to_string(k));
    uint32_t wrote = 0, still = 0;
    for (size_t t = 0; t < r.wrote.size(); ++t) wrote += r.wrote[t], still += r.wrote[t] && r.zeroBefore[t];
    std::string by;
    for (const auto& f : r.from) by += (by.empty() ? "" : " ") + f;
    for (char& ch : ks)
      if (ch == '"') ch = '\'';
    if (csv)
      fprintf(csv, "%zu,%s,%u,%u,%u,%u,%d,0x%x,0x%x,%u,%.2f,%u,%u,%u,%u,%.2f,%u,\"%s\",\"%s\",\"%s\",\"%s\",%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,\"%s\",%d,%u\n", i, r.buffer ? "buffer" : "texture", r.w,
              r.h, r.arr, r.mips, static_cast<int>(r.fmt), r.bind, r.misc, r.stride, r.bytes / 1048576.0, r.tiles, r.scans, r.zeroNow, never,
              never / 16.0, r.draws, Slices(r.firstZero).c_str(), Slices(r.lastZero).c_str(), ks.c_str(), r.name.c_str(), r.usage, r.writes, wrote, still, r.unseen, r.clears, r.clearsZero, r.depthDraws, r.uavs, r.framesWritten,
              r.mostTiles, r.mostCalls, by.c_str(), r.watch >= 0, r.unexplained);
    if (r.skipped || !r.scans) {
      ++skipped;
      continue;
    }
    mb += r.bytes / 1048576.0, zero += never / 16.0;
    if (never < 160) continue;  // 10 MB
    snprintf(b, sizeof(b), "zero: #%zu %s %ux%u x%u fmt %d bind 0x%x stride %u: %.0f MB, never used %.0f MB (%u of %u tiles, %u scans)", i,
             r.buffer ? "buffer" : "texture", r.w, r.h, r.arr, static_cast<int>(r.fmt), r.bind, r.stride, r.bytes / 1048576.0, never / 16.0, never,
             r.tiles, r.scans);
    log(b);
  }
  snprintf(b, sizeof(b), "zero: %zu resources of %d MB and above, %.0f MB read, never used %.0f MB; %u scans, %u not readable, results lost %u, command "
           "lists executed %llu (their draws are not seen)%s%s",
           g_res.size(), g_set.minMb, mb, zero, g_scans, skipped, g_lost, static_cast<unsigned long long>(g_lists), g_error.empty() ? "" : ", error: ",
           g_error.c_str());
  log(b);
  snprintf(b, sizeof(b), "zero: DCS's device: feature level 0x%x, tiled resources tier %d", g_level, g_tier);
  log(b);
}
template <class L>
void HdrReport(L&& log) {
  char b[320];
  snprintf(b, sizeof(b), "hdr: %llu pictures compared with Far depth's second copy after xrEndFrame, %llu differ (%llu texels), not compared %llu%s%s",
           static_cast<unsigned long long>(g_hdrPairs), static_cast<unsigned long long>(g_hdrDiffPairs),
           static_cast<unsigned long long>(g_hdrDiffTexels), static_cast<unsigned long long>(g_hdrSkipped), g_error.empty() ? "" : ", error: ",
           g_error.c_str());
  log(b);
}

}  // namespace zerotiles
