// Constant-buffer bytes shared between the two eyes: what reuse could save, on the real GPU.
//
// Replays one recorded DCS frame (cb_share_census.py --trace: every whole constant-buffer upload and every draw, in
// order) and times the calling thread and the GPU for each way of getting the bytes to the draws. The bytes are made up
// (equal where the capture's were equal); the sizes, the buffers, the order, the stages and the slots are DCS's.
//
// Arms:
//   stock   UpdateSubresource into DCS's own buffer. The buffer is bound once: a repeated bind of the same pointer is
//           already dropped in DCS today ([Effects] SkipSameConstantBuffer, [D3D] SplitFilter).
//   batch   every upload's slice written to a ring in ONE map at the frame's start, then offset binds per upload. Not
//           reachable in DCS (the bytes arrive between the draws): the floor of any ring.
//   ring    one NO_OVERWRITE map per upload, offset binds.
//   rshare  ring, but bytes already in this frame's ring are found (hash, table, byte compare) and bound again.
//   pool    a set of DEFAULT buffers per size: new bytes go to a free buffer with UpdateSubresource, known bytes bind
//           the buffer that holds them. No offsets, so no 256-byte rule and no bytes past the end.
//           Binding again is skipped when the buffer already stands for those bytes.
//   same    stock, but an upload with the bytes its buffer already holds is dropped (compare with a kept copy; no bind).
//   poolx   pool whose contents live on across frames. Uploads the capture did not see in the frame before are made
//           misses; nothing is charged for giving buffers back. Best case: the recorded scene stands still.
//   drop    stock without the repeated uploads, and nothing charged for finding them or for binding. The image is wrong:
//           this is the most that any reuse inside one frame could save, whatever its design.
//   dropx   drop, and also without the uploads whose bytes the frame before had: the same ceiling across frames.
//   stock2  stock again: the A/A. Its saving must be within +-0.02 ms, else the run is INVALID.
// Charged to ring / rshare / pool: the hook's lookup of the buffer, the hash, the kept CPU copy and the compare, zeroing
// a slice's tail (a read past the buffer must return 0), the binds. --restore N also writes DCS's own buffer for N of the
// hits of rshare and pool (the ones the census finds read by a copy or before a partial update).
//
//   pre     prefilled slices (second opinion of 2026-12-15): every content of this frame that the frame before also had, or
//           that came earlier in this frame, already lies in one large buffer on the GPU. Such an upload becomes an offset
//           bind and nothing else: finding the slice, checking the bytes and keeping them there is free. A ceiling.
//   prechk  pre, with the least a real hook pays: DCS's buffer looked up by pointer, the slice guessed from the upload's
//           place in the frame (always right here) and its CPU copy compared with DCS's bytes, the restores.
//
// Every arm but the two drops must draw the same image: each draw is one pixel holding a hash of what both stages read in all 14
// slots.
//
// Rule, fixed before the first run (same and poolx are for information): the lever is killed unless rshare or pool saves at least 0.15 ms of calling-thread
// time per frame (median of the paired repetitions) with the GPU time no worse than +0.02 ms. If drop itself stays under
// 0.15 ms, no design can pass.
//
// Rule for prechk, fixed on 2026-12-15 before its first run: killed unless it saves more than 0.05 ms (median of the paired
// repetitions) with the GPU time no worse than +0.02 ms.
//
// Build: build.ps1. Run: run.ps1 (takes the quiet lock; nothing else may run).
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace {

constexpr double kKillMs = 0.15, kPreKillMs = 0.05, kGpuSlackMs = 0.02, kAaMs = 0.02;
constexpr UINT kSlots = 14, kTargetSide = 128;

enum Arm { kStock, kBatch, kRing, kRShare, kPool, kSame, kPoolX, kDrop, kDropX, kPre, kPreChk, kStock2, kArms };
const char* const kArmNames[kArms] = {"stock", "batch", "ring", "rshare", "pool", "same", "poolx", "drop", "dropx", "pre", "prechk", "stock2"};

struct Bind {
  uint8_t ps, slot;  // ps: 0 = VS, 1 = PS
};
struct Op {
  bool draw = false;
  uint32_t buf = 0, size = 0, content = 0;
  bool seen = false;    // the same content came earlier in this frame
  bool before = false;  // ... or in the frame before
  uint32_t firstBind = 0, binds = 0;
};
struct Trace {
  std::vector<Op> ops;
  std::vector<Bind> binds;
  std::vector<uint32_t> bufSize;                // per buffer
  std::vector<std::vector<uint8_t>> bytes;      // per content
  uint32_t uploads = 0, repeats = 0, draws = 0;
  size_t ringBytes = 0;
};

template <class T>
void SafeRel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

bool Check(HRESULT hr, const char* what) {
  if (SUCCEEDED(hr)) return true;
  std::fprintf(stderr, "FAILED %s: 0x%08lx\n", what, static_cast<unsigned long>(hr));
  return false;
}

UINT Align256(UINT n) { return (n + 255) & ~255u; }

// ---- the trace -----------------------------------------------------------------------------------------------------
void Finish(Trace& t) {
  std::vector<bool> seen;
  for (Op& o : t.ops) {
    if (o.draw) {
      ++t.draws;
      continue;
    }
    ++t.uploads;
    if (o.buf >= t.bufSize.size()) t.bufSize.resize(o.buf + 1, 0);
    t.bufSize[o.buf] = std::max(t.bufSize[o.buf], o.size);
    if (o.content >= seen.size()) seen.resize(o.content + 1, false), t.bytes.resize(o.content + 1);
    o.seen = seen[o.content];
    t.repeats += o.seen;
    if (!o.seen) {
      seen[o.content] = true;
      std::vector<uint8_t>& b = t.bytes[o.content];
      b.resize(o.size);
      uint32_t x = o.content * 2654435761u + 12345u;
      for (size_t i = 0; i + 4 <= b.size(); i += 4) {
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        std::memcpy(&b[i], &x, 4);
      }
      std::memcpy(b.data(), &o.content, 4);  // the first word names the content
    }
    t.ringBytes += Align256(o.size);
  }
}

bool LoadTrace(const char* path, Trace& t) {
  FILE* f = nullptr;
  if (fopen_s(&f, path, "r") || !f) return false;
  char line[512];
  bool ok = true;
  while (std::fgets(line, sizeof(line), f)) {
    if (line[0] == '#' || line[0] == '\n') continue;
    Op o;
    if (line[0] == 'D') {
      o.draw = true;
      t.ops.push_back(o);
      continue;
    }
    char* ctx = nullptr;
    char* tok = strtok_s(line, " \n", &ctx);
    uint32_t v[5] = {};
    bool good = tok && !std::strcmp(tok, "U");
    for (int i = 0; i < 5 && good; ++i) {
      tok = strtok_s(nullptr, " \n", &ctx);
      good = tok != nullptr;
      if (good) v[i] = static_cast<uint32_t>(std::strtoul(tok, nullptr, 10));
    }
    good = good && v[1] >= 16 && v[1] <= 65536 && v[1] % 16 == 0;
    if (!good) {
      ok = false;
      break;
    }
    o.buf = v[0], o.size = v[1], o.content = v[2], o.before = v[4] != 0;
    o.firstBind = static_cast<uint32_t>(t.binds.size());
    while ((tok = strtok_s(nullptr, " \n", &ctx)) != nullptr) {
      const int slot = std::atoi(tok + 1);
      if ((tok[0] == 'V' || tok[0] == 'P') && slot >= 0 && slot < static_cast<int>(kSlots))
        t.binds.push_back({static_cast<uint8_t>(tok[0] == 'P'), static_cast<uint8_t>(slot)}), ++o.binds;
    }
    t.ops.push_back(o);
  }
  std::fclose(f);
  if (ok) Finish(t);
  return ok && t.uploads;
}

// Without a trace (smoke): 4 views of `n` items, the 2nd and 4th repeat 97 % of the view before. One vertex block per item.
void MakeSynthetic(Trace& t, uint32_t n) {
  uint32_t next = 0;
  std::vector<uint32_t> last(n, 0);
  for (int view = 0; view < 4; ++view)
    for (uint32_t i = 0; i < n; ++i) {
      Op o;
      o.buf = i & 1, o.size = o.buf ? 48 : 304;
      o.content = (view & 1) && i % 33 ? last[i] : next++;
      last[i] = o.content;
      o.before = i % 25 != 0;
      o.firstBind = static_cast<uint32_t>(t.binds.size());
      o.binds = 1 + o.buf;
      t.binds.push_back({0, static_cast<uint8_t>(o.buf)});
      if (o.buf) t.binds.push_back({1, 1});
      t.ops.push_back(o);
      Op d;
      d.draw = true;
      t.ops.push_back(d);
    }
  Finish(t);
}

// ---- the device ----------------------------------------------------------------------------------------------------
struct Gpu {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11DeviceContext1* ctx1 = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* ids = nullptr;
  ID3D11Texture2D *rt = nullptr, *staging = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Query *t0 = nullptr, *t1 = nullptr, *dj = nullptr, *idle = nullptr;
  std::wstring adapter;
};

std::string Hlsl() {
  std::string s, sum = "uint Sum() {\n  uint h = 2166136261u;\n";
  for (UINT i = 0; i < kSlots; ++i) {
    const std::string n = std::to_string(i);
    s += "cbuffer C" + n + " : register(b" + n + ") { uint4 v" + n + "[4]; };\n";
    for (const char* k : {"0", "1", "2", "3"})
      sum += "  h = (h ^ v" + n + "[" + k + "].x) * 16777619u; h = (h ^ v" + n + "[" + k + "].w) * 16777619u;\n";
  }
  return s + sum + "  return h;\n}\n" + R"(
struct O { float4 pos : SV_Position; nointerpolation uint h : H; };
O VS(uint id : ID) {
  O o;
  o.pos = float4(((id % 128) + 0.5) / 64.0 - 1.0, 1.0 - ((id / 128) % 128 + 0.5) / 64.0, 0.5, 1.0);
  o.h = Sum();
  return o;
}
uint2 PS(O i) : SV_Target { return uint2(i.h, Sum()); }
)";
}

bool InitGpu(Gpu& g, bool warp) {
  IDXGIFactory1* f = nullptr;
  if (!Check(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)), "CreateDXGIFactory1")) return false;
  IDXGIAdapter1* pick = nullptr;
  for (UINT i = 0; !warp && !pick; ++i) {
    IDXGIAdapter1* a = nullptr;
    if (FAILED(f->EnumAdapters1(i, &a))) break;
    DXGI_ADAPTER_DESC1 d{};
    a->GetDesc1(&d);
    if (d.VendorId == 0x10DE) pick = a, g.adapter = d.Description;
    else a->Release();
  }
  f->Release();
  if (!warp && !pick) {
    std::fprintf(stderr, "no NVIDIA adapter\n");
    return false;
  }
  if (warp) g.adapter = L"WARP";
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  const HRESULT hr = D3D11CreateDevice(pick, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1,
                                       D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx);
  SafeRel(pick);
  if (!Check(hr, "D3D11CreateDevice")) return false;
  if (!Check(g.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g.ctx1)), "context 11.1"))
    return false;
  D3D11_FEATURE_DATA_D3D11_OPTIONS opt{};
  g.dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof(opt));
  std::printf("caps: CB offsets %d, NO_OVERWRITE on dynamic CB %d, partial CB update %d\n", opt.ConstantBufferOffsetting,
              opt.MapNoOverwriteOnDynamicConstantBuffer, opt.ConstantBufferPartialUpdate);
  if (!opt.ConstantBufferOffsetting || !opt.MapNoOverwriteOnDynamicConstantBuffer) return false;

  const std::string src = Hlsl();
  ID3DBlob *bvs = nullptr, *bps = nullptr, *err = nullptr;
  if (FAILED(D3DCompile(src.data(), src.size(), "cbshare", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &bvs, &err)) ||
      FAILED(D3DCompile(src.data(), src.size(), "cbshare", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &bps, &err))) {
    std::fprintf(stderr, "compile: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
    return false;
  }
  const D3D11_INPUT_ELEMENT_DESC el{"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1};
  bool ok = Check(g.dev->CreateVertexShader(bvs->GetBufferPointer(), bvs->GetBufferSize(), nullptr, &g.vs), "VS") &&
            Check(g.dev->CreatePixelShader(bps->GetBufferPointer(), bps->GetBufferSize(), nullptr, &g.ps), "PS") &&
            Check(g.dev->CreateInputLayout(&el, 1, bvs->GetBufferPointer(), bvs->GetBufferSize(), &g.il), "layout");
  bvs->Release(), bps->Release();
  std::vector<uint32_t> ids(kTargetSide * kTargetSide);
  for (uint32_t i = 0; i < ids.size(); ++i) ids[i] = i;
  D3D11_BUFFER_DESC bd{static_cast<UINT>(ids.size() * 4), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA sd{ids.data(), 0, 0};
  ok = ok && Check(g.dev->CreateBuffer(&bd, &sd, &g.ids), "ids");
  D3D11_TEXTURE2D_DESC td{kTargetSide, kTargetSide, 1, 1, DXGI_FORMAT_R32G32_UINT, {1, 0}, D3D11_USAGE_DEFAULT,
                          D3D11_BIND_RENDER_TARGET, 0, 0};
  ok = ok && Check(g.dev->CreateTexture2D(&td, nullptr, &g.rt), "rt") &&
       Check(g.dev->CreateRenderTargetView(g.rt, nullptr, &g.rtv), "rtv");
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ok = ok && Check(g.dev->CreateTexture2D(&td, nullptr, &g.staging), "staging");
  const D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0}, qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qe{D3D11_QUERY_EVENT, 0};
  return ok && Check(g.dev->CreateQuery(&qt, &g.t0), "query") && Check(g.dev->CreateQuery(&qt, &g.t1), "query") &&
         Check(g.dev->CreateQuery(&qd, &g.dj), "query") && Check(g.dev->CreateQuery(&qe, &g.idle), "query");
}

template <class T>
void Wait(Gpu& g, ID3D11Query* q, T& v) {
  while (g.ctx->GetData(q, &v, sizeof(v), 0) == S_FALSE) SwitchToThread();
}

// ---- finding known bytes -------------------------------------------------------------------------------------------
uint64_t HashBytes(const uint8_t* p, size_t n) {  // n is a multiple of 16
  uint64_t a = 0x9e3779b97f4a7c15ull ^ n, b = 0xa0761d6478bd642full;
  for (size_t i = 0; i < n; i += 16) {
    uint64_t x, y, hi;
    std::memcpy(&x, p + i, 8), std::memcpy(&y, p + i + 8, 8);
    a = _umul128(x ^ a, y ^ b, &hi);
    b = a ^ hi ^ (b << 1 | b >> 63);
  }
  return a ^ b;
}

struct Known {
  uint64_t hash = 0;
  uint32_t frame = 0, size = 0, copy = 0;  // frame 0 = empty; copy = where its CPU bytes are
  uint32_t first = 0;                      // ring: FirstConstant
  ID3D11Buffer* buf = nullptr;             // pool
};
// One frame's contents; entries of older frames count as empty, so no clearing.
struct Table {
  std::vector<Known> e = std::vector<Known>(1u << 15);
  std::vector<uint8_t> copies;
  uint32_t used = 0, frame = 0;
  void Begin() { ++frame, used = 0; }
  Known* Find(const uint8_t* p, uint32_t size, bool& hit) {
    const uint64_t h = HashBytes(p, size);
    for (size_t i = h & (e.size() - 1);; i = (i + 1) & (e.size() - 1)) {
      Known& k = e[i];
      if (k.frame != frame) {
        k.hash = h, k.frame = frame, k.size = size, k.copy = used;
        std::memcpy(&copies[used], p, size);
        used += size;
        hit = false;
        return &k;
      }
      if (k.hash == h && k.size == size && !std::memcmp(&copies[k.copy], p, size)) {
        hit = true;
        return &k;
      }
    }
  }
};

// The hook knows DCS's buffer by pointer: what a detour pays before it can do anything.
struct BufMap {
  struct E {
    ID3D11Buffer* p = nullptr;
    uint32_t i = 0;
  };
  std::vector<E> e = std::vector<E>(1024);
  static size_t H(ID3D11Buffer* p) { return (reinterpret_cast<uintptr_t>(p) * 0x9e3779b97f4a7c15ull) >> 54; }
  void Add(ID3D11Buffer* p, uint32_t i) {
    size_t k = H(p);
    while (e[k].p) k = (k + 1) & 1023;
    e[k] = {p, i};
  }
  uint32_t Get(ID3D11Buffer* p) const {
    size_t k = H(p);
    while (e[k].p && e[k].p != p) k = (k + 1) & 1023;
    return e[k].i;
  }
};

struct Work {
  std::vector<ID3D11Buffer*> own;                      // DCS's buffers
  BufMap map;
  ID3D11Buffer* ring = nullptr;
  std::map<uint32_t, std::vector<ID3D11Buffer*>> bySize;  // pool, by size
  std::vector<std::vector<ID3D11Buffer*>*> poolOf;     // per DCS buffer: its size's set
  std::vector<uint32_t> nextX;                         // poolx: per size, buffers taken so far
  std::vector<uint32_t> next;                          // per size: the next free pool buffer of this frame
  std::vector<uint32_t> sizeOf;                        // per DCS buffer: index of its size
  std::vector<uint32_t> slots;                         // per DCS buffer: the slots it is bound to (VS 0-13, PS 14-27)
  Table table, tableX;                                 // tableX: poolx, never cleared
  std::vector<ID3D11Buffer*> stands;                   // per DCS buffer: the pool buffer bound for it now
  std::vector<std::vector<uint8_t>> held;              // same: per DCS buffer, the bytes it holds
  std::vector<uint8_t> heldOk;
  ID3D11Buffer* shelf = nullptr;                       // pre: every distinct content, in slices of 256 bytes
  std::vector<uint32_t> shelfAt;                       // per content: its byte offset there
  std::vector<uint8_t> shelfCpu;                       // prechk: the CPU copy it compares with
  std::vector<int64_t> on;                             // per DCS buffer: the slice bound for it, -1 = DCS's own buffer
  uint32_t restoreEvery = 0;
};

bool MakeWork(Gpu& g, const Trace& t, uint32_t restore, Work& w) {
  for (uint32_t i = 0; i < t.bufSize.size(); ++i) {
    const D3D11_BUFFER_DESC bd{std::max(16u, t.bufSize[i]), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    ID3D11Buffer* b = nullptr;
    if (!Check(g.dev->CreateBuffer(&bd, nullptr, &b), "cb")) return false;
    w.own.push_back(b);
    w.map.Add(b, i);
  }
  if (w.own.size() > 900) return std::fprintf(stderr, "too many buffers\n"), false;
  const D3D11_BUFFER_DESC rd{static_cast<UINT>(t.ringBytes + 256), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER,
                             D3D11_CPU_ACCESS_WRITE, 0, 0};
  if (!Check(g.dev->CreateBuffer(&rd, nullptr, &w.ring), "ring")) return false;
  w.shelfAt.assign(t.bytes.size(), 0);
  for (size_t c = 0; c < t.bytes.size(); ++c) {
    w.shelfAt[c] = static_cast<uint32_t>(w.shelfCpu.size());
    w.shelfCpu.insert(w.shelfCpu.end(), t.bytes[c].begin(), t.bytes[c].end());
    w.shelfCpu.resize((w.shelfCpu.size() + 255) & ~size_t{255}, 0);
  }
  const D3D11_BUFFER_DESC sd{static_cast<UINT>(w.shelfCpu.size()), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA init{w.shelfCpu.data(), 0, 0};
  if (!Check(g.dev->CreateBuffer(&sd, &init, &w.shelf), "shelf")) return false;
  w.on.assign(t.bufSize.size(), -1);
  std::map<uint32_t, uint32_t> distinct;
  size_t copies = 0;
  for (const Op& o : t.ops)
    if (!o.draw && !o.seen) ++distinct[o.size], copies += o.size;
  w.table.copies.resize(copies + 16);
  w.tableX.copies.resize(copies + 16);
  w.tableX.Begin();
  std::map<uint32_t, uint32_t> sizeIdx;
  for (const auto& d : distinct) {
    const uint32_t k = static_cast<uint32_t>(sizeIdx.size());
    sizeIdx[d.first] = k;
    const D3D11_BUFFER_DESC bd{d.first, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    for (uint32_t i = 0; i < d.second; ++i) {
      ID3D11Buffer* b = nullptr;
      if (!Check(g.dev->CreateBuffer(&bd, nullptr, &b), "pool")) return false;
      w.bySize[d.first].push_back(b);
    }
  }
  w.next.assign(sizeIdx.size(), 0);
  w.nextX.assign(sizeIdx.size(), 0);
  w.slots.assign(t.bufSize.size(), 0);
  w.stands.assign(t.bufSize.size(), nullptr);
  w.heldOk.assign(t.bufSize.size(), 0);
  for (uint32_t s : t.bufSize) w.held.emplace_back(s);
  for (uint32_t s : t.bufSize) {
    if (!sizeIdx.count(s)) return std::fprintf(stderr, "a buffer is uploaded with two sizes\n"), false;
    w.poolOf.push_back(&w.bySize[s]);
    w.sizeOf.push_back(sizeIdx[s]);
  }
  for (const Op& o : t.ops)
    if (!o.draw && o.size != t.bufSize[o.buf]) return std::fprintf(stderr, "a buffer is uploaded with two sizes\n"), false;
  w.restoreEvery = restore ? std::max(1u, t.repeats / restore) : 0;
  return true;
}

// ---- one frame -----------------------------------------------------------------------------------------------------
void BindAt(Gpu& g, const Bind& b, ID3D11Buffer* buf, UINT first, UINT num) {
  if (b.ps) g.ctx1->PSSetConstantBuffers1(b.slot, 1, &buf, &first, &num);
  else g.ctx1->VSSetConstantBuffers1(b.slot, 1, &buf, &first, &num);
}
void BindWhole(Gpu& g, const Bind& b, ID3D11Buffer* buf) {
  if (b.ps) g.ctx->PSSetConstantBuffers(b.slot, 1, &buf);
  else g.ctx->VSSetConstantBuffers(b.slot, 1, &buf);
}
template <class F>
void ForSlots(uint32_t mask, F&& fn) {
  unsigned long s = 0;
  for (; _BitScanForward(&s, mask); mask &= mask - 1)
    fn(Bind{static_cast<uint8_t>(s >= kSlots), static_cast<uint8_t>(s % kSlots)});
}
void PutSlice(uint8_t* dst, const uint8_t* src, uint32_t size) {
  std::memcpy(dst, src, size);
  std::memset(dst + size, 0, Align256(size) - size);
}

void PlayFrame(Gpu& g, Arm arm, const Trace& t, Work& w) {
  UINT off = 0, draw = 0;
  uint32_t hits = 0;
  bool first = true;
  w.table.Begin();
  std::fill(w.next.begin(), w.next.end(), 0);
  int at[2 * kSlots];         // per stage and slot: the DCS buffer logically bound there
  std::fill(std::begin(at), std::end(at), -1);
  std::fill(w.slots.begin(), w.slots.end(), 0u);
  std::fill(w.stands.begin(), w.stands.end(), nullptr);
  std::fill(w.heldOk.begin(), w.heldOk.end(), uint8_t{0});
  std::fill(w.on.begin(), w.on.end(), int64_t{-1});
  const Bind* const binds = t.binds.data();
  if (arm == kBatch) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(g.ctx->Map(w.ring, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    for (const Op& o : t.ops)
      if (!o.draw) PutSlice(static_cast<uint8_t*>(m.pData) + off, t.bytes[o.content].data(), o.size), off += Align256(o.size);
    g.ctx->Unmap(w.ring, 0);
    off = 0;
  }
  for (const Op& o : t.ops) {
    if (o.draw) {
      g.ctx->DrawInstanced(1, 1, 0, draw++ % (kTargetSide * kTargetSide));
      continue;
    }
    const uint8_t* src = t.bytes[o.content].data();
    ID3D11Buffer* own = w.own[o.buf];
    // Slots this buffer is newly bound to. Stock binds only those; a lever must bind every slot that holds the buffer
    // again, because its bytes moved.
    uint32_t fresh = 0;
    for (uint32_t i = 0; i < o.binds; ++i) {
      const Bind b = binds[o.firstBind + i];
      const int s = b.ps * kSlots + b.slot;
      if (at[s] == static_cast<int>(o.buf)) continue;
      if (at[s] >= 0) w.slots[at[s]] &= ~(1u << s);
      at[s] = static_cast<int>(o.buf);
      fresh |= 1u << s;
    }
    w.slots[o.buf] |= fresh;
    if (arm == kStock || arm == kStock2 || arm == kDrop || arm == kDropX) {
      const bool skip = (arm == kDrop || arm == kDropX) && (o.seen || (arm == kDropX && o.before));
      if (!skip) g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
      ForSlots(fresh, [&](Bind b) { BindWhole(g, b, own); });
      continue;
    }
    if (arm == kPre || arm == kPreChk) {
      const uint32_t at = w.shelfAt[o.content];
      const uint32_t b = arm == kPreChk ? w.map.Get(own) : o.buf;
      bool hit = o.seen || o.before;
      if (arm == kPreChk && hit) hit = !std::memcmp(&w.shelfCpu[at], src, o.size);
      if (hit) {
        if (arm == kPreChk && w.restoreEvery && ++hits % w.restoreEvery == 0) g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
        const uint32_t mask = w.on[b] == at ? fresh : w.slots[o.buf];
        w.on[b] = at;
        ForSlots(mask, [&](Bind s) { BindAt(g, s, w.shelf, at / 16, Align256(o.size) / 16); });
      } else {
        g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
        const uint32_t mask = w.on[b] < 0 ? fresh : w.slots[o.buf];
        w.on[b] = -1;
        ForSlots(mask, [&](Bind s) { BindWhole(g, s, own); });
      }
      continue;
    }
    const uint32_t id = w.map.Get(own);
    const UINT aligned = Align256(o.size);
    if (arm == kSame) {
      uint8_t* const h = w.held[id].data();
      if (!w.heldOk[id] || std::memcmp(h, src, o.size)) {
        std::memcpy(h, src, o.size), w.heldOk[id] = 1;
        g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
      }
      ForSlots(fresh, [&](Bind b) { BindWhole(g, b, own); });
      continue;
    }
    if (arm == kPool || arm == kPoolX) {
      bool hit = false;
      Known* k = (arm == kPool ? w.table : w.tableX).Find(src, o.size, hit);
      if (!hit) k->buf = (*w.poolOf[id])[arm == kPool ? w.next[w.sizeOf[id]]++ : w.nextX[w.sizeOf[id]]++];
      if (arm == kPoolX && !o.seen) hit = hit && o.before;
      if (!hit) {
        g.ctx->UpdateSubresource(k->buf, 0, nullptr, src, 0, 0);
      } else if (w.restoreEvery && ++hits % w.restoreEvery == 0) {
        g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
      }
      ForSlots(w.stands[id] == k->buf ? fresh : w.slots[o.buf], [&](Bind b) { BindWhole(g, b, k->buf); });
      w.stands[id] = k->buf;
      continue;
    }
    UINT from = off;
    Known* k = nullptr;
    bool hit = false;
    if (arm == kRShare) k = w.table.Find(src, o.size, hit);
    if (hit) {
      from = k->first * 16;
      if (w.restoreEvery && ++hits % w.restoreEvery == 0) g.ctx->UpdateSubresource(own, 0, nullptr, src, 0, 0);
    } else {
      if (arm != kBatch) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(g.ctx->Map(w.ring, 0, first ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m))) return;
        first = false;
        PutSlice(static_cast<uint8_t*>(m.pData) + off, src, o.size);
        g.ctx->Unmap(w.ring, 0);
      }
      if (k) k->first = off / 16;
      off += aligned;
    }
    ForSlots(w.slots[o.buf], [&](Bind b) { BindAt(g, b, w.ring, from / 16, aligned / 16); });
  }
}

double g_tscPerMs = 0;
void CalibrateTsc() {
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  const uint64_t t0 = __rdtsc();
  Sleep(200);
  QueryPerformanceCounter(&b);
  g_tscPerMs = static_cast<double>(__rdtsc() - t0) / (1000.0 * static_cast<double>(b.QuadPart - a.QuadPart) / f.QuadPart);
}

struct Sample {
  double rt = 0, wall = 0, gpu = -1;
};
Sample RunFrame(Gpu& g, Arm arm, const Trace& t, Work& w) {
  const float zero[4] = {};
  const D3D11_VIEWPORT vp{0, 0, static_cast<float>(kTargetSide), static_cast<float>(kTargetSide), 0, 1};
  const UINT stride = 4, offset = 0;
  g.ctx->ClearState();
  g.ctx->ClearRenderTargetView(g.rtv, zero);
  g.ctx->OMSetRenderTargets(1, &g.rtv, nullptr);
  g.ctx->RSSetViewports(1, &vp);
  g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
  g.ctx->IASetInputLayout(g.il);
  g.ctx->IASetVertexBuffers(0, 1, &g.ids, &stride, &offset);
  g.ctx->VSSetShader(g.vs, nullptr, 0);
  g.ctx->PSSetShader(g.ps, nullptr, 0);
  g.ctx->Begin(g.dj);
  g.ctx->End(g.t0);
  ULONG64 c0 = 0, c1 = 0;
  const uint64_t w0 = __rdtsc();
  QueryThreadCycleTime(GetCurrentThread(), &c0);
  PlayFrame(g, arm, t, w);
  QueryThreadCycleTime(GetCurrentThread(), &c1);
  const uint64_t w1 = __rdtsc();
  g.ctx->End(g.t1);
  g.ctx->End(g.dj);
  g.ctx->Flush();
  Sample s;
  s.rt = (c1 - c0) / g_tscPerMs, s.wall = (w1 - w0) / g_tscPerMs;
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
  UINT64 a = 0, b = 0;
  Wait(g, g.dj, d), Wait(g, g.t0, a), Wait(g, g.t1, b);  // one frame in flight, the same for every arm
  if (!d.Disjoint && d.Frequency) s.gpu = (b - a) * 1000.0 / d.Frequency;
  return s;
}

std::vector<uint8_t> ReadTarget(Gpu& g) {
  std::vector<uint8_t> out(kTargetSide * kTargetSide * 8);
  g.ctx->CopyResource(g.staging, g.rt);
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(g.ctx->Map(g.staging, 0, D3D11_MAP_READ, 0, &m))) {
    for (UINT y = 0; y < kTargetSide; ++y)
      std::memcpy(&out[y * kTargetSide * 8], static_cast<uint8_t*>(m.pData) + y * m.RowPitch, kTargetSide * 8);
    g.ctx->Unmap(g.staging, 0);
  }
  return out;
}

double Pct(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>(p * (v.size() - 1) + 0.5)];
}

}  // namespace

int main(int argc, char** argv) {
  const char* path = nullptr;
  int reps = 20, frames = 30, warm = 5;
  uint32_t restore = 0;
  bool smoke = false, warp = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--smoke") smoke = true;
    else if (a == "--warp") warp = true;
    else if (a == "--reps" && i + 1 < argc) reps = std::max(1, std::atoi(argv[++i]));
    else if (a == "--frames" && i + 1 < argc) frames = std::max(1, std::atoi(argv[++i]));
    else if (a == "--restore" && i + 1 < argc) restore = static_cast<uint32_t>(std::atoi(argv[++i]));
    else if (a[0] != '-') path = argv[i];
    else return std::fprintf(stderr, "unknown option %s\n", argv[i]), 2;
  }
  if (smoke) reps = 2, frames = 3, warm = 1;
  Trace t;
  if (path) {
    if (!LoadTrace(path, t)) return std::fprintf(stderr, "cannot read the trace %s\n", path), 2;
  } else if (smoke) {
    MakeSynthetic(t, 400);
  } else {
    return std::fprintf(stderr, "a trace is needed (cb_share_census.py --trace), or --smoke\n"), 2;
  }
  CalibrateTsc();
  Gpu g;
  Work w;
  if (!InitGpu(g, warp) || !MakeWork(g, t, restore, w)) return 1;
  std::printf("cb share bench: %ls; trace %s: %u uploads into %zu buffers, %u repeat earlier bytes, %u draws, %zu binds; "
              "%u restores; %d frames x %d reps\n",
              g.adapter.c_str(), path ? path : "(synthetic)", t.uploads, w.own.size(), t.repeats, t.draws, t.binds.size(),
              restore, frames, reps);

  std::vector<double> rt[kArms], wall[kArms], gpu[kArms];  // per repetition: the median of its frames
  std::vector<uint8_t> image[kArms];
  for (int r = 0; r < reps; ++r)
    for (int i = 0; i < kArms; ++i) {
      const Arm arm = static_cast<Arm>(r & 1 ? kArms - 1 - i : i);  // the order turns around every repetition
      std::vector<double> a, b, c;
      for (int f = 0; f < warm + frames; ++f) {
        const Sample s = RunFrame(g, arm, t, w);
        if (f < warm) continue;
        a.push_back(s.rt), b.push_back(s.wall);
        if (s.gpu >= 0) c.push_back(s.gpu);
      }
      rt[arm].push_back(Pct(a, 0.5)), wall[arm].push_back(Pct(b, 0.5)), gpu[arm].push_back(Pct(c, 0.5));
      if (r == 0) image[arm] = ReadTarget(g);
    }

  std::printf("%-7s %10s %10s %10s   %s\n", "arm", "thread ms", "wall ms", "GPU ms",
              "saved against stock, paired: thread median [p10, p90], GPU median");
  bool same = true, pass = false, prePass = false;
  double pre = 0, preChk = 0;
  double ceiling = 0, ceilingX = 0, aa = 0;
  for (int k = 0; k < kArms; ++k) {
    std::vector<double> d, dg;
    for (int r = 0; r < reps; ++r) d.push_back(rt[kStock][r] - rt[k][r]), dg.push_back(gpu[kStock][r] - gpu[k][r]);
    const bool eq = image[k] == image[kStock];
    const bool wrong = k == kDrop || k == kDropX;
    if (!wrong) same = same && eq;
    std::printf("%-7s %10.3f %10.3f %10.3f   %+.3f [%+.3f, %+.3f], %+.3f  image %s\n", kArmNames[k], Pct(rt[k], 0.5),
                Pct(wall[k], 0.5), Pct(gpu[k], 0.5), Pct(d, 0.5), Pct(d, 0.1), Pct(d, 0.9), Pct(dg, 0.5),
                eq ? "same" : wrong ? "differs (by design)" : "DIFFERS");
    if (k == kDrop) ceiling = Pct(d, 0.5);
    if (k == kDropX) ceilingX = Pct(d, 0.5);
    if (k == kStock2) aa = Pct(d, 0.5);
    if (k == kPre) pre = Pct(d, 0.5);
    if (k == kPreChk) preChk = Pct(d, 0.5), prePass = preChk > kPreKillMs && Pct(dg, 0.5) >= -kGpuSlackMs;
    if ((k == kRShare || k == kPool) && Pct(d, 0.5) >= kKillMs && Pct(dg, 0.5) >= -kGpuSlackMs) pass = true;
  }
  if (!same) return std::printf("INVALID: an arm drew another image\n"), 10;
  if (!smoke && !warp && (aa > kAaMs || aa < -kAaMs))
    return std::printf("INVALID: A/A %+.3f ms, limit %.2f (the PC was not quiet)\n", aa, kAaMs), 11;
  std::printf("rule: %.2f ms of calling-thread time. A/A %+.3f ms. Ceiling in the frame (drop) %+.3f ms: %s; across frames (dropx) %+.3f ms. Verdict: %s\n", kKillMs, aa, ceiling,
              ceiling < kKillMs ? "no design can pass" : "room for a design", ceilingX,
              smoke || warp ? "none (smoke)" : pass ? "PASS, write the counting rider" : "KILL");
  std::printf("prefilled slices: ceiling (pre) %+.3f ms, with lookup and compare (prechk) %+.3f ms, line %.2f ms. Verdict: %s\n", pre,
              preChk, kPreKillMs, smoke || warp ? "none (smoke)" : prePass ? "PASS" : "KILL");
  return 0;
}
