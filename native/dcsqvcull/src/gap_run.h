// Driver of gap_ablate.h. DEVELOPMENT ONLY ([GapDev] Enable=1; never shipped).
//
// A plan file gap_plan.txt next to the dev ini starts one run (worker.inc picks it up and deletes it). A run is one
// gpu_pass_timing.h session in full mode with pipeline statistics; the plan's lines are executed in order:
//   out <folder>                      where the files go (created); the rest of the line
//   shadow 0|1                        1: VS / PS from the split filter's shadow when it is known (else the Get calls)
//   enum <frames>                     counts every class over that many frames -> classes.csv, kinds.csv
//   probe <class id> ...              describes the next draw of each class (bindings, resources) -> probes.txt
//   frames <n> settle <n> rounds <n>  block length, frames dropped at the start of each block, repetitions
//   step <name> <spec>                one ablation; spec = terms joined by '+': c:<class id>[:mode], k:<kind id>[:mode],
//                                     mode = cull (default) | nops | vsonly; "none" = nothing ablated
//   run                               runs the steps listed so far: per round and step one OFF block, one ON block
//                                     (a last OFF block closes it) -> blocks.csv (appended); forgets the steps
//   hold <frames> <name> <spec>       keeps one ablation on for that many frames; hold_<name>.txt exists meanwhile
//   done <file>                       creates that file (the rest of the line) when the plan reaches it
// blocks.csv: per block and (pass kind, call order within the frame; occ -1 = the kind's sum) the mean and standard
// deviation over the block's frames of the exclusive GPU ms, and the per-frame means of the pipeline statistics of
// the outermost passes. kind -1: frame period (first pass start to the next frame's), -2: passes span, -3: draws not
// issued or altered per frame.
//
// Included once from main.cpp inside its anonymous namespace, after gpu_pass_timing.h.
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
  {
    char pp[32];
    snprintf(pp, sizeof(pp), " @%p", static_cast<void*>(r));  // W1: resource identity across probes
    s += pp;
  }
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
  for (int stage = 0; stage < 2; ++stage) {
    ID3D11Buffer* cb[14] = {};
    if (stage == 0)
      c->VSGetConstantBuffers(0, 14, cb);
    else
      c->PSGetConstantBuffers(0, 14, cb);
    o += stage == 0 ? "  VS cb:" : "  PS cb:";
    for (int i = 0; i < 14; ++i)
      if (cb[i]) {
        D3D11_BUFFER_DESC d{};
        cb[i]->GetDesc(&d);
        snprintf(t, sizeof(t), " b%d=%u", i, d.ByteWidth);
        o += t;
        cb[i]->Release();
      }
    o += "\n";
    static ID3D11ShaderResourceView* srv[128];
    memset(srv, 0, sizeof(srv));
    if (stage == 0)
      c->VSGetShaderResources(0, 128, srv);
    else
      c->PSGetShaderResources(0, 128, srv);
    for (int i = 0; i < 128; ++i)
      if (srv[i]) {
        ID3D11Resource* r = nullptr;
        srv[i]->GetResource(&r);
        snprintf(t, sizeof(t), "  %s t%d: %s\n", stage == 0 ? "VS" : "PS", i, ResText(r).c_str());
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
    // W1 instrumentation: the whole depth-stencil state, every RT's blend and write mask, UAVs, constant buffers.
    snprintf(t, sizeof(t),
             "  stencil read 0x%x write 0x%x front fail %d dfail %d pass %d func %d back fail %d dfail %d pass %d func %d\n",
             dd.StencilReadMask, dd.StencilWriteMask, dd.FrontFace.StencilFailOp, dd.FrontFace.StencilDepthFailOp,
             dd.FrontFace.StencilPassOp, dd.FrontFace.StencilFunc, dd.BackFace.StencilFailOp, dd.BackFace.StencilDepthFailOp,
             dd.BackFace.StencilPassOp, dd.BackFace.StencilFunc);
    o += t;
    o += "  blend RT0-7 (enable/writemask):";
    for (int i = 0; i < 8; ++i) {
      snprintf(t, sizeof(t), " %d/0x%x", bd.RenderTarget[i].BlendEnable, bd.RenderTarget[i].RenderTargetWriteMask);
      o += t;
    }
    snprintf(t, sizeof(t), " independent %d\n", bd.IndependentBlendEnable);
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
    for (int stage = 0; stage < 3; ++stage) {
      ID3D11Buffer* cb[14] = {};
      if (stage == 0) c->HSGetConstantBuffers(0, 14, cb);
      if (stage == 1) c->DSGetConstantBuffers(0, 14, cb);
      if (stage == 2) c->GSGetConstantBuffers(0, 14, cb);
      bool any = false;
      for (int i = 0; i < 14; ++i)
        if (cb[i]) {
          if (!any) o += stage == 0 ? "  HS cb:" : stage == 1 ? "  DS cb:" : "  GS cb:";
          any = true;
          D3D11_BUFFER_DESC d{};
          cb[i]->GetDesc(&d);
          snprintf(t, sizeof(t), " b%d=%u", i, d.ByteWidth);
          o += t;
          cb[i]->Release();
        }
      if (any) o += "\n";
      ID3D11ShaderResourceView* sv[128] = {};
      if (stage == 0) c->HSGetShaderResources(0, 128, sv);
      if (stage == 1) c->DSGetShaderResources(0, 128, sv);
      if (stage == 2) c->GSGetShaderResources(0, 128, sv);
      for (int i = 0; i < 128; ++i)
        if (sv[i]) {
          ID3D11Resource* r = nullptr;
          sv[i]->GetResource(&r);
          snprintf(t, sizeof(t), "  %s t%d: %s\n", stage == 0 ? "HS" : stage == 1 ? "DS" : "GS", i, ResText(r).c_str());
          o += t;
          if (r) r->Release();
          sv[i]->Release();
        }
    }
  }
  std::lock_guard<std::mutex> lock(g_probeMutex);
  g_probeText.push_back(std::move(o));
}

// ---------------------------------------------------------------------------
// W1 instrumentation (development only): readers of the water passes' outputs, per-frame water dump.
// Plan lines:  readers <frames>   every render target / UAV bound at a draw of the water kinds (wave mask,
//                                 refraction, rivers, sea, reflection) is a "water output"; every SRV bind of one
//                                 at any draw / dispatch, and every copy from one, anywhere in the frame -> readers.txt
//              wdump <frames>     per frame and outermost pass of the water kinds and the G-buffer: exclusive GPU ms
//                                 and pipeline statistics incl. samples passed -> water.csv (needs GpuPassStats)
//              hooks 0|1          draw hooks off (pass kinds and statistics only: cheaper for long dumps) / on
// ---------------------------------------------------------------------------
bool g_waterKind[kMaxKinds] = {};
inline void ResolveWaterKinds() {
  static const char* const names[] = {"PassData:WaterWaveMaskPass", "RefractionPassData", "RiversPassData", "SeaPassData",
                                      "ReflectionPassData"};
  std::lock_guard<std::mutex> lock(g_kindMutex);
  for (size_t i = 0; i < g_kindNames.size() && i < static_cast<size_t>(kMaxKinds); ++i)
    for (const char* n : names)
      if (g_kindNames[i] == n) g_waterKind[i] = true;
}
struct WOut {
  uint32_t writerKinds = 0;  // bit per kind index < 32 (water kinds are early in the list)
  uint64_t lastFrame = 0;
  std::string desc;
};
struct RKey {
  void* res;
  int kind;
  uint32_t cls;
  int stage;  // 0 VS 1 HS 2 DS 3 GS 4 PS 5 CS 6 copy source
  int slot;
  bool operator<(const RKey& o) const {
    return std::tie(res, kind, cls, stage, slot) < std::tie(o.res, o.kind, o.cls, o.stage, o.slot);
  }
};
struct RVal {
  uint64_t n = 0, sameFrame = 0;  // reads, of which after a write of that resource in the same frame
};
std::mutex g_rdMutex;
std::unordered_map<void*, WOut> g_wOut;
std::map<RKey, RVal> g_rd;
inline void NoteWriter(Ctx* c, int kind) {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11UnorderedAccessView* uav[8] = {};
  c->OMGetRenderTargetsAndUnorderedAccessViews(8, rtv, &dsv, 0, 8, uav);
  auto add = [&](ID3D11View* v, const char* what) {
    if (!v) return;
    ID3D11Resource* r = nullptr;
    v->GetResource(&r);
    if (r) {
      std::lock_guard<std::mutex> lock(g_rdMutex);
      WOut& w = g_wOut[r];
      if (kind < 32) w.writerKinds |= 1u << kind;
      w.lastFrame = g_frames.load(std::memory_order_relaxed);
      if (w.desc.empty()) w.desc = std::string(what) + " " + ResText(r);
      r->Release();
    }
    v->Release();
  };
  for (auto* v : rtv) add(v, "RT");
  if (dsv) dsv->Release();  // the main depth: written by the G-buffer as well, read everywhere (probes list it)
  for (auto* v : uav) add(v, "UAV");
}
inline void NoteSrvs(int stage, ID3D11ShaderResourceView** sv, int n, int kind, uint32_t cls) {
  const uint64_t f = g_frames.load(std::memory_order_relaxed);
  for (int i = 0; i < n; ++i) {
    if (!sv[i]) continue;
    ID3D11Resource* r = nullptr;
    sv[i]->GetResource(&r);
    if (r) {
      std::lock_guard<std::mutex> lock(g_rdMutex);
      auto it = g_wOut.find(r);
      if (it != g_wOut.end()) {
        RVal& v = g_rd[{r, kind, cls, stage, i}];
        ++v.n;
        if (it->second.lastFrame == f) ++v.sameFrame;
      }
      r->Release();
    }
    sv[i]->Release();
  }
}
void ReaderDraw(Ctx* c, int kind, Class* k) {
  if (kind > 0 && kind < kMaxKinds && g_waterKind[kind]) NoteWriter(c, kind);
  static ID3D11ShaderResourceView* sv[128];
  const uint32_t cls = k ? k->id : ~0u;
  memset(sv, 0, sizeof(sv)), c->VSGetShaderResources(0, 128, sv), NoteSrvs(0, sv, 128, kind, cls);
  memset(sv, 0, sizeof(sv)), c->HSGetShaderResources(0, 128, sv), NoteSrvs(1, sv, 128, kind, cls);
  memset(sv, 0, sizeof(sv)), c->DSGetShaderResources(0, 128, sv), NoteSrvs(2, sv, 128, kind, cls);
  memset(sv, 0, sizeof(sv)), c->GSGetShaderResources(0, 128, sv), NoteSrvs(3, sv, 128, kind, cls);
  memset(sv, 0, sizeof(sv)), c->PSGetShaderResources(0, 128, sv), NoteSrvs(4, sv, 128, kind, cls);
}
void ReaderDispatch(Ctx* c) {
  static ID3D11ShaderResourceView* sv[128];
  memset(sv, 0, sizeof(sv));
  c->CSGetShaderResources(0, 128, sv);
  NoteSrvs(5, sv, 128, g_curKind, ~0u);
}
void ReaderCopy(Ctx* c, ID3D11Resource* dst, ID3D11Resource* src) {
  (void)c;
  (void)dst;
  if (!src) return;
  std::lock_guard<std::mutex> lock(g_rdMutex);
  auto it = g_wOut.find(src);
  if (it == g_wOut.end()) return;
  RVal& v = g_rd[{src, g_curKind, ~0u, 6, 0}];
  ++v.n;
  if (it->second.lastFrame == g_frames.load(std::memory_order_relaxed)) ++v.sameFrame;
}
std::map<std::pair<int, void*>, uint64_t> g_upd;  // (kind, destination) -> UpdateSubresource calls
void ReaderUpdate(Ctx* c, ID3D11Resource* dst) {
  (void)c;
  std::lock_guard<std::mutex> lock(g_rdMutex);
  ++g_upd[{g_curKind, static_cast<void*>(dst)}];
}
void WriteReaders(const std::wstring& out, double frames) {
  FILE* f = nullptr;
  if (_wfopen_s(&f, (out + L"readers.txt").c_str(), L"w") != 0 || !f) return;
  std::vector<std::string> kinds;
  {
    std::lock_guard<std::mutex> lock(g_kindMutex);
    kinds = g_kindNames;
  }
  static const char* const st[] = {"VS", "HS", "DS", "GS", "PS", "CS", "copy-src"};
  std::lock_guard<std::mutex> lock(g_rdMutex);
  fprintf(f, "frames %.0f\n## water outputs (resource, first bind, writer kinds)\n", frames);
  for (const auto& kv : g_wOut) {
    fprintf(f, "%p %s; writers:", kv.first, kv.second.desc.c_str());
    for (int i = 0; i < 32; ++i)
      if (kv.second.writerKinds & (1u << i)) fprintf(f, " %s", i < static_cast<int>(kinds.size()) ? kinds[i].c_str() : "?");
    fprintf(f, "\n");
  }
  fprintf(f, "## reads (resource, reader kind, class, stage, slot, reads per frame, share after a write in the same frame)\n");
  for (const auto& kv : g_rd) {
    const RKey& k = kv.first;
    fprintf(f, "%p | %s | class %d | %s t%d | %.2f/frame | same-frame %.0f%%\n", k.res,
            k.kind >= 0 && k.kind < static_cast<int>(kinds.size()) ? kinds[k.kind].c_str() : "?", static_cast<int>(k.cls),
            st[k.stage], k.slot, kv.second.n / frames, kv.second.n ? 100.0 * kv.second.sameFrame / kv.second.n : 0.0);
  }
  fprintf(f, "## UpdateSubresource in the water kinds (kind, destination, calls per frame)\n");
  for (const auto& kv : g_upd) {
    const int k = kv.first.first;
    if (k <= 0 || k >= kMaxKinds || !g_waterKind[k]) continue;
    fprintf(f, "%s | %s | %.2f/frame\n", k < static_cast<int>(kinds.size()) ? kinds[k].c_str() : "?",
            ResText(static_cast<ID3D11Resource*>(kv.first.second)).c_str(), kv.second / frames);
  }
  g_upd.clear();
  fclose(f);
}
// W1 identity check: plan line "ihash <frames> <w1 mode>": for that many frames W1 runs in that mode and the render
// target bound at the end of each view's LightingPass (the lit image, water composed) is copied to a staging texture
// and hashed (FNV-1a 64 over the pixel bytes) a few frames later -> ihash.csv (frame, view, mode, hash, w, h).
int g_ihKind = -1;
struct IhSlot {
  ID3D11Texture2D* st = nullptr;
  bool pending = false;
  uint64_t frame = 0;
  int mode = 0;
  UINT w = 0, h = 0, bpp = 4;
};
IhSlot g_ih[4][6];
FILE* g_ihCsv = nullptr;
uint64_t g_ihMiss = 0, g_ihDone = 0;
int g_ihSave[4] = {};  // frames per view still to write raw (plan "ihash <frames> <mode> <save>")
std::wstring g_ihDir;
inline UINT Bpp(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM: return 2;
    case DXGI_FORMAT_R8_UNORM: return 1;
    default: return 4;
  }
}
void IhashRead(bool wait) {
  for (auto& view : g_ih)
    for (IhSlot& s : view) {
      if (!s.pending) continue;
      D3D11_MAPPED_SUBRESOURCE m{};
      if (g_ctx->Map(s.st, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) continue;
      uint64_t h = 0xcbf29ce484222325ull;
      for (UINT y = 0; y < s.h; ++y) {
        const uint8_t* row = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
        for (UINT x = 0; x < s.w * s.bpp; ++x) h = (h ^ row[x]) * 0x100000001b3ull;
      }
      if (g_ihSave[&view - g_ih] > 0 && !g_ihDir.empty()) {  // raw pixel rows for an offline diff
        --g_ihSave[&view - g_ih];
        wchar_t nm[96];
        swprintf_s(nm, L"ih_%llu_v%d_m%d_%ux%u_b%u.bin", static_cast<unsigned long long>(s.frame), static_cast<int>(&view - g_ih),
                   s.mode, s.w, s.h, s.bpp);
        FILE* bf = nullptr;
        if (_wfopen_s(&bf, (g_ihDir + nm).c_str(), L"wb") == 0 && bf) {
          for (UINT y = 0; y < s.h; ++y)
            fwrite(static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, 1, s.w * s.bpp, bf);
          fclose(bf);
        }
      }
      g_ctx->Unmap(s.st, 0);
      if (g_ihCsv)
        fprintf(g_ihCsv, "%llu,%d,%d,%016llx,%u,%u\n", static_cast<unsigned long long>(s.frame), static_cast<int>(&view - g_ih),
                s.mode, static_cast<unsigned long long>(h), s.w, s.h);
      s.pending = false;
      ++g_ihDone;
    }
}
// The lighting pass's own render target: the first RTV bound at its draws (between passes DCS binds its default frame
// buffer, so the end boundary cannot read it).
ID3D11Resource* g_ihRes[4] = {};
UINT g_ihSub[4] = {};
void IhashDraw(ID3D11DeviceContext* c, int kind, int occ) {
  if (kind != g_ihKind || occ < 0 || occ >= 4) return;
  ID3D11RenderTargetView* rtv = nullptr;
  c->OMGetRenderTargets(1, &rtv, nullptr);
  if (!rtv) return;
  ID3D11Resource* r = nullptr;
  rtv->GetResource(&r);
  D3D11_RENDER_TARGET_VIEW_DESC vd{};
  rtv->GetDesc(&vd);
  rtv->Release();
  UINT sub = 0;
  if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) {
    D3D11_TEXTURE2D_DESC td{};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    sub = D3D11CalcSubresource(vd.Texture2DArray.MipSlice, vd.Texture2DArray.FirstArraySlice, td.MipLevels);
  } else if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) {
    sub = vd.Texture2D.MipSlice;
  }
  if (g_ihRes[occ] != r) {
    if (g_ihRes[occ]) g_ihRes[occ]->Release();
    g_ihRes[occ] = r;  // keeps the reference
  } else if (r) {
    r->Release();
  }
  g_ihSub[occ] = sub;
}
void IhashBoundary(int kind, uint16_t occ) {
  if (kind != g_ihKind || occ >= 4 || !g_ctx) return;
  IhashRead(false);
  ID3D11Resource* r = g_ihRes[occ];
  if (!r) {
    ++g_ihMiss;
    return;
  }
  r->AddRef();
  D3D11_TEXTURE2D_DESC d{};
  D3D11_RESOURCE_DIMENSION dim{};
  r->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    r->Release();
    ++g_ihMiss;
    return;
  }
  static_cast<ID3D11Texture2D*>(r)->GetDesc(&d);
  IhSlot* slot = nullptr;
  for (IhSlot& s : g_ih[occ])
    if (!s.pending) {
      slot = &s;
      break;
    }
  if (!slot || d.SampleDesc.Count != 1) {
    r->Release();
    ++g_ihMiss;
    return;
  }
  if (!slot->st || slot->w != d.Width || slot->h != d.Height) {
    if (slot->st) slot->st->Release(), slot->st = nullptr;
    D3D11_TEXTURE2D_DESC sd = d;
    sd.ArraySize = 1, sd.MipLevels = 1, sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Device* dev = nullptr;
    g_ctx->GetDevice(&dev);
    if (dev) dev->CreateTexture2D(&sd, nullptr, &slot->st), dev->Release();
  }
  if (slot->st) {
    g_ctx->CopySubresourceRegion(slot->st, 0, 0, 0, 0, r, g_ihSub[occ], nullptr);  // the slice the pass drew into
    slot->pending = true, slot->frame = g_frames.load(std::memory_order_relaxed);
    const int ov = ptiming::g_w1Override.load(std::memory_order_relaxed);
    slot->mode = ov, slot->w = d.Width, slot->h = d.Height, slot->bpp = Bpp(d.Format);
  }
  r->Release();
}
FILE* g_wdump = nullptr;
inline void WaterDumpFrame(const gpt::Done& d, const std::unordered_map<void*, uint16_t>& kindOf,
                           const std::unordered_map<void*, double>& exclMs, int64_t firstTop) {
  if (!g_wdump) return;
  fprintf(g_wdump, "%llu,-1,0,%lld,%llu,%lld,0,0,0,0\n", static_cast<unsigned long long>(d.serial),
          static_cast<long long>(firstTop), static_cast<unsigned long long>(d.freq), static_cast<long long>(d.qpc));
  uint8_t occ[kMaxKinds] = {};
  for (const gpt::PassStats& p : d.stats) {
    auto it = kindOf.find(p.pass);
    const int k = it != kindOf.end() && it->second < kMaxKinds ? it->second : 0;
    const int oc = occ[k] < 254 ? occ[k]++ : 254;
    if (!(g_waterKind[k] || k == kKindGBuffer)) continue;
    auto e = exclMs.find(p.pass);
    fprintf(g_wdump, "%llu,%d,%d,%.4f,%llu,%llu,%llu,%llu,%llu,%llu\n", static_cast<unsigned long long>(d.serial), k, oc,
            e != exclMs.end() ? e->second : -1.0, static_cast<unsigned long long>(p.ia), static_cast<unsigned long long>(p.vs),
            static_cast<unsigned long long>(p.cPrims), static_cast<unsigned long long>(p.ps), static_cast<unsigned long long>(p.samples),
            static_cast<unsigned long long>(p.cs));
  }
}

// ---------------------------------------------------------------------------
// Per-block aggregation of the timing frames (run thread)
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
    const double ms = 1000.0 / static_cast<double>(d.freq);
    int64_t firstTop = -1, lastTopEnd = -1;
    st.clear();
    double perKind[kMaxKinds] = {};
    bool seen[kMaxKinds] = {};
    uint8_t occ[kMaxKinds] = {};
    std::unordered_map<void*, uint16_t> kindOf;
    std::unordered_map<void*, double> exclOf;  // W1 water dump
    std::map<uint32_t, double> opMs;
    uint64_t opT = 0;
    const bool use = block >= 0 && block < static_cast<int>(g_agg.size()) && fib >= g_settle;
    BlockAgg* a = use ? &g_agg[block] : nullptr;
    for (size_t i = 0; i < d.ev.size(); ++i) {
      const gpt::Event& e = d.ev[i];
      const uint64_t t = d.ticks[i];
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
          fprintf(g_dump, "%llu,%u,%d,%d,%llu,%llu,%llu\n", static_cast<unsigned long long>(d.serial), static_cast<unsigned>(e.kind), static_cast<int>(st.size()),
                  static_cast<int>(occ[e.kind < kMaxKinds ? e.kind : 0]), static_cast<unsigned long long>(o.t), static_cast<unsigned long long>(t),
                  static_cast<unsigned long long>(d.freq));
        const int k = e.kind < kMaxKinds ? e.kind : 0;
        perKind[k] += excl * ms;
        if (g_wdump) exclOf[e.pass] += excl * ms;
        seen[k] = true;
        const int oc = occ[k] < 254 ? occ[k]++ : 254;
        if (a) a->rows[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(oc + 1)].ms.Add(excl * ms);
      } else if (e.type == gpt::kOpBegin) {
        opT = t;
      } else if (e.type == gpt::kOpEnd) {  // plan line "ops 1": GPU time inside copies / clears / dispatches, by pass kind
        const intptr_t op = reinterpret_cast<intptr_t>(e.pass);
        const int k = e.kind < kMaxKinds ? e.kind : 0;
        if (op >= 0 && op <= gpt::kOpCount && t >= opT) opMs[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(201 + op)] += (t - opT) * ms;
      }
    }
    if (g_wdump) WaterDumpFrame(d, kindOf, exclOf, firstTop);
    if (a)
      for (const auto& kv : opMs) a->rows[kv.first].ms.Add(kv.second);
    if (a) {
      for (int k = 0; k < kMaxKinds; ++k)
        if (seen[k]) a->rows[static_cast<uint32_t>(k) << 8].ms.Add(perKind[k]);
      if (firstTop >= 0 && lastTopEnd >= firstTop) a->span.Add((lastTopEnd - firstTop) * ms);
      a->skips.Add(g_tagSkips[d.serial & (kTagRing - 1)].load(std::memory_order_relaxed));
      if (!d.stats.empty()) {
        uint8_t socc[kMaxKinds] = {};
        bool sseen[kMaxKinds] = {};
        gpt::PassStats sum[kMaxKinds] = {};
        for (const gpt::PassStats& p : d.stats) {
          auto it = kindOf.find(p.pass);
          const int k = it != kindOf.end() && it->second < kMaxKinds ? it->second : 0;
          const int oc = socc[k] < 254 ? socc[k]++ : 254;
          Row& r = a->rows[static_cast<uint32_t>(k) << 8 | static_cast<uint32_t>(oc + 1)];
          ++r.statN;
          r.ia += p.ia, r.vs += p.vs, r.cp += p.cPrims, r.ps += p.ps, r.smp += p.samples;
          sseen[k] = true;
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
// Levers round (2026-11-18, DEVELOPMENT ONLY, measure only). Plan line "capture <class id> ..." captures ONE frame:
//  - every draw of those classes: kind, call order of its pass (occ), call type, counts, start, base vertex, index
//    buffer (pointer, format, offset, size), vertex buffer 0, viewport, topology, and for indirect draws the argument
//    record as the GPU had it at that draw (copied in stream order) -> cap_draws.csv, cap_args.bin
//  - each distinct index buffer, whole, as at its first draw in the frame -> cap_ib_<n>.bin
//  - G-buffer triangle-list draws once more right after DCS's draw with NO render target and NO depth target bound,
//    depth/stencil off and a pixel shader that sets bit SV_PrimitiveID of the draw's range in a bit set and counts
//    its own invocations: which triangles cover at least one sample centre under the GPU's own rasteriser, with
//    DCS's viewport, scissor and cull mode -> cap_bits.bin (per draw range), cap_cnt.bin (invocations per draw).
//    The second draw writes nothing DCS reads: the picture does not change.
// Plan lines "plod <pct> <mask>" / "plodoff": periph_lod.h's periphery tables at that scale (mask: factors +0x10 1,
// +0x48 2, +0x4c 4, +0x50 8), swapped in only inside ON blocks of steps with the term "l:1".
// ---------------------------------------------------------------------------
std::atomic<int> g_plodReady{0};  // periph_lod.h: the request it has captured tables for (pct | mask << 8)
struct CapRec {
  uint32_t cls, kind, occ, dk, idx, inst, start;
  int32_t base;
  void* ib;
  uint32_t ibFmt, ibOff, ibBytes, ibNo;
  void* vb;
  uint32_t vbStride, vbOff, vbBytes;
  uint32_t args, argsBytes;
  uint32_t covWord, covPrims, covDraw;
  float vpX, vpY, vpW, vpH;
  uint32_t topo;
};
std::vector<uint8_t> g_capSet;
std::vector<CapRec> g_capRecs;
std::unordered_map<void*, uint32_t> g_capIbNo;
struct CapIb {
  ID3D11Buffer* st = nullptr;
  uint32_t bytes = 0;
  std::vector<uint8_t> data;
  bool read = false;
};
std::vector<CapIb> g_capIbs;
uint64_t g_capIbTotal = 0, g_capOverflow = 0, g_capIbSkipped = 0;
constexpr uint32_t kCapArgsMax = 16384;
ID3D11Buffer* g_capArgsSt = nullptr;
uint32_t g_capArgsN = 0;
std::vector<uint8_t> g_capArgsData;
bool g_capArgsRead = false;
ID3D11Buffer *g_covBits = nullptr, *g_covCnt = nullptr, *g_covCb = nullptr, *g_covBitsSt = nullptr, *g_covCntSt = nullptr;
ID3D11UnorderedAccessView *g_covBitsUav = nullptr, *g_covCntUav = nullptr;
ID3D11PixelShader* g_covPs = nullptr;
constexpr uint32_t kCovWords = 8u << 20;  // 256 M primitive bits
constexpr uint32_t kCovDraws = 65536;
uint32_t g_covWordsUsed = 0, g_covDrawsUsed = 0;
bool g_covBitsRead = false, g_covCntRead = false;
std::vector<uint8_t> g_covBitsData, g_covCntData;
std::atomic<int> g_capPhase{0};  // 0 idle, 1 requested, 2 capturing this frame, 3 reading back, 4 read, 5 gave up
int g_capWait = 0;
ID3D11PixelShader* g_svPs = nullptr;
ID3D11Buffer* g_svCb = nullptr;
ID3D11RenderTargetView* g_svRtv[8] = {};
ID3D11DepthStencilView* g_svDsv = nullptr;
ID3D11DepthStencilState* g_svDss = nullptr;
UINT g_svRef = 0;

inline bool CapWanted(Class* k) { return k && k->id < g_capSet.size() && g_capSet[k->id]; }
inline bool IsIndexedKind(int dk) { return dk == kIndexed || dk == kIndexedInstanced || dk == kIndexedIndirect; }

void CapNote(Ctx* c, int dk, UINT idx, UINT inst, UINT start, INT base, ID3D11Buffer* args, UINT argsOff) {
  if (g_capPhase.load(std::memory_order_relaxed) != 2 || !CapWanted(g_lastK)) return;
  if (g_capRecs.size() >= 400000) {
    ++g_capOverflow;
    return;
  }
  Class* k = g_lastK;
  CapRec r{};
  r.cls = k->id, r.kind = k->meta >> 8, r.occ = static_cast<uint32_t>(g_curOcc), r.dk = static_cast<uint32_t>(dk);
  r.idx = idx, r.inst = inst, r.start = start, r.base = base;
  r.ibNo = r.args = r.covWord = r.covPrims = r.covDraw = ~0u;
  D3D11_PRIMITIVE_TOPOLOGY t = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->IAGetPrimitiveTopology(&t);
  r.topo = static_cast<uint32_t>(t);
  D3D11_VIEWPORT vp{};
  UINT nv = 1;
  c->RSGetViewports(&nv, &vp);
  if (nv) r.vpX = vp.TopLeftX, r.vpY = vp.TopLeftY, r.vpW = vp.Width, r.vpH = vp.Height;
  if (IsIndexedKind(dk)) {
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
    UINT off = 0;
    c->IAGetIndexBuffer(&ib, &f, &off);
    if (ib) {
      D3D11_BUFFER_DESC d{};
      ib->GetDesc(&d);
      r.ib = ib, r.ibFmt = static_cast<uint32_t>(f), r.ibOff = off, r.ibBytes = d.ByteWidth;
      auto it = g_capIbNo.find(ib);
      if (it == g_capIbNo.end()) {
        uint32_t no = ~0u;
        if (g_capIbTotal + d.ByteWidth <= (1024ull << 20) && gpt::g_dev) {
          D3D11_BUFFER_DESC s{};
          s.ByteWidth = d.ByteWidth, s.Usage = D3D11_USAGE_STAGING, s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
          ID3D11Buffer* st = nullptr;
          if (SUCCEEDED(gpt::g_dev->CreateBuffer(&s, nullptr, &st)) && st) {
            c->CopyResource(st, ib);
            CapIb b;
            b.st = st, b.bytes = d.ByteWidth;
            g_capIbs.push_back(std::move(b));
            no = static_cast<uint32_t>(g_capIbs.size() - 1);
            g_capIbTotal += d.ByteWidth;
          }
        } else {
          ++g_capIbSkipped;
        }
        g_capIbNo[ib] = no;
        r.ibNo = no;
      } else {
        r.ibNo = it->second;
      }
      ib->Release();
    }
  }
  {
    ID3D11Buffer* vb = nullptr;
    UINT st = 0, of = 0;
    c->IAGetVertexBuffers(0, 1, &vb, &st, &of);
    if (vb) {
      D3D11_BUFFER_DESC d{};
      vb->GetDesc(&d);
      r.vb = vb, r.vbStride = st, r.vbOff = of, r.vbBytes = d.ByteWidth;
      vb->Release();
    }
  }
  if (args && g_capArgsSt && g_capArgsN < kCapArgsMax) {
    D3D11_BUFFER_DESC d{};
    args->GetDesc(&d);
    const UINT n = dk == kIndexedIndirect ? 20u : 16u;
    if (argsOff + n <= d.ByteWidth) {
      D3D11_BOX b{argsOff, 0, 0, argsOff + n, 1, 1};
      c->CopySubresourceRegion(g_capArgsSt, 0, g_capArgsN * 20u, 0, 0, args, 0, &b);
      r.args = g_capArgsN++, r.argsBytes = n;
    }
  }
  g_capRecs.push_back(r);
}

bool CoverPre(Ctx* c, int dk, UINT idx, UINT inst) {
  (void)inst;
  if (g_capPhase.load(std::memory_order_relaxed) != 2 || !g_covPs || !g_dssOff || !CapWanted(g_lastK)) return false;
  Class* k = g_lastK;
  if ((k->meta >> 8) != static_cast<uint32_t>(kKindGBuffer) || (k->meta & 1)) return false;
  if (g_capRecs.empty() || g_capRecs.back().cls != k->id) return false;
  CapRec& r = g_capRecs.back();
  if (r.topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || g_covDrawsUsed >= kCovDraws) return false;
  const bool indirect = dk == kIndexedIndirect || dk == kInstancedIndirect;
  const uint32_t prims = indirect ? 0u : idx / 3u;
  const uint32_t words = (prims + 31u) / 32u;
  uint32_t wordOff = ~0u;
  if (prims && g_covWordsUsed + words <= kCovWords) wordOff = g_covWordsUsed, g_covWordsUsed += words;
  r.covDraw = g_covDrawsUsed++, r.covWord = wordOff, r.covPrims = prims;
  const uint32_t cb[4] = {wordOff == ~0u ? 0u : wordOff, r.covDraw, wordOff == ~0u ? 0u : 1u, 0u};
  c->UpdateSubresource(g_covCb, 0, nullptr, cb, 0, 0);
  c->PSGetShader(&g_svPs, nullptr, nullptr);
  c->PSGetConstantBuffers(13, 1, &g_svCb);
  c->OMGetRenderTargets(8, g_svRtv, &g_svDsv);
  c->OMGetDepthStencilState(&g_svDss, &g_svRef);
  c->PSSetShader(g_covPs, nullptr, 0);
  c->PSSetConstantBuffers(13, 1, &g_covCb);
  c->OMSetDepthStencilState(g_dssOff, 0);
  ID3D11UnorderedAccessView* u[2] = {g_covBitsUav, g_covCntUav};
  c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 2, u, nullptr);
  return true;
}
void CoverPost(Ctx* c) {
  c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 0, nullptr, nullptr);
  c->OMSetRenderTargets(8, g_svRtv, g_svDsv);
  c->OMSetDepthStencilState(g_svDss, g_svRef);
  c->PSSetConstantBuffers(13, 1, &g_svCb);
  c->PSSetShader(g_svPs, nullptr, 0);
  for (auto*& v : g_svRtv)
    if (v) v->Release(), v = nullptr;
  if (g_svDsv) g_svDsv->Release(), g_svDsv = nullptr;
  if (g_svDss) g_svDss->Release(), g_svDss = nullptr;
  if (g_svCb) g_svCb->Release(), g_svCb = nullptr;
  if (g_svPs) g_svPs->Release(), g_svPs = nullptr;
}

inline bool ReadStaging(ID3D11Buffer* st, size_t bytes, std::vector<uint8_t>& out) {
  D3D11_MAPPED_SUBRESOURCE m{};
  if (g_ctx->Map(st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) return false;
  out.assign(static_cast<const uint8_t*>(m.pData), static_cast<const uint8_t*>(m.pData) + bytes);
  g_ctx->Unmap(st, 0);
  return true;
}
// Render thread, at every timing frame start while a run is on.
void CapFrame() {
  const int ph = g_capPhase.load(std::memory_order_acquire);
  if (ph == 1 && g_ctx) {
    const UINT z[4] = {0, 0, 0, 0};
    if (g_covBitsUav) g_ctx->ClearUnorderedAccessViewUint(g_covBitsUav, z);
    if (g_covCntUav) g_ctx->ClearUnorderedAccessViewUint(g_covCntUav, z);
    g_capRecs.clear();
    g_capRecs.reserve(65536);
    g_capIbNo.clear();
    g_covWordsUsed = g_covDrawsUsed = 0;
    g_capArgsN = 0;
    g_capArm.store(true, std::memory_order_relaxed);
    g_capPhase.store(2, std::memory_order_release);
  } else if (ph == 2 && g_ctx) {
    g_capArm.store(false, std::memory_order_relaxed);
    if (g_covBitsSt) g_ctx->CopyResource(g_covBitsSt, g_covBits);
    if (g_covCntSt) g_ctx->CopyResource(g_covCntSt, g_covCnt);
    g_capWait = 0;
    g_capPhase.store(3, std::memory_order_release);
  } else if (ph == 3 && g_ctx) {
    bool all = true;
    for (CapIb& b : g_capIbs)
      if (!b.read) {
        if (ReadStaging(b.st, b.bytes, b.data))
          b.read = true;
        else
          all = false;
      }
    if (g_capArgsSt && !g_capArgsRead) {
      if (ReadStaging(g_capArgsSt, static_cast<size_t>(kCapArgsMax) * 20u, g_capArgsData))
        g_capArgsRead = true;
      else
        all = false;
    }
    if (g_covBitsSt && !g_covBitsRead) {
      if (ReadStaging(g_covBitsSt, static_cast<size_t>(g_covWordsUsed) * 4u, g_covBitsData))
        g_covBitsRead = true;
      else
        all = false;
    }
    if (g_covCntSt && !g_covCntRead) {
      if (ReadStaging(g_covCntSt, static_cast<size_t>(g_covDrawsUsed) * 4u, g_covCntData))
        g_covCntRead = true;
      else
        all = false;
    }
    if (all)
      g_capPhase.store(4, std::memory_order_release);
    else if (++g_capWait > 900)
      g_capPhase.store(5, std::memory_order_release);
  }
}

const char kCovHlsl[] =
    "cbuffer CovCb : register(b13) { uint gWord; uint gDraw; uint gBits; uint gPad; };\n"
    "RWByteAddressBuffer gB : register(u0);\n"
    "RWByteAddressBuffer gC : register(u1);\n"
    "void main(uint pid : SV_PrimitiveID) {\n"
    "  uint o;\n"
    "  if (gBits != 0) gB.InterlockedOr((gWord + (pid >> 5)) << 2, 1u << (pid & 31), o);\n"
    "  gC.InterlockedAdd(gDraw << 2, 1, o);\n"
    "}\n";

void CapRelease() {
  for (CapIb& b : g_capIbs)
    if (b.st) b.st->Release();
  g_capIbs.clear();
  g_capIbNo.clear();
  g_capIbTotal = 0;
  for (ID3D11Buffer** b : {&g_capArgsSt, &g_covBits, &g_covCnt, &g_covCb, &g_covBitsSt, &g_covCntSt})
    if (*b) (*b)->Release(), *b = nullptr;
  for (ID3D11UnorderedAccessView** u : {&g_covBitsUav, &g_covCntUav})
    if (*u) (*u)->Release(), *u = nullptr;
  if (g_covPs) g_covPs->Release(), g_covPs = nullptr;
  g_capArgsData.clear(), g_covBitsData.clear(), g_covCntData.clear();
  g_capArgsRead = g_covBitsRead = g_covCntRead = false;
}

// Suite thread: the GPU objects of a capture. False: nothing is captured.
bool CapPrepare(std::string* err) {
  ID3D11Device* dev = gpt::g_dev;
  if (!dev) return *err = "no device", false;
  {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = kCapArgsMax * 20u, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateBuffer(&d, nullptr, &g_capArgsSt))) return *err = "args staging", false;
  }
  wchar_t sys[MAX_PATH] = {};
  GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  auto compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) return *err = "D3DCompile not available", false;
  ID3DBlob* code = nullptr;
  ID3DBlob* e = nullptr;
  if (FAILED(compile(kCovHlsl, sizeof(kCovHlsl) - 1, "cover", nullptr, nullptr, "main", "ps_5_0", 0, 0, &code, &e))) {
    *err = e ? std::string(static_cast<const char*>(e->GetBufferPointer()), e->GetBufferSize()) : "compile failed";
    if (e) e->Release();
    return false;
  }
  if (e) e->Release();
  const HRESULT hr = dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_covPs);
  code->Release();
  if (FAILED(hr)) return *err = "CreatePixelShader", false;
  auto raw = [&](UINT words, ID3D11Buffer** b, ID3D11UnorderedAccessView** u, ID3D11Buffer** st) -> bool {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = words * 4u, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    if (FAILED(dev->CreateBuffer(&d, nullptr, b))) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC v{};
    v.Format = DXGI_FORMAT_R32_TYPELESS, v.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    v.Buffer.NumElements = words, v.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (FAILED(dev->CreateUnorderedAccessView(*b, &v, u))) return false;
    D3D11_BUFFER_DESC s{};
    s.ByteWidth = words * 4u, s.Usage = D3D11_USAGE_STAGING, s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(dev->CreateBuffer(&s, nullptr, st));
  };
  if (!raw(kCovWords, &g_covBits, &g_covBitsUav, &g_covBitsSt) || !raw(kCovDraws, &g_covCnt, &g_covCntUav, &g_covCntSt))
    return *err = "coverage buffers", false;
  D3D11_BUFFER_DESC cbd{};
  cbd.ByteWidth = 16, cbd.Usage = D3D11_USAGE_DEFAULT, cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  if (FAILED(dev->CreateBuffer(&cbd, nullptr, &g_covCb))) return *err = "constant buffer", false;
  return true;
}

inline FILE* OpenOut(const std::wstring& dir, const wchar_t* name, const wchar_t* mode);
void CapWrite(const std::wstring& out) {
  if (FILE* f = OpenOut(out, L"cap_draws.csv", L"w")) {
    fprintf(f, "rec,cls,kind,occ,call,idx,inst,start,base,ib,ib_fmt,ib_off,ib_bytes,ib_no,vb,vb_stride,vb_off,vb_bytes,args,"
               "args_bytes,cov_word,cov_prims,cov_draw,vp_x,vp_y,vp_w,vp_h,topo\n");
    for (size_t i = 0; i < g_capRecs.size(); ++i) {
      const CapRec& r = g_capRecs[i];
      fprintf(f, "%zu,%u,%u,%u,%u,%u,%u,%u,%d,%p,%u,%u,%u,%d,%p,%u,%u,%u,%d,%u,%d,%d,%d,%.1f,%.1f,%.1f,%.1f,%u\n", i, r.cls,
              r.kind, r.occ, r.dk, r.idx, r.inst, r.start, r.base, r.ib, r.ibFmt, r.ibOff, r.ibBytes, static_cast<int>(r.ibNo),
              r.vb, r.vbStride, r.vbOff, r.vbBytes, static_cast<int>(r.args), r.argsBytes, static_cast<int>(r.covWord),
              static_cast<int>(r.covPrims), static_cast<int>(r.covDraw), r.vpX, r.vpY, r.vpW, r.vpH, r.topo);
    }
    fclose(f);
  }
  for (size_t i = 0; i < g_capIbs.size(); ++i) {
    wchar_t nm[48];
    swprintf_s(nm, L"cap_ib_%zu.bin", i);
    if (FILE* f = OpenOut(out, nm, L"wb")) {
      fwrite(g_capIbs[i].data.data(), 1, g_capIbs[i].data.size(), f);
      fclose(f);
    }
  }
  auto dump = [&](const wchar_t* nm, const std::vector<uint8_t>& v, size_t n) {
    if (FILE* f = OpenOut(out, nm, L"wb")) {
      fwrite(v.data(), 1, (std::min)(n, v.size()), f);
      fclose(f);
    }
  };
  dump(L"cap_args.bin", g_capArgsData, static_cast<size_t>(g_capArgsN) * 20u);
  dump(L"cap_bits.bin", g_covBitsData, g_covBitsData.size());
  dump(L"cap_cnt.bin", g_covCntData, g_covCntData.size());
}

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
    if (t.size() >= 3 && t[0] == 'w' && t[1] == ':') {  // W1: its mode for the block
      out->push_back({false, kW1Term, static_cast<uint8_t>(atoi(t.c_str() + 2))});
      continue;
    }
    if (t.size() >= 3 && t[0] == 'l' && t[1] == ':') {  // levers: periph_lod.h's periphery tables swapped in (1) or not
      out->push_back({false, kPlodTerm, static_cast<uint8_t>(atoi(t.c_str() + 2) ? 1 : 0)});
      continue;
    }
    if (t.size() < 3 || (t[0] != 'c' && t[0] != 'k') || t[1] != ':') return false;
    char* end = nullptr;
    const unsigned long id = strtoul(t.c_str() + 2, &end, 10);
    uint8_t mode = kCull;
    if (end && *end == ':') {
      const std::string m = end + 1;
      mode = m == "cull" ? kCull : m == "nops" ? kNoPs : m == "vsonly" ? kVsOnly : m == "degen" ? kDegen : 0;
      if (!mode) return false;
    }
    out->push_back({t[0] == 'k', static_cast<uint32_t>(id), mode});
  }
  return !out->empty();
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
    } else if (cmd == "run") {
      std::vector<Block> blocks;
      std::vector<BlockInfo> info;
      for (int r = 0; r < rounds; ++r)
        for (size_t i = 0; i < steps.size(); ++i) {
          Block off;
          off.frames = frames;
          blocks.push_back(off);
          info.push_back({static_cast<int>(i), r, false});
          Block on;
          on.frames = frames;
          on.terms = steps[i].terms;
          blocks.push_back(std::move(on));
          info.push_back({static_cast<int>(i), r, true});
        }
      Block last;
      last.frames = frames;
      blocks.push_back(last);
      info.push_back({-1, rounds, false});
      const size_t nb = blocks.size();
      const ULONGLONG t0 = GetTickCount64();
      alive = RunSchedule(std::move(blocks), nb);
      WriteBlocks(out, runNo, steps, info);
      WriteKinds(out);
      Log("gap: run %d: %zu steps x %d rounds, %zu blocks of %d frames in %.1f s; %llu timing frames read; draws not issued "
          "%llu, altered %llu; table re-hooks %llu; degen draws left on DCS's index buffer %llu",
          runNo, steps.size(), rounds, nb, frames, (GetTickCount64() - t0) / 1000.0, static_cast<unsigned long long>(g_framesRead),
          static_cast<unsigned long long>(g_skips.load()), static_cast<unsigned long long>(g_alts.load()),
          static_cast<unsigned long long>(g_rehooks.load()), static_cast<unsigned long long>(g_degenMiss.load()));
      ++runNo;
      steps.clear();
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
    } else if (cmd == "hooks") {  // W1: draw hooks off / on
      const bool on = atoi(rest.c_str()) != 0;
      g_hookWanted = on;
      if (!on) {
        Sleep(30);
        Withdraw(g_table);
      }
      Log("gap: draw hooks %s", on ? "on" : "off");
    } else if (cmd == "readers") {  // W1: who reads the water outputs
      ResolveWaterKinds();
      {
        std::lock_guard<std::mutex> lock(g_rdMutex);
        g_wOut.clear(), g_rd.clear();
      }
      const uint64_t want = static_cast<uint64_t>((std::max)(3, atoi(rest.c_str())));
      const uint64_t f0 = g_frames.load();
      g_rdOn = true;
      const ULONGLONG t0 = GetTickCount64();
      while (g_frames.load() - f0 < want && GetTickCount64() - t0 < want * 2000 + 20000) {
        Sleep(100);
        gpt::TakeDone();
      }
      g_rdOn = false;
      Sleep(200);
      WriteReaders(out, static_cast<double>(g_frames.load() - f0));
      Log("gap: reader scan over %llu frames: %zu water outputs, %zu read sites", static_cast<unsigned long long>(g_frames.load() - f0),
          g_wOut.size(), g_rd.size());
    } else if (cmd == "ihash") {  // W1: identity check of the lit image per view
      int nf = 100, mode = 0, save = 0;
      sscanf_s(rest.c_str(), "%d %d %d", &nf, &mode, &save);
      g_ihDir = out;
      for (int& s : g_ihSave) s = save;
      {
        std::lock_guard<std::mutex> lock(g_kindMutex);
        for (size_t i = 0; i < g_kindNames.size(); ++i)
          if (g_kindNames[i] == "LightingPassData") g_ihKind = static_cast<int>(i);
      }
      if (!g_ihCsv) {
        const bool fresh = GetFileAttributesW((out + L"ihash.csv").c_str()) == INVALID_FILE_ATTRIBUTES;
        g_ihCsv = OpenOut(out, L"ihash.csv", L"a");
        if (g_ihCsv && fresh) fprintf(g_ihCsv, "frame,view,mode,hash,w,h\n");
      }
      ptiming::g_w1Override.store(mode);
      Sleep(400);  // the mode is in force and earlier frames are out
      const uint64_t f0 = g_frames.load();
      g_ihashOn = true;
      const ULONGLONG t0 = GetTickCount64();
      while (g_frames.load() - f0 < static_cast<uint64_t>(nf) && GetTickCount64() - t0 < static_cast<ULONGLONG>(nf) * 300 + 20000) {
        Sleep(100);
        gpt::TakeDone();
      }
      g_ihashOn = false;
      Sleep(300);
      Log("gap: ihash %d frames in W1 mode %d: %llu hashed so far, %llu missed (the rest are read at the next ihash)",
          nf, mode, static_cast<unsigned long long>(g_ihDone), static_cast<unsigned long long>(g_ihMiss));
      ptiming::g_w1Override.store(-1);
    } else if (cmd == "ihashclose") {
      if (g_ihCsv) fclose(g_ihCsv), g_ihCsv = nullptr;
    } else if (cmd == "wdump") {  // W1: per-frame water passes
      ResolveWaterKinds();
      g_wdump = OpenOut(out, L"water.csv", L"a");
      if (g_wdump) {
        fprintf(g_wdump, "serial,kind,occ,ms_or_firsttop,ia_or_freq,vs_or_qpc,cprims,ps,samples,cs\n");
        const uint64_t f0 = g_frames.load();
        const ULONGLONG t0 = GetTickCount64();
        const uint64_t want = static_cast<uint64_t>((std::max)(10, atoi(rest.c_str())));
        uint64_t lastF = f0;
        ULONGLONG lastMove = t0;
        while (g_frames.load() - f0 < want && GetTickCount64() - t0 < want * 250 + 20000) {
          Sleep(100);
          auto done = gpt::TakeDone();
          Process(done);
          const uint64_t fnow = g_frames.load();
          if (fnow != lastF) lastF = fnow, lastMove = GetTickCount64();
          if (GetTickCount64() - lastMove > 15000 || !gpt::g_active.load()) break;
          if (GetFileAttributesW((out + L"wdump_stop.txt").c_str()) != INVALID_FILE_ATTRIBUTES) break;
        }
        fclose(g_wdump);
        g_wdump = nullptr;
        Log("gap: water dump %llu frames", static_cast<unsigned long long>(g_frames.load() - f0));
      }
    } else if (cmd == "capture") {  // levers: one frame of draw records, index buffers, args, coverage
      g_capSet.assign(kMaxClasses, 0);
      int asked = 0;
      char* p = const_cast<char*>(rest.c_str());
      while (*p) {
        const unsigned long id = strtoul(p, &p, 10);
        if (id < kMaxClasses) g_capSet[id] = 1, ++asked;
        while (*p == ' ') ++p;
      }
      std::string err;
      if (!CapPrepare(&err)) {
        Log("gap: capture not prepared: %s", err.c_str());
      } else {
        g_capPhase = 1;
        const ULONGLONG t0 = GetTickCount64();
        while (g_capPhase.load() < 4 && GetTickCount64() - t0 < 90000) {
          Sleep(100);
          gpt::TakeDone();
        }
        const int ph = g_capPhase.load();
        if (ph == 4) CapWrite(out);
        Log("gap: capture of %d classes: %s; %zu draws, %zu index buffers (%llu MB, %llu not copied), %u args, coverage %u draws "
            "%u words, records dropped %llu",
            asked, ph == 4 ? "written" : "NOT complete", g_capRecs.size(), g_capIbs.size(),
            static_cast<unsigned long long>(g_capIbTotal >> 20), static_cast<unsigned long long>(g_capIbSkipped), g_capArgsN,
            g_covDrawsUsed, g_covWordsUsed, static_cast<unsigned long long>(g_capOverflow));
      }
      g_capArm = false;
      g_capPhase = 0;
      Sleep(300);
      CapRelease();
      g_capRecs.clear();
      g_capRecs.shrink_to_fit();
    } else if (cmd == "plod") {  // levers: periph_lod.h tables at <pct> with factor <mask>, swapped by "l:1" terms
      int pct = 50, mask = 15;
      sscanf_s(rest.c_str(), "%d %d", &pct, &mask);
      const int req = (std::max)(1, (std::min)(99, pct)) | ((mask & 15) << 8);
      g_plodOverride = 0;
      g_plodReq = req;
      const ULONGLONG t0 = GetTickCount64();
      while (g_plodReady.load() != req && GetTickCount64() - t0 < 8000) {
        Sleep(100);
        gpt::TakeDone();
      }
      Log("gap: periph lod request x%.2f mask 0x%x: %s", pct / 100.0, mask & 15,
          g_plodReady.load() == req ? "tables captured" : "tables NOT captured (blocks with l:1 then equal OFF)");
    } else if (cmd == "plodimg") {  // levers: periph_lod.h's per-view final images OFF / ON / OFF -> <out>plod folder
      const int nf = (std::max)(1, (std::min)(60, atoi(rest.c_str())));
      const std::wstring dir = out + L"plod\\";
      CreateDirectoryW(dir.c_str(), nullptr);
      if (PlodImageFn f = g_plodImage.load())
        f(nf, dir.c_str());
      else
        Log("gap: periph lod image capture not available (periph_lod.h not installed)");
      g_plodOverride = g_plodReq.load() > 0 ? 0 : -1;
    } else if (cmd == "plodoff") {
      g_plodReq = 0;
      g_plodOverride = -1;
      Sleep(1500);
      Log("gap: periph lod request off");
    } else if (cmd == "done") {
      Touch(std::wstring(rest.begin(), rest.end()));
    }
  }
  g_plodReq = 0;
  g_plodOverride = -1;
  if (!alive)  // the plan's end marker also after an early stop
    for (const std::string& s : lines)
      if (s.rfind("done ", 0) == 0) Touch(std::wstring(s.begin() + 5, s.end()));
  g_schedLen.store(0);
  g_stampOps = false;
  g_on = false;
  Sleep(60);
  ClearAllModes();
  sfilt::g_afterEclProbe = nullptr;
  gpt::End();
  gpt::TakeDone();
  gpt::g_statsWanted = false;
  g_hookWanted = false;
  if (g_dssOff) {
    Sleep(100);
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

}  // namespace gap
