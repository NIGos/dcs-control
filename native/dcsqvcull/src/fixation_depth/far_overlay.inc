// Far depth's overlay mask and pre-overlay colour (LDR and HDR), its trace
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// Called while an overlay-class pass runs: `rtv` was bound by DCS in that pass
// and `vp` is the first viewport set after it. When it is the colour target of
// a focus view whose depth is waiting this frame, its viewport box is copied
// now (the viewport point), or, in a watched OverlayLDRPass decided "after the
// composite", after the scene composite draw (5b).
void FarPreOverlay(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed) || !rtv || !s.ctx || !s.dev) return;
  ID3D11Resource* res = nullptr;
  rtv->GetResource(&res);
  if (!res) return;
  res->Release();  // identity: DCS keeps it bound
  int view = -1;
  for (int v = 2; v <= 3 && view < 0; ++v) {
    const fdexport::PendingPush& p = fdexport::g_pend[v - 2];
    if (p.on && !p.copied && !fdexport::ViewHdr(v) &&
        (res == fdexport::g_target[v - 2] || (g_overlayLdr && s.hmdOrd == v)))
      view = v;
  }
  if (view < 0) return;
  fdexport::g_pend[view - 2].copied = true;  // the first overlay-class bind of this view's target: copied now or never
  const int mode = fdexport::g_preMode[view - 2];
  if (g_overlayLdr && g_cmp.view == view && g_drawArmed && mode != fdexport::kPreAtViewport) {
    g_cmp.pending = true;
    g_cmp.res = res;
    g_cmp.vp = vp;
    g_cmp.learning = mode == fdexport::kPreLearn;
    if (!g_cmp.learning) return;  // copied after the scene composite draw
  }
  FarPreCopy(view, rtv, res, vp, 0);
}

// 5f. MaskMain on DCS's device: compiled once (d3dcompiler_47 from System32, as CompileShaders), created per device.
// False (logged once) when it cannot be: the HDR pair is pushed as before.
struct OverlayMaskCs {
  std::vector<uint8_t> blob;
  bool compileFailed = false;
  ID3D11Device* dev = nullptr;  // identity
  ID3D11ComputeShader* cs = nullptr;
  ID3D11Buffer* cb = nullptr;
  bool createFailed = false;
  bool logged = false;
};
OverlayMaskCs g_omc;
void ReleaseOverlayMaskCs() {
  if (g_omc.cs) g_omc.cs->Release();
  if (g_omc.cb) g_omc.cb->Release();
  g_omc.cs = nullptr;
  g_omc.cb = nullptr;
  g_omc.dev = nullptr;
  g_omc.createFailed = false;
}
bool OverlayMaskReady(ID3D11Device* dev) {
  if (!dev) return false;
  if (g_omc.dev == dev) return g_omc.cs && g_omc.cb;
  ReleaseOverlayMaskCs();
  g_omc.dev = dev;
  std::string why;
  if (g_omc.blob.empty() && !g_omc.compileFailed) {
    wchar_t sys[MAX_PATH];
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    HMODULE m = n && n < MAX_PATH ? LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()) : nullptr;
    auto compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    if (!compile) {
      why = "d3dcompiler_47.dll / D3DCompile not available";
    } else if (FAILED(compile(fdmask::kMaskHlsl, sizeof(fdmask::kMaskHlsl) - 1, "far_depth_mask", nullptr, nullptr,
                              "MaskMain", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)) ||
               !code) {
      why = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                : std::string("D3DCompile failed");
    } else {
      const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
      g_omc.blob.assign(b, b + code->GetBufferSize());
    }
    if (code) code->Release();
    if (err) err->Release();
    if (g_omc.blob.empty()) g_omc.compileFailed = true;
  }
  if (!g_omc.blob.empty()) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(fdmask::MaskConstants);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(dev->CreateComputeShader(g_omc.blob.data(), g_omc.blob.size(), nullptr, &g_omc.cs)) || !g_omc.cs ||
        FAILED(dev->CreateBuffer(&bd, nullptr, &g_omc.cb)) || !g_omc.cb) {
      if (g_omc.cs) g_omc.cs->Release();
      if (g_omc.cb) g_omc.cb->Release();
      g_omc.cs = nullptr;
      g_omc.cb = nullptr;
      why = "CreateComputeShader / CreateBuffer failed";
    }
  } else if (why.empty()) {
    why = "not compiled (earlier failure)";
  }
  const bool ok = g_omc.cs && g_omc.cb;
  if (!ok) g_omc.createFailed = true;
  if (!g_omc.logged) {
    g_omc.logged = true;
    if (ok)
      Log("far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes a %s R8 mask instead of the "
          "HDR pair; the pair lives in a scratch shared by both eyes%s",
          "2w x h", fdexport::g_maskInPlace.load() ? " (pre copy only: the post is read in place, FarDepthMaskPostInPlace=1)" : "");
    else
      Log("far depth: overlay mask unavailable (%s): the HDR pair is pushed as before (logged once)", why.c_str());
  }
  return ok;
}

// 5f. MaskMain from the scratch pair `pair` (pre at (0, 0), post at (w, 0), SRV format viewFmt) into the right half
// of `mask` (R8_UNORM, 2w x h). Every CS binding it touches is saved before and put back after (SaveState covers
// t0-t1, u0, b0-b1 and the shader). False when a view cannot be made.
bool RunOverlayMask(ID3D11Texture2D* pair, DXGI_FORMAT viewFmt, ID3D11Texture2D* mask, UINT w, UINT h) {
  State& s = g_s;
  if (!OverlayMaskReady(s.dev) || !pair || !mask || !w || !h) return false;
  auto* srv = static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, pair, viewFmt, false));
  auto* uav = static_cast<ID3D11UnorderedAccessView*>(fdexport::MaskViewFor(s.dev, mask, DXGI_FORMAT_R8_UNORM, true));
  if (!srv || !uav) return false;
  ID3D11DeviceContext* c = s.ctx;
  const fdmask::MaskConstants k = fdmask::MakeMaskConstants(w, h, w, 0, true, fdmask::kSrgbThreshold);
  c->UpdateSubresource(g_omc.cb, 0, nullptr, &k, 0, 0);
  Saved sv;
  SaveState(c, s.ctx1, sv);
  ID3D11Buffer* cbs[2] = {g_omc.cb, nullptr};
  c->CSSetConstantBuffers(0, 2, cbs);
  c->CSSetShader(g_omc.cs, nullptr, 0);
  ID3D11ShaderResourceView* srvs[2] = {srv, srv};
  c->CSSetShaderResources(0, 2, srvs);
  const UINT keep = static_cast<UINT>(-1);
  c->CSSetUnorderedAccessViews(0, 1, &uav, &keep);
  c->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);
  RestoreState(c, s.ctx1, sv);
  return true;
}

// 5g. MaskMain with the pre copy in `pre` (w x h at (0, 0)) and the post read in place: DCS's HDR source p.postSrc,
// subresource p.postSub, box p.postBox, through an SRV in viewFmt (ToneMappingPass's own). When D3D11 refuses that
// SRV (the source still bound as an output: the bound slot reads back null) or it cannot be made, the post box is
// copied into the post scratch and read at (0, 0), as the copy path. Same bindings saved and restored as
// RunOverlayMask. inPlace: the source was read in place.
bool RunOverlayMaskInPlace(const fdexport::PendingPush& p, ID3D11Texture2D* pre, ID3D11Texture2D* mask, UINT w,
                           UINT h, bool& inPlace) {
  State& s = g_s;
  inPlace = false;
  if (!OverlayMaskReady(s.dev) || !pre || !mask || !p.postSrc || !w || !h) return false;
  const DXGI_FORMAT viewFmt = p.maskViewFmt;
  auto* srvPre = static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, pre, viewFmt, false));
  auto* uav = static_cast<ID3D11UnorderedAccessView*>(fdexport::MaskViewFor(s.dev, mask, DXGI_FORMAT_R8_UNORM, true));
  if (!srvPre || !uav) return false;
  ID3D11Texture2D* src = nullptr;  // identity only below (p.postSrc holds the reference)
  if (SUCCEEDED(p.postSrc->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&src))) && src)
    src->Release();
  auto* srvSrc =
      src ? static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, src, viewFmt, false, p.postSub))
          : nullptr;
  ID3D11DeviceContext* c = s.ctx;
  Saved sv;
  SaveState(c, s.ctx1, sv);
  ID3D11Buffer* cbs[2] = {g_omc.cb, nullptr};
  c->CSSetConstantBuffers(0, 2, cbs);
  c->CSSetShader(g_omc.cs, nullptr, 0);
  ID3D11ShaderResourceView* srvs[2] = {srvPre, srvSrc};
  c->CSSetShaderResources(0, 2, srvs);
  if (srvSrc) {
    ID3D11ShaderResourceView* got = nullptr;
    c->CSGetShaderResources(1, 1, &got);
    inPlace = got == srvSrc;
    if (got) got->Release();
  }
  bool ok = true;
  if (!inPlace) {
    fdexport::g_maskPostBound++;
    D3D11_TEXTURE2D_DESC pd{};
    pre->GetDesc(&pd);
    ID3D11Texture2D* post = fdexport::TakePostScratch(s.dev, pd.Format, w, h);
    auto* srvPost =
        post ? static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, post, viewFmt, false)) : nullptr;
    if (srvPost) {
      c->CopySubresourceRegion(post, 0, 0, 0, 0, p.postSrc, p.postSub, &p.postBox);
      c->CSSetShaderResources(1, 1, &srvPost);
    } else {
      ok = false;
    }
  }
  if (ok) {
    const fdmask::MaskConstants k = fdmask::MakeMaskConstants(w, h, inPlace ? p.postBox.left : 0,
                                                              inPlace ? p.postBox.top : 0, true, fdmask::kSrgbThreshold);
    c->UpdateSubresource(g_omc.cb, 0, nullptr, &k, 0, 0);
    const UINT keep = static_cast<UINT>(-1);
    c->CSSetUnorderedAccessViews(0, 1, &uav, &keep);
    c->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  }
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);
  RestoreState(c, s.ctx1, sv);
  if (ok && inPlace) fdexport::g_maskInPlaceRuns++;
  return ok;
}

// 5c. At view `view`'s CopyToHMDPass begin: the post-overlay copy of the
// pre-overlay box to (w, 0) of the same texture, then the push.
void FarPostOverlay(int view) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!p.on || !p.postSrc || !p.postDst || !(p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY) || !s.ctx ||
      fdexport::g_stopping.load(std::memory_order_relaxed))
    return;
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  const UINT w = p.postBox.right - p.postBox.left;
  bool masked = true;
  if (p.maskDst && p.maskInPlace) {
    // 5g: the pre copy in the scratch, the post read in place (or copied when the source is still an output).
    bool inPlace = false;
    masked = RunOverlayMaskInPlace(p, p.postDst, p.maskDst, w, p.postBox.bottom - p.postBox.top, inPlace);
    if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
    p.scratch = -1;
  } else {
    c->CopySubresourceRegion(p.postDst, 0, w, 0, 0, p.postSrc, p.postSub, &p.postBox);
    zerotiles::NoteHdr(view - 2, p.postDst, w, p.postSrc, p.postSub, p.postBox);  // GPU map plan line "hdr" only
    if (p.maskDst) {
      // 5f: the overlay mask from the scratch pair into the view's ring texture; the scratch is free again after it.
      masked = RunOverlayMask(p.postDst, p.maskViewFmt, p.maskDst, w, p.postBox.bottom - p.postBox.top);
      if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
      p.scratch = -1;
    }
  }
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (!masked) {  // no mask: no coverage this frame (as a pre copy that could not be made)
    p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
    fdexport::g_maskFails++;
    return;
  }
  if (p.maskDst) fdexport::g_maskRuns++;
  p.d.flags |= DCSVR_DEPTH_PRE_POST_OVERLAY;
  fdexport::g_postCopies++;
}

// 5d. ToneMappingPass's first draw (view g_hdrLearnView): its PS SRV 0 is
// the HDR source. A change voids this frame's HDR colour of the view.
void HdrLearnDraw(const D3D11_VIEWPORT& vp, UINT nvp) {
  State& s = g_s;
  const int view = g_hdrLearnView;
  g_hdrLearnView = -1;
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  ID3D11Resource* res = nullptr;
  if (srv) srv->GetResource(&res);
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  if (srv) srv->GetDesc(&sd);
  ID3D11Texture2D* t = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
    t->GetDesc(&td);
    t->Release();
  }
  UINT sub = ~0u;
  if (t && td.SampleDesc.Count == 1) {
    if (sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
      sub = D3D11CalcSubresource(sd.Texture2D.MostDetailedMip, 0, td.MipLevels);
    else if (sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
      sub = D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice, td.MipLevels);
  }
  HdrSrc& h = g_hdr[view - 2];
  const bool same = res && h.res == res && h.sub == sub && sub != ~0u;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!same) {
    // This frame's HDR copies (if any) came from another resource: voided.
    if (fdexport::ViewHdr(view) && (p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY)) {
      p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
      fdexport::g_hdrMismatch++;
    }
    HdrSourceViewsRelease(h.res);  // 5g
    if (h.res) h.res->Release();
    h = HdrSrc{};
    if (res && sub != ~0u) {
      h.res = res;
      res->AddRef();
      h.sub = sub;
      h.texFmt = td.Format;
      h.viewFmt = sd.Format != DXGI_FORMAT_UNKNOWN ? sd.Format : td.Format;
      const UINT mip = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip
                                                                         : sd.Texture2DArray.MostDetailedMip;
      h.texW = std::max(1u, td.Width >> mip);
      h.texH = std::max(1u, td.Height >> mip);
      fdexport::g_hdrLearns++;
    }
  }
  if (h.res) h.vp = nvp ? vp : D3D11_VIEWPORT{0, 0, static_cast<float>(h.texW), static_cast<float>(h.texH), 0, 1};
  if (h.res && (!g_hdrLogged[view - 2] || !same)) {
    g_hdrLogged[view - 2] = true;
    int& n = g_hdrLogN[view - 2];  // R91 (M3)
    if (n < kHdrSrcLogMax) {
      ++n;
      Log("far depth: HDR source of HMD view %d (ToneMappingPass PS SRV0): res %p %ux%u format %u (SRV format %u), "
          "subresource %u, draw viewport %.1f,%.1f %.1fx%.1f%s",
          view, static_cast<void*>(h.res), h.texW, h.texH, static_cast<unsigned>(h.texFmt),
          static_cast<unsigned>(h.viewFmt), h.sub, h.vp.TopLeftX, h.vp.TopLeftY, h.vp.Width, h.vp.Height,
          n == kHdrSrcLogMax ? "; further changes of this view are counted (HDR source learns), not logged" : "");
    }
  }
  if (g_trOpen && g_trView == view) {
    char l[260];
    snprintf(l, sizeof(l), "frame %llu view %d ToneMappingPass PS SRV0: res %p %ux%u format %u (SRV format %u)%s",
             static_cast<unsigned long long>(s.frame), view, static_cast<void*>(res), td.Width, td.Height,
             static_cast<unsigned>(td.Format), static_cast<unsigned>(sd.Format), same ? "" : " (new)");
    fdexport::TraceLine(l);
  }
  if (res) res->Release();
  if (srv) srv->Release();
  if (!g_trOpen && g_cmp.view < 2) DisarmDraws();
}

// 5d. Pre: the HDR source's box of view `view` into (0, 0) of its 2w texture
// (DLSSPass end, or the fallback pass begin).
void FarHdrPre(int view) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed) || !p.on || p.copied || !s.ctx ||
      !s.dev)
    return;
  const HdrSrc& h = g_hdr[view - 2];
  if (!h.res) {
    fdexport::g_hdrNoSource++;
    return;
  }
  p.copied = true;
  if (!fdexport::HdrFloatFormat(h.viewFmt)) {  // 5e: not an HDR buffer; no colour (the fallback follows)
    fdexport::g_hdrBadFormat++;
    return;
  }
  D3D11_BOX box{};
  if (!fdexport::PreBox(h.vp, h.texW, h.texH, box) &&
      !fdexport::PreBox(D3D11_VIEWPORT{0, 0, static_cast<float>(h.texW), static_cast<float>(h.texH), 0, 1}, h.texW,
                        h.texH, box)) {
    fdexport::g_preNoViewport++;
    return;
  }
  const UINT bw = box.right - box.left, bh = box.bottom - box.top;
  if (2 * bw > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
    fdexport::g_postSkipWide++;
    return;
  }
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  const DXGI_FORMAT dstFmt = fdexport::TypelessOf(h.texFmt);
  // 5f: with the overlay mask the pair goes into a shared scratch and the ring holds the R8 mask the push names.
  const bool mask = fdexport::g_maskOn.load(std::memory_order_relaxed) &&
                    fdexport::g_postOn.load(std::memory_order_relaxed) && OverlayMaskReady(s.dev);
  if (!mask) {  // the mask was turned off: the free scratch pairs go, and every cached mask view (5g: DCS's source too)
    fdexport::ReleaseScratch();
    fdexport::ReleaseMaskViews();
  }
  if (fdexport::g_maskOn.load(std::memory_order_relaxed) && !mask) fdexport::g_maskNoCs++;
  ID3D11Texture2D* pre = nullptr;
  ID3D11Texture2D* scratch = nullptr;
  int scratchIndex = -1;
  // 5g: the post read in place needs a scratch for the pre copy only.
  const bool inPlace = mask && fdexport::g_maskInPlace.load(std::memory_order_relaxed);
  if (mask) {
    pre = fdexport::EnsurePreTex(s.dev, view, slot, DXGI_FORMAT_R8_UNORM, 2 * bw, bh, slots, true);
    if (pre) {
      scratch = fdexport::TakeScratch(s.dev, view, dstFmt, inPlace ? bw : 2 * bw, bh, scratchIndex);
      if (!scratch) {  // both held, or the texture refused: its own count, not the format's (REVIEW_R5 #8)
        fdexport::g_scratchFails++;
        return;
      }
    }
  } else {
    pre = fdexport::EnsurePreTex(s.dev, view, slot, dstFmt, 2 * bw, bh, slots);  // R91
  }
  if (!pre) {
    if (!fdexport::g_deferredNow) fdexport::g_preSkipFormat++;  // 0.7 fardepth: as FarCapture
    return;
  }
  ID3D11Texture2D* pairTex = mask ? scratch : pre;
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  c->CopySubresourceRegion(pairTex, 0, 0, 0, 0, h.res, h.sub, &box);
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  fdexport::g_hdrPre++;
  fdexport::g_preCopies++;
  p.d.preOverlay = pre;
  p.d.preOverlayFormat = static_cast<uint32_t>(mask ? DXGI_FORMAT_R8_UNORM : h.viewFmt);
  p.d.preOverlaySize = bw | (bh << 16);
  p.d.flags |= DCSVR_DEPTH_HAS_PRE_OVERLAY;
  p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_PRE_POST_OVERLAY);
  if (p.postSrc) p.postSrc->Release();
  p.postSrc = h.res;
  h.res->AddRef();
  p.postSub = h.sub;
  p.postBox = box;
  p.postDst = pairTex;
  if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
  p.scratch = scratchIndex;
  p.maskDst = mask ? pre : nullptr;
  p.maskViewFmt = h.viewFmt;
  p.maskInPlace = inPlace;
  if (!fdexport::g_preLogged[view - 2]) {
    fdexport::g_preLogged[view - 2] = true;
    Log("far depth: HDR coverage of HMD view %d: pre at the %s, post at the ToneMappingPass begin: source %ux%u "
        "format %u (SRV format %u) -> box %u,%u %ux%u copied as format %u into %ux%u",
        view, g_dlssSeen[view - 2] ? "DLSSPass end" : "first pass after it (no DLSSPass)", h.texW, h.texH,
        static_cast<unsigned>(h.texFmt), static_cast<unsigned>(h.viewFmt), box.left, box.top, bw, bh,
        static_cast<unsigned>(dstFmt), 2 * bw, bh);
  }
}

// 5d. The HDR-interval pass boundaries of the focus view being rendered.
void HdrBoundary(void* pass, bool begin) {
  State& s = g_s;
  const int v = s.hmdOrd;
  if ((v != 2 && v != 3) || !fdexport::Active()) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  const bool hdr = fdexport::ViewHdr(v);  // this view's copies follow 5d (not fallen back, 5e)
  fdexport::HdrWatch& hw = fdexport::g_hw[v - 2];
  if (!begin) {
    if (strcmp(n, "DLSSPass") == 0) {
      g_dlssSeen[v - 2] = true;
      hw.pre = true;
      if (hdr) FarHdrPre(v);
    } else if (strcmp(n, "ToneMappingPass") == 0 && (g_hdrLearnView >= 0 || g_hdrArmOwn)) {
      g_hdrLearnView = -1;
      if (g_hdrArmOwn && !g_trOpen && !g_overlayArm) DisarmOm();
      g_hdrArmOwn = false;
    }
    return;
  }
  const bool preClass = strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "HistogramPass") == 0;
  if (preClass) hw.pre = true;
  if (hdr && !g_dlssSeen[v - 2] && !fdexport::g_pend[v - 2].copied && preClass) {
    const uint64_t n0 = fdexport::g_hdrPre.load();
    FarHdrPre(v);
    if (fdexport::g_hdrPre.load() != n0) fdexport::g_hdrFallback++;
  }
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (hw.pre) hw.tone = true;
  // Post: the same box right before ToneMappingPass reads it.
  fdexport::PendingPush& p = fdexport::g_pend[v - 2];
  if (hdr && p.on && p.postSrc) {
    FarPostOverlay(v);
    if (p.d.flags & DCSVR_DEPTH_PRE_POST_OVERLAY) fdexport::g_hdrPost++;
    p.postSrc->Release();
    p.postSrc = nullptr;
  }
  // Learn / re-check the source at this pass's first draw (hdr mode, also
  // while fallen back so the source can return (5e), or the trace).
  if ((fdexport::HdrMode() && (fdexport::g_mask & (1u << v))) || g_trOpen) {
    if (!g_armTable) g_hdrArmOwn = ArmOm(true);  // (a forward cockpit pass's arm is never taken as ours)
    ArmDraws();
    if (g_drawArmed) g_hdrLearnView = v;
  }
}

// 5e. At the frame end (after fdexport::EndFrame: nothing waits to be
// pushed): each focus view that was wanted and rendered this frame had a
// usable HDR pair or not; a sustained miss switches it to the overlay-mode
// copies, a sustained pair back to hdr.
void HdrWatchFrame() {
  const bool eval = fdexport::Active() && fdexport::HdrMode() && fdexport::g_preOn.load(std::memory_order_relaxed);
  static const char* const kWhy[4] = {"no ToneMappingPass source learnt",
                                      "no DLSSPass / OverlayHDRPass / HistogramPass pre point",
                                      "no ToneMappingPass after the pre point", "source format not a float HDR format"};
  for (int v = 2; v <= 3; ++v) {
    fdexport::HdrWatch& w = fdexport::g_hw[v - 2];
    const bool counted = eval && w.rendered && (fdexport::g_mask & (1u << v));
    const bool pre = w.pre, tone = w.tone;
    w.rendered = w.pre = w.tone = false;
    if (!counted) continue;
    if (w.fb) fdexport::g_hdrOverlayFrames++;
    const HdrSrc& h = g_hdr[v - 2];
    const int why = !h.res ? 0 : !pre ? 1 : !tone ? 2 : !fdexport::HdrFloatFormat(h.viewFmt) ? 3 : -1;
    if (why >= 0) {
      fdexport::g_hdrNoPair[why]++;
      w.ok = 0;
      if (w.fb || ++w.miss < fdexport::kHdrMissFallback) continue;
      w.fb = true;
      w.miss = 0;
      fdexport::ReleasePreView(v);
      fdexport::g_preLogged[v - 2] = false;
      fdexport::g_hdrToOverlay++;
      if (!w.fbLogged) {
        w.fbLogged = true;
        Log("far depth: HMD view %d: no usable HDR pair for %d frames (%s, format %u): overlay-mode coverage copies "
            "for this view until the HDR source returns",
            v, fdexport::kHdrMissFallback, kWhy[why], static_cast<unsigned>(h.viewFmt));
      }
    } else {
      w.miss = 0;
      if (!w.fb || ++w.ok < fdexport::kHdrOkReturn) continue;
      w.fb = false;
      w.ok = 0;
      fdexport::ReleasePreView(v);
      fdexport::g_preLogged[v - 2] = false;
      fdexport::g_hdrToHdr++;
      if (!w.backLogged) {
        w.backLogged = true;
        Log("far depth: HMD view %d: HDR pair back for %d frames (source format %u): hdr coverage again", v,
            fdexport::kHdrOkReturn, static_cast<unsigned>(h.viewFmt));
      }
    }
  }
}

void FarPreOverlaySeh(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  __try {
    FarPreOverlay(rtv, vp);
  } __except (FaultNote(GetExceptionInformation(), kFaultPreOverlay)) {
    g_fault = true;
  }
}

// Overlay-class passes (far_depth.h 5): armed only while a focus view's
// depth is waiting for its pre-overlay colour.
bool IsOverlayPass(void* pass, bool* ldr) {
  char n[48];
  PassName(pass, n, sizeof(n));
  *ldr = strcmp(n, "OverlayLDRPass") == 0;
  return *ldr || strcmp(n, "GUIPass") == 0;
}
bool PreOverlayWaiting() {
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed)) return false;
  for (int v = 2; v <= 3; ++v) {  // views in hdr mode (5d) take their colour elsewhere
    const fdexport::PendingPush& p = fdexport::g_pend[v - 2];
    if (p.on && !p.copied && !fdexport::ViewHdr(v)) return true;
  }
  return false;
}
void OverlayPassBoundary(void* pass, bool begin) {
  if (begin) {
    bool ldr = false;
    if (g_overlayArm || !PreOverlayWaiting() || !IsOverlayPass(pass, &ldr)) return;
    ArmOm(true);  // (already armed by the overlay trace window: kept)
    // No context yet, the slots are unknown, or a forward cockpit pass holds
    // its own arm (no capture in it; not expected around an overlay pass).
    if (!g_armTable || g_usOnlyArm) return;
    g_overlayArm = true;
    g_overlayLdr = ldr;
    g_ovRtv = nullptr;
    fdexport::g_preArms++;
    // 5b: the view's OverlayLDRPass, watched for its scene composite while
    // its copy point is learnt or decided "after the composite".
    const int v = g_s.hmdOrd;
    if (ldr && (v == 2 || v == 3) && fdexport::g_pend[v - 2].on && !fdexport::g_pend[v - 2].copied &&
        !fdexport::ViewHdr(v) && fdexport::g_preMode[v - 2] != fdexport::kPreAtViewport) {
      ArmDraws();
      if (g_drawArmed) {
        g_cmp = Cmp{};
        g_cmp.view = v;
        g_cmpPassView = v;
        g_cmpPassObserved = false;
      }
    }
    return;
  }
  if (!g_overlayArm) return;
  bool ldr = false;
  if (!IsOverlayPass(pass, &ldr)) return;  // a nested pass
  if (g_cmpPassView >= 2) {
    const int v = g_cmpPassView;
    // Decided "after the composite" and no draw into the target came: the
    // depth goes without its pre-overlay colour (counted).
    if (g_cmp.view == v && g_cmp.pending && !g_cmp.learning) fdexport::g_cmpNoDraw++;
    if (!g_cmpPassObserved && fdexport::g_preMode[v - 2] == fdexport::kPreLearn) {
      const int m = fdexport::LearnEmpty(v);
      if (m != fdexport::kPreLearn) LogCopyPoint(v, m, 0, 0);
    }
    CmpFinish();
    g_cmpPassView = -1;
  }
  if (!g_trOpen) DisarmOm();  // the trace window keeps its arm to its own end
  g_overlayArm = false;
  for (int v = 2; v <= 3; ++v)  // with a post copy due: pushed after it, at the view's CopyToHMDPass begin
    if (fdexport::g_pend[v - 2].on && fdexport::g_pend[v - 2].copied && !fdexport::g_pend[v - 2].postSrc)
      fdexport::DoPush(v);
}

// [Perception] FarDepthOverlayTrace (far_depth.h 5b): a focus view's passes
// from ToneMappingPass begin to OverlayLDRPass end, with the draw entries
// redirected (only while tracing).
bool TraceIsTarget(ID3D11Resource* r) { return r && g_trView >= 2 && r == fdexport::g_target[g_trView - 2]; }
void TracePassEnd(const char* name) {
  State& s = g_s;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  bool rtvT = false;
  if (rtv) {
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    rtvT = TraceIsTarget(r);
    if (r) r->Release();
    rtv->Release();
  }
  ID3D11UnorderedAccessView* uav[8] = {};
  s.ctx->CSGetUnorderedAccessViews(0, 8, uav);
  int uavT = -1;
  for (int i = 0; i < 8; ++i)
    if (uav[i]) {
      ID3D11Resource* r = nullptr;
      uav[i]->GetResource(&r);
      if (uavT < 0 && TraceIsTarget(r)) uavT = i;
      if (r) r->Release();
      uav[i]->Release();
    }
  char l[300];
  snprintf(l, sizeof(l),
           "frame %llu view %d %s end: draws %d, into the pre-overlay target %d; left bound: RTV0 %s, CS UAV %s",
           static_cast<unsigned long long>(s.frame), g_trView, name, g_trDraws, g_trTargetDraws,
           rtvT ? "= target" : "other/none", uavT >= 0 ? "= target" : "other/none");
  fdexport::TraceLine(l);
}
void TraceClose() {
  if (!g_trOpen) return;
  g_trOpen = false;
  g_trView = -1;
  if (!g_overlayArm)
    DisarmOm();
  else if (g_cmp.view < 2)
    DisarmDraws();
}
void TraceOpen(int v, const char* where) {
  State& s = g_s;
  g_trOpen = true;
  g_trView = v;
  fdexport::g_tracedThisFrame = true;
  if (!g_armTable) ArmOm(true);
  ArmDraws();
  // What the DLSS pass left bound (its output, if DCS leaves it).
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11Resource* rr = nullptr;
  if (rtv) {
    rtv->GetResource(&rr);
    rtv->Release();
  }
  ID3D11UnorderedAccessView* uav = nullptr;
  s.ctx->CSGetUnorderedAccessViews(0, 1, &uav);
  ID3D11Resource* ur = nullptr;
  if (uav) {
    uav->GetResource(&ur);
    uav->Release();
  }
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->CSGetShaderResources(0, 1, &srv);
  ID3D11Resource* sr = nullptr;
  if (srv) {
    srv->GetResource(&sr);
    srv->Release();
  }
  static const char* const kMode[3] = {"learning", "first viewport after the bind", "after the scene composite"};
  char l[420];
  snprintf(l, sizeof(l),
           "frame %llu view %d: window opens at %s; left bound: RTV0 res %p, CS UAV0 res %p, CS SRV0 res %p; HDR "
           "source %p; pre-overlay target %p; LDR copy point %s; coverage mode %s; draw hooks %s",
           static_cast<unsigned long long>(s.frame), v, where, static_cast<void*>(rr), static_cast<void*>(ur),
           static_cast<void*>(sr), static_cast<void*>(g_hdr[v - 2].res), static_cast<void*>(fdexport::g_target[v - 2]),
           kMode[fdexport::g_preMode[v - 2]],
           fdexport::ViewHdr(v) ? "hdr" : fdexport::HdrMode() ? "overlay (hdr fallback)" : "overlay",
           g_drawArmed ? "in" : "NOT in (another module holds the table)");
  if (rr) rr->Release();
  if (ur) ur->Release();
  if (sr) sr->Release();
  fdexport::TraceLine(l);
}
void TraceBoundary(void* pass, bool begin) {
  State& s = g_s;
  char n[48];
  PassName(pass, n, sizeof(n));
  const int v = s.hmdOrd;
  const bool can = !g_trOpen && fdexport::g_ovTraceLeft.load(std::memory_order_relaxed) > 0 && fdexport::Active() &&
                   s.ctx && (v == 2 || v == 3);
  if (begin) {
    if (can && (strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "HistogramPass") == 0 ||
                strcmp(n, "ToneMappingPass") == 0)) {
      char where[80];
      snprintf(where, sizeof(where), "%s begin (no DLSSPass)", n);
      TraceOpen(v, where);
    }
    if (!g_trOpen) return;
    strncpy_s(g_trPass, n, _TRUNCATE);
    g_trDraws = g_trTargetDraws = 0;
    return;
  }
  if (g_trOpen) {
    TracePassEnd(n);
    return;  // closed at the view's CopyToHMDPass begin
  }
  if (can && strcmp(n, "DLSSPass") == 0) {
    TraceOpen(v, "DLSSPass end");
    strncpy_s(g_trPass, "(after DLSSPass)", _TRUNCATE);
    g_trDraws = g_trTargetDraws = 0;
  }
}
