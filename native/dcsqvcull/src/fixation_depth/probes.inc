// Developer probes: tone map, swap, geometry only; colour mode arming; the symbology and effects traces
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// R41 live probes (dev, measure only; [Color] ToneProbe / SwapProbe, [Suite] GeoOnlyProbe; color_grade.h).
// Nothing here runs while the keys are 0. Each probe reads state at a pass's first draw (the draw entries of an
// arm, as 5d's HDR learning) and reads back through staging copies with a Map wait (dev only: a few frames).
// ---------------------------------------------------------------------------
int g_tpView = -1;            // ToneMappingPass of this view: its first draw is probed
bool g_tpArmOwn = false;
int g_tpFramesLeft = 0;       // probe frames left in the running session
bool g_tpThisFrame = false;   // this frame is probed (decided at view 0's ToneMappingPass)
int g_tpSession = 0;
bool g_tpHdrDone[4] = {};     // one HDR file per view and session
bool g_tpCbDone[4] = {};      // one full cb0 dump per view and session
std::wstring g_tpDir;
// R91 (R90 phase 2): the tone probe's HDR files and folders are written by the config thread (Tick), not the render
// thread (a file write can stall for ms on a filter driver or a reader of the folder).
struct TpFile {
  std::wstring root, dir, name;
  std::vector<float> data;
};
std::mutex g_tpFileMutex;
std::vector<TpFile> g_tpFiles;  // under g_tpFileMutex
std::wstring g_tpRoot;          // render thread: tone_probe\ of this session's g_tpDir
void WriteToneProbeFiles() {
  std::vector<TpFile> files;
  {
    std::lock_guard<std::mutex> lock(g_tpFileMutex);
    files.swap(g_tpFiles);
  }
  for (const TpFile& f : files) {
    CreateDirectoryW(f.root.c_str(), nullptr);
    CreateDirectoryW(f.dir.c_str(), nullptr);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, (f.dir + f.name).c_str(), L"wb") == 0 && fp) {
      fwrite(f.data.data(), sizeof(float), f.data.size(), fp);
      fclose(fp);
    }
  }
}
int g_spView = -1;            // CopyToHMDPass of this view: its first draw is probed
bool g_spArmOwn = false;
int g_spFramesLeft = 0;
bool g_spThisFrame = false;
struct SwapSeen {
  ID3D11Resource* dst = nullptr;  // the RTV's resource (swapchain image), AddRef'd
  ID3D11Resource* src = nullptr;  // PS SRV 0's resource (the view's LDR image), AddRef'd
  UINT dstSub = 0, srcSub = 0;
  D3D11_VIEWPORT vp{};
};
SwapSeen g_spSeen;
// R71: [Perception] CockpitFgDump: HMD view 0 / 1's CopyToHMDPass, its first draw's target (the swapchain image) and
// PS SRV 0 (its source), kept until the pass end, where cmask::FgNoteColour copies the submitted box.
int g_fgView = -1;
bool g_fgArmOwn = false;
SwapSeen g_fgSeen;
// R71 live: a view's CopyToHMDPass whose draw was not seen (draw arm refused or lost: ~1 frame in 36) takes its copy
// source instead, the view's LDR image as seen in the previous frame (the bytes DCS copies unchanged: R41 verdict A).
int g_fgWant = -1;                         // the CopyToHMDPass (view) that should be captured
ID3D11Resource* g_fgLastSrc[2] = {};       // the view's last copy source (AddRef'd while a dump runs)
UINT g_fgLastSrcSub[2] = {};
uint64_t g_fgLastSrcFrame[2] = {};
std::atomic<uint64_t> g_fgArmMiss{0}, g_fgDrawMiss{0}, g_fgFallback{0};
// GeoOnlyProbe: the focus views' main GBufferPass is open (first GBufferPass of HMD view 2 / 3).
bool g_geoActive = false;
int g_geoLastView = -1;
uint64_t g_geoPasses = 0, g_geoVps = 0;

const char* ProbeFmtName(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "R16G16B16A16_TYPELESS";
    case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10_FLOAT";
    case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
    case DXGI_FORMAT_R32G32_FLOAT: return "R32G32_FLOAT";
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return "R32G32B32A32_FLOAT";
    case DXGI_FORMAT_R16_FLOAT: return "R16_FLOAT";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_UNKNOWN: return "UNKNOWN";
    default: return "other";
  }
}

// A staging copy of a resource, mapped; Done unmaps and releases.
struct ProbeMap {
  ID3D11Resource* st = nullptr;
  D3D11_MAPPED_SUBRESOURCE m{};
  bool ok = false;
  void Done(ID3D11DeviceContext* c) {
    if (st) {
      if (ok) c->Unmap(st, 0);
      st->Release();
    }
    st = nullptr;
    ok = false;
  }
};
bool ProbeReadTex(ID3D11Texture2D* t, UINT sub, const D3D11_BOX* box, ProbeMap& pm) {
  State& s = g_s;
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  if (td.SampleDesc.Count != 1 || !s.dev) return false;
  const UINT mip = sub % td.MipLevels;
  D3D11_TEXTURE2D_DESC sd{};
  sd.Width = box ? box->right - box->left : std::max(1u, td.Width >> mip);
  sd.Height = box ? box->bottom - box->top : std::max(1u, td.Height >> mip);
  sd.MipLevels = sd.ArraySize = 1;
  sd.Format = td.Format;
  sd.SampleDesc.Count = 1;
  sd.Usage = D3D11_USAGE_STAGING;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* st = nullptr;
  if (FAILED(s.dev->CreateTexture2D(&sd, nullptr, &st)) || !st) return false;
  s.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, t, sub, box);
  pm.st = st;
  pm.ok = SUCCEEDED(s.ctx->Map(st, 0, D3D11_MAP_READ, 0, &pm.m));
  return pm.ok;
}
bool ProbeReadBuf(ID3D11Buffer* b, ProbeMap& pm) {
  State& s = g_s;
  D3D11_BUFFER_DESC bd{};
  b->GetDesc(&bd);
  if (!bd.ByteWidth || !s.dev) return false;
  D3D11_BUFFER_DESC sd{};
  sd.ByteWidth = bd.ByteWidth;
  sd.Usage = D3D11_USAGE_STAGING;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  sd.StructureByteStride = bd.StructureByteStride;
  sd.MiscFlags = bd.MiscFlags & (D3D11_RESOURCE_MISC_BUFFER_STRUCTURED | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
  ID3D11Buffer* st = nullptr;
  if (FAILED(s.dev->CreateBuffer(&sd, nullptr, &st)) || !st) return false;
  s.ctx->CopyResource(st, b);
  pm.st = st;
  pm.ok = SUCCEEDED(s.ctx->Map(st, 0, D3D11_MAP_READ, 0, &pm.m));
  return pm.ok;
}
void ProbeLogFloats(const char* what, const void* p, UINT bytes, bool half) {
  char l[900];
  int n = snprintf(l, sizeof(l), "tone probe:   %s:", what);
  const UINT cnt = std::min<UINT>(half ? bytes / 2 : bytes / 4, 24);
  for (UINT i = 0; i < cnt && n < static_cast<int>(sizeof(l)) - 24; ++i) {
    const float v = half ? cgrade::HalfToFloat(static_cast<const uint16_t*>(p)[i]) : static_cast<const float*>(p)[i];
    n += snprintf(l + n, sizeof(l) - n, " %.6g", v);
  }
  Log("%s", l);
}

// ToneMappingPass's first draw of view g_tpView.
void ToneProbeDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  const int v = g_tpView;
  g_tpView = -1;
  if (!s.dev) return;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  D3D11_TEXTURE2D_DESC rtd{};
  if (rtv) {
    rtv->GetDesc(&rd);
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    ID3D11Texture2D* t = nullptr;
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&rtd);
      t->Release();
    }
    if (r) r->Release();
    rtv->Release();
  }
  Log("tone probe: session %d view %d ToneMappingPass first draw: target RTV %s (%d) on texture %s (%d) %ux%u, "
      "viewport %.0f,%.0f %.0fx%.0f",
      g_tpSession, v, ProbeFmtName(rd.Format), static_cast<int>(rd.Format), ProbeFmtName(rtd.Format),
      static_cast<int>(rtd.Format), rtd.Width, rtd.Height, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
  ID3D11ShaderResourceView* srvs[8] = {};
  s.ctx->PSGetShaderResources(0, 8, srvs);
  for (int i = 0; i < 8; ++i) {
    ID3D11ShaderResourceView* sv = srvs[i];
    if (!sv) continue;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sv->GetDesc(&sd);
    ID3D11Resource* r = nullptr;
    sv->GetResource(&r);
    sv->Release();
    if (!r) continue;
    D3D11_RESOURCE_DIMENSION dim{};
    r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
      ID3D11Buffer* b = static_cast<ID3D11Buffer*>(r);
      D3D11_BUFFER_DESC bd{};
      b->GetDesc(&bd);
      Log("tone probe:  t%d buffer %u bytes, view %s (%d), stride %u", i, bd.ByteWidth, ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format), bd.StructureByteStride);
      ProbeMap pm;
      if (bd.ByteWidth <= 65536 && ProbeReadBuf(b, pm)) {
        char w[32];
        snprintf(w, sizeof(w), "t%d floats", i);
        ProbeLogFloats(w, pm.m.pData, std::min<UINT>(96, bd.ByteWidth), false);
      }
      pm.Done(s.ctx);
    } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
      ID3D11Texture2D* t = static_cast<ID3D11Texture2D*>(r);
      D3D11_TEXTURE2D_DESC td{};
      t->GetDesc(&td);
      Log("tone probe:  t%d texture %ux%u mips %u array %u, texture %s (%d), view %s (%d)", i, td.Width, td.Height,
          td.MipLevels, td.ArraySize, ProbeFmtName(td.Format), static_cast<int>(td.Format), ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format));
      const bool f32 = td.Format == DXGI_FORMAT_R32_FLOAT || td.Format == DXGI_FORMAT_R32G32_FLOAT ||
                       td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT || td.Format == DXGI_FORMAT_R32_TYPELESS;
      const bool f16 = td.Format == DXGI_FORMAT_R16_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                       td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
      if ((f32 || f16) && td.Width * td.Height <= 64 && td.SampleDesc.Count == 1) {
        ProbeMap pm;
        if (ProbeReadTex(t, 0, nullptr, pm)) {
          char w[32];
          snprintf(w, sizeof(w), "t%d texels", i);
          UINT bpp = 4;
          if (td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT) bpp = 16;
          else if (td.Format == DXGI_FORMAT_R32G32_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                   td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS) bpp = 8;
          else if (td.Format == DXGI_FORMAT_R16_FLOAT) bpp = 2;
          ProbeLogFloats(w, pm.m.pData, std::min<UINT>(td.Width * bpp, pm.m.RowPitch), f16);
        }
        pm.Done(s.ctx);
      }
      const bool hdr = td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
      if (hdr && td.Width >= 256 && td.SampleDesc.Count == 1 && cgrade::g_toneProbeHdr.load() && !g_tpHdrDone[v] &&
          !g_tpDir.empty()) {
        g_tpHdrDone[v] = true;
        ProbeMap pm;
        const UINT sub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                             ? D3D11CalcSubresource(0, sd.Texture2DArray.FirstArraySlice, td.MipLevels)
                             : 0;
        if (ProbeReadTex(t, sub, nullptr, pm)) {
          const unsigned f = v >= 2 ? 8u : 4u;
          std::vector<float> ds;
          unsigned ow = 0, oh = 0;
          cgrade::DownsampleHalf(static_cast<const uint8_t*>(pm.m.pData), pm.m.RowPitch, td.Width, td.Height, f, ds,
                                 &ow, &oh);
          pm.Done(s.ctx);
          const cgrade::LumStats ls = cgrade::LumStatsOf(ds);
          wchar_t fn[96];
          swprintf_s(fn, L"hdr_s%d_v%d_%ux%u_f%u_%ux%u.f32", g_tpSession, v, td.Width, td.Height, f, ow, oh);
          {  // R91: written by the config thread (fixation_depth.h Tick)
            std::lock_guard<std::mutex> lock(g_tpFileMutex);
            if (g_tpFiles.size() < 16) g_tpFiles.push_back(TpFile{g_tpRoot, g_tpDir, fn, std::move(ds)});
          }
          Log("tone probe:  t%d HDR source of view %d: %ls queued (RGB float32, 1/%u box); luminance over the "
              "texture: mean %.5g, log-avg %.5g, p1 %.5g, p50 %.5g, p99 %.5g, max %.5g",
              i, v, fn, f, ls.mean, ls.logAvg, ls.p1, ls.p50, ls.p99, ls.max);
        }
        pm.Done(s.ctx);
      }
    } else {
      Log("tone probe:  t%d resource dimension %d, view %s (%d)", i, static_cast<int>(dim), ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format));
    }
    r->Release();
  }
  ID3D11Buffer* cbs[4] = {};
  s.ctx->PSGetConstantBuffers(0, 4, cbs);
  for (int i = 0; i < 4; ++i) {
    if (!cbs[i]) continue;
    D3D11_BUFFER_DESC bd{};
    cbs[i]->GetDesc(&bd);
    if (i == 0 && bd.ByteWidth <= 4096) {
      ProbeMap pm;
      if (ProbeReadBuf(cbs[i], pm)) {
        const float* f = static_cast<const float*>(pm.m.pData);
        const UINT rows = std::min<UINT>(bd.ByteWidth / 16, g_tpCbDone[v] ? 11u : 64u);
        for (UINT r = 0; r < rows; ++r)
          Log("tone probe:  b0 view %d +0x%03x: %.6g %.6g %.6g %.6g", v, r * 16, f[r * 4], f[r * 4 + 1],
              f[r * 4 + 2], f[r * 4 + 3]);
        g_tpCbDone[v] = true;
      }
      pm.Done(s.ctx);
    } else {
      Log("tone probe:  b%d %u bytes", i, bd.ByteWidth);
    }
    cbs[i]->Release();
  }
}

// CopyToHMDPass's first draw of view g_spView: the target and the source, kept until the pass end.
void SwapProbeDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  const int v = g_spView;
  g_spView = -1;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  D3D11_TEXTURE2D_DESC dtd{}, stdd{};
  SwapSeen& w = g_spSeen;
  if (rtv) {
    rtv->GetDesc(&rd);
    rtv->GetResource(&w.dst);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    if (w.dst && SUCCEEDED(w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&dtd);
      t->Release();
      w.dstSub = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(rd.Texture2DArray.MipSlice, rd.Texture2DArray.FirstArraySlice, dtd.MipLevels)
                     : rd.Texture2D.MipSlice;
    }
  }
  if (srv) {
    srv->GetDesc(&sd);
    srv->GetResource(&w.src);
    srv->Release();
    ID3D11Texture2D* t = nullptr;
    if (w.src && SUCCEEDED(w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&stdd);
      t->Release();
      w.srcSub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice,
                                            stdd.MipLevels)
                     : sd.Texture2D.MostDetailedMip;
    }
  }
  w.vp = vp;
  Log("swap probe: view %d CopyToHMDPass first draw: RTV %s (%d) dim %d on texture %s (%d) %ux%u array %u sub %u; "
      "PS SRV0 %s (%d) on texture %s (%d) %ux%u; viewport %.0f,%.0f %.0fx%.0f",
      v, ProbeFmtName(rd.Format), static_cast<int>(rd.Format), static_cast<int>(rd.ViewDimension),
      ProbeFmtName(dtd.Format), static_cast<int>(dtd.Format), dtd.Width, dtd.Height, dtd.ArraySize, w.dstSub,
      ProbeFmtName(sd.Format), static_cast<int>(sd.Format), ProbeFmtName(stdd.Format), static_cast<int>(stdd.Format),
      stdd.Width, stdd.Height, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
}
// CopyToHMDPass end: a 64 x 64 box of the source against the same box of the target (1:1 copy).
void SwapProbeEnd(int v) {
  State& s = g_s;
  SwapSeen& w = g_spSeen;
  if (w.dst && w.src && s.dev) {
    ID3D11Texture2D *dt = nullptr, *st = nullptr;
    w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&dt));
    w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&st));
    if (dt && st) {
      D3D11_TEXTURE2D_DESC dd{}, sd{};
      dt->GetDesc(&dd);
      st->GetDesc(&sd);
      const UINT cx = static_cast<UINT>(w.vp.TopLeftX + w.vp.Width / 2);
      const UINT cy = static_cast<UINT>(w.vp.TopLeftY + w.vp.Height / 2);
      const bool oneToOne = std::fabs(w.vp.Width - static_cast<float>(sd.Width)) < 1 &&
                            std::fabs(w.vp.Height - static_cast<float>(sd.Height)) < 1;
      const UINT sx = static_cast<UINT>(w.vp.Width / 2), sy = static_cast<UINT>(w.vp.Height / 2);
      const D3D11_BOX db{cx - 32, cy - 32, 0, cx + 32, cy + 32, 1}, sb{sx - 32, sy - 32, 0, sx + 32, sy + 32, 1};
      ProbeMap dm, sm;
      const bool fit = cx >= 32 && cy >= 32 && sx >= 32 && sy >= 32 && cx + 32 <= dd.Width && cy + 32 <= dd.Height &&
                       sx + 32 <= sd.Width && sy + 32 <= sd.Height;
      const bool ok = fit && ProbeReadTex(dt, w.dstSub, &db, dm) && ProbeReadTex(st, w.srcSub, &sb, sm);
      if (ok) {
        std::vector<uint8_t> a(64 * 64 * 4), b(64 * 64 * 4);
        for (int y = 0; y < 64; ++y) {
          memcpy(&a[y * 256], static_cast<const uint8_t*>(sm.m.pData) + y * sm.m.RowPitch, 256);
          memcpy(&b[y * 256], static_cast<const uint8_t*>(dm.m.pData) + y * dm.m.RowPitch, 256);
        }
        const cgrade::CopyClass c = cgrade::ClassifyCopy(a.data(), b.data(), 64 * 64);
        double ma = 0, mb = 0;
        int dark = 0, darkEq = 0;
        for (int i = 0; i < 64 * 64; ++i)
          for (int ch = 0; ch < 3; ++ch) {
            ma += a[i * 4 + ch];
            mb += b[i * 4 + ch];
            if (a[i * 4 + ch] < 40) {
              ++dark;
              if (a[i * 4 + ch] == b[i * 4 + ch]) ++darkEq;
            }
          }
        Log("swap probe: view %d 64x64 box (source %u,%u -> target %u,%u, 1:1 %s): channels %d, equal %d, "
            "sRGB-encoded %d, other %d; mean byte source %.2f target %.2f; source bytes < 40: %d (%d equal); "
            "first px source %u %u %u target %u %u %u; verdict %c (A = bytes copied unchanged, B = encoded again)",
            v, sx, sy, cx, cy, oneToOne ? "yes" : "no", c.n, c.equal, c.srgb, c.other, ma / (64 * 64 * 3),
            mb / (64 * 64 * 3), dark, darkEq, a[0], a[1], a[2], b[0], b[1], b[2], cgrade::CopyVerdict(c));
      } else {
        Log("swap probe: view %d: box readback not possible (target %ux%u, source %ux%u)", v, dd.Width, dd.Height,
            sd.Width, sd.Height);
      }
      dm.Done(s.ctx);
      sm.Done(s.ctx);
    }
    if (dt) dt->Release();
    if (st) st->Release();
  }
  if (w.dst) w.dst->Release();
  if (w.src) w.src->Release();
  w = SwapSeen{};
}

// R71: CopyToHMDPass's first draw of view g_fgView (CockpitFgDump): the target and the source, no log.
void FgDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  g_fgView = -1;
  SwapSeen& w = g_fgSeen;
  if (w.dst || w.src) return;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  if (rtv) {
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rtv->GetDesc(&rd);
    rtv->GetResource(&w.dst);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (w.dst && SUCCEEDED(w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&td);
      t->Release();
      w.dstSub = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(rd.Texture2DArray.MipSlice, rd.Texture2DArray.FirstArraySlice, td.MipLevels)
                     : rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D ? rd.Texture2D.MipSlice : 0;
    }
  }
  if (srv) {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    srv->GetDesc(&sd);
    srv->GetResource(&w.src);
    srv->Release();
    ID3D11Texture2D* t = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (w.src && SUCCEEDED(w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&td);
      t->Release();
      w.srcSub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice,
                                            td.MipLevels)
                     : sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip : 0;
    }
  }
  w.vp = vp;
}
// R71: CopyToHMDPass end of view v: DCS's copy is in the stream; the submitted box goes to the dump's record.
void FgEnd(int v) {
  SwapSeen& w = g_fgSeen;
  cmask::FgNoteColour(v, w.dst, w.dstSub, w.vp, w.src, w.srcSub);
  if (w.src && (v == 0 || v == 1)) {  // the fallback of a later frame whose draw is not seen
    if (g_fgLastSrc[v] != w.src) {
      if (g_fgLastSrc[v]) g_fgLastSrc[v]->Release();
      g_fgLastSrc[v] = w.src;
      w.src->AddRef();
    }
    g_fgLastSrcSub[v] = w.srcSub;
    g_fgLastSrcFrame[v] = g_s.frame;
  }
  if (w.dst) w.dst->Release();
  if (w.src) w.src->Release();
  w = SwapSeen{};
}

void ProbeDisarm(bool& own) {
  if (own && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass) DisarmOm();
  own = false;
}

// From OnBoundaryInner, before its own work for the boundary (hmdOrd not yet advanced at a CopyToHMDPass end).
void ProbeBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  const int v = s.hmdOrd;
  static int geoDbg = 0;
  if (k == plod::kGBuffer && begin && cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) && geoDbg < 24) {
    ++geoDbg;
    Log("probe: GeoOnlyProbe: GBufferPass begin, HMD ordinal %d, last view %d, ctx %p", v, g_geoLastView,
        static_cast<void*>(s.ctx));
  }
  if (v < 0 || v > 3 || !s.ctx) return;
  if (k == plod::kGBuffer) {
    if (begin) {
      g_geoActive = false;
      if (cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) && (v == 2 || v == 3) && g_geoLastView != v) {
        g_geoActive = true;  // the view's first GBufferPass: the main pass (the decal pass follows)
        ++g_geoPasses;
      }
      g_geoLastView = v;
    } else {
      if (g_geoActive && g_geoPasses % 600 == 1)
        Log("probe: GeoOnlyProbe: %llu focus main G-buffer passes so far, %llu viewports set off target",
            static_cast<unsigned long long>(g_geoPasses), static_cast<unsigned long long>(g_geoVps));
      g_geoActive = false;
    }
    return;
  }
  if (k == plod::kHmd) {
    // R71: CockpitFgDump: views 0 / 1's submitted image (their CopyToHMDPass's first draw arms, its end copies).
    if (begin) {
      g_fgWant = -1;
      if ((v == 0 || v == 1) && g_fgView < 0 && !g_fgSeen.dst && !g_fgSeen.src && cmask::FgColourWanted()) {
        g_fgWant = v;
        if (!g_armTable) g_fgArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed) {
          g_fgView = v;
        } else {
          g_fgArmMiss++;
          ProbeDisarm(g_fgArmOwn);
        }
      }
    } else {
      g_fgView = -1;
      if (g_fgSeen.dst || g_fgSeen.src) {
        FgEnd(v);
      } else if (g_fgWant == v && (v == 0 || v == 1)) {
        g_fgDrawMiss++;
        if (g_fgLastSrc[v] && g_s.frame - g_fgLastSrcFrame[v] <= 2) {  // the same image target as in the last frame
          cmask::FgNoteColour(v, nullptr, 0, D3D11_VIEWPORT{}, g_fgLastSrc[v], g_fgLastSrcSub[v]);
          g_fgFallback++;
        }
        static int logged = 0;
        if (logged < 8) {
          ++logged;
          Log("cockpit mask: frame-generation dump: view %d CopyToHMDPass without a seen draw (draw arm %s); colour %s",
              v, g_fgArmMiss.load() ? "refused at least once" : "held", g_fgLastSrc[v] ? "from its copy source" : "missing");
        }
      }
      g_fgWant = -1;
      ProbeDisarm(g_fgArmOwn);
      if (!cmask::FgColourWanted())
        for (int i = 0; i < 2; ++i)
          if (g_fgLastSrc[i]) {
            g_fgLastSrc[i]->Release();
            g_fgLastSrc[i] = nullptr;
          }
    }
    if (begin) {
      if (v == 0) {
        if (g_spFramesLeft <= 0) {
          const int r = cgrade::g_swapProbeReq.exchange(0);
          if (r > 0) g_spFramesLeft = std::min(r, 30);
        }
        g_spThisFrame = g_spFramesLeft > 0;
        if (g_spThisFrame) --g_spFramesLeft;
      }
      if (g_spThisFrame && g_spView < 0) {
        if (!g_armTable) g_spArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed)
          g_spView = v;
        else
          ProbeDisarm(g_spArmOwn);
      }
    } else {
      g_spView = -1;
      if (g_spSeen.dst || g_spSeen.src) SwapProbeEnd(v);
      ProbeDisarm(g_spArmOwn);
      if (v == 3) g_geoLastView = -1;
    }
    return;
  }
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_tpView = -1;
    ProbeDisarm(g_tpArmOwn);
    return;
  }
  if (v == 0) {
    if (g_tpFramesLeft <= 0) {
      const int r = cgrade::g_toneProbeReq.exchange(0);
      if (r > 0) {
        g_tpFramesLeft = std::min(r, 600);
        ++g_tpSession;
        for (int i = 0; i < 4; ++i) g_tpHdrDone[i] = g_tpCbDone[i] = false;
        std::wstring base;
        {
          std::lock_guard<std::mutex> lock(ckipd::g_dumpDirMutex);
          base = ckipd::g_dumpBase;
        }
        const size_t at = base.rfind(L"cockpit_frames\\");
        g_tpDir.clear();
        if (at != std::wstring::npos) {
          SYSTEMTIME st;
          GetLocalTime(&st);
          wchar_t sub[48];
          swprintf_s(sub, L"tone_probe\\%04u%02u%02u_%02u%02u%02u\\", st.wYear, st.wMonth, st.wDay, st.wHour,
                     st.wMinute, st.wSecond);
          g_tpRoot = base.substr(0, at) + L"tone_probe\\";
          g_tpDir = base.substr(0, at) + sub;  // R91: made by the config thread with the session's first file
        }
        Log("tone probe: session %d, %d frames, views mask 0x%x, HDR files %d (%ls)", g_tpSession, g_tpFramesLeft,
            cgrade::g_toneProbeViews.load(), cgrade::g_toneProbeHdr.load(), g_tpDir.c_str());
      }
    }
    g_tpThisFrame = g_tpFramesLeft > 0;
    if (g_tpThisFrame) --g_tpFramesLeft;
  }
  if (g_tpThisFrame && (cgrade::g_toneProbeViews.load() & (1 << v)) && g_tpView < 0) {
    if (!g_armTable) g_tpArmOwn = ArmOm(true);
    ArmDraws();
    if (g_drawArmed)
      g_tpView = v;
    else
      ProbeDisarm(g_tpArmOwn);
  }
}
bool ProbesWanted() {
  return g_tpFramesLeft > 0 || g_tpView >= 0 || g_tpArmOwn || g_spFramesLeft > 0 || g_spView >= 0 || g_spArmOwn ||
         g_spSeen.dst || g_spSeen.src || g_geoActive || g_geoLastView >= 0 ||
         g_fgView >= 0 || g_fgArmOwn || g_fgSeen.dst || g_fgSeen.src || cmask::FgColourWanted() ||  // R71
         g_fgLastSrc[0] || g_fgLastSrc[1] ||
         cgrade::g_toneProbeReq.load(std::memory_order_relaxed) > 0 ||
         cgrade::g_swapProbeReq.load(std::memory_order_relaxed) > 0 ||
         cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) != 0;
}

// ---------------------------------------------------------------------------
// R42 colour modes ([Color] Mode / Timing; color_pass.h). The draw entries are armed in each HMD view's
// ToneMappingPass (its first draw: DCS's tone map, pixel shader swapped for ours by cpass::ToneDrawPre, put back by
// cpass::ToneDrawPost right after) and, while the views' image sizes are learnt, in their CopyToHMDPass (PS SRV 0 =
// the view's LDR image). Nothing is armed while both keys are 0. A fault in our part turns the colour modes off
// (cpass::g_fault), not fixation depth.
// ---------------------------------------------------------------------------
int g_cpView = -1;         // ToneMappingPass of this HMD view is open with our draw arm: its first draw is the tone map
bool g_cpArmOwn = false;
int g_cpDrawView = -1;     // the draw in flight is that view's tone map (ToneDrawPre ran)
int g_cpAct = 0;
int g_cpLearnView = -1;    // CopyToHMDPass of this view: its first draw's PS SRV 0 is the view's image
bool g_cpLearnArmOwn = false;
bool g_cpTpAdded = false;  // R47: the state-call toggle points were added to the arm for this ToneMappingPass
bool g_cpToned = false;    // the open view's own tone map has run (ColorBoundary)
uint64_t g_cpArmFail = 0;  // arms refused (another module's context hooks hold the table)
// r2-nodlss5: this ToneMappingPass's draw arm was another feature's, held already (ArmDraws took nothing); how often.
bool g_cpInherited = false;
std::atomic<uint64_t> g_cpInheritedN{0};
// r2-nodlss5: who held DCS's draw entries at the end of a ToneMappingPass whose tone map went past our hook (the first
// few in a session): proves on the next flight whether d3d11 (and which state) or another module took them.
int g_cpBypassLogs = 0;
void LogBypassOwners(int v) {
  if (g_cpBypassLogs >= 3 || !g_s.ctx) return;
  ++g_cpBypassLogs;
  void** vt = *reinterpret_cast<void***>(g_s.ctx);
  if (g_dSlot[0] < 0)
    for (int k = 0; k < fdexport::kDkCount; ++k) g_dSlot[k] = DcsQv_ContextSlot(fdexport::kDrawNames[k]);
  std::string b;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    char d[MAX_PATH + 48];
    void* cur = g_dSlot[k] >= 0 ? vt[g_dSlot[k]] : nullptr;
    d3ds::DescribeAddress(cur, d, sizeof(d));
    b += k ? ", " : "";
    b += fdexport::kDrawNames[k];
    b += " ";
    b += cur == DrawHookOf(k) ? "ours" : d;
  }
  static const int ps = DcsQv_ContextSlot("PSSetShaderResources");
  char p[MAX_PATH + 48];
  d3ds::DescribeAddress(ps >= 0 ? vt[ps] : nullptr, p, sizeof(p));
  Log("colour: tone map of view %d went past the hook (%s arm); at the pass end the draw entries were: %s; "
      "PSSetShaderResources %s; table re-validated at arms so far %llu",
      v, g_cpInherited ? "another feature's" : "its own", b.c_str(), p,
      static_cast<unsigned long long>(g_tblRevalidated.load()));
}

// ---------------------------------------------------------------------------
// R94: [Perception] SymbologyTrace (sym_trace.h; dev, measure only). In each HMD view's ToneMappingPass of a learn or
// traced frame the draw entries are armed (as the R41 tone probe does: its own arm when none is held, else nested);
// the first draw learns the tone map's PS SRV0 / RTV 0 and, in a traced frame, copies the source. Nothing runs while
// no session is active (one bool test per boundary).
// ---------------------------------------------------------------------------
int g_stTmView = -1;     // ToneMappingPass of this HMD view is open with the draw arm: its first draw is traced
bool g_stArmOwn = false;
void SymTraceDisarm() {
  if (g_stArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn)
    DisarmOm();
  g_stArmOwn = false;
}
void SymTraceBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  symtr::OnBoundary(pass, begin, k);
  if (k == plod::kGBuffer && begin && (g_stTmView >= 0 || g_stArmOwn)) {  // a ToneMappingPass whose end did not come
    g_stTmView = -1;
    SymTraceDisarm();
    return;
  }
  if (k != plod::kOther) return;
  const int v = s.hmdOrd;
  if (v < 0 || v > 3 || !s.ctx) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_stTmView = -1;
    SymTraceDisarm();
    return;
  }
  if (!symtr::g_learn || g_stTmView >= 0) return;
  if (!g_armTable) g_stArmOwn = ArmOm(true);
  ArmDraws();
  if (g_drawArmed)
    g_stTmView = v;
  else
    SymTraceDisarm();
}
// The tone map's first draw of view g_stTmView (DrawPre, before the colour pass's pixel shader swap).
void SymTraceToneDraw(const D3D11_VIEWPORT& vp) {
  const int v = g_stTmView;
  g_stTmView = -1;
  symtr::ToneDraw(v, g_s.ctx, vp);
  if (symtr::g_on.load(std::memory_order_relaxed) && symtr::g_tone && g_tpView < 0) {  // the R41 tone probe's lines
    Log("symtrace: frame %llu view %d tone probe:", static_cast<unsigned long long>(symtr::g_frameNo), v);
    g_tpView = v;
    ToneProbeDraw(vp);
  }
}
// fg-ghosting 2026-11-30: [Perception] SymbologyTraceEffects=K (dev, measure only, default 0). In each traced frame
// of a SymbologyTrace session, one HMD view's passes (the lowest bit of SymbologyTraceViews) from its first pass after GBufferLightingPass up to its
// ToneMappingPass have their draw entries armed; every draw is logged (pass, kind, counts, VS / PS objects, blend RT0,
// depth write, targets), and at each change of draw class (VS, PS, render target) the previous class's target is copied
// after it and the new class's target before it (fxNNNN_post / fxNNNN_pre), at most K copies a frame: the difference of a
// class's pre and post copies is what that class drew. To find the draws of lights, flames, vapour and smoke by what
// they draw, then recognise them by their state. Nothing DCS draws changes.
bool g_etrPass = false;       // a traced effects pass of the traced view (g_etrView) is open with the draw arm
bool g_etrArmOwn = false;
bool g_etrAfterLight = false; // the traced view is past GBufferLightingPass
bool g_etrStop = false;       // the traced view reached ToneMappingPass
int g_etrCopies = 0, g_etrSeq = 0, g_etrDraws = 0;
char g_etrPassName[48] = {};
const void* g_etrKeyVs = nullptr;
const void* g_etrKeyPs = nullptr;
ID3D11Resource* g_etrKeyRes = nullptr;  // AddRef'd while a class is open
UINT g_etrKeySub = 0;
uint64_t g_etrFrame = ~0ull;
int g_etrView = 0;  // the traced HMD view: the lowest bit of SymbologyTraceViews (4 = view 2, the left focus view)
void EffectsTraceDisarm() {
  if (g_etrArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_mkArmOwn)
    DisarmOm();
  g_etrArmOwn = false;
}
// The open class's target copied after its draws (it ends here).
void EffectsTraceCloseClass() {
  if (!g_etrKeyRes) return;
  if (g_etrCopies < symtrcfg::g_fx.load(std::memory_order_relaxed)) {
    char tag[32];
    snprintf(tag, sizeof(tag), "fx%04d_post", g_etrSeq);
    if (symtr::Capture(g_etrView, tag, g_etrKeyRes, g_etrKeySub)) ++g_etrCopies;
  }
  g_etrKeyRes->Release();
  g_etrKeyRes = nullptr;
}
void EffectsTraceBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  if (s.frame != g_etrFrame) {  // a new frame: the window starts over
    g_etrFrame = s.frame;
    g_etrAfterLight = g_etrStop = false;
    g_etrCopies = 0;
    const int vm = symtr::g_views;
    g_etrView = (vm & 1) ? 0 : (vm & 2) ? 1 : (vm & 4) ? 2 : (vm & 8) ? 3 : 0;
  }
  if (s.hmdOrd != g_etrView || !s.ctx) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (!begin) {
    if (strcmp(n, "GBufferLightingPass") == 0) g_etrAfterLight = true;
    if (g_etrPass) {
      EffectsTraceCloseClass();
      symtr::Line("X E %s draws %d", g_etrPassName, g_etrDraws);
      g_etrPass = false;
      EffectsTraceDisarm();
    }
    return;
  }
  if (strcmp(n, "ToneMappingPass") == 0) g_etrStop = true;
  if (!g_etrAfterLight || g_etrStop || g_etrPass || k != plod::kOther) return;
  if (!g_armTable) g_etrArmOwn = ArmOm(true);
  ArmDraws();
  if (!g_drawArmed) {
    EffectsTraceDisarm();
    return;
  }
  g_etrPass = true;
  g_etrDraws = 0;
  g_etrKeyVs = g_etrKeyPs = nullptr;
  strncpy_s(g_etrPassName, n, _TRUNCATE);
  symtr::Line("X B %s", n);
}
// A draw in a traced effects pass of the traced view (DrawPre).
void EffectsTraceDraw(int kind, UINT count, UINT inst, ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  c->PSGetShader(&ps, nullptr, nullptr);
  ID3D11Resource* res = nullptr;
  UINT sub = 0;
  if (rtv) symtr::RtvSub(rtv, &res, &sub);  // res AddRef'd (or null)
  ++g_etrDraws;
  const bool change = vs != g_etrKeyVs || ps != g_etrKeyPs || res != g_etrKeyRes;
  if (change) {
    EffectsTraceCloseClass();
    ++g_etrSeq;
    g_etrKeyVs = vs, g_etrKeyPs = ps;
    g_etrKeyRes = res, g_etrKeySub = sub;
    if (res) res->AddRef();
    if (res && g_etrCopies < symtrcfg::g_fx.load(std::memory_order_relaxed)) {
      char tag[32];
      snprintf(tag, sizeof(tag), "fx%04d_pre", g_etrSeq);
      if (symtr::Capture(g_etrView, tag, res, sub)) ++g_etrCopies;
    }
    // The class's state at its first draw: blend RT0, depth-stencil (depth write), DSV, all render targets.
    ID3D11BlendState* bs = nullptr;
    float bf[4] = {};
    UINT bm = 0;
    c->OMGetBlendState(&bs, bf, &bm);
    D3D11_BLEND_DESC bd{};
    if (bs) bs->GetDesc(&bd), bs->Release();
    ID3D11DepthStencilState* ds = nullptr;
    UINT sref = 0;
    c->OMGetDepthStencilState(&ds, &sref);
    D3D11_DEPTH_STENCIL_DESC dd{};
    if (ds) ds->GetDesc(&dd), ds->Release();
    ID3D11RenderTargetView* rtvs[8] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(8, rtvs, &dsv);
    int nrt = 0;
    std::string rts;
    for (auto*& r : rtvs)
      if (r) {
        ID3D11Resource* rr = nullptr;
        UINT rs = 0;
        if (symtr::RtvSub(r, &rr, &rs)) rts += " [" + symtr::Describe(rr, rs) + "]";
        if (rr) rr->Release();
        r->Release();
        ++nrt;
      }
    if (dsv) dsv->Release();
    ID3D11ShaderResourceView* srvs[16] = {};
    c->PSGetShaderResources(0, 16, srvs);
    std::string t0 = "none", tall;
    for (int i = 0; i < 16; ++i) {
      if (!srvs[i]) continue;
      ID3D11Resource* sr = nullptr;
      UINT ss = 0;
      D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
      srvs[i]->GetDesc(&sd);
      std::string d = symtr::SrvSub(srvs[i], &sr, &ss) ? symtr::Describe(sr, ss) : std::string("dim ") + std::to_string(sd.ViewDimension);
      if (i == 0) t0 = d;
      // the slot's view format (a depth read is a typeless depth resource viewed as R24X8 / R32 / R32X8X24)
      char b[48];
      snprintf(b, sizeof(b), " t%d:vf%d:", i, static_cast<int>(sd.Format));
      tall += b + (d.find("fmt") != std::string::npos ? d.substr(d.find("fmt") + 4, d.find(" (") - d.find("fmt") - 4) : d);
      if (sr) sr->Release();
      srvs[i]->Release();
    }
    const D3D11_RENDER_TARGET_BLEND_DESC& b = bd.RenderTarget[0];
    symtr::Line("X C %04d %s vs %p ps %p blend %d src %d dst %d op %d write 0x%x depth %d write %d func %d stencil %d dsv %d "
                "vp %.0fx%.0f rts %d%s t0 %s |%s",
                g_etrSeq, g_etrPassName, static_cast<void*>(vs), static_cast<void*>(ps), b.BlendEnable, b.SrcBlend, b.DestBlend,
                b.BlendOp, b.RenderTargetWriteMask, dd.DepthEnable, dd.DepthWriteMask, dd.DepthFunc, dd.StencilEnable,
                dsv ? 1 : 0, vp.Width, vp.Height, nrt, rts.c_str(), t0.c_str(), tall.c_str());
  }
  symtr::Line("X D %04d %d %u %u", g_etrSeq, kind, count, inst);
  if (res) res->Release();
  if (vs) vs->Release();
  if (ps) ps->Release();
}
