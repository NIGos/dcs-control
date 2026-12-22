// The compute cull's GPU side: pool, box builder, cull of a view, the replaced draw. Used by compute_cull_lever.h.
// Render thread only (Init, Release: the worker). Proven by test/compute_cull_test.h (QV_CCULL_ONLY=1).
//
// The caller's part, not checked here: the draw is the known surface shader's on DCS's whole index buffer (Key, TakeMats of
// compute_cull_observe.h), the pixel shader reads no SV_PrimitiveID, the vertex buffers have not been written since Build,
// b11 is the draw's, the viewport covers w x h from the corner, one sample, no predicate.
#pragma once
#include "compute_cull_hlsl.h"

namespace ccull {
constexpr uint32_t kGroupBytes = 256 * 8 + 240;       // pool memory of 256 triangles
constexpr uint32_t kGroupView = 12 * 256 + 24;        // of a view's: survivor indices, mask, counts, offset, live list
constexpr uint32_t kMaxDraws = 1024, kMaxPatch = 1u << 19, kBuilds = 32, kMaxSide = 4096;
constexpr uint32_t kFixedBytes = kMaxPatch * 12 + kMaxDraws * (48 + 20 + 8) + 4096;  // copy of one index buffer, lists

// The lever's memory. A view's share holds the worst case, every triangle of a cull surviving; a longer list is culled in
// batches (Fit). 6.1 M triangles: the largest list of the 2.9.34 flights was 5.6 M, so a batch behind the first is rare.
constexpr uint64_t kLeverBytes = 156ull << 20;
// How a memory cap is split: pool and a view's survivors 8 : 7.
struct Sizes {
  uint32_t pool = 0, view = 0;  // groups of 256 triangles
  uint64_t Bytes() const { return uint64_t(pool) * kGroupBytes + uint64_t(view) * kGroupView + kFixedBytes; }
};
inline Sizes SizesFor(uint64_t cap) {
  Sizes s;
  if (cap <= kFixedBytes + (1u << 20)) return s;
  const uint64_t room = cap - kFixedBytes;
  s.pool = static_cast<uint32_t>(room * 8 / 15 / kGroupBytes), s.view = static_cast<uint32_t>(room * 7 / 15 / kGroupView);
  return s;
}

// Places in the pool: runs of groups, first fit.
class Runs {
 public:
  void Reset(uint32_t n) { free_.clear(), n ? (void)free_.push_back({0, n}) : (void)0; }
  bool Take(uint32_t n, uint32_t& at) {
    if (!n) return false;
    for (size_t i = 0; i < free_.size(); ++i) {
      if (free_[i].n < n) continue;
      at = free_[i].at, free_[i].at += n;
      if (!(free_[i].n -= n)) free_.erase(free_.begin() + i);
      return true;
    }
    return false;
  }
  void Give(uint32_t at, uint32_t n) {
    size_t i = 0;
    while (i < free_.size() && free_[i].at < at) ++i;
    free_.insert(free_.begin() + i, {at, n});
    if (i + 1 < free_.size() && free_[i].at + free_[i].n == free_[i + 1].at) free_[i].n += free_[i + 1].n, free_.erase(free_.begin() + i + 1);
    if (i && free_[i - 1].at + free_[i - 1].n == free_[i].at) free_[i - 1].n += free_[i].n, free_.erase(free_.begin() + i);
  }
  uint32_t Free() const {
    uint32_t n = 0;
    for (const Run& r : free_) n += r.n;
    return n;
  }
  size_t Pieces() const { return free_.size(); }

 private:
  struct Run {
    uint32_t at, n;
  };
  std::vector<Run> free_;
};

struct CullRec {  // DrawRec of the shader
  float T[3];
  uint32_t tris;
  float N[3];
  uint32_t grp0, first, pad[3];
};
static_assert(sizeof(CullRec) == 48);

class Core {
 public:
  enum Result { kPending, kGood, kBad };
  Core() = default;
  Core(const Core&) = delete;
  Core& operator=(const Core&) = delete;
  // d3d11's own entries, past the hooks of other levers (the billboard spread takes indirect draws for its own).
  void(STDMETHODCALLTYPE* setIb)(ID3D11DeviceContext*, ID3D11Buffer*, DXGI_FORMAT, UINT) = nullptr;
  void(STDMETHODCALLTYPE* drawInd)(ID3D11DeviceContext*, ID3D11Buffer*, UINT) = nullptr;

  // Any thread, before the first use. Null: ready.
  const char* Init(ID3D11Device* d, const Sizes& s, const char* plant = nullptr) {
    Release();
    if (!s.pool || !s.view) return "no room under the memory cap";
    if (d->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return "feature level";
    if (!chainfast::LoadCompiler()) return "no shader compiler";
    const UINT sr = D3D11_BIND_SHADER_RESOURCE, ua = D3D11_BIND_UNORDERED_ACCESS, raw = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, st = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    size_ = s;
    chunks_ = s.view / 64 + kMaxDraws;
    const bool ok =
        Make(d, s.pool * 2048, sr | ua, raw, 0, &idx_, &sIdx_, &uIdx_) && Make(d, s.pool * 240, sr | ua, raw, 0, &box_, &sBox_, &uBox_) &&
        Make(d, kMaxPatch * 12, sr, raw, 0, &copy_, &sCopy_, nullptr) && Make(d, kBuilds * 16, ua, raw, 0, &stat_, nullptr, &uStat_) &&
        Make(d, kMaxDraws * 48, sr, st, 48, &recs_, &sRecs_, nullptr) && Make(d, chunks_ * 8, sr, st, 8, &chunk_, &sChunk_, nullptr) &&
        Make(d, s.view * 4, ua, st, 4, &mask_, nullptr, &uMask_) && Make(d, s.view * 8, ua, st, 8, &cnt_, nullptr, &uCnt_) &&
        Make(d, s.view * 4, ua, st, 4, &off_, nullptr, &uOff_) && Make(d, s.view * 8, ua, st, 8, &live_, nullptr, &uLive_) &&
        Make(d, 16 + kMaxDraws * 20, ua, raw | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0, &args_, nullptr, &uArgs_) &&
        Make(d, s.view * 3072, ua | D3D11_BIND_INDEX_BUFFER, raw, 0, &out_, nullptr, &uOut_) &&
        Make(d, 32, D3D11_BIND_CONSTANT_BUFFER, 0, 0, &cbBuild_, nullptr, nullptr) && Make(d, 16, D3D11_BIND_CONSTANT_BUFFER, 0, 0, &cbCull_, nullptr, nullptr);
    if (!ok) return Release(), "no memory for its buffers";
    for (Slot& b : build_) {
      const D3D11_BUFFER_DESC bd{16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
      if (FAILED(d->CreateBuffer(&bd, nullptr, &b.read))) return Release(), "no memory for its buffers";
    }
    if (!Shader(d, "csBuild", true, plant, &builder_) || !Shader(d, "csCluster", false, plant, &cluster_) || !Shader(d, "csScan", false, plant, &scan_) ||
        !Shader(d, "csScatter", false, plant, &scatter_))
      return Release(), "its shaders do not compile";
    runs_.Reset(s.pool);
    recList_.reserve(kMaxDraws), chunkList_.reserve(chunks_);
    d->AddRef(), dev_ = d;
    return nullptr;
  }
  bool Ready() const { return dev_ != nullptr; }
  const Sizes& Room() const { return size_; }
  uint32_t FreeGroups() const { return runs_.Free(); }
  bool Take(uint32_t tris, uint32_t& grp0) { return tris && tris <= kMaxPatch && runs_.Take((tris + 255) / 256, grp0); }
  void Give(uint32_t grp0, uint32_t tris) { runs_.Give(grp0, (tris + 255) / 256); }

  // Boxes and packed indices of one patch, from DCS's own buffers (held by the caller until this returns). The ticket's
  // answer comes frames later (Poll); until it says kGood the patch must not be culled. -1: not now, or not this one.
  int Build(ID3D11DeviceContext* c, ID3D11Buffer* ib, uint32_t tris, ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1, const float N[3], uint32_t grp0) {
    if (!dev_ || !tris || tris > kMaxPatch || uint64_t(grp0) * 256 + tris > uint64_t(size_.pool) * 256 || Predicated(c)) return -1;
    D3D11_BUFFER_DESC d{};
    ib->GetDesc(&d);
    if (d.ByteWidth != tris * 12) return -1;
    int at = 0;
    while (at < static_cast<int>(kBuilds) && build_[at].busy) ++at;
    if (at == static_cast<int>(kBuilds) || !Begin(c)) return -1;
    Slot& b = build_[at];
    b.busy = true, b.groups = (tris + 255) / 256, b.number = ++number_;
    const D3D11_BOX all{0, 0, 0, tris * 12, 1, 1}, word{static_cast<UINT>(at) * 16, 0, 0, static_cast<UINT>(at) * 16 + 16, 1, 1};
    const uint32_t zero[4] = {};
    struct {
      float n[3];
      uint32_t tris, grp0, at, number, pad;
    } k{{N[0], N[1], N[2]}, tris, grp0, static_cast<uint32_t>(at), b.number, 0};
    c->CopySubresourceRegion(copy_, 0, 0, 0, 0, ib, 0, &all);
    c->UpdateSubresource(stat_, 0, &word, zero, 0, 0);
    c->UpdateSubresource(cbBuild_, 0, nullptr, &k, 0, 0);
    ID3D11ShaderResourceView* const s[4] = {t0, t1, sCopy_, nullptr};
    ID3D11UnorderedAccessView* const u[6] = {uIdx_, uBox_, uStat_};
    ID3D11Buffer* const cb[2] = {cbBuild_, nullptr};
    Bind(c, s, u, cb);
    c->CSSetShader(builder_, nullptr, 0);
    c->Dispatch(b.groups, 1, 1);
    End(c);
    c->CopySubresourceRegion(b.read, 0, 0, 0, 0, stat_, 0, &word);
    return at;
  }
  // Never waits. kGood / kBad frees the ticket. wait: tests only.
  Result Poll(ID3D11DeviceContext* c, int at, bool wait = false) {
    Slot& b = build_[at];
    if (!b.busy) return kBad;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(b.read, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return kPending;
    b.busy = false;
    if (FAILED(hr)) return kBad;
    uint32_t w[4];
    memcpy(w, m.pData, 16);
    c->Unmap(b.read, 0);
    return !w[0] && w[1] == b.groups && w[2] == b.number ? kGood : kBad;
  }

  // How many of the n patches at d one Cull takes: up to the first that has no room behind the others.
  uint32_t Fit(const CullRec* d, uint32_t n) const {
    const uint32_t room = std::min(size_.view, 65535u);  // D3D11's limit of a dispatch
    uint32_t i = 0, g = 0;
    for (; i < n && i < kMaxDraws; ++i) {
      const uint32_t gr = (d[i].tris + 255) / 256;
      if (gr > room - g) break;
      g += gr;
    }
    return i;
  }
  // One view, or a batch of it: n patches of the pool (Poll said kGood), T and N from the b0 their draws will have, b11 DCS's camera buffer
  // from its start. False: nothing was done, every draw stays DCS's. Slot i of DrawOne is d[i], until the next Cull.
  bool Cull(ID3D11DeviceContext* c, const CullRec* d, uint32_t n, ID3D11Buffer* b11, uint32_t w, uint32_t h) {
    drawn_ = 0;
    if (!dev_ || !n || n > kMaxDraws || !b11 || !w || !h || w > kMaxSide || h > kMaxSide || Predicated(c)) return false;
    recList_.clear(), chunkList_.clear();
    uint32_t g = 0;
    for (uint32_t i = 0; i < n; ++i) {
      CullRec r = d[i];
      const uint32_t gr = (r.tris + 255) / 256;
      if (!gr || r.tris > kMaxPatch || gr > size_.view - g || uint64_t(r.grp0) + gr > size_.pool) return false;
      r.first = g;
      for (uint32_t k = 0; k < gr; k += 64) chunkList_.push_back({i, k});
      recList_.push_back(r), g += gr;
    }
    if (g > 65535 || chunkList_.size() > chunks_ || !Begin(c)) return false;  // D3D11's limit of a dispatch
    struct {
      uint32_t G, n;
      float w, h;
    } k{g, n, static_cast<float>(w), static_cast<float>(h)};
    const uint32_t ini[4] = {0, 1, 1, 0};
    const D3D11_BOX a{0, 0, 0, 16, 1, 1}, r{0, 0, 0, n * 48, 1, 1}, q{0, 0, 0, static_cast<UINT>(chunkList_.size()) * 8, 1, 1};
    c->UpdateSubresource(args_, 0, &a, ini, 0, 0);
    c->UpdateSubresource(recs_, 0, &r, recList_.data(), 0, 0);
    c->UpdateSubresource(chunk_, 0, &q, chunkList_.data(), 0, 0);
    c->UpdateSubresource(cbCull_, 0, nullptr, &k, 0, 0);
    ID3D11ShaderResourceView* const s[4] = {sRecs_, sChunk_, sIdx_, sBox_};
    ID3D11UnorderedAccessView* const u[6] = {uMask_, uCnt_, uOff_, uArgs_, uOut_, uLive_};
    ID3D11Buffer* const cb[2] = {cbCull_, b11};
    Bind(c, s, u, cb);
    c->CSSetShader(cluster_, nullptr, 0);
    c->Dispatch(static_cast<UINT>(chunkList_.size()), 1, 1);
    c->CSSetShader(scan_, nullptr, 0);
    c->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* const none = nullptr;
    c->CSSetUnorderedAccessViews(3, 1, &none, nullptr);  // a UAV or the arguments, not both
    c->CSSetShader(scatter_, nullptr, 0);
    c->DispatchIndirect(args_, 0);
    End(c);
    drawn_ = n;
    return true;
  }
  // Instead of DCS's DrawIndexed of patch d[slot]; its index buffer is bound again behind it.
  bool DrawOne(ID3D11DeviceContext* c, uint32_t slot, ID3D11Buffer* dcsIb, DXGI_FORMAT f, UINT off) {
    if (slot >= drawn_) return false;
    const auto ib = [&](ID3D11Buffer* b, DXGI_FORMAT x, UINT o) { setIb ? setIb(c, b, x, o) : c->IASetIndexBuffer(b, x, o); };
    ib(out_, DXGI_FORMAT_R32_UINT, 0);
    drawInd ? drawInd(c, args_, 16 + 20 * slot) : c->DrawIndexedInstancedIndirect(args_, 16 + 20 * slot);
    ib(dcsIb, f, off);
    return true;
  }
  void Forget() { drawn_ = 0; }  // the view ended, or something the cull depended on has changed

  // The compute stage back as it was, if a fault stopped the work between Begin and End.
  void Abort(ID3D11DeviceContext* c) { End(c), drawn_ = 0; }
  // Nothing of ours may be bound or under way on the calling thread. The device goes with it: another one needs Init.
  void Release() {
    for (IUnknown** p : std::initializer_list<IUnknown**>{
             reinterpret_cast<IUnknown**>(&sIdx_), reinterpret_cast<IUnknown**>(&sBox_), reinterpret_cast<IUnknown**>(&sCopy_), reinterpret_cast<IUnknown**>(&sRecs_),
             reinterpret_cast<IUnknown**>(&sChunk_), reinterpret_cast<IUnknown**>(&uIdx_), reinterpret_cast<IUnknown**>(&uBox_), reinterpret_cast<IUnknown**>(&uStat_),
             reinterpret_cast<IUnknown**>(&uMask_), reinterpret_cast<IUnknown**>(&uCnt_), reinterpret_cast<IUnknown**>(&uOff_), reinterpret_cast<IUnknown**>(&uLive_),
             reinterpret_cast<IUnknown**>(&uArgs_), reinterpret_cast<IUnknown**>(&uOut_), reinterpret_cast<IUnknown**>(&idx_), reinterpret_cast<IUnknown**>(&box_),
             reinterpret_cast<IUnknown**>(&copy_), reinterpret_cast<IUnknown**>(&stat_), reinterpret_cast<IUnknown**>(&recs_), reinterpret_cast<IUnknown**>(&chunk_),
             reinterpret_cast<IUnknown**>(&mask_), reinterpret_cast<IUnknown**>(&cnt_), reinterpret_cast<IUnknown**>(&off_), reinterpret_cast<IUnknown**>(&live_),
             reinterpret_cast<IUnknown**>(&args_), reinterpret_cast<IUnknown**>(&out_), reinterpret_cast<IUnknown**>(&cbBuild_), reinterpret_cast<IUnknown**>(&cbCull_),
             reinterpret_cast<IUnknown**>(&builder_), reinterpret_cast<IUnknown**>(&cluster_), reinterpret_cast<IUnknown**>(&scan_), reinterpret_cast<IUnknown**>(&scatter_),
             reinterpret_cast<IUnknown**>(&dev_)})
      if (*p) (*p)->Release(), *p = nullptr;
    for (Slot& b : build_) {
      if (b.read) b.read->Release();
      b = Slot{};
    }
    runs_.Reset(0);
    size_ = Sizes{}, drawn_ = 0;
  }
  ~Core() { Release(); }

  ID3D11Buffer* Args() const { return args_; }    // for the tests and a survivor count
  ID3D11Buffer* Boxes() const { return box_; }

 private:
  struct Slot {
    ID3D11Buffer* read = nullptr;
    uint32_t groups = 0, number = 0;
    bool busy = false;
  };
  static bool Predicated(ID3D11DeviceContext* c) {  // it could leave out our uploads and dispatches, and DCS's
    ID3D11Predicate* p = nullptr;
    BOOL v = FALSE;
    c->GetPredication(&p, &v);
    if (p) p->Release();
    return p != nullptr;
  }
  static bool Make(ID3D11Device* d, UINT bytes, UINT bind, UINT misc, UINT stride, ID3D11Buffer** b, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
    const D3D11_BUFFER_DESC bd{bytes, D3D11_USAGE_DEFAULT, bind, 0, misc, stride};
    if (FAILED(d->CreateBuffer(&bd, nullptr, b))) return false;
    const UINT n = bytes / (stride ? stride : 4);
    if (s) {
      D3D11_SHADER_RESOURCE_VIEW_DESC v{stride ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_TYPELESS, D3D11_SRV_DIMENSION_BUFFEREX};
      v.BufferEx.NumElements = n, v.BufferEx.Flags = stride ? 0 : D3D11_BUFFEREX_SRV_FLAG_RAW;
      if (FAILED(d->CreateShaderResourceView(*b, &v, s))) return false;
    }
    if (u) {
      D3D11_UNORDERED_ACCESS_VIEW_DESC v{stride ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
      v.Buffer.NumElements = n, v.Buffer.Flags = stride ? 0 : D3D11_BUFFER_UAV_FLAG_RAW;
      if (FAILED(d->CreateUnorderedAccessView(*b, &v, u))) return false;
    }
    return true;
  }
  // plant: a line of text put before the source (the tests' planted faults).
  static bool Shader(ID3D11Device* d, const char* entry, bool forBuild, const char* plant, ID3D11ComputeShader** s) {
    const std::string src = std::string(forBuild ? "#define BUILD 1\n" : "") + (plant ? plant : "") + kCullHlsl;
    ID3DBlob *b = nullptr, *e = nullptr;
    const HRESULT hr = chainfast::g_compile(src.c_str(), src.size(), "compute_cull", nullptr, nullptr, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
#ifdef DCSQV_TESTS_SAY
    if (e) printf("%s: %s\n", entry, static_cast<const char*>(e->GetBufferPointer()));
#endif
    if (e) e->Release();
    const bool ok = SUCCEEDED(hr) && b && SUCCEEDED(d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, s));
    if (b) b->Release();
    return ok;
  }

 public:  // the lever's check compares through them too
  // What is bound where we bind: the shader with its class instances, b0-b1 with their ranges, t0-t3, u0-u5.
  bool Begin(ID3D11DeviceContext* c) {
    if (was_.on || FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&was_.c1)))) return false;
    was_.nci = 256;
    was_.bound = chainfast::g_curCs;
    c->CSGetShader(&was_.cs, was_.ci, &was_.nci);
    c->CSGetShaderResources(0, 4, was_.s);
    c->CSGetUnorderedAccessViews(0, 6, was_.u);
    was_.c1->CSGetConstantBuffers1(0, 2, was_.cb, was_.first, was_.num);
    was_.on = true;
    return true;
  }
  static void Bind(ID3D11DeviceContext* c, ID3D11ShaderResourceView* const (&s)[4], ID3D11UnorderedAccessView* const (&u)[6], ID3D11Buffer* const (&cb)[2]) {
    ID3D11UnorderedAccessView* const none[6] = {};
    c->CSSetUnorderedAccessViews(0, 6, none, nullptr);
    c->CSSetShaderResources(0, 4, s);
    c->CSSetUnorderedAccessViews(0, 6, u, nullptr);
    c->CSSetConstantBuffers(0, 2, cb);
  }
  void End(ID3D11DeviceContext* c) {
    if (!was_.on) return;
    static const UINT keep[6] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u};  // append buffers keep their counters
    ID3D11ShaderResourceView* const none[4] = {};
    c->CSSetShaderResources(0, 4, none);
    c->CSSetUnorderedAccessViews(0, 6, was_.u, keep);
    c->CSSetShaderResources(0, 4, was_.s);
    was_.c1->CSSetConstantBuffers1(0, 2, was_.cb, was_.first, was_.num);
    c->CSSetShader(was_.cs, was_.nci ? was_.ci : nullptr, was_.nci);
    chainfast::g_curCs = was_.bound;  // its hook has noted our binds as DCS's
    for (auto*& x : was_.s) x ? (void)x->Release() : (void)0, x = nullptr;
    for (auto*& x : was_.u) x ? (void)x->Release() : (void)0, x = nullptr;
    for (auto*& x : was_.cb) x ? (void)x->Release() : (void)0, x = nullptr;
    for (UINT i = 0; i < was_.nci; ++i) was_.ci[i]->Release(), was_.ci[i] = nullptr;
    if (was_.cs) was_.cs->Release(), was_.cs = nullptr;
    was_.c1->Release(), was_.c1 = nullptr;
    was_.on = false;
  }

 private:
  struct Was {
    bool on = false;
    ID3D11DeviceContext1* c1 = nullptr;
    ID3D11ComputeShader* cs = nullptr;
    ID3D11ClassInstance* ci[256] = {};
    UINT nci = 0;
    ID3D11ShaderResourceView* s[4] = {};
    ID3D11UnorderedAccessView* u[6] = {};
    ID3D11Buffer* cb[2] = {};
    UINT first[2] = {}, num[2] = {};
    ID3D11ComputeShader* bound = nullptr;
  } was_;
  ID3D11Device* dev_ = nullptr;
  Sizes size_;
  uint32_t chunks_ = 0, drawn_ = 0, number_ = 0;
  Runs runs_;
  std::vector<CullRec> recList_;
  std::vector<std::array<uint32_t, 2>> chunkList_;
  Slot build_[kBuilds];
  ID3D11Buffer *idx_ = nullptr, *box_ = nullptr, *copy_ = nullptr, *stat_ = nullptr, *recs_ = nullptr, *chunk_ = nullptr, *mask_ = nullptr, *cnt_ = nullptr,
               *off_ = nullptr, *live_ = nullptr, *args_ = nullptr, *out_ = nullptr, *cbBuild_ = nullptr, *cbCull_ = nullptr;
  ID3D11ShaderResourceView *sIdx_ = nullptr, *sBox_ = nullptr, *sCopy_ = nullptr, *sRecs_ = nullptr, *sChunk_ = nullptr;
  ID3D11UnorderedAccessView *uIdx_ = nullptr, *uBox_ = nullptr, *uStat_ = nullptr, *uMask_ = nullptr, *uCnt_ = nullptr, *uOff_ = nullptr, *uLive_ = nullptr,
                            *uArgs_ = nullptr, *uOut_ = nullptr;
  ID3D11ComputeShader *builder_ = nullptr, *cluster_ = nullptr, *scan_ = nullptr, *scatter_ = nullptr;
};
}  // namespace ccull
