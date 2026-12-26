// The frame-boundary trace, a run's end, the grid's sampling, Far depth's copies
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// #64 round 5: the frame-boundary trace. One letter per boundary of the passes that number the views and end the
// frame (begin upper case, end lower case; '^' before a nested one): L/l LightsBuffersPass, M/m HeightMapPass,
// C/c CascadeShadowPass*, G/g GBufferPass, H/h CopyToHMDPass; a digit after 'R' = the closed run's HMD ordinal.
// Logged (rate-limited: 24 lines, then one every 30 s with the count of those not logged) for a frame whose CopyToHMDPass count is not 2 / 4 and for the frame after it, with the
// previous frame's trace: why the cockpit mask's identity rule (NoteRun) skips a frame's views.
namespace hmdtr {
constexpr int kCap = 224;
char g_cur[kCap + 1] = {}, g_prev[kCap + 1] = {};
int g_curN = 0, g_prevN = 0;
int g_depth = 0;  // the boundary's nesting depth (OnBoundaryBody)
uint64_t g_odd = 0, g_logged = 0, g_unlogged = 0;
ULONGLONG g_lastLog = 0;
void Put(char c) {
  if (g_curN < kCap) g_cur[g_curN++] = c;
}
void Boundary(int k, bool begin) {
  static const char kU[] = {0, 'L', 'M', 'C', 'H', 'G'};
  if (k <= 0 || k > 5) return;
  if (g_depth > 0) Put('^');
  Put(begin ? kU[k] : static_cast<char>(kU[k] + ('a' - 'A')));
}
void RunClosed(int idx) {
  Put('R');
  Put(idx >= 0 && idx <= 9 ? static_cast<char>('0' + idx) : '?');
}
// At the frame end (before lastHmdCount takes this frame's count): count = this frame's CopyToHMDPass ends.
void FrameEnd(uint64_t frame, int count, int lastCount, int offset) {
  auto hmd = [](int n) { return n == 2 || n == 4; };
  // (0 after 0: a frame without HMD views, the monitor; not logged)
  const bool odd = (!hmd(count) && (count != 0 || hmd(lastCount))) || (!hmd(lastCount) && lastCount != 0);
  if (odd) {
    ++g_odd;
    const ULONGLONG now = GetTickCount64();
    if (g_logged < 24 || now - g_lastLog >= 30000) {  // (REVIEW_R3 #4: then one every 30 s, was one a second)
      g_cur[g_curN] = 0;
      g_prev[g_prevN] = 0;
      Log("view count: engine frame %llu had %d CopyToHMDPass (the frame before %d, HMD offset %d; %llu odd frames, "
          "%llu not logged since the last line): frame [%s] | before [%s]",
          static_cast<unsigned long long>(frame), count, lastCount, offset, static_cast<unsigned long long>(g_odd),
          static_cast<unsigned long long>(g_unlogged), g_cur, g_prev);
      ++g_logged;
      g_unlogged = 0;
      g_lastLog = now;
    } else {
      ++g_unlogged;
    }
  }
  memcpy(g_prev, g_cur, static_cast<size_t>(g_curN));
  g_prevN = g_curN;
  g_curN = 0;
}
}  // namespace hmdtr

void CloseRun() {
  State& s = g_s;
  Run& r = s.run;
  if (!r.open) return;
  {
    const int w = static_cast<int>(r.vp.Width), h = static_cast<int>(r.vp.Height);
    int k = 0;
    for (auto& z : s.sizes)
      if (z.first == w && z.second == h) ++k;
    const int rank = s.runsThisFrame++;
    s.sizes.emplace_back(w, h);
    g_runs++;
    bool target = false;
    const bool hmd = s.lastHmdCount >= 2;
    int idx = rank;
    if (hmd) {
      // DCS renders the HMD views in order (each ends with a CopyToHMDPass;
      // MFD sensor views come before all of them): view t's G-buffer run is
      // the first run after the t-th CopyToHMDPass. With DLSS all views share
      // one depth target and render size, so the size cannot tell them apart.
      idx = s.hmdOrd;
      Decide();
      int t = std::clamp(static_cast<int>(s.want) + g_hmdOffset.load(), 0, s.lastHmdCount - 1);
      if (g_verify.load()) t = static_cast<int>(s.verifyCounter % static_cast<uint32_t>(s.lastHmdCount));
      target = s.hmdOrd == t;
    } else if (g_verify.load()) {
      const size_t n = s.lastSizes.empty() ? 1 : s.lastSizes.size();
      target = static_cast<size_t>(rank) == s.verifyCounter % n;
    } else if (!s.lastSizes.empty()) {
      std::pair<int, int> big{0, 0};
      for (auto& z : s.lastSizes)
        if (static_cast<int64_t>(z.first) * z.second > static_cast<int64_t>(big.first) * big.second) big = z;
      target = w == big.first && h == big.second && k == g_targetK.load();
    }
    // The grid: the left periphery (HMD view 0 + the learned offset; in the
    // fallback without CopyToHMDPass the frame's first run).
    if (g_gridOn.load() &&
        (hmd ? idx == std::clamp(g_hmdOffset.load(), 0, s.lastHmdCount - 1) : rank == 0)) {
      if (s.hasGridPending) ReleaseRun(s.gridPending);
      s.gridPending = r;
      if (r.dsv) r.dsv->AddRef();
      if (r.cb) r.cb->AddRef();
      s.hasGridPending = true;
      s.waterSeen = false;
    }
    // Far depth export: the focus views (HMD views 2 and 3 by the
    // CopyToHMDPass ordinal), copied at their WaterSeaPass end (FlushPending).
    if (fdexport::Active() && hmd && (idx == 2 || idx == 3)) {
      if (r.cpuProj && fdexport::g_logProjLeft.load() > 0) {
        fdexport::LogProj(s.frame, static_cast<uint32_t>(idx), r.proj, r.vp);
        fdexport::g_loggedThisFrame = true;
      }
      if (fdexport::g_mask & (1u << idx)) {
        if (s.hasFarPending) {  // not expected: the next view's passes flush it first
          s.hasFarPending = false;
          FarCapture(s.farPending, s.farIdx, false);
          ReleaseRun(s.farPending);
        }
        s.farPending = r;
        if (r.dsv) r.dsv->AddRef();
        if (r.cb) r.cb->AddRef();
        s.hasFarPending = true;
        s.farIdx = idx;
        s.waterSeen = false;
      }
    }
    // R65 cockpit mask: the configured HMD views, sampled at their WaterSeaPass end (or before their transparents).
    if (hmd) hmdtr::RunClosed(idx);  // #64 round 5
    if (hmd && cmask::Active()) cmask::NoteRun(r, idx, s.lastHmdCount, g_runMv);  // R70: with the run's MV target
    // R51 VrFx: every HMD view's run (GazeDof's depth; both effects' projection).
    if (hmd && idx >= 0 && idx <= 3 && vrfx::Wanted()) FxKeepRun(r, idx);
    if (!ConeSampling()) target = false;
    if (target && !s.sampled) {
      s.sampled = true;
      if (!s.loggedSetup) {
        s.loggedSetup = true;
        Log("fixation depth: first target run: depth %ux%u format %u variant %d slice %u, viewport %.0f,%.0f "
            "%.0fx%.0f depth %.2f..%.2f, depth func %d, cPerView %s (first %u num %u), %s %d size rank %d, "
            "%d G-buffer passes, execute frame arg %llu",
            r.texW, r.texH, static_cast<unsigned>(r.texFmt), r.variant, r.slice, r.vp.TopLeftX, r.vp.TopLeftY,
            r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth, static_cast<int>(r.depthFunc),
            r.cb ? "bound" : "missing", r.cbFirst, r.cbNum, hmd ? "HMD view" : "run rank", idx, k, r.passes,
            static_cast<unsigned long long>(ptiming::g_execFrame.load(std::memory_order_relaxed)));
      }
      if (!g_passesMin.load() || r.passes < g_passesMin.load()) g_passesMin = r.passes;
      if (r.passes > g_passesMax.load()) g_passesMax = r.passes;
      // Sampled after DCS's water passes (FlushPending): they draw water into
      // this depth target, with depth writes on and the WATER stencil type
      // (Bazar/shaders/enlight/waterCommon.hlsl Water_DepthStencilState).
      if (s.hasPending) ReleaseRun(s.pending);
      s.pending = r;
      r = Run{};
      s.hasPending = true;
      s.pendingIdx = idx;
      s.pendingW = w;
      s.pendingH = h;
      s.pendingHmd = hmd;
      s.waterSeen = false;
    }
  }
  ReleaseRun(r);
}

// Samples the waiting target run: at the end of WaterSeaPass (DCS's last
// water pass of the view; afterWater), or, when the view has none, at the
// next pass that could change or reuse its depth target's meaning
// (GBufferLightingPass, the next view, the frame end).
// The depth grid of the grid's target run (the left periphery: the whole
// field of view), after the water passes like the cone: one 32 x 32-group
// dispatch reading every texel of the viewport once, the 12 KB result copied
// into a 3-slot staging ring, mapped with DO_NOT_WAIT >= 2 frames later.
void SampleGrid(const Run& r, bool afterWater) {
  State& s = g_s;
  LARGE_INTEGER t0, t1;
  QueryPerformanceCounter(&t0);
  Decide();  // the newest gaze's displayTime (no gaze: 0)
  if (s.gridCount == 3) {
    g_gridRingFull++;
    return;
  }
  if (r.variant < 0 || !CbBigEnough(r) || !s.gridOut) return;
  const SrvEntry* se = FindSrv(r);
  if (!se) {
    g_noSrv++;
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(s.gridParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
  GridParams gp{};
  gp.vpOrg[0] = r.vp.TopLeftX;
  gp.vpOrg[1] = r.vp.TopLeftY;
  gp.vpSize[0] = r.vp.Width;
  gp.vpSize[1] = r.vp.Height;
  gp.tex[0] = static_cast<int32_t>(r.texW);
  gp.tex[1] = static_cast<int32_t>(r.texH);
  gp.minD = r.vp.MinDepth;
  gp.maxD = r.vp.MaxDepth;
  memcpy(m.pData, &gp, sizeof(gp));
  c->Unmap(s.gridParams, 0);
  Slot& sl = s.gridRing[(s.gridHead + s.gridCount) % 3];
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  if (sl.dj) c->Begin(sl.dj);
  if (sl.ts0) c->End(sl.ts0);
  ID3D11ShaderResourceView* srvs[2] = {se->srv, se->stencil};
  RunCs(r, s.gridParams, s.gridCs[r.variant], srvs, s.gridUav, kGridN, kGridN);
  c->CopyResource(sl.staging, s.gridOut);
  if (sl.ts1) c->End(sl.ts1);
  if (sl.dj) c->End(sl.dj);
  sl.timed = sl.ts0 && sl.ts1 && sl.dj;
  if (check) {
    g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) g_stateDiffs++;
  }
  sl.busy = sl.gpu = true;
  sl.frame = s.frame;
  sl.gaze = s.haveGaze ? s.gaze : GazeOut{};
  sl.view = 0;
  sl.afterWater = afterWater;
  ++s.gridCount;
  g_gridDispatches++;
  QueryPerformanceCounter(&t1);
  sl.cpuUs = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
}

void PollGrid() {
  State& s = g_s;
  while (s.gridCount > 0) {
    Slot& sl = s.gridRing[s.gridHead];
    if (s.frame - sl.frame < 2) break;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = s.ctx->Map(sl.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      g_gridLate++;
      break;
    }
    Job j;
    j.kind = 1;
    j.meta = sl;
    j.meta.staging = nullptr;
    j.meta.ts0 = j.meta.ts1 = j.meta.dj = nullptr;
    j.latency = static_cast<double>(s.frame - sl.frame);
    if (SUCCEEDED(hr)) {
      const float* f = static_cast<const float*>(m.pData);
      j.data = TakeData();  // R91 (M4)
      j.data.assign(f, f + kGridWords);
      s.ctx->Unmap(sl.staging, 0);
      j.gpu = true;
    }
    if (sl.timed) {
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
      UINT64 a = 0, b = 0;
      if (s.ctx->GetData(sl.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
          dj.Frequency && s.ctx->GetData(sl.ts0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
          s.ctx->GetData(sl.ts1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && b >= a)
        j.gpuUs = (b - a) * 1e6 / static_cast<double>(dj.Frequency);
    }
    sl.busy = sl.gpu = false;
    s.gridHead = (s.gridHead + 1) % 3;
    --s.gridCount;
    PushJob(std::move(j));
  }
}

// Far depth export (far_depth.h 2-5): the waiting focus view's depth+stencil
// copied whole into our ring texture, then its descriptor pushed to Quad
// Views. seaEnd: at the view's WaterSeaPass end (else a fallback point). No
// binding is read or changed.
void FarCapture(const Run& r, int idx, bool seaEnd) {
  State& s = g_s;
  if (!fdexport::Active() || !(fdexport::g_mask & (1u << idx)) || !s.ctx || !s.dev) return;
  LARGE_INTEGER t0{}, t1{};
  const bool timed = qvcost::On();  // [Log] CostTiming (cost line only)
  if (timed) QueryPerformanceCounter(&t0);
  // Identity must be certain (FAR_DEPTH.md duty 5).
  if (!r.armOk) {
    fdexport::g_skipArm++;
    return;
  }
  if (s.lastHmdCount != 4 || g_hmdOffset.load() != 0) {
    fdexport::g_skipIdentity++;
    return;
  }
  if (r.variant == 2 || r.variant == 3) {
    fdexport::g_skipMsaa++;
    // GitHub #53: nothing is copied, but Quad Views is told why (a notice push its panel shows as "off with MSAA").
    ID3D11Texture2D* t = nullptr;
    if (r.tex && SUCCEEDED(r.tex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      D3D11_TEXTURE2D_DESC td{};
      t->GetDesc(&td);
      fdexport::PushMsaaNotice(idx, t, td);
      t->Release();  // the DSV keeps it alive; Quad Views holds no reference to it
    }
    return;
  }
  if (r.variant < 0 || !fdexport::FormatOk(r.rawFmt) || !r.tex) {
    fdexport::g_skipFormat++;
    return;
  }
  const Proj p = ParseProj(r.proj);
  if (!r.cpuProj || !p.ok) {
    fdexport::g_skipNoProj++;
    return;
  }
  if (void* gv = g_gazeView.load()) {
    GazeOut g{};
    if (SeqRead(gv, g) && (g.flags & kGazeValid) && g.viewCount >= 4) {
      double f[4];
      DcsFov(p, f);
      const Match m = MatchFov(g, f);
      int& run = fdexport::g_mismatchRun[idx - 2];
      if (!m.decisive || m.best == idx) {
        run = 0;
      } else {
        // The newest gaze record can be the next frame's already: in a fast head turn this frame's view then fits the
        // other focus view (#64 round 5, worker.inc). DCS's own located views decide; where nobody records them, only a
        // mismatch that lasts (Quad Views bridges two frames without depth, a wrong refusal shows after them).
        const int located = LocatedViewHasFov(idx, f, m.convention);
        if (located == 1) {
          run = 0;
        } else if (located == 0 || m.best != (idx ^ 1) || ++run >= fdexport::kMismatchRun) {
          fdexport::g_skipMismatch++;
          return;
        }
      }
    }
  }
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  ID3D11Texture2D* t = fdexport::EnsureTex(s.dev, idx, slot, r.rawFmt, r.texW, r.texH, slots);  // R91: all slots
  if (!t) {
    if (!fdexport::g_deferredNow) fdexport::g_skipFormat++;  // 0.7 fardepth: a deferred remake is counted apart
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  // Whole subresource, no box (D3D11 forbids a source box on depth-stencil);
  // the DSV's slice into our subresource 0.
  c->CopySubresourceRegion(t, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(0, r.slice, r.mipLevels), nullptr);
  fdexport::g_copies++;
  fdexport::g_copiedUnpushed[idx - 2] = true;  // until its push is accepted (fdexport::EndFrame's one-slot guard)
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (seaEnd)
    fdexport::g_afterWater++;
  else
    fdexport::g_fallback++;
  fdexport::CaptureInfo ci;
  ci.hmdView = static_cast<uint32_t>(idx);
  ci.engineFrame = s.frame;
  ci.generation = fdexport::g_gen;
  ci.format = r.rawFmt;
  ci.texture = t;
  ci.texW = r.texW;
  ci.texH = r.texH;
  ci.vp = r.vp;
  memcpy(ci.proj, r.proj, sizeof(ci.proj));
  memcpy(ci.viewInv, r.viewInv, sizeof(ci.viewInv));
  ci.viewInvValid = true;
  ci.afterWater = seaEnd;
  ci.fallback = !seaEnd;
  fdexport::PendingPush& pp = fdexport::g_pend[idx - 2];
  fdexport::ClearPend(pp);
  if (!fdexport::FillView(ci, pp.d)) {
    fdexport::g_skipNoProj++;
    return;
  }
  pp.on = true;
  // Pushed with its pre-overlay colour (FarPreOverlay, at the overlay pass
  // end) or at the view's CopyToHMDPass end; at once without the pre-overlay.
  if (!fdexport::g_preOn.load(std::memory_order_relaxed)) fdexport::DoPush(idx);
  if (!timed) return;  // [Log] CostTiming=0: no CPU time sample
  QueryPerformanceCounter(&t1);
  const double us = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
  fdexport::g_cpuUsSum += us;
  fdexport::g_cpuUsMax = std::max(fdexport::g_cpuUsMax, us);
  ++fdexport::g_cpuN;
}

// Copies the viewport box of `rtv` (resource `res`, bound by DCS) into view
// `view`'s pre-overlay texture and marks its waiting descriptor. point: 0 at
// the first viewport after the bind, 1 right after the scene composite draw,
// 2 just before the first draw into the target (not full-screen). Reads the
// target only; no binding changes.
void FarPreCopy(int view, ID3D11RenderTargetView* rtv, ID3D11Resource* res, const D3D11_VIEWPORT& vp, int point) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!p.on) return;
  ID3D11Texture2D* t = nullptr;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) {
    fdexport::g_preSkipFormat++;
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  t->Release();
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rtv->GetDesc(&rd);
  if (td.SampleDesc.Count != 1 || rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMS ||
      rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY) {
    fdexport::g_preSkipMsaa++;
    return;
  }
  UINT mip = 0, slice = 0;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) {
    mip = rd.Texture2D.MipSlice;
  } else if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && rd.Texture2DArray.ArraySize == 1) {
    mip = rd.Texture2DArray.MipSlice;
    slice = rd.Texture2DArray.FirstArraySlice;
  } else {
    fdexport::g_preSkipFormat++;
    return;
  }
  const UINT w = std::max(1u, td.Width >> mip), h = std::max(1u, td.Height >> mip);
  D3D11_BOX box{};
  if (!fdexport::PreBox(vp, w, h, box)) {
    fdexport::g_preNoViewport++;
    return;
  }
  const UINT bw = box.right - box.left, bh = box.bottom - box.top;
  const DXGI_FORMAT dstFmt = fdexport::TypelessOf(td.Format);
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  // 5c: room for the post-overlay copy at (w, 0).
  bool post = fdexport::g_postOn.load(std::memory_order_relaxed);
  if (post && 2 * bw > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
    post = false;
    fdexport::g_postSkipWide++;
  }
  ID3D11Texture2D* pre = fdexport::EnsurePreTex(s.dev, view, slot, dstFmt, post ? 2 * bw : bw, bh, slots);  // R91
  if (!pre) {
    if (!fdexport::g_deferredNow) fdexport::g_preSkipFormat++;  // 0.7 fardepth: as FarCapture
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  c->CopySubresourceRegion(pre, 0, 0, 0, 0, res, D3D11CalcSubresource(mip, slice, td.MipLevels), &box);
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (!(p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY)) fdexport::g_preCopies++;  // one per view and frame
  p.d.preOverlay = pre;
  p.d.preOverlayFormat = static_cast<uint32_t>(rd.Format != DXGI_FORMAT_UNKNOWN ? rd.Format : td.Format);
  p.d.preOverlaySize = bw | (bh << 16);
  p.d.flags |= DCSVR_DEPTH_HAS_PRE_OVERLAY;
  p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_PRE_POST_OVERLAY);
  if (p.postSrc) p.postSrc->Release();
  p.postSrc = nullptr;
  if (post) {  // the same box of the same target, at the view's CopyToHMDPass begin
    p.postSrc = res;
    res->AddRef();
    p.postSub = D3D11CalcSubresource(mip, slice, td.MipLevels);
    p.postBox = box;
    p.postDst = pre;
  }
  fdexport::g_target[view - 2] = res;
  if (!fdexport::g_preLogged[view - 2]) {
    fdexport::g_preLogged[view - 2] = true;
    static const char* const kPoint[3] = {"the first viewport after the bind", "after the scene composite draw",
                                          "before the first draw into it"};
    Log("far depth: pre-overlay of HMD view %d at %s (%s): target %ux%u format %u (RTV format %u, mip %u slice %u), "
        "viewport %.2f,%.2f %.2fx%.2f -> box %u,%u %ux%u copied as format %u",
        view, g_overlayLdr ? "OverlayLDRPass" : "GUIPass", kPoint[point], td.Width, td.Height,
        static_cast<unsigned>(td.Format), static_cast<unsigned>(rd.Format), mip, slice, vp.TopLeftX, vp.TopLeftY,
        vp.Width, vp.Height, box.left, box.top, bw, bh, static_cast<unsigned>(dstFmt));
  }
}

// 5b: the focus view whose OverlayLDRPass is watched for its scene composite.
struct Cmp {
  int view = -1;                 // 2 or 3 while watched, else -1
  bool pending = false;          // target bound, viewport set: waiting for the first draw into it
  bool learning = false;         // the view's copy point is not decided yet (the viewport copy was made)
  ID3D11Resource* res = nullptr;  // the target (identity; DCS keeps it bound)
  D3D11_VIEWPORT vp{};           // the first viewport after the bind (the copied box)
  int others = 0;                // draws into other targets meanwhile
  ID3D11RenderTargetView* rtv = nullptr;  // AddRef'd from the composite draw's begin to its end
} g_cmp;

// The overlay trace window ([Perception] FarDepthOverlayTrace): a focus
// view's passes from ToneMappingPass begin to OverlayLDRPass end.
bool g_trOpen = false;
int g_trView = -1;
char g_trPass[48] = "";
int g_trDraws = 0, g_trTargetDraws = 0;

// 5d. The HDR source per focus view: the resource ToneMappingPass's first
// draw reads at PS SRV 0 (AddRef'd), its subresource, formats, size and the
// viewport of that draw.
struct HdrSrc {
  ID3D11Resource* res = nullptr;
  UINT sub = 0, texW = 0, texH = 0;
  DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN, viewFmt = DXGI_FORMAT_UNKNOWN;
  D3D11_VIEWPORT vp{};
};
HdrSrc g_hdr[2];
bool g_hdrLogged[2] = {};
// R91 (R90 phase 2, M3): the "HDR source of HMD view" line at most this often per view and install (a source that
// alternates between two resources logged one line per frame on the render thread); the learns stay counted.
constexpr int kHdrSrcLogMax = 8;
int g_hdrLogN[2] = {};
int g_hdrLearnView = -1;  // ToneMappingPass of this view: its first draw's PS SRV 0 is learnt
bool g_hdrArmOwn = false;  // the learning arm is ours (no overlay / trace arm under it)
bool g_dlssSeen[2] = {};   // this frame: the view's DLSSPass ended
// 5g. The cached mask views of DCS's HDR source r (an SRV holds its texture): dropped with our reference to it.
void HdrSourceViewsRelease(ID3D11Resource* r) {
  ID3D11Texture2D* t = nullptr;
  if (!r || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return;
  t->Release();  // identity only: r is still referenced by the caller
  fdexport::ReleaseMaskViewsOf(t);
}
void HdrRelease() {
  for (HdrSrc& h : g_hdr) {
    HdrSourceViewsRelease(h.res);
    if (h.res) h.res->Release();
    h = HdrSrc{};
  }
  g_hdrLogged[0] = g_hdrLogged[1] = false;
  g_hdrLogN[0] = g_hdrLogN[1] = 0;  // R91
  g_hdrLearnView = -1;
  g_dlssSeen[0] = g_dlssSeen[1] = false;
}
void HdrLearnDraw(const D3D11_VIEWPORT& vp, UINT nvp);  // below

int g_cmpPassView = -1;          // the view watched in the running OverlayLDRPass (until its end)
bool g_cmpPassObserved = false;  // its first draw into the target was seen

// The watch of this pass ends; the draw hooks go right after the decision.
void CmpFinish() {
  if (g_cmp.rtv) g_cmp.rtv->Release();
  g_cmp = Cmp{};
  if (!g_trOpen) DisarmDraws();
}

void LogCopyPoint(int view, int mode, int kind, UINT count) {
  if (fdexport::g_modeLogged[view - 2] || mode == fdexport::kPreLearn) return;
  fdexport::g_modeLogged[view - 2] = true;
  const int seen = fdexport::g_learnSeen[view - 2], full = fdexport::g_learnFull[view - 2];
  if (mode == fdexport::kPreAfterComposite)
    Log("far depth: pre-overlay copy point of HMD view %d: after the scene composite draw (%s, %u vertices) in "
        "OverlayLDRPass (%d of %d learning passes began with a full-screen draw into the target)",
        view, fdexport::kDrawNames[kind], count, full, seen);
  else if (seen)
    Log("far depth: pre-overlay copy point of HMD view %d: the first viewport after the target bind (first draw "
        "%s, %u vertices; %d of %d learning passes began with a full-screen draw); draw hooks off",
        view, fdexport::kDrawNames[kind], count, full, seen);
  else
    Log("far depth: pre-overlay copy point of HMD view %d: the first viewport after the target bind (no draw into "
        "the target in %d OverlayLDRPasses); draw hooks off",
        view, fdexport::kLearnMaxPasses);
}

// The size of `rtv`'s mip (0 x 0 when not a 2D texture).
void RtvSize(ID3D11RenderTargetView* rtv, ID3D11Resource* res, UINT* w, UINT* h) {
  *w = *h = 0;
  ID3D11Texture2D* t = nullptr;
  if (!rtv || !res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t)
    return;
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  t->Release();
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rtv->GetDesc(&rd);
  UINT mip = 0;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = rd.Texture2D.MipSlice;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) mip = rd.Texture2DArray.MipSlice;
  *w = std::max(1u, td.Width >> mip);
  *h = std::max(1u, td.Height >> mip);
}

void TraceDraw(int kind, UINT count, UINT inst, ID3D11RenderTargetView* rtv, ID3D11Resource* res,
               const D3D11_VIEWPORT& vp, UINT nvp) {
  ++g_trDraws;
  const bool isTarget = res && res == fdexport::g_target[g_trView - 2];
  if (isTarget) ++g_trTargetDraws;
  if (g_trDraws > 16) return;
  State& s = g_s;
  UINT w = 0, h = 0;
  RtvSize(rtv, res, &w, &h);
  D3D11_RENDER_TARGET_VIEW_DESC rdesc{};
  if (rtv) rtv->GetDesc(&rdesc);
  const HdrSrc& hs = g_hdr[g_trView - 2];
  ID3D11PixelShader* ps = nullptr;
  s.ctx->PSGetShader(&ps, nullptr, nullptr);
  if (ps) ps->Release();  // identity
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  ID3D11Resource* srvRes = nullptr;
  if (srv) {
    srv->GetResource(&srvRes);
    if (srvRes) srvRes->Release();
    srv->Release();
  }
  const bool full = fdexport::FullScreenDraw(kind, count, inst, vp, w, h);
  char l[400];
  snprintf(l, sizeof(l),
           "frame %llu view %d %s draw %d: %s(%u) x%u; RTV0 res %p %ux%u format %u; viewport %.1f,%.1f %.1fx%.1f "
           "(%u); PS %p; PS SRV0 res %p; full-screen %s; pre-overlay target %s; HDR source %s",
           static_cast<unsigned long long>(s.frame), g_trView, g_trPass, g_trDraws, fdexport::kDrawNames[kind], count,
           inst, static_cast<void*>(res), w, h, static_cast<unsigned>(rdesc.Format), vp.TopLeftX, vp.TopLeftY,
           vp.Width, vp.Height, nvp, static_cast<void*>(ps), static_cast<void*>(srvRes), full ? "yes" : "no",
           !fdexport::g_target[g_trView - 2] ? "unknown" : isTarget ? "YES" : "no",
           !hs.res ? "unknown" : (res && res == hs.res) ? "YES" : "no");
  fdexport::TraceLine(l);
}
