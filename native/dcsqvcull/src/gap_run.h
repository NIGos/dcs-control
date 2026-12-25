// GPU map, part 2: the plan runner of gap_ablate.h. DEVELOPMENT ONLY ([GapDev] Enable=1 in the dev ini; never shipped).
//
// A plan file gap_plan.txt next to the dev ini starts one run (worker.inc picks it up and deletes it). A run is one
// gpu_pass_timing.h session in full mode with pipeline statistics; the plan's lines are executed in order ('#' starts
// a comment line):
//   out <folder>                      where the files go (created; default: the dev ini's folder); the rest of the line
//   shadow 0|1                        1: VS / PS from the split filter's shadow when it is known (else the Get calls)
//   ops 0|1                           1: a timestamp pair around each copy / clear / dispatch inside a pass (blocks.csv
//                                     rows occ 200 + op + 1: GPU ms inside those ops per kind)
//   hooks 0|1                         0: draw hooks out (pass kinds and statistics only, cheaper for long dumps)
//   enum <frames>                     counts every class over that many frames -> classes.csv, kinds.csv
//   probe <class id> ...              describes the next draw of each class (bindings, resources) -> probes.txt
//   dump <frames>                     every pass's interval on the GPU clock -> frames.csv
//   frames <n> settle <n> rounds <n>  block length, frames dropped at the start of each block, repetitions
//   step <name> <spec>                one ablation; spec = terms joined by '+': c:<class id>[:mode], k:<kind id>[:mode],
//                                     e:1 (W2 below); mode = cull (default) | nops | vsonly | degen; "none" = nothing
//   w2 [every]                        W2 empty-indirect: from here on every DrawIndexedInstancedIndirect inside a pass
//                                     has its InstanceCount copied to a staging buffer every <every> frames (default 4,
//                                     in OFF and ON blocks alike) and read back without waiting; adds the step
//                                     "W2 empty-indirect" (spec e:1): in its ON blocks a draw whose (args buffer,
//                                     offset) read 0 in the last read-back frame is not issued. -> w2.csv per run
//   run                               runs the steps listed so far: per round and step one OFF block, one ON block
//                                     (a last OFF block closes it) -> blocks.csv (appended); forgets the steps
//   hold <frames> <name> <spec>       keeps one ablation on for that many frames; hold_<name>.txt exists meanwhile
//   zero <frames> [every N] [min MB]  zero_tiles.h: which 64 KiB tiles of DCS's resources of MB and above are zero, every
//                                     N frames -> zero.csv
//   hdr <frames>                      zero_tiles.h: Far depth's second HDR copy against DCS's texture after xrEndFrame
//   done <file>                       creates that file (the rest of the line) when the plan reaches it (also after an
//                                     early stop)
// blocks.csv: run,block,round,step,name,on,kind,occ,n,ms_mean,ms_sd,stat_n,ia,vs,cprims,ps,samples. Per block and
// (pass kind, call order within the frame; occ -1 = the kind's sum) the mean and standard deviation over the block's
// frames of the exclusive GPU ms, and the per-frame means of the pipeline statistics of the outermost passes. kind -1:
// frame period (first pass start to the next frame's), -2: passes span, -3: draws not issued or altered per frame.
// The parser is native\dcsqvcull\tools\gap_report.py (step deltas ON - OFF with their noise).
//
// Included once from main.cpp inside its anonymous namespace (features.inc), after gpu_pass_timing.h and
// early_shaders.h (shader ids from its creation record).
#pragma once

namespace gap {

// ---------------------------------------------------------------------------
// Probe: what is bound at one draw of a class (render thread)
// ---------------------------------------------------------------------------
std::mutex g_probeMutex;
std::vector<std::string> g_probeText;
const GUID kDebugName = {0x429b8c22, 0x9188, 0x4b0c, {0x87, 0x42, 0xac, 0xb0, 0xbf, 0x85, 0xc2, 0x00}};

inline std::string ResText(ID3D11Resource* r) {
  if (!r) return "null";
  char t[256] = "";
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
    D3D11_BUFFER_DESC d{};
    static_cast<ID3D11Buffer*>(r)->GetDesc(&d);
    snprintf(t, sizeof(t), "buffer %u bytes stride %u misc 0x%x", d.ByteWidth, d.StructureByteStride, d.MiscFlags);
  } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    D3D11_TEXTURE2D_DESC d{};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&d);
    snprintf(t, sizeof(t), "tex2d %ux%u fmt %d mips %u array %u bind 0x%x misc 0x%x", d.Width, d.Height, static_cast<int>(d.Format),
             d.MipLevels, d.ArraySize, d.BindFlags, d.MiscFlags);
  } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
    D3D11_TEXTURE3D_DESC d{};
    static_cast<ID3D11Texture3D*>(r)->GetDesc(&d);
    snprintf(t, sizeof(t), "tex3d %ux%ux%u fmt %d mips %u", d.Width, d.Height, d.Depth, static_cast<int>(d.Format), d.MipLevels);
  } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
    D3D11_TEXTURE1D_DESC d{};
    static_cast<ID3D11Texture1D*>(r)->GetDesc(&d);
    snprintf(t, sizeof(t), "tex1d %u fmt %d", d.Width, static_cast<int>(d.Format));
  }
  std::string s = t;
  char pp[32];
  snprintf(pp, sizeof(pp), " @%p", static_cast<void*>(r));  // resource identity across probes
  s += pp;
  char name[128] = {};
  UINT n = sizeof(name) - 1;
  if (SUCCEEDED(r->GetPrivateData(kDebugName, &n, name)) && n) {
    for (char& ch : name)
      if (ch && (ch < 0x20 || ch > 0x7e || ch == ',')) ch = '_';
    s += " name '";
    s += name;
    s += "'";
  }
  return s;
}

void ProbeCapture(Ctx* c, Class* k, int dk, UINT idx, UINT inst) {
  k->probe.fetch_sub(1, std::memory_order_relaxed);
  std::string o;
  char t[512];
  snprintf(t, sizeof(t), "class %u kind %u call %s indices/vertices %u instances %u topology %u occ %d\n", k->id, k->meta >> 8,
           kDrawKindName[dk], idx, inst, k->topo, g_curOcc);
  o += t;
  {
    ID3D11InputLayout* il = nullptr;
    c->IAGetInputLayout(&il);
    ID3D11Buffer* vb[4] = {};
    UINT stride[4] = {}, off[4] = {};
    c->IAGetVertexBuffers(0, 4, vb, stride, off);
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    UINT ioff = 0;
    c->IAGetIndexBuffer(&ib, &fmt, &ioff);
    snprintf(t, sizeof(t), "  IA layout %p index format %d (%s)\n", static_cast<void*>(il), static_cast<int>(fmt), ResText(ib).c_str());
    o += t;
    for (int i = 0; i < 4; ++i)
      if (vb[i]) {
        snprintf(t, sizeof(t), "  IA vb%d stride %u (%s)\n", i, stride[i], ResText(vb[i]).c_str());
        o += t;
        vb[i]->Release();
      }
    if (il) il->Release();
    if (ib) ib->Release();
  }
  static ID3D11ShaderResourceView* srv[128];
  for (int stage = 0; stage < 5; ++stage) {  // VS PS HS DS GS
    static const char* const st[5] = {"VS", "PS", "HS", "DS", "GS"};
    ID3D11Buffer* cb[14] = {};
    memset(srv, 0, sizeof(srv));
    switch (stage) {
      case 0: c->VSGetConstantBuffers(0, 14, cb), c->VSGetShaderResources(0, 128, srv); break;
      case 1: c->PSGetConstantBuffers(0, 14, cb), c->PSGetShaderResources(0, 128, srv); break;
      case 2: c->HSGetConstantBuffers(0, 14, cb), c->HSGetShaderResources(0, 128, srv); break;
      case 3: c->DSGetConstantBuffers(0, 14, cb), c->DSGetShaderResources(0, 128, srv); break;
      default: c->GSGetConstantBuffers(0, 14, cb), c->GSGetShaderResources(0, 128, srv); break;
    }
    bool any = false;
    for (int i = 0; i < 14; ++i)
      if (cb[i]) {
        if (!any) o += std::string("  ") + st[stage] + " cb:";
        any = true;
        D3D11_BUFFER_DESC d{};
        cb[i]->GetDesc(&d);
        snprintf(t, sizeof(t), " b%d=%u", i, d.ByteWidth);
        o += t;
        cb[i]->Release();
      }
    if (any) o += "\n";
    for (int i = 0; i < 128; ++i)
      if (srv[i]) {
        ID3D11Resource* r = nullptr;
        srv[i]->GetResource(&r);
        snprintf(t, sizeof(t), "  %s t%d: %s\n", st[stage], i, ResText(r).c_str());
        o += t;
        if (r) r->Release();
        srv[i]->Release();
      }
  }
  {
    ID3D11RenderTargetView* rtv[8] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(8, rtv, &dsv);
    for (int i = 0; i < 8; ++i)
      if (rtv[i]) {
        ID3D11Resource* r = nullptr;
        rtv[i]->GetResource(&r);
        snprintf(t, sizeof(t), "  RT%d: %s\n", i, ResText(r).c_str());
        o += t;
        if (r) r->Release();
        rtv[i]->Release();
      }
    if (dsv) {
      ID3D11Resource* r = nullptr;
      dsv->GetResource(&r);
      snprintf(t, sizeof(t), "  DS: %s\n", ResText(r).c_str());
      o += t;
      if (r) r->Release();
      dsv->Release();
    }
    UINT nvp = 1;
    D3D11_VIEWPORT vp{};
    c->RSGetViewports(&nvp, &vp);
    ID3D11RasterizerState* rs = nullptr;
    c->RSGetState(&rs);
    D3D11_RASTERIZER_DESC rd{};
    if (rs) rs->GetDesc(&rd), rs->Release();
    ID3D11DepthStencilState* dss = nullptr;
    UINT ref = 0;
    c->OMGetDepthStencilState(&dss, &ref);
    D3D11_DEPTH_STENCIL_DESC dd{};
    if (dss) dss->GetDesc(&dd), dss->Release();
    ID3D11BlendState* bs = nullptr;
    FLOAT bf[4];
    UINT sm = 0;
    c->OMGetBlendState(&bs, bf, &sm);
    D3D11_BLEND_DESC bd{};
    if (bs) bs->GetDesc(&bd), bs->Release();
    snprintf(t, sizeof(t),
             "  viewport %.0f,%.0f %.0fx%.0f  raster fill %d cull %d bias %d scissor %d  depth enable %d write %d func %d "
             "stencil %d ref %u  blend0 %d a2c %d writemask0 0x%x\n",
             vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, static_cast<int>(rd.FillMode), static_cast<int>(rd.CullMode),
             rd.DepthBias, rd.ScissorEnable, dd.DepthEnable, static_cast<int>(dd.DepthWriteMask), static_cast<int>(dd.DepthFunc),
             dd.StencilEnable, ref, bd.RenderTarget[0].BlendEnable, bd.AlphaToCoverageEnable, bd.RenderTarget[0].RenderTargetWriteMask);
    o += t;
    ID3D11UnorderedAccessView* uav[8] = {};
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 8, uav);
    for (int i = 0; i < 8; ++i)
      if (uav[i]) {
        ID3D11Resource* r = nullptr;
        uav[i]->GetResource(&r);
        snprintf(t, sizeof(t), "  UAV%d: %s\n", i, ResText(r).c_str());
        o += t;
        if (r) r->Release();
        uav[i]->Release();
      }
  }
  std::lock_guard<std::mutex> lock(g_probeMutex);
  g_probeText.push_back(std::move(o));
}

// ---------------------------------------------------------------------------
// W2: empty DrawIndexedInstancedIndirect (render thread; the aggregation is pure and unit-tested)
// ---------------------------------------------------------------------------
struct W2Key {
  const void* buf;
  UINT off;
  bool operator==(const W2Key& o) const { return buf == o.buf && off == o.off; }
};
struct W2KeyHash {
  size_t operator()(const W2Key& k) const {
    return static_cast<size_t>((reinterpret_cast<uintptr_t>(k.buf) >> 4) * 0x9e3779b97f4a7c15ull ^ k.off * 0xc2b2ae3d27d4eb4full);
  }
};
using W2Map = std::unordered_map<W2Key, uint32_t, W2KeyHash>;
struct W2Rec {
  W2Key key;
  uint16_t kind;
  uint8_t culled;  // not issued (ON block, read 0 earlier)
};
struct W2Kind {
  uint64_t draws = 0, empty = 0, culled = 0, wrong = 0;  // wrong: culled, but this very frame's count was not 0
};
struct W2Agg {
  uint64_t frames = 0;
  W2Kind k[kMaxKinds];
};
// One read-back frame: the per-kind counts, and `last` becomes this frame's (key -> InstanceCount). A key drawn more
// than once in the frame keeps its LAST count (that is what a later cull of the same key would have needed).
inline void W2AddFrame(const std::vector<W2Rec>& recs, const uint32_t* counts, W2Map* last, W2Agg* a) {
  ++a->frames;
  last->clear();
  for (size_t j = 0; j < recs.size(); ++j) {
    const W2Rec& r = recs[j];
    W2Kind& k = a->k[r.kind < kMaxKinds ? r.kind : 0];
    const bool empty = counts[j] == 0;
    ++k.draws;
    if (empty) ++k.empty;
    if (r.culled) {
      ++k.culled;
      if (!empty) ++k.wrong;
    }
    (*last)[r.key] = counts[j];
  }
}
// The cull decision (pure): true when the key read 0 in the last read-back frame. Unknown keys are drawn.
inline bool W2ShouldCull(const W2Map& last, const W2Key& key, bool* known) {
  auto it = last.find(key);
  *known = it != last.end();
  return *known && it->second == 0;
}

constexpr int kW2Ring = 4;
constexpr uint32_t kW2MaxRec = 16384;
struct W2Slot {
  ID3D11Buffer* st = nullptr;  // staging, kW2MaxRec x 4 bytes: draw j's InstanceCount at j x 4
  std::vector<W2Rec> recs;
  bool open = false, pending = false;
  int waits = 0;
  uint64_t seq = 0;
};
W2Slot g_w2Ring[kW2Ring];
int g_w2Cur = -1;
uint64_t g_w2FrameNo = 0, g_w2Seq = 0;
std::atomic<int> g_w2Every{4};
W2Map g_w2Last;  // render thread only
std::mutex g_w2Mu;
W2Agg g_w2Agg;  // under g_w2Mu
std::atomic<uint64_t> g_w2Seen{0}, g_w2Culled{0}, g_w2Unknown{0}, g_w2NoArgs{0}, g_w2Lost{0}, g_w2Overflow{0},
    g_w2StagingFail{0};

// gpt's own CopySubresourceRegion entry when its table hooks are in (the copy is not counted as one of DCS's ops),
// then its re-arm (d3d11 may switch that entry inside the call).
inline void W2Copy(Ctx* c, ID3D11Buffer* dst, UINT dstX, ID3D11Buffer* src, const D3D11_BOX* box) {
  if (gpt::g_opsHooked.load(std::memory_order_relaxed) && gpt::g_orig[gpt::kCopySubresourceRegion]) {
    gpt::Orig<decltype(&gpt::H_CopySubresourceRegion)>(gpt::kCopySubresourceRegion)(c, dst, 0, dstX, 0, 0, src, 0, box);
    gpt::Rearm(c, gpt::kCopySubresourceRegion);
  } else {
    c->CopySubresourceRegion(dst, 0, dstX, 0, 0, src, 0, box);
  }
}

void W2Poll(Ctx* c) {
  for (;;) {  // oldest pending slot first, so g_w2Last ends with the newest frame read
    W2Slot* s = nullptr;
    for (W2Slot& x : g_w2Ring)
      if (x.pending && (!s || x.seq < s->seq)) s = &x;
    if (!s) return;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(s->st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++s->waits > 240) s->pending = false, g_w2Lost.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    s->pending = false;
    if (FAILED(hr)) {
      g_w2Lost.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    {
      std::lock_guard<std::mutex> lock(g_w2Mu);
      W2AddFrame(s->recs, static_cast<const uint32_t*>(m.pData), &g_w2Last, &g_w2Agg);
    }
    c->Unmap(s->st, 0);
  }
}

// Frame open (gap_ablate.h FrameOpen, render thread, only while g_w2On).
void W2Frame() {
  if (g_w2Cur >= 0) {
    W2Slot& s = g_w2Ring[g_w2Cur];
    s.open = false;
    s.pending = !s.recs.empty() && s.st;
    g_w2Cur = -1;
  }
  if (g_ctx) W2Poll(g_ctx);
  const int every = (std::max)(1, g_w2Every.load(std::memory_order_relaxed));
  if (g_w2FrameNo++ % static_cast<uint64_t>(every) != 0) return;
  for (int i = 0; i < kW2Ring; ++i)
    if (!g_w2Ring[i].open && !g_w2Ring[i].pending) {
      W2Slot& s = g_w2Ring[i];
      s.open = true, s.waits = 0, s.seq = ++g_w2Seq;
      s.recs.clear();
      g_w2Cur = i;
      return;
    }
  g_w2Lost.fetch_add(1, std::memory_order_relaxed);
}

// Before DCS's DrawIndexedInstancedIndirect inside a pass (gap_ablate.h H_kIndexedIndirect, render thread, after the
// class decision). Reads DCS's args only through a GPU copy into our staging buffer.
void W2Draw(Ctx* c, ID3D11Buffer* args, UINT off, int* mode) {
  g_w2Seen.fetch_add(1, std::memory_order_relaxed);
  if (!args) {
    g_w2NoArgs.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const W2Key key{args, off};
  bool culled = false;
  if (*mode == kNone && g_w2Cull.load(std::memory_order_relaxed)) {
    bool known = false;
    if (W2ShouldCull(g_w2Last, key, &known)) {
      *mode = kCull;
      culled = true;
      g_w2Culled.fetch_add(1, std::memory_order_relaxed);
    } else if (!known) {
      g_w2Unknown.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (g_w2Cur < 0) return;
  W2Slot& s = g_w2Ring[g_w2Cur];
  if (s.recs.size() >= kW2MaxRec) {
    g_w2Overflow.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (!s.st) {
    D3D11_BUFFER_DESC bd{kW2MaxRec * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (!gpt::g_dev || FAILED(gpt::g_dev->CreateBuffer(&bd, nullptr, &s.st)) || !s.st) {
      s.st = nullptr;
      g_w2StagingFail.fetch_add(1, std::memory_order_relaxed);
      s.open = false;
      g_w2Cur = -1;
      return;
    }
  }
  const D3D11_BOX box{off + 4, 0, 0, off + 8, 1, 1};  // InstanceCount
  W2Copy(c, s.st, static_cast<UINT>(s.recs.size() * 4), args, &box);
  s.recs.push_back({key, static_cast<uint16_t>(g_curKind), static_cast<uint8_t>(culled ? 1 : 0)});
}

void W2Reset() {
  std::lock_guard<std::mutex> lock(g_w2Mu);
  g_w2Agg = W2Agg{};
  for (auto* a : {&g_w2Seen, &g_w2Culled, &g_w2Unknown, &g_w2NoArgs, &g_w2Lost, &g_w2Overflow, &g_w2StagingFail}) a->store(0);
}
// Run thread, after gpt::End (the render thread no longer touches the ring).
void W2Release() {
  for (W2Slot& s : g_w2Ring) {
    if (s.st) s.st->Release();
    s = W2Slot{};
  }
  g_w2Cur = -1;
  g_w2FrameNo = 0;
  g_w2Last.clear();
}

// ---------------------------------------------------------------------------
// Per-block aggregation of the timing frames (run thread; pure apart from g_tag / g_tagSkips, unit-tested)
// ---------------------------------------------------------------------------
struct Acc {
  uint64_t n = 0;
  double s = 0, s2 = 0;
  void Add(double x) { ++n, s += x, s2 += x * x; }
  double Mean() const { return n ? s / n : 0; }
  double Sd() const { return n > 1 ? sqrt((std::max)(0.0, (s2 - s * s / n) / (n - 1))) : 0; }
};
struct Row {
  Acc ms;
  uint64_t statN = 0;
  double ia = 0, vs = 0, cp = 0, ps = 0, smp = 0;
};
struct BlockAgg {
  std::map<uint32_t, Row> rows;  // kind << 8 | (occ + 1), 0 in the low byte = the kind's sum
  Acc period, span, skips;
};
struct BlockInfo {
  int step, round;
  bool on;
};
std::vector<BlockAgg> g_agg;
int g_settle = 4;
struct Prev {
  bool ok = false;
  uint64_t serial = 0, freq = 0;
  int64_t first = -1;
  int block = -1, fib = 0;
} g_prev;
uint64_t g_framesRead = 0;
FILE* g_dump = nullptr;

void Process(std::vector<gpt::Done>& done) {
  std::sort(done.begin(), done.end(), [](const gpt::Done& a, const gpt::Done& b) { return a.serial < b.serial; });
  struct OpenP {
    void* pass;
    uint64_t t, child;
  };
  std::vector<OpenP> st;
  for (const gpt::Done& d : done) {
    ++g_framesRead;
    const uint32_t tag = g_tag[d.serial & (kTagRing - 1)].load(std::memory_order_relaxed);
    const int block = static_cast<int>(tag >> 10) - 1, fib = static_cast<int>(tag & 1023);
    const double ms = d.freq ? 1000.0 / static_cast<double>(d.freq) : 0.0;
    int64_t firstTop = -1, lastTopEnd = -1;
    st.clear();
    std::vector<double> perKind(kMaxKinds, 0.0);
    std::vector<uint8_t> seen(kMaxKinds, 0), occ(kMaxKinds, 0);
    std::unordered_map<void*, uint16_t> kindOf;
    std::map<uint32_t, double> opMs;
    uint64_t opT = 0;
    const bool use = block >= 0 && block < static_cast<int>(g_agg.size()) && fib >= g_settle;
    BlockAgg* a = use ? &g_agg[block] : nullptr;
    for (size_t i = 0; i < d.ev.size() && i < d.ticks.size(); ++i) {
      const gpt::Event& e = d.ev[i];
      const uint64_t t = d.ticks[i];
      const int k = e.kind < kMaxKinds ? e.kind : 0;
      if (e.type == gpt::kBegin) {
        if (st.empty() && firstTop < 0) firstTop = static_cast<int64_t>(t);
        st.push_back({e.pass, t, 0});
        kindOf[e.pass] = e.kind;
      } else if (e.type == gpt::kEnd) {
        if (st.empty() || st.back().pass != e.pass) {
          st.clear();
          continue;
        }
        const OpenP o = st.back();
        st.pop_back();
        const uint64_t incl = t > o.t ? t - o.t : 0, excl = incl > o.child ? incl - o.child : 0;
        if (!st.empty())
          st.back().child += incl;
        else
          lastTopEnd = static_cast<int64_t>(t);
        if (g_dump)  // plan line "dump <frames>": every pass's interval on the GPU clock
          fprintf(g_dump, "%llu,%u,%d,%d,%llu,%llu,%llu\n", static_cast<unsigned long long>(d.serial), static_cast<unsigned>(e.kind),
                  static_cast<int>(st.size()), static_cast<int>(occ[k]), static_cast<unsigned long long>(o.t),
                  static_cast<unsigned long long>(t), static_cast<unsigned long long>(d.freq));
        perKind[k] += excl * ms;
        seen[k] = 1;
        const int oc = occ[k] < 254 ? occ[k]++ : 254;
        if (a) a->rows[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(oc + 1)].ms.Add(excl * ms);
      } else if (e.type == gpt::kOpBegin) {
        opT = t;
      } else if (e.type == gpt::kOpEnd) {  // plan line "ops 1": GPU time inside copies / clears / dispatches, by pass kind
        const intptr_t op = reinterpret_cast<intptr_t>(e.pass);
        if (op >= 0 && op <= gpt::kOpCount && t >= opT) opMs[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(201 + op)] += (t - opT) * ms;
      }
    }
    if (a) {
      for (const auto& kv : opMs) a->rows[kv.first].ms.Add(kv.second);
      for (int k = 0; k < kMaxKinds; ++k)
        if (seen[k]) a->rows[static_cast<uint32_t>(k) << 8].ms.Add(perKind[k]);
      if (firstTop >= 0 && lastTopEnd >= firstTop) a->span.Add((lastTopEnd - firstTop) * ms);
      a->skips.Add(g_tagSkips[d.serial & (kTagRing - 1)].load(std::memory_order_relaxed));
      if (!d.stats.empty()) {
        std::vector<uint8_t> socc(kMaxKinds, 0), sseen(kMaxKinds, 0);
        std::vector<gpt::PassStats> sum(kMaxKinds);
        for (const gpt::PassStats& p : d.stats) {
          auto it = kindOf.find(p.pass);
          const int k = it != kindOf.end() && it->second < kMaxKinds ? it->second : 0;
          const int oc = socc[k] < 254 ? socc[k]++ : 254;
          Row& r = a->rows[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(oc + 1)];
          ++r.statN;
          r.ia += p.ia, r.vs += p.vs, r.cp += p.cPrims, r.ps += p.ps, r.smp += p.samples;
          sseen[k] = 1;
          sum[k].ia += p.ia, sum[k].vs += p.vs, sum[k].cPrims += p.cPrims, sum[k].ps += p.ps, sum[k].samples += p.samples;
        }
        for (int k = 0; k < kMaxKinds; ++k)
          if (sseen[k]) {
            Row& r = a->rows[static_cast<uint32_t>(k) << 8];
            ++r.statN;
            r.ia += sum[k].ia, r.vs += sum[k].vs, r.cp += sum[k].cPrims, r.ps += sum[k].ps, r.smp += sum[k].samples;
          }
      }
    }
    // The frame period belongs to the earlier frame (its GPU work fills that interval).
    if (g_prev.ok && g_prev.serial + 1 == d.serial && g_prev.freq == d.freq && firstTop > g_prev.first && g_prev.block >= 0 &&
        g_prev.block < static_cast<int>(g_agg.size()) && g_prev.fib >= g_settle)
      g_agg[g_prev.block].period.Add((firstTop - g_prev.first) * ms);
    g_prev.ok = firstTop >= 0;
    g_prev.serial = d.serial, g_prev.freq = d.freq, g_prev.first = firstTop, g_prev.block = block, g_prev.fib = fib;
  }
}

// ---------------------------------------------------------------------------
// The run
// ---------------------------------------------------------------------------
std::atomic<bool> g_running{false};
std::wstring g_planPath;

struct Step {
  std::string name, spec;
  std::vector<Term> terms;
};

inline bool ParseSpec(const std::string& spec, std::vector<Term>* out) {
  out->clear();
  if (spec == "none") return true;
  size_t p = 0;
  while (p < spec.size()) {
    size_t e = spec.find('+', p);
    if (e == std::string::npos) e = spec.size();
    const std::string t = spec.substr(p, e - p);
    p = e + 1;
    if (t.size() >= 3 && t[0] == 'e' && t[1] == ':') {  // W2: empty indirect draws culled in the ON block
      out->push_back({false, kW2Term, static_cast<uint8_t>(atoi(t.c_str() + 2) ? 1 : 0)});
      continue;
    }
    if (t.size() < 3 || (t[0] != 'c' && t[0] != 'k') || t[1] != ':') return false;
    char* end = nullptr;
    const unsigned long id = strtoul(t.c_str() + 2, &end, 10);
    if (end == t.c_str() + 2) return false;
    uint8_t mode = kCull;
    if (end && *end == ':') {
      const std::string m = end + 1;
      mode = m == "cull" ? kCull : m == "nops" ? kNoPs : m == "vsonly" ? kVsOnly : m == "degen" ? kDegen : 0;
      if (!mode) return false;
    } else if (end && *end) {
      return false;
    }
    out->push_back({t[0] == 'k', static_cast<uint32_t>(id), mode});
  }
  return !out->empty();
}

// The blocks of a "run": per round and step one OFF block, one ON block, then a closing OFF block (pure).
inline void BuildRun(const std::vector<Step>& steps, int rounds, int frames, std::vector<Block>* blocks,
                     std::vector<BlockInfo>* info) {
  blocks->clear(), info->clear();
  for (int r = 0; r < rounds; ++r)
    for (size_t i = 0; i < steps.size(); ++i) {
      Block off;
      off.frames = frames;
      blocks->push_back(off);
      info->push_back({static_cast<int>(i), r, false});
      Block on;
      on.frames = frames;
      on.terms = steps[i].terms;
      blocks->push_back(std::move(on));
      info->push_back({static_cast<int>(i), r, true});
    }
  Block last;
  last.frames = frames;
  blocks->push_back(last);
  info->push_back({-1, rounds, false});
}

inline void MakeDirs(const std::wstring& dir) {
  for (size_t p = dir.find(L'\\', 3); p != std::wstring::npos; p = dir.find(L'\\', p + 1))
    CreateDirectoryW(dir.substr(0, p).c_str(), nullptr);
}
inline void Touch(const std::wstring& path) {
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"w") == 0 && f) fclose(f);
}
inline FILE* OpenOut(const std::wstring& dir, const wchar_t* name, const wchar_t* mode) {
  FILE* f = nullptr;
  _wfopen_s(&f, (dir + name).c_str(), mode);
  return f;
}

// Sets a schedule and waits for it to run out, reading timing frames meanwhile. False: it did not finish.
bool RunSchedule(std::vector<Block>&& blocks, size_t aggBlocks) {
  g_schedLen.store(0);
  Sleep(60);
  g_agg.clear();
  g_agg.resize(aggBlocks);
  g_prev = Prev{};
  int total = 0;
  for (const Block& b : blocks) total += b.frames;
  g_sched = std::move(blocks);
  g_blockIdx.store(-1);
  const int len = static_cast<int>(g_sched.size());
  g_schedLen.store(len);
  uint64_t lastFrames = g_frames.load();
  ULONGLONG lastMove = GetTickCount64();
  const ULONGLONG t0 = lastMove;
  bool ok = true;
  while (g_blockIdx.load() < len) {
    Sleep(120);
    auto done = gpt::TakeDone();
    Process(done);
    const uint64_t f = g_frames.load();
    const ULONGLONG now = GetTickCount64();
    if (f != lastFrames) lastFrames = f, lastMove = now;
    if (now - lastMove > 15000 || now - t0 > static_cast<ULONGLONG>(total) * 250 + 60000 || !gpt::g_active.load()) {
      Log("gap: schedule stopped early (block %d of %d, no frames for %llu ms)", g_blockIdx.load(), len,
          static_cast<unsigned long long>(now - lastMove));
      ok = false;
      break;
    }
  }
  g_schedLen.store(0);
  Sleep(60);
  ClearAllModes();
  g_blockIdx.store(-1);
  Sleep(250);  // the last frames come back
  auto done = gpt::TakeDone();
  Process(done);
  return ok;
}

void WriteKinds(const std::wstring& out) {
  if (FILE* f = OpenOut(out, L"kinds.csv", L"w")) {
    fprintf(f, "kind,name\n");
    std::lock_guard<std::mutex> lock(g_kindMutex);
    for (size_t i = 0; i < g_kindNames.size(); ++i) fprintf(f, "%zu,\"%s\"\n", i, g_kindNames[i].c_str());
    fclose(f);
  }
}

// The DXBC checksum of a shader object from early_shaders.h's creation record ("" = created before the record went
// in, "null" = no shader bound).
inline std::string IdOf(void* obj) {
  if (!obj) return "null";
  std::array<uint8_t, 16> h;
  if (!eshd::CreatedHash(obj, &h)) return "";
  char t[40];
  for (int k = 0; k < 16; ++k) sprintf_s(t + 2 * k, 3, "%02x", h[k]);
  return t;
}

void Enumerate(const std::wstring& out, int frames) {
  const uint32_t n0 = (std::min)(g_classCount.load(), kMaxClasses);
  for (uint32_t i = 0; i < n0; ++i)
    if (Class* k = g_byId[i].load()) k->draws = 0, k->inst = 0, k->idx = 0, k->skipped = 0;
  for (auto* a : {&g_shadowHit, &g_shadowMiss, &g_untracked}) a->store(0);
  const uint64_t f0 = g_frames.load();
  const ULONGLONG t0 = GetTickCount64();
  while (g_frames.load() - f0 < static_cast<uint64_t>(frames) && GetTickCount64() - t0 < static_cast<ULONGLONG>(frames) * 250 + 20000) {
    Sleep(100);
    gpt::TakeDone();
  }
  const double f = static_cast<double>((std::max<uint64_t>)(1, g_frames.load() - f0));
  const uint32_t n = (std::min)(g_classCount.load(), kMaxClasses);
  std::vector<std::string> kinds;
  {
    std::lock_guard<std::mutex> lock(g_kindMutex);
    kinds = g_kindNames;
  }
  if (FILE* fp = OpenOut(out, L"classes.csv", L"w")) {
    fprintf(fp, "id,kind,kind_name,call,patch,topology,vs,ps,hs,ds,gs,vs_id,ps_id,draws_per_frame,instances_per_frame,"
                "indices_per_frame\n");
    for (uint32_t i = 0; i < n; ++i) {
      Class* k = g_byId[i].load();
      if (!k) continue;
      const uint32_t kind = k->meta >> 8, dk = (k->meta >> 1) & 0x7f;
      fprintf(fp, "%u,%u,\"%s\",%s,%u,%u,%p,%p,%p,%p,%p,%s,%s,%.3f,%.3f,%.1f\n", k->id, kind,
              kind < kinds.size() ? kinds[kind].c_str() : "?", dk < kDrawKinds ? kDrawKindName[dk] : "?", k->meta & 1, k->topo,
              k->vs, k->ps, k->hs, k->ds, k->gs, IdOf(k->vs).c_str(), IdOf(k->ps).c_str(), k->draws.load() / f,
              k->inst.load() / f, k->idx.load() / f);
    }
    fclose(fp);
  }
  WriteKinds(out);
  Log("gap: enumeration over %.0f frames: %u classes, %zu pass kinds; shadow check: %llu draws equal, %llu different or "
      "unknown; %llu draws outside passes; table re-hooks %llu, entries left to another hook of ours %llu",
      f, n, kinds.size(), static_cast<unsigned long long>(g_shadowHit.load()), static_cast<unsigned long long>(g_shadowMiss.load()),
      static_cast<unsigned long long>(g_untracked.load()), static_cast<unsigned long long>(g_rehooks.load()),
      static_cast<unsigned long long>(g_foreign.load()));
}

void WriteBlocks(const std::wstring& out, int run, const std::vector<Step>& steps, const std::vector<BlockInfo>& info) {
  const bool fresh = GetFileAttributesW((out + L"blocks.csv").c_str()) == INVALID_FILE_ATTRIBUTES;
  FILE* f = OpenOut(out, L"blocks.csv", L"a");
  if (!f) return;
  if (fresh) fprintf(f, "run,block,round,step,name,on,kind,occ,n,ms_mean,ms_sd,stat_n,ia,vs,cprims,ps,samples\n");
  for (size_t b = 0; b < g_agg.size() && b < info.size(); ++b) {
    const BlockAgg& a = g_agg[b];
    const BlockInfo& bi = info[b];
    const char* nm = bi.step >= 0 && bi.step < static_cast<int>(steps.size()) ? steps[bi.step].name.c_str() : "";
    auto head = [&](int kind, int occ) { fprintf(f, "%d,%zu,%d,%d,%s,%d,%d,%d,", run, b, bi.round, bi.step, nm, bi.on ? 1 : 0, kind, occ); };
    head(-1, -1);
    fprintf(f, "%llu,%.5f,%.5f,0,0,0,0,0,0\n", static_cast<unsigned long long>(a.period.n), a.period.Mean(), a.period.Sd());
    head(-2, -1);
    fprintf(f, "%llu,%.5f,%.5f,0,0,0,0,0,0\n", static_cast<unsigned long long>(a.span.n), a.span.Mean(), a.span.Sd());
    head(-3, -1);
    fprintf(f, "%llu,%.3f,%.3f,0,0,0,0,0,0\n", static_cast<unsigned long long>(a.skips.n), a.skips.Mean(), a.skips.Sd());
    for (const auto& kv : a.rows) {
      const Row& r = kv.second;
      const double sn = static_cast<double>((std::max<uint64_t>)(1, r.statN));
      head(static_cast<int>(kv.first >> 8), static_cast<int>(kv.first & 0xff) - 1);
      fprintf(f, "%llu,%.5f,%.5f,%llu,%.0f,%.0f,%.0f,%.0f,%.0f\n", static_cast<unsigned long long>(r.ms.n), r.ms.Mean(), r.ms.Sd(),
              static_cast<unsigned long long>(r.statN), r.ia / sn, r.vs / sn, r.cp / sn, r.ps / sn, r.smp / sn);
    }
  }
  fclose(f);
}

// w2.csv: run,kind,kind_name,sampled_frames,draws_per_frame,empty_per_frame,empty_share,culled,wrong. Per pass kind,
// over the read-back frames of the run (OFF and ON blocks): DrawIndexedInstancedIndirect calls and those with
// InstanceCount 0 per sampled frame; culled = draws not issued in sampled ON frames, wrong = of those, the ones whose
// count in that same frame was not 0 (the price of deciding from an earlier frame).
void WriteW2(const std::wstring& out, int run) {
  W2Agg a;
  {
    std::lock_guard<std::mutex> lock(g_w2Mu);
    a = g_w2Agg;
  }
  std::vector<std::string> kinds;
  {
    std::lock_guard<std::mutex> lock(g_kindMutex);
    kinds = g_kindNames;
  }
  const bool fresh = GetFileAttributesW((out + L"w2.csv").c_str()) == INVALID_FILE_ATTRIBUTES;
  FILE* f = OpenOut(out, L"w2.csv", L"a");
  const double fr = static_cast<double>((std::max<uint64_t>)(1, a.frames));
  uint64_t draws = 0, empty = 0, culled = 0, wrong = 0;
  if (f && fresh) fprintf(f, "run,kind,kind_name,sampled_frames,draws_per_frame,empty_per_frame,empty_share,culled,wrong\n");
  for (int k = 0; k < kMaxKinds; ++k) {
    const W2Kind& w = a.k[k];
    if (!w.draws) continue;
    draws += w.draws, empty += w.empty, culled += w.culled, wrong += w.wrong;
    if (f)
      fprintf(f, "%d,%d,\"%s\",%llu,%.2f,%.2f,%.4f,%llu,%llu\n", run, k, k < static_cast<int>(kinds.size()) ? kinds[k].c_str() : "?",
              static_cast<unsigned long long>(a.frames), w.draws / fr, w.empty / fr, static_cast<double>(w.empty) / w.draws,
              static_cast<unsigned long long>(w.culled), static_cast<unsigned long long>(w.wrong));
  }
  if (f) fclose(f);
  Log("gap: W2 empty-indirect run %d: %llu frames read back (lost %llu, overflow %llu, staging failed %llu); "
      "DrawIndexedInstancedIndirect in passes %.1f/sampled frame, InstanceCount 0 %.1f (%.1f %%); culled %llu (in sampled "
      "frames %llu, of which not empty in that frame %llu), not culled for want of a reading %llu, no args %llu; "
      "draw entries left to another hook of ours %llu",
      run, static_cast<unsigned long long>(a.frames), static_cast<unsigned long long>(g_w2Lost.load()),
      static_cast<unsigned long long>(g_w2Overflow.load()), static_cast<unsigned long long>(g_w2StagingFail.load()),
      draws / fr, empty / fr, draws ? 100.0 * empty / draws : 0.0, static_cast<unsigned long long>(g_w2Culled.load()),
      static_cast<unsigned long long>(culled), static_cast<unsigned long long>(wrong),
      static_cast<unsigned long long>(g_w2Unknown.load()), static_cast<unsigned long long>(g_w2NoArgs.load()),
      static_cast<unsigned long long>(g_foreign.load()));
}

// A plan of "hdr" lines alone runs without the pass timer: its context hooks make Far depth stand aside (ForeignTableHooks), so there
// was nothing to compare (round 20261223-0640). Far depth's own frame end drives the counter then. False: the plan has other lines.
bool RunHdrAlone(const std::vector<std::string>& lines) {
  bool any = false;
  for (const std::string& s : lines) {
    if (s.rfind("hdr ", 0) == 0) any = true;
    else if (s.rfind("out ", 0) != 0 && s.rfind("done ", 0) != 0) return false;
  }
  if (!any) return false;
  for (const std::string& s : lines) {
    if (s.rfind("done ", 0) == 0) {
      Touch(std::wstring(s.begin() + 5, s.end()));
    } else if (s.rfind("hdr ", 0) == 0) {
      const int n = std::clamp(atoi(s.c_str() + 4), 1, 200000);
      if (!zerotiles::Start({}, true, true)) {
        Log("gap: hdr not started: %s", zerotiles::g_error.c_str());
        continue;
      }
      const ULONGLONG t0 = GetTickCount64();
      while (zerotiles::HdrFrames() < static_cast<uint32_t>(n) && GetTickCount64() - t0 < static_cast<ULONGLONG>(n) * 250 + 20000 && !zerotiles::g_hdrIdle.load()) Sleep(100);
      if (!zerotiles::Finish()) Log("gap: hdr: no frame of Far depth came to end the run (is it on?); no report");
      else zerotiles::HdrReport([](const char* t) { Log("gap: %s", t); });
    }
  }
  Log("gap: plan finished");
  return true;
}
DWORD WINAPI RunThread(void*) {
  struct Clear {
    ~Clear() { g_running = false; }
  } clear;
  std::vector<std::string> lines;
  {
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_planPath.c_str(), L"r") != 0 || !f) return 0;
    char line[8192];
    while (fgets(line, sizeof(line), f)) {
      std::string s = line;
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
      if (!s.empty() && s[0] != '#') lines.push_back(s);
    }
    fclose(f);
    DeleteFileW(g_planPath.c_str());
  }
  Log("gap: plan with %zu lines (DEVELOPMENT ONLY: the picture is wrong on purpose while a class is ablated)", lines.size());
  if (RunHdrAlone(lines)) return 0;
  for (auto& t : g_tag) t.store(0, std::memory_order_relaxed);
  for (auto& t : g_tagSkips) t.store(0, std::memory_order_relaxed);
  g_prevSerial = ~0ull;
  g_frames = 0;
  g_hookWanted = true;
  gpt::g_statsWanted = true;
  if (!gpt::Begin(g_quadFrame, false)) {
    Log("gap: the GPU pass timing session did not start; nothing run");
    gpt::End();
    gpt::g_statsWanted = false;
    g_hookWanted = false;
    for (const std::string& s : lines)
      if (s.rfind("done ", 0) == 0) Touch(std::wstring(s.begin() + 5, s.end()));
    return 0;
  }
  if (!g_dssOff && gpt::g_dev) {
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dd.StencilEnable = FALSE;
    if (FAILED(gpt::g_dev->CreateDepthStencilState(&dd, &g_dssOff))) g_dssOff = nullptr;
  }
  bool wantsDegen = false;
  for (const std::string& s : lines)
    if (s.find(":degen") != std::string::npos) wantsDegen = true;
  if (wantsDegen && !g_zeroIb && gpt::g_dev) {  // kDegen: 128 MB of zero indices
    const UINT bytes = 128u << 20;
    std::vector<uint8_t> zeros(bytes, 0);
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = bytes, d.Usage = D3D11_USAGE_IMMUTABLE, d.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init{zeros.data(), 0, 0};
    if (SUCCEEDED(gpt::g_dev->CreateBuffer(&d, &init, &g_zeroIb)) && g_zeroIb) g_zeroIbBytes = bytes;
    Log("gap: zero index buffer for degen steps: %s", g_zeroIb ? "128 MB" : "NOT created (degen = vsonly)");
  }
  sfilt::g_afterEclProbe = &AfterEcl;
  g_on = true;
  std::wstring out = g_devDir;
  int frames = 40, rounds = 2, runNo = 0;
  g_settle = 4;
  std::vector<Step> steps;
  bool alive = true;
  for (size_t li = 0; li < lines.size() && alive; ++li) {
    const std::string& s = lines[li];
    const size_t sp = s.find(' ');
    const std::string cmd = s.substr(0, sp), rest = sp == std::string::npos ? std::string() : s.substr(sp + 1);
    if (cmd == "out") {
      out.assign(rest.begin(), rest.end());
      if (!out.empty() && out.back() != L'\\') out += L'\\';
      MakeDirs(out);
    } else if (cmd == "shadow") {
      g_useShadow = atoi(rest.c_str()) != 0;
    } else if (cmd == "dump") {
      g_dump = OpenOut(out, L"frames.csv", L"w");
      if (g_dump) {
        fprintf(g_dump, "serial,kind,depth,occ,begin_tick,end_tick,ticks_per_second\n");
        const uint64_t f0 = g_frames.load();
        const ULONGLONG t0 = GetTickCount64();
        const uint64_t want = static_cast<uint64_t>((std::max)(10, atoi(rest.c_str())));
        while (g_frames.load() - f0 < want && GetTickCount64() - t0 < want * 250 + 20000) {
          Sleep(100);
          auto done = gpt::TakeDone();
          Process(done);
        }
        fclose(g_dump);
        g_dump = nullptr;
      }
    } else if (cmd == "ops") {
      g_stampOps = atoi(rest.c_str()) != 0;
    } else if (cmd == "hooks") {
      const bool on = atoi(rest.c_str()) != 0;
      g_hookWanted = on;
      if (!on) {
        Sleep(30);
        Withdraw(g_table);
      }
      Log("gap: draw hooks %s", on ? "on" : "off");
    } else if (cmd == "enum") {
      Enumerate(out, (std::max)(10, atoi(rest.c_str())));
    } else if (cmd == "probe") {
      {
        std::lock_guard<std::mutex> lock(g_probeMutex);
        g_probeText.clear();
      }
      char* p = const_cast<char*>(rest.c_str());
      int asked = 0;
      while (*p) {
        const unsigned long id = strtoul(p, &p, 10);
        if (id < kMaxClasses)
          if (Class* k = g_byId[id].load()) k->probe.store(1), ++asked;
        while (*p == ' ') ++p;
        if (*p && (*p < '0' || *p > '9')) break;
      }
      Sleep(1500);
      const uint32_t n = (std::min)(g_classCount.load(), kMaxClasses);
      for (uint32_t i = 0; i < n; ++i)
        if (Class* k = g_byId[i].load()) k->probe.store(0);
      std::lock_guard<std::mutex> lock(g_probeMutex);
      if (FILE* f = OpenOut(out, L"probes.txt", L"a")) {
        for (const std::string& t : g_probeText) fputs(t.c_str(), f);
        fclose(f);
      }
      Log("gap: %zu of %d probes captured", g_probeText.size(), asked);
      g_probeText.clear();
    } else if (cmd == "frames") {
      int a = frames, b = g_settle, c = rounds;
      if (sscanf_s(rest.c_str(), "%d settle %d rounds %d", &a, &b, &c) >= 1)
        frames = (std::max)(8, (std::min)(1000, a)), g_settle = (std::max)(0, (std::min)(frames - 4, b)), rounds = (std::max)(1, c);
    } else if (cmd == "step") {
      const size_t q = rest.find(' ');
      Step st;
      st.name = rest.substr(0, q);
      st.spec = q == std::string::npos ? std::string("none") : rest.substr(q + 1);
      if (ParseSpec(st.spec, &st.terms))
        steps.push_back(std::move(st));
      else
        Log("gap: step '%s' has a spec that does not parse: left out", st.name.c_str());
    } else if (cmd == "w2") {
      const int every = rest.empty() ? 4 : (std::max)(1, (std::min)(64, atoi(rest.c_str())));
      g_w2Every = every;
      if (!g_w2On.load()) W2Reset();
      g_w2On = true;
      Step st;
      st.name = "W2 empty-indirect";
      st.spec = "e:1";
      ParseSpec(st.spec, &st.terms);
      steps.push_back(std::move(st));
      Log("gap: W2 empty-indirect: InstanceCount of every DrawIndexedInstancedIndirect in a pass read back every %d frames "
          "(OFF and ON blocks alike); ON blocks skip the draws that read 0",
          every);
    } else if (cmd == "run") {
      std::vector<Block> blocks;
      std::vector<BlockInfo> info;
      BuildRun(steps, rounds, frames, &blocks, &info);
      const size_t nb = blocks.size();
      const ULONGLONG t0 = GetTickCount64();
      alive = RunSchedule(std::move(blocks), nb);
      WriteBlocks(out, runNo, steps, info);
      WriteKinds(out);
      if (g_w2On.load()) WriteW2(out, runNo), W2Reset();
      Log("gap: run %d: %zu steps x %d rounds, %zu blocks of %d frames in %.1f s; %llu timing frames read; draws not issued "
          "%llu, altered %llu; table re-hooks %llu, entries left to another hook of ours %llu; degen draws left on DCS's "
          "index buffer %llu",
          runNo, steps.size(), rounds, nb, frames, (GetTickCount64() - t0) / 1000.0, static_cast<unsigned long long>(g_framesRead),
          static_cast<unsigned long long>(g_skips.load()), static_cast<unsigned long long>(g_alts.load()),
          static_cast<unsigned long long>(g_rehooks.load()), static_cast<unsigned long long>(g_foreign.load()),
          static_cast<unsigned long long>(g_degenMiss.load()));
      ++runNo;
      steps.clear();
    } else if (cmd == "zero" || cmd == "hdr") {  // zero_tiles.h
      const bool hdr = cmd == "hdr";
      int n = 0;
      zerotiles::Settings zs;
      sscanf_s(rest.c_str(), "%d every %d min %d", &n, &zs.every, &zs.minMb);
      n = std::clamp(n, 1, 200000), zs.every = std::clamp(zs.every, 1, 100000), zs.minMb = std::clamp(zs.minMb, 1, 4096);
      if (!zerotiles::Start(zs, hdr)) {
        Log("gap: %s not started: %s", cmd.c_str(), zerotiles::g_error.c_str());
        continue;
      }
      const uint64_t f0 = g_frames.load();
      const ULONGLONG t0 = GetTickCount64();
      while (g_frames.load() - f0 < static_cast<uint64_t>(n) && GetTickCount64() - t0 < static_cast<ULONGLONG>(n) * 250 + 20000 &&
             gpt::g_active.load() && !(hdr ? zerotiles::g_hdrIdle : zerotiles::g_idle).load() && g_on.load()) {
        Sleep(100);
        gpt::TakeDone();
      }
      if (!zerotiles::Finish()) {  // the render thread may still use the results: they are not read
        Log("gap: %s: no frame came to end the run; no report", cmd.c_str());
      } else if (hdr) {
        zerotiles::HdrReport([](const char* t) { Log("gap: %s", t); });
      } else {
        std::vector<std::string> kinds;
        {
          std::lock_guard<std::mutex> lock(g_kindMutex);
          kinds = g_kindNames;
        }
        FILE* f = OpenOut(out, L"zero.csv", L"w");
        zerotiles::Report(f, [](const char* t) { Log("gap: %s", t); }, kinds);
        if (f) fclose(f);
      }
    } else if (cmd == "hold") {
      int n = 0;
      char name[128] = {}, spec[4096] = {};
      if (sscanf_s(rest.c_str(), "%d %127s %4095s", &n, name, static_cast<unsigned>(sizeof(name)), spec,
                   static_cast<unsigned>(sizeof(spec))) == 3) {
        Block b;
        b.frames = (std::max)(20, n);
        if (ParseSpec(spec, &b.terms)) {
          std::vector<Block> blocks{b};
          std::wstring marker = out + L"hold_";
          for (const char* p = name; *p; ++p) marker += static_cast<wchar_t>(*p);
          marker += L".txt";
          g_schedLen.store(0);
          Sleep(60);
          g_sched = std::move(blocks);
          g_blockIdx.store(-1);
          g_schedLen.store(1);
          Sleep(700);
          Touch(marker);
          const ULONGLONG t0 = GetTickCount64();
          while (g_blockIdx.load() < 1 && GetTickCount64() - t0 < static_cast<ULONGLONG>(b.frames) * 250 + 20000) {
            Sleep(100);
            gpt::TakeDone();
          }
          g_schedLen.store(0);
          Sleep(60);
          ClearAllModes();
          g_blockIdx.store(-1);
          DeleteFileW(marker.c_str());
        }
      }
    } else if (cmd == "done") {
      Touch(std::wstring(rest.begin(), rest.end()));
    } else {
      Log("gap: plan line '%s' not understood: skipped", s.c_str());
    }
  }
  if (!alive)  // the plan's end marker also after an early stop
    for (const std::string& s : lines)
      if (s.rfind("done ", 0) == 0) Touch(std::wstring(s.begin() + 5, s.end()));
  g_schedLen.store(0);
  g_stampOps = false;
  g_w2On = false;
  g_on = false;
  Sleep(60);
  ClearAllModes();
  {  // F6: cleared only while it is ours (another probe may hold it)
    auto mine = &AfterEcl;
    sfilt::g_afterEclProbe.compare_exchange_strong(mine, nullptr);
  }
  gpt::End();
  gpt::TakeDone();
  gpt::g_statsWanted = false;
  g_hookWanted = false;
  Sleep(100);
  W2Release();
  if (g_dssOff) {
    g_dssOff->Release();
    g_dssOff = nullptr;
  }
  if (g_zeroIb) {
    g_zeroIb->Release();
    g_zeroIb = nullptr;
    g_zeroIbBytes = 0;
  }
  Log("gap: plan finished%s", alive ? "" : " (stopped early)");
  return 0;
}

// Payload stop (exports.inc): nothing ablated any more; the draw hooks leave with gpu_pass_timing.h's.
inline void Stop() {
  g_on = false;
  g_w2On = false;
  g_schedLen = 0;
  ClearAllModes();
}

}  // namespace gap
