// The frame: runs of symbology replayed into our target, the second tone map's inputs
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread: the frame
// ---------------------------------------------------------------------------

// cockpit_mask.h BeginFrame (the frame's first capture): this frame's view records start empty.
void FrameBegin() {
  g_frameFlags = g_helmetFlags.load();
  EndFixed();
  for (FrameView& f : g_fv) f = FrameView{};
  g_watch = -1;
  g_tsOps = 0;
  for (double& c : g_frameCpu) c = 0;
  g_frameWork = false;
  g_lateView = -1;
  ckipd::ocpu::g_symViews = 0;
  if (g_f.sym) ++g_frameN;
  g_veil.list.clear();
  g_veil.nSlot = g_veil.search ? 0 : 2;
  g_timed = qvcost::On() && g_frameN % kTimeEvery == 0;  // [Log] CostTiming: GPU stamps (cost line only)
}

// The pose the window is chosen with: the located views of the frame being rendered, else the last committed one.
// (The ring is read once per frame, at its first view: DCS locates a frame's four views in one call.)
uint64_t g_predFrame = ~0ull;
ctime::Rec g_predRec{};
bool g_predOk = false;
Pose PredictPose(int v) {
  if (g_predFrame != g_frameN) {
    g_predFrame = g_frameN;
    g_predOk = false;
    if (ctime::g_hooked.load(std::memory_order_relaxed)) {
      LARGE_INTEGER now;
      QueryPerformanceCounter(&now);
      AcquireSRWLockShared(&ctime::g_lock);
      const int i = PickPredict(ctime::g_ring, ctime::kRing, g_lastDt, now.QuadPart);
      if (i >= 0) g_predRec = ctime::g_ring[i], g_predOk = true;
      ReleaseSRWLockShared(&ctime::g_lock);
    }
  }
  if (g_predOk && static_cast<uint32_t>(v) < g_predRec.vn) {
    g_predicted++;
    return PoseOf(g_predRec.vq[v], g_predRec.vfov[v]);
  }
  g_predictFallback++;
  return g_lastPose[v];
}

// Pimax's own Quad Views: while the eyes (or the head under them) turn, DCS draws and submits the focus views with a FOV
// it moved itself; xrLocateViews' record keeps the one at rest, and the symbols lie elsewhere in the view than it says.
// Each focus view's FOV as drawn, from its G-buffer run's projection (cockpit_mask.h NoteRun), before its overlay pass.
struct DrawnFov {
  uint64_t frame = ~0ull;  // g_s.frame
  double tan[4] = {};
};
DrawnFov g_drawn[kViews];
void NoteDrawnFov(int v, const float proj[16]) {
  const Proj p = ParseProj(proj);
  if (v < 2 || v >= kViews || !p.ok) return;
  DcsFov(p, g_drawn[v].tan);
  g_drawn[v].frame = g_s.frame;
}
// The pose view v is drawn with: PredictPose, with the drawn FOV when DCS located no such one lately. With the bundled
// Quad Views DCS always draws with a located FOV: nothing changes there.
Pose DrawnPose(int v) {
  Pose p = PredictPose(v);
  if (v < 2 || v >= kViews || !p.ok || g_drawn[v].frame != g_s.frame) return p;
  const double* t = g_drawn[v].tan;
  double off = 0;
  for (int k = 0; k < 4; ++k) off = std::max(off, std::fabs(t[k] - p.tan[k]));
  if (off <= kFovTol || !(t[1] > t[0]) || !(t[2] > t[3]) || LocatedViewHasFov(static_cast<uint32_t>(v), t, 0) != 0) return p;
  for (int k = 0; k < 4; ++k) p.tan[k] = static_cast<float>(t[k]);
  g_fovMoved++;
  return p;
}

// R2 #3: the head's forward direction of the frame being rendered: the located periphery views (PredictPose's record),
// else the last committed ones.
bool FrameHeadDir(double d[3]) {
  if (g_predFrame == g_frameN && g_predOk && g_predRec.vn >= 2)
    return HeadDir(PoseOf(g_predRec.vq[0], g_predRec.vfov[0]), PoseOf(g_predRec.vq[1], g_predRec.vfov[1]), d);
  return HeadDir(g_lastPose[0], g_lastPose[1], d);
}

// REVIEW_R3 #1: the frame's gaze (GazeOut, the pupil shift layer's block), read once per frame at its first view: valid,
// four views and fresh (a new record within the last 30 frames, as ReadGaze). nullptr: no eye tracking (or no block);
// else view v's gaze tangents (x right, y up, in that view's frame; the views in located order, as PredictPose's).
uint64_t g_gazeFrame = ~0ull, g_gazeSeq = 0, g_gazeSeqFrame = 0;
bool g_gazeOk = false;
float g_gazeTan[4][2] = {};
const float* FrameGaze(int v) {
  if (g_gazeFrame != g_frameN) {
    g_gazeFrame = g_frameN;
    g_gazeOk = false;
    if (void* gv = g_gazeView.load(std::memory_order_relaxed)) {
      GazeOut g{};
      if (SeqRead(gv, g)) {
        if (g.seq != g_gazeSeq) g_gazeSeq = g.seq, g_gazeSeqFrame = g_frameN;
        if ((g.flags & kGazeValid) && g.viewCount >= 4 && g_frameN - g_gazeSeqFrame <= 30) {
          memcpy(g_gazeTan, g.gazeTan, sizeof(g_gazeTan));
          g_gazeOk = true;
        }
      }
    }
  }
  return g_gazeOk && v >= 0 && v < 4 ? g_gazeTan[v] : nullptr;
}

// The view's constants (R97: only written when they change: a still head keeps them).
// Two HMD views (no Quad Views): the frame's eyes take the focus views' larger windows of the atlas, which nothing else
// uses then. Set at the frame's begin from the previous frame's views (cockpit_mask.h BeginFrame).
bool g_two = false;
inline Pack FramePack() {
  Pack p = MakePack(g_r.sCap[0], g_r.sCap[1], g_r.wide);
  for (int v = 0; g_two && v < 2; ++v) p.x[v] = p.x[v + 2], p.y[v] = p.y[v + 2], p.cap[v] = p.cap[v + 2];
  return p;
}
void WriteConstants(int v, const FrameView& fv, const Learn& L, const Pack& pk) {
  const uint32_t tx = std::min((L.bw + kTile - 1) / kTile, kScanTiles), ty = std::min((L.bh + kTile - 1) / kTile, kScanTiles);
  const uint32_t edge = (fv.wx > 0 ? 1u : 0u) | (fv.wy > 0 ? 2u : 0u) | (fv.wx + fv.ww < L.bw ? 4u : 0u) |
                        (fv.wy + fv.wh < L.bh ? 8u : 0u);
  uint32_t p[32] = {L.bx + fv.wx, L.by + fv.wy, fv.ww, fv.wh, pk.x[v], pk.y[v], static_cast<uint32_t>(v), edge,
                    L.bx, L.by, L.bw, L.bh, tx, ty, 0, 0};
  const float tan[4] = {fv.pose.ok ? fv.pose.tan[0] : 0.0f, fv.pose.ok ? fv.pose.tan[1] : 0.0f,
                        fv.pose.ok ? fv.pose.tan[2] : 0.0f, fv.pose.ok ? fv.pose.tan[3] : 0.0f};
  memcpy(p + 16, tan, sizeof(tan));
  float rot[12] = {};
  if (fv.pose.ok) RotRows(fv.pose.q, rot, ViewYaw(fv.pose.q));
  memcpy(p + 20, rot, sizeof(rot));
  p[14] = fv.firstRow;
  p[15] = fv.rows;
  if (!g_b.cbValid[v] || memcmp(p, g_b.cbLast[v], sizeof(p)) != 0) {
    g_s.ctx->UpdateSubresource(g_b.cb[v], 0, nullptr, p, 0, 0);
    memcpy(g_b.cbLast[v], p, sizeof(p));
    g_b.cbValid[v] = true;
    g_cbWrites++;
  }
  if (fv.win) {
    int32_t full[16] = {static_cast<int32_t>(L.bx + fv.wx), static_cast<int32_t>(L.by + fv.wy),
                        static_cast<int32_t>(fv.ww), static_cast<int32_t>(fv.wh), static_cast<int32_t>(pk.x[v]),
                        static_cast<int32_t>(pk.y[v]), g_symAlpha.load(std::memory_order_relaxed) ? 1 : 0, 0};
    if (!g_b.psValid[v] || memcmp(full, g_b.psLast[v], sizeof(full)) != 0) {
      g_s.ctx->UpdateSubresource(g_b.psCb[v], 0, nullptr, full, 0, 0);
      memcpy(g_b.psLast[v], full, sizeof(full));
      g_b.psValid[v] = true;
      g_cbWrites++;
    }
  }
}

// f7 vram-engine-2: the scan signature texture, sized to the views. R95 made 512 x 512 tiles at the set's build
// (1.05 MB); the pilot's largest view (focus 1952 x 1928) needs 244 x 241. Made at the first
// scan that needs it, on the render thread (PassBegin of the view, before its replay: no scan run of another view is
// open), grown (never shrunk) in steps of kSigStep tiles up to kScanTiles, released with the set (ReleaseRender). A
// scan writes (MODE 1) and reads (MODE 2) only the tiles below its view's (tx, ty), each written before it is read in
// the same run, so any texture at least that large gives the same bounds as the 512 x 512 one. A failed create keeps
// the old texture and postpones the scan (it stays requested / due): no scan runs on a texture too small.
constexpr uint32_t kSigStep = 64;
std::atomic<uint64_t> g_sigMade{0}, g_sigFail{0}, g_sigWait{0};
inline uint32_t SigTiles(uint32_t px) {
  const uint32_t t = std::min((px + kTile - 1) / kTile, kScanTiles);
  return std::min(kScanTiles, (t + kSigStep - 1) / kSigStep * kSigStep);
}
bool EnsureSig(int v, uint32_t bw, uint32_t bh) {
  const uint32_t tx = std::min((bw + kTile - 1) / kTile, kScanTiles), ty = std::min((bh + kTile - 1) / kTile, kScanTiles);
  uint32_t cw = 0, ch = 0;
  if (g_r.sSig) {
    D3D11_TEXTURE2D_DESC d{};
    g_r.sSig->GetDesc(&d);
    cw = d.Width, ch = d.Height;
  }
  if (g_r.sSigUav && tx <= cw && ty <= ch) return true;
  for (int u = 0; u < kViews; ++u)
    if (u != v && g_fv[u].seen && g_fv[u].scan && g_fv[u].cur) {  // its run still reads the signatures
      g_sigWait++;
      return false;
    }
  if (!g_s.dev) return false;
  D3D11_TEXTURE2D_DESC pd{};
  pd.Width = std::max(cw, SigTiles(bw));
  pd.Height = std::max(ch, SigTiles(bh));
  pd.MipLevels = pd.ArraySize = 1;
  pd.Format = DXGI_FORMAT_R32_UINT;
  pd.SampleDesc.Count = 1;
  pd.Usage = D3D11_USAGE_DEFAULT;
  pd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  ID3D11Texture2D* t = nullptr;
  ID3D11UnorderedAccessView* u = nullptr;
  if (FAILED(g_s.dev->CreateTexture2D(&pd, nullptr, &t)) || !t || FAILED(g_s.dev->CreateUnorderedAccessView(t, nullptr, &u)) ||
      !u) {
    RelP(t);
    if (g_sigFail++ == 0) Log("symbology: scan signature texture %ux%u not created; the scan waits", pd.Width, pd.Height);
    return false;
  }
  RelP(g_r.sSigUav);
  RelP(g_r.sSig);
  g_r.sSig = t, g_r.sSigUav = u;
  g_sigMade++;
  Log("symbology: scan signatures %ux%u tiles R32_UINT, %.2f MB (view %d, %ux%u px; was %ux%u)", pd.Width, pd.Height,
      double(pd.Width) * pd.Height * 4 / 1e6, v, bw, bh, cw, ch);
  return true;
}

// OverlayHDRPass begin of HMD view v (fixation_depth.h's boundary callback, first in the boundary).
// One view per frame, one sixteenth of its rows. All rows visited
// once per 64 frames, including a partial final strip.
inline void SampleStrip(FrameView& f, uint64_t frame, int v, uint32_t height) {
  if (frame % 4 != static_cast<unsigned>(v)) return;
  const unsigned i = (frame / 4) % 16;
  f.firstRow = i * height / 16;
  f.rows = (i + 1) * height / 16 - f.firstRow;
}
// late: the record begins at the OverlayLDRPass (LateBegin), the view had no OverlayHDRPass.
void PassBegin(int v, bool late = false) {
  if (v < 0 || v >= kViews || !Ready()) return;
  if (!RenderPoint()) {
    g_noRenderPoint++;
    return;
  }
  CpuScope cpu(kCWin);
  FrameView& fv = g_fv[v];
  if (fv.seen) return;  // (a second OverlayHDRPass of the view in one frame: the first one's record stands)
  const bool dlssFirst = fv.preDlss;
  fv = FrameView{};
  fv.seen = true;
  // What the OverlayHDRPass draws after an OverlayHDRPassDLSS is DCS's HDR before the tone map as ever: its E is taken
  // (GitHub #64: without HUD_MFD_after_DLSS the AH-64D's helmet comes this way; 0.7.8 refused every view).
  fv.dlssFirst = dlssFirst;
  fv.preDlss = late && dlssFirst;
  if (const uint32_t rg = g_resetGen.load(std::memory_order_acquire); rg != g_lastResetGen) {
    g_lastResetGen = rg;
    ResetLearn();
  }
  Learn& L = g_l[v];
  const Pack pk = FramePack();
  if (!L.HasBox()) {  // the target is learnt at the replay's first record; windows from the next frame on
    fv.armed = fv.learnOnly = true;
    ckipd::ocpu::g_symViews |= 1u << v;
    return;
  }
  fv.pose = DrawnPose(v);
  const bool learnt = L.col.ok || HelmetExtent(L, g_frameN).ok;
  fv.scan = ScanDue(L, g_frameN, v, learnt);  // R101: + every kScanFallback frames in the fallback / overflow
  if (fv.scan && !EnsureSig(v, L.bw, L.bh)) fv.scan = false;  // f7: not now (stays due: L.scanReq / lastScan kept)
  if (fv.scan) {
    L.scanReq = false;
    L.lastScan = g_frameN;
    g_scans++;
  }
  // Scene overlays: with every scan and every 8th frame; one periphery view per frame while searching.
  fv.probe = v < 2 && !g_testNoVeil && (g_veil.search ? (g_frameN & 1) == static_cast<uint64_t>(v)
                                     : fv.scan || (g_frameN + static_cast<uint64_t>(v) * 4) % kVeilEvery == 0);
  double head[3], centre[3];
  const bool headOk = FrameHeadDir(head);  // R2 #3: the cut window's centre
  // Keep the normal learner independent of the experiment (instant return
  // to the original hold/clip). Full bounds also cover a sudden gaze jump.
  const uint32_t normal = g_r.sCap[g_two || v >= 2], cap = CutCap(v, L, normal, pk.cap[v]);
  // REVIEW_R3 #1: a focus view with eye tracking centres it on the gaze (the periphery and the larger window on the head)
  const double* ctr =
      WindowCentreDir(v, fv.pose, v >= 2 ? FrameGaze(v) : nullptr, headOk ? head : nullptr, centre, cap > normal);
  WinOut w = DecideWindow(L, fv.pose, L.bw, L.bh, cap, g_frameN, ctr, g_veil.search, cap > normal);
  if (cap > normal) w = SpreadWindow(w, L.bw, L.bh, cap);
  // (searching: the HUD's window alone, the helmet's symbols stay in the image)
  if ((g_testVeil & 2) && g_veil.search) w = WinOut{};
  const bool whole = !g_veil.search && (g_frameFlags & kWhole) && WholeView(g_frameFlags, g_helmetViews.load(), v, L, pk.cap[v]);
  if (whole) w = {true, false, 0, 0, L.bw, L.bh};
  if ((g_frameN + static_cast<uint64_t>(v)) % 64 == 0) {  // the centre for the log, sampled (a projection per view)
    int cx = -1, cy = -1;
    bool onAxis = false;
    HeadPixel(fv.pose, L.bw, L.bh, ctr, cx, cy, &onAxis);
    if (cx >= 0) {  // REVIEW_R5 #14: a head or gaze direction outside the view fell back to the axis: said so
      g_ctrX[v].store(cx, std::memory_order_relaxed), g_ctrY[v].store(cy, std::memory_order_relaxed);
      g_ctrSrc[v].store(!ctr || onAxis ? 3 : ctr == centre ? 2 : 1, std::memory_order_relaxed);
    }
  }
  if (w.overflow) {
    fv.overflow = true;
    g_overflows++;
  } else if (w.any) {
    fv.win = true;
    fv.wx = w.x, fv.wy = w.y, fv.ww = w.w, fv.wh = w.h;
    fv.hudOnly = g_veil.search || (!whole && L.hudOnly);
    fv.clip = !whole && L.helClip;
    fv.helFirst = !whole && L.helFirst;
    g_viewsWin++;
    if (fv.hudOnly && !g_veil.search) g_hudOnlyViews++;
    if (fv.clip) g_helClipViews++;  // #64
    if (fv.helFirst) g_helFirstViews++;  // #64 R2 #4
    if (L.recent) g_recentViews++;
  }
  fv.obsWinL = L.obsWinL, fv.obsViewL = L.obsViewL, fv.obsWinR = L.obsWinR, fv.obsViewR = L.obsViewR;  // R101
  fv.armed = fv.win || fv.scan || (g_veil.search && fv.probe);
  if (!fv.armed) return;
  if (g_frameFlags & kDiag) SampleStrip(fv, g_frameN, v, L.bh);
  WriteConstants(v, fv, L, pk);
  ckipd::ocpu::g_symViews |= 1u << v;
}

// The first record of the view's replay: DCS's HDR target as bound (RTV 0) and the viewport. A new target or box is
// learnt; this frame then does nothing more for the view when the box's size changed (the window was chosen for the
// old one).
void CheckTarget(int v) {
  FrameView& fv = g_fv[v];
  Learn& L = g_l[v];
  fv.tgtChecked = true;
  ID3D11DeviceContext* c = g_s.ctx;
  ID3D11RenderTargetView* rtv = nullptr;
  c->OMGetRenderTargets(1, &rtv, nullptr);
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  c->RSGetViewports(&nvp, &vp);
  const uint32_t bx = static_cast<uint32_t>(std::max(0.0f, vp.TopLeftX)), by = static_cast<uint32_t>(std::max(0.0f, vp.TopLeftY));
  const uint32_t bw = static_cast<uint32_t>(vp.Width), bh = static_cast<uint32_t>(vp.Height);
  // R99: the RTV the target was learnt through, the same box: nothing to look up (a view's resource and format are
  // fixed at its creation, and the reference held keeps its pointer from being reused).
  if (rtv && rtv == L.rtv && L.tgtOk && nvp && bx == L.bx && by == L.by && bw == L.bw && bh == L.bh) {
    rtv->Release();
    return;
  }
  ID3D11Resource* res = nullptr;
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  if (rtv) {
    rtv->GetResource(&res);
    rtv->GetDesc(&rd);
  }
  bool ok = res && nvp && bw && bh && rd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT &&
            rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && rd.Texture2D.MipSlice == 0;
  if (ok && res == L.tex && L.tgtOk && bx == L.bx && by == L.by && bw == L.bw && bh == L.bh) {
    res->Release();
    RelP(L.rtv);  // R99: another RTV of the same target: remembered for the next frame's check
    L.rtv = rtv;
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  if (ok) {
    ID3D11Texture2D* t2 = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t2))) && t2) {
      t2->GetDesc(&td);
      t2->Release();
      ok = td.SampleDesc.Count == 1 && (td.BindFlags & D3D11_BIND_SHADER_RESOURCE) && td.ArraySize == 1 &&
           bx + bw <= td.Width && by + bh <= td.Height && ViewFits(bw, bh);
    } else {
      ok = false;
    }
  }
  const bool sameSize = L.HasBox() && bw == L.bw && bh == L.bh && bx == L.bx && by == L.by;
  RelP(L.srv);
  RelP(L.tex);
  RelP(L.rtv);
  L.tgtOk = false;
  if (ok) {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MostDetailedMip = 0;
    sd.Texture2D.MipLevels = 1;
    if (SUCCEEDED(g_r.dev->CreateShaderResourceView(res, &sd, &L.srv)) && L.srv) {
      L.tex = res;
      res = nullptr;  // the reference moves into L.tex
      L.sub = 0;
      if (!sameSize) ForgetHelmet(L);  // view pixels of another size
      L.bx = bx, L.by = by, L.bw = bw, L.bh = bh;
      L.tgtOk = true;
      L.boxOk = false;
      L.rtv = rtv;  // R99: the reference moves into L.rtv
      rtv = nullptr;
      g_b.cbValid[v] = g_b.psValid[v] = false;
      g_tgtLearns++;
    }
  }
  if (res) res->Release();
  if (rtv) rtv->Release();
  if (!L.tgtOk) g_noTarget++;
  // A new target of the same box keeps this frame's window; anything else waits for the next frame.
  if (!(L.tgtOk && sameSize) || fv.learnOnly) fv.tgtBad = true;
}

// R99: one of our dispatches on DCS's context during its overlay replay or right after its tone-map draw, leaner than
// covl::RunOv (the profile, 5090 HW pipeline: RunOv 1.09 us of the records stage's 1.8 us per transition):
//  - DCS's target `hdr` is bound (the replay's RTV 0, CheckTarget; the tone map's RTV 0, LdrSrv), so the OM targets are
//    taken off and put back unconditionally: no GetResource / Release over the eight RTV slots to find the conflict
//    (with nothing bound the put-back is the same state, so this is exact either way);
//  - only the slots our shaders use are saved and set: b0 (b1 is not ours to clear), t0-t1, u0-u2 in one call each;
//  - no separate nulling of t0-t1 after the dispatch: the put-back of DCS's t0-t1 comes before the OM targets.
// Every binding touched is put back exactly, as RunOv (constant-buffer offsets through ID3D11DeviceContext1 included).
void RunSym(ID3D11ComputeShader* cs, ID3D11Buffer* cb, ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1,
            ID3D11UnorderedAccessView* u0, ID3D11UnorderedAccessView* u1, ID3D11UnorderedAccessView* u2, UINT gx, UINT gy,
            bool unbindOm) {
  ID3D11DeviceContext* c = g_s.ctx;
  ID3D11DeviceContext1* c1 = g_s.ctx1;
  ID3D11ComputeShader* sCs = nullptr;
  ID3D11ClassInstance* sInst[256];
  UINT nInst = 256;
  c->CSGetShader(&sCs, sInst, &nInst);
  if (nInst > 256) nInst = 256;
  ID3D11Buffer* sCb = nullptr;
  UINT cbFirst = 0, cbNum = 0;
  bool cbOff = false;
  if (c1) {
    c1->CSGetConstantBuffers1(0, 1, &sCb, &cbFirst, &cbNum);
    cbOff = sCb && !(cbFirst == 0 && (cbNum == 4096 || cbNum == 0));
  } else {
    c->CSGetConstantBuffers(0, 1, &sCb);
  }
  ID3D11ShaderResourceView* sSrv[2] = {};
  c->CSGetShaderResources(0, 2, sSrv);
  ID3D11UnorderedAccessView* sUav[3] = {};
  c->CSGetUnorderedAccessViews(0, 3, sUav);
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  if (unbindOm) {
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
    c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr);
  }
  const UINT keep[3] = {static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1)};
  c->CSSetShader(cs, nullptr, 0);
  c->CSSetConstantBuffers(0, 1, &cb);
  ID3D11UnorderedAccessView* us[3] = {u0, u1, u2};
  c->CSSetUnorderedAccessViews(0, 3, us, keep);  // before the SRVs (a target of DCS's left at a CS UAV is displaced)
  ID3D11ShaderResourceView* ts[2] = {t0, t1};
  c->CSSetShaderResources(0, 2, ts);
  c->Dispatch(gx, gy, 1);
  c->CSSetUnorderedAccessViews(0, 3, sUav, keep);
  c->CSSetShaderResources(0, 2, sSrv);
  if (cbOff && c1)
    c1->CSSetConstantBuffers1(0, 1, &sCb, &cbFirst, &cbNum);
  else
    c->CSSetConstantBuffers(0, 1, &sCb);
  c->CSSetShader(sCs, nInst ? sInst : nullptr, nInst);
  if (unbindOm) {
    UINT n = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
      if (rtv[i]) n = i + 1;
    c->OMSetRenderTargetsAndUnorderedAccessViews(n, rtv, dsv, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr, nullptr);
    for (auto* r : rtv)
      if (r) r->Release();
    if (dsv) dsv->Release();
  }
  if (sCs) sCs->Release();
  for (UINT i = 0; i < nInst; ++i)
    if (sInst[i]) sInst[i]->Release();
  if (sCb) sCb->Release();
  for (auto* v : sSrv)
    if (v) v->Release();
  for (auto* u : sUav)
    if (u) u->Release();
}

// R97: a helmet (type 2) run is accumulated only outside the HUD-only fallback; its scan runs either way (the helmet's
// extent is learnt from the scans while it is left out).
// #64 R2 #4: a HUD (type 1) run likewise only outside the helmet-first fallback.
// Scene overlays: the view's box and the slot (or the window) for one dispatch of kVeilHlsl.
void VeilCb(const Learn& L, const FrameView& fv, int slot) {
  const uint32_t c[12] = {L.bx, L.by, L.bw, L.bh, static_cast<uint32_t>(kStatVeil + slot * kVeilU), 0, 0, 0,
                          L.bx + fv.wx, L.by + fv.wy, fv.ww, fv.wh};
  g_s.ctx->UpdateSubresource(g_b.veilCb, 0, nullptr, c, 0, 0);
}
ID3D11ShaderResourceView* VeilSrc(int v) { return v == g_lateView ? g_l[v].lateSrv : g_l[v].srv; }
void VeilOpen(int v, int slot) {
  g_fv[v].slot = slot;
  int op;
  TsBegin(op, kGScan);
  VeilCb(g_l[v], g_fv[v], slot);
  RunSym(g_b.cs[12], g_b.veilCb, VeilSrc(v), nullptr, g_b.veilUav, nullptr, nullptr, 32, 32, true);
  TsEnd(op);
}
// A run of helmet records begins: as a whole, or (searching) one element that is asked for in this frame.
void VeilStart(int v) {
  FrameView& fv = g_fv[v];
  fv.slot = -1;
  fv.hel = true;
  if (!fv.probe) return;
  if (!g_veil.search) {
    fv.ran = true;
    VeilOpen(v, v);
    return;
  }
  if (!fv.elem || g_veil.nSlot >= kVeilSlots) return;
  for (int i = 0; i < g_veil.nSlot; ++i)
    if (g_veil.slotKey[i] == fv.elem) return;  // (drawn twice: judged by its first run)
  g_veil.slotKey[g_veil.nSlot] = fv.elem;
  VeilOpen(v, g_veil.nSlot++);
}
// A known element begins: asked again now and then. It stays in the image while the answer is on its way.
void VeilAgain(int v) {
  FrameView& fv = g_fv[v];
  fv.slot = -1;
  const int i = g_veil.Find(fv.elem);
  if ((g_testVeil & 4) || v >= 2 || i < 0 || g_veil.search || g_frameN < g_veil.e[i].check || g_veil.nSlot >= kVeilSlots) return;
  g_veil.e[i].check = g_frameN + g_veilCheck;
  g_veil.slotKey[g_veil.nSlot] = fv.elem;
  VeilOpen(v, g_veil.nSlot++);
}
void VeilEnd(int v) {
  FrameView& fv = g_fv[v];
  if (fv.slot < 0) return;
  int op;
  TsBegin(op, kGScan);
  VeilCb(g_l[v], fv, fv.slot);
  RunSym(g_b.cs[13], g_b.veilCb, VeilSrc(v), g_b.veilSrv, nullptr, g_b.statUav, nullptr, 32, 32, true);
  TsEnd(op);
  fv.slot = -1;
}
// The element of a helmet record. True: a known overlay. next: searching, another run begins with it.
bool VeilRecord(int v, bool& next) {
  FrameView& fv = g_fv[v];
  const uint64_t k = VeilKey();
  if (g_veil.n && g_veil.Known(k, g_frameN)) {
    next = fv.cur == kVeil && k != fv.elem;  // (each by itself: two halves of a glass, or one wrongly taken for one)
    fv.next = k;
    return true;
  }
  if (g_veil.search && fv.probe) {
    if (g_veil.list.size() < 512 && (g_veil.list.empty() || g_veil.list.back() != k)) g_veil.list.push_back(k);
    fv.next = g_veil.Picked(v, k) ? k : 0;
    next = fv.cur == 2 && fv.next != fv.elem;
  }
  return false;
}
// A tint over symbols the view has already accumulated: they are in the image dimmed by it.
void DimStart(int v) {
  FrameView& fv = g_fv[v];
  const Learn& L = g_l[v];
  g_veilRuns++;
  VeilAgain(v);
  fv.dim = fv.win && fv.accInit;
  if (!fv.dim) return;
  const D3D11_BOX b{L.bx + fv.wx, L.by + fv.wy, 0, L.bx + fv.wx + fv.ww, L.by + fv.wy + fv.wh, 1};
  g_s.ctx->CopySubresourceRegion(g_r.sPre, 0, 0, 0, 0, L.tex, L.sub, &b);
}
void DimEnd(int v) {
  FrameView& fv = g_fv[v];
  VeilEnd(v);
  if (!fv.dim) return;
  fv.dim = false;
  g_veilDims++;
  VeilCb(g_l[v], fv, 0);
  RunSym(g_b.cs[14], g_b.veilCb, g_l[v].srv, g_r.sPreSrv, g_r.sAccUav, nullptr, nullptr, (fv.ww + 7) / 8, (fv.wh + 7) / 8, true);
}
// The open helmet run's class to the shader (atl.w bit 4).
void FixedConstants(int v, bool on) {
  uint32_t* const p = g_b.cbLast[v];
  if (!g_b.cbValid[v] || ((p[7] & 16u) != 0) == on) return;
  p[7] ^= 16u;
  g_s.ctx->UpdateSubresource(g_b.cb[v], 0, nullptr, p, 0, 0);
}
// A helmet record: noted, and whether its symbol stands still. True: another run begins with it.
bool FixedRecord(int v, int t) {
  if (!ckipd::ocpu::g_symWantPlace) return false;
  FrameView& fv = g_fv[v];
  const uint64_t k = VeilKey();
  g_fixed[v].Note(k, ckipd::ocpu::g_symPlace);
  ckipd::ocpu::g_symPlace.ok = false;
  const bool fixed = g_fixed[v].Turning() && g_fixed[v].Fixed(k);
  if (fv.cur == t && (fixed == fv.fixed || fv.turns >= kFixedTurns)) return false;
  if (fv.cur == t) ++fv.turns;
  const bool next = fv.cur == t;
  fv.fixedNext = fixed;
  return next;
}
inline bool AccRun(const FrameView& fv, int t) { return fv.win && (t == 1 ? !fv.helFirst : !fv.hudOnly); }
// Staggered diagnostic strips only. Grow only, never wait on a
// readback. The four unused words of the existing stats ring carry counts.
bool DiagSnapshot(const Learn& l, const FrameView& f) {
  for (int i = 8; i < 10; ++i)
    if (!g_b.cs[i] && (g_blob[i].empty() ||
        FAILED(g_r.dev->CreateComputeShader(g_blob[i].data(), g_blob[i].size(), nullptr, &g_b.cs[i])))) return false;
  if (g_b.diagW < l.bw || g_b.diagH < f.rows) {
    RelP(g_b.diagSrv);
    RelP(g_b.diag);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = std::max(g_b.diagW, l.bw);
    d.Height = std::max(g_b.diagH, (l.bh + 15) / 16);
    d.SampleDesc.Count = d.ArraySize = d.MipLevels = 1;
    d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    g_b.diagW = g_b.diagH = 0;
    if (FAILED(g_r.dev->CreateTexture2D(&d, nullptr, &g_b.diag)) ||
        FAILED(g_r.dev->CreateShaderResourceView(g_b.diag, nullptr, &g_b.diagSrv))) return false;
    g_b.diagW = d.Width;
    g_b.diagH = d.Height;
  }
  const D3D11_BOX src{l.bx, l.by + f.firstRow, 0, l.bx + l.bw, l.by + f.firstRow + f.rows, 1};
  g_s.ctx->CopySubresourceRegion(g_b.diag, 0, 0, 0, 0, l.tex, l.sub, &src);
  return true;
}
void RunStart(int v, int t) {
  if (t == kVeil) return DimStart(v);
  FrameView& fv = g_fv[v];
  const Learn& L = g_l[v];
  const bool scan = fv.scan && !(t == 2 && g_veil.search);  // (the overlay is among them)
  ID3D11DeviceContext* c = g_s.ctx;
  int op;
  fv.sample = fv.rows && DiagSnapshot(L, fv);
  if (AccRun(fv, t)) {
    TsBegin(op, kGCopy);
    const D3D11_BOX b{L.bx + fv.wx, L.by + fv.wy, 0, L.bx + fv.wx + fv.ww, L.by + fv.wy + fv.wh, 1};
    c->CopySubresourceRegion(g_r.sPre, 0, 0, 0, 0, L.tex, L.sub, &b);
    TsEnd(op);
  }
  if (scan) {
    TsBegin(op, kGScan);
    const uint32_t tx = std::min((L.bw + kTile - 1) / kTile, kScanTiles), ty = std::min((L.bh + kTile - 1) / kTile, kScanTiles);
    RunSym(g_b.cs[4], g_b.cb[v], L.srv, nullptr, g_r.sSigUav, g_b.statUav, nullptr, (tx + 7) / 8, (ty + 7) / 8, true);
    TsEnd(op);
  }
  if (t == 2) VeilStart(v);
}
void RunEnd(int v, int t) {
  if (t == kVeil) return DimEnd(v);
  FrameView& fv = g_fv[v];
  const Learn& L = g_l[v];
  const bool scan = fv.scan && !(t == 2 && g_veil.search);
  int op;
  if (t == 2) VeilEnd(v);
  if (AccRun(fv, t)) {
    if (t == 2) FixedConstants(v, fv.fixed), g_fixedRuns += fv.fixed;
    TsBegin(op, kGAcc);
    RunSym(g_b.cs[(t == 2 ? 2 : 0) + (fv.accInit ? 1 : 0)], g_b.cb[v], L.srv, g_r.sPreSrv, g_r.sAccUav, g_b.statUav,
           g_r.scuav[g_f.slot], (fv.ww + 7) / 8, (fv.wh + 7) / 8, true);
    TsEnd(op);
    fv.accInit = true;
  }
  if (scan) {
    TsBegin(op, kGScan);
    const uint32_t tx = std::min((L.bw + kTile - 1) / kTile, kScanTiles), ty = std::min((L.bh + kTile - 1) / kTile, kScanTiles);
    RunSym(g_b.cs[t == 2 ? 6 : 5], g_b.cb[v], L.srv, nullptr, g_r.sSigUav, g_b.statUav, nullptr, (tx + 7) / 8,
           (ty + 7) / 8, true);
    TsEnd(op);
  }
  if (fv.sample)
    RunSym(g_b.cs[7 + t], g_b.cb[v], L.srv, g_b.diagSrv, nullptr, g_b.statUav, nullptr,
           (L.bw + 7) / 8, (fv.rows + 7) / 8, true);
  ++fv.runs;
  g_runs++;
}

// A late helmet's target at each helmet run (a pass may hold more than one replay): RTV 0 and the viewport, as CheckTarget. 8-bit RGBA only, and
// the same box as the view's window was chosen in. A view without a box learns it here (its windows start next frame).
void CheckLate(int v) {
  FrameView& fv = g_fv[v];
  Learn& L = g_l[v];
  ID3D11DeviceContext* c = g_s.ctx;
  ID3D11RenderTargetView* rtv = nullptr;
  c->OMGetRenderTargets(1, &rtv, nullptr);
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  c->RSGetViewports(&nvp, &vp);
  const uint32_t bx = static_cast<uint32_t>(std::max(0.0f, vp.TopLeftX)), by = static_cast<uint32_t>(std::max(0.0f, vp.TopLeftY));
  const uint32_t bw = static_cast<uint32_t>(vp.Width), bh = static_cast<uint32_t>(vp.Height);
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  if (rtv && rtv != L.lateRtv) {
    RelP(L.lateRtv);
    RelP(L.lateSrv);
    RelP(L.lateTex);
    ID3D11Resource* res = nullptr;
    rtv->GetResource(&res);
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rtv->GetDesc(&rd);
    fmt = rd.Format;
    ID3D11Texture2D* t2 = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t2))) && t2) {
      t2->GetDesc(&td);
      t2->Release();
    }
    // (UNORM_SRGB through a typeless texture: the bytes are the same; the view below reads them as they are)
    const bool ok = (fmt == DXGI_FORMAT_R8G8B8A8_UNORM || fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) &&
                    rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && rd.Texture2D.MipSlice == 0 &&
                    td.SampleDesc.Count == 1 && td.ArraySize == 1 && (td.BindFlags & D3D11_BIND_SHADER_RESOURCE);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    if (ok && SUCCEEDED(g_r.dev->CreateShaderResourceView(res, &sd, &L.lateSrv)) && L.lateSrv) {
      L.lateTex = res;
      res = nullptr;
      L.lateRtv = rtv;
      rtv->AddRef();
    }
    if (res) res->Release();
  }
  D3D11_TEXTURE2D_DESC td{};
  if (L.lateTex) static_cast<ID3D11Texture2D*>(L.lateTex)->GetDesc(&td);
  const bool usable = rtv && L.lateSrv && nvp && bw && bh && bx + bw <= td.Width && by + bh <= td.Height &&
                      ViewFits(bw, bh);
  if (rtv) rtv->Release();
  const bool sameBox = L.HasBox() && bx == L.bx && by == L.by && bw == L.bw && bh == L.bh;
  if (usable && !sameBox && (!L.tgtOk || fv.lateOnly)) {
    ForgetHelmet(L);  // view pixels of another size
    RelP(L.srv);      // (lateOnly: no OverlayHDRPass any more, its box is of an earlier mission or resolution)
    RelP(L.tex);
    RelP(L.rtv);
    L.tgtOk = false;
    L.bx = bx, L.by = by, L.bw = bw, L.bh = bh;
    L.boxOk = true;
    g_b.cbValid[v] = g_b.psValid[v] = false;
  }
  fv.lateBad = !usable || !sameBox || fv.learnOnly;
  const bool foreign = !usable || (L.tgtOk && !sameBox);
  if (foreign) g_lateBad++;
  else if (fv.lateBad) g_lateLeft[kLeftNew]++;
  if (const int note = foreign ? 2 : 1; !(g_lateNote.load() & note)) {
    g_lateNote.fetch_or(note);
    Log("symbology: helmet symbols drawn after the tone map (view %d): target %ux%u, viewport %u,%u %ux%u: %s", v,
        td.Width, td.Height, bx, by, bw, bh,
        foreign ? "not taken (another format, or another box than the view's)" : "taken");
  }
}
// t: 2 the helmet's symbols, kVeil a known scene overlay (only asked again; symbols already taken are not dimmed by it:
// they were drawn before the glass, an order no module with a late helmet has).
void RunStartLate(int v, int t) {
  if (t == kVeil) return VeilAgain(v);
  FrameView& fv = g_fv[v];
  const Learn& L = g_l[v];
  int op;
  if (!AccRun(fv, 2)) {
    g_lateLeft[g_veil.search ? kLeftSearch : fv.overflow ? kLeftLarge : fv.win ? kLeftHud : kLeftNew]++;
  } else if (!EnsureLatePre(std::max({g_r.sCap[0], g_r.sCap[1], g_r.wide.side}))) {
    g_lateLeft[kLeftMemory]++;
  } else {
    TsBegin(op, kGCopy);
    const D3D11_BOX b{L.bx + fv.wx, L.by + fv.wy, 0, L.bx + fv.wx + fv.ww, L.by + fv.wy + fv.wh, 1};
    g_s.ctx->CopySubresourceRegion(g_lp.tex, 0, 0, 0, 0, L.lateTex, 0, &b);
    TsEnd(op);
    fv.late = true;
  }
  if (fv.scan && !g_veil.search) {
    TsBegin(op, kGScan);
    const uint32_t tx = std::min((L.bw + kTile - 1) / kTile, kScanTiles), ty = std::min((L.bh + kTile - 1) / kTile, kScanTiles);
    RunSym(g_b.cs[4], g_b.cb[v], L.lateSrv, nullptr, g_r.sSigUav, g_b.statUav, nullptr, (tx + 7) / 8, (ty + 7) / 8, true);
    TsEnd(op);
  }
  VeilStart(v);
}
void RunEndLate(int v, int t) {
  if (t == kVeil) return VeilEnd(v);
  FrameView& fv = g_fv[v];
  const Learn& L = g_l[v];
  int op;
  VeilEnd(v);
  if (fv.late) {
    FixedConstants(v, fv.fixed), g_fixedRuns += fv.fixed;
    TsBegin(op, kGFinal);
    RunSym(g_b.cs[fv.written ? 11 : 10], g_b.cb[v], L.lateSrv, g_lp.srv, g_r.suav[g_f.slot], g_b.statUav,
           g_r.scuav[g_f.slot], (fv.ww + 7) / 8, (fv.wh + 7) / 8, true);
    TsEnd(op);
    fv.written = true;  // (the next run of the pass adds to it)
    g_lateRuns++;
  }
  if (fv.scan && !g_veil.search) {
    TsBegin(op, kGScan);
    const uint32_t tx = std::min((L.bw + kTile - 1) / kTile, kScanTiles), ty = std::min((L.bh + kTile - 1) / kTile, kScanTiles);
    RunSym(g_b.cs[6], g_b.cb[v], L.lateSrv, nullptr, g_r.sSigUav, g_b.statUav, nullptr, (tx + 7) / 8, (ty + 7) / 8, true);
    TsEnd(op);
  }
  ++fv.runs;
  g_runs++;
}
// A record of the view's OverlayLDRPass: helmet runs only.
void RecordLate(int v, int c9) {
  FrameView& fv = g_fv[v];
  bool next = false;
  int t = c9 == 2 ? 2 : 0;
  if (t && (g_veil.n || g_veil.search) && VeilRecord(v, next)) t = kVeil;
  if (t == 2 && FixedRecord(v, t)) next = true;
  if ((t == fv.cur && !next) || fv.lateBad || !Ready()) return;
  CpuScope cpu(kCRec);
  if (fv.cur) {
    RunEndLate(v, fv.cur);
    if (fv.cur == 2 && t != 2) g_lateAfter++;  // (a record drawn over the helmet would leave its light in E)
    fv.cur = 0;
  }
  if (t) {
    CheckLate(v);
    if (fv.lateBad) return;
    fv.elem = fv.next;
    fv.fixed = t == 2 && fv.fixedNext;
    RunStartLate(v, t);
  }
  fv.cur = t;
}
// The view's OverlayLDRPass begins. A view with its window (or a scan due) has its records reported; one without an
// OverlayHDRPass this frame (HUD_MFD_after_DLSS = false) begins its record here.
void LateBegin(int v) {
  if (!Ready() || !RenderPoint()) return;
  FrameView& fv = g_fv[v];
  if (!fv.seen) {
    PassBegin(v, true);
    fv.lateOnly = fv.seen;
    ckipd::ocpu::g_symViews &= ~(1u << v);
  }
  if (!fv.armed || fv.tgtBad || fv.cur) return;
  g_lateView = v;
  ckipd::ocpu::g_symViews |= 1u << (v + ckipd::ocpu::kSymLate);
}

// ovl_cpu.h's render point: a record of view v's replay, before DCS draws it (c9: its indicator type, -1 unreadable).
void Record(int v, int c9) {
  if (v < 0 || v >= kViews) return;
  if (v == g_lateView) return RecordLate(v, c9);
  FrameView& fv = g_fv[v];
  // #64: with SymbologyHelmetOnly a COLLIMATOR record counts as COMMON (left in the image: no run, no scan, no field)
  int t = c9 == 2 ? 2 : (c9 == 1 && !g_symHelmetOnly.load(std::memory_order_relaxed)) ? 1 : 0;
  bool next = false;  // another element of the same type while searching: a run of its own
  if (t == 2 && (g_veil.n || g_veil.search) && VeilRecord(v, next)) t = kVeil;
  if (t == 2 && FixedRecord(v, t)) next = true;
  if (!fv.armed || (fv.tgtChecked && (fv.tgtBad || (t == fv.cur && !next)))) return;  // most records: the same run (no QPC)
  if (!Ready()) return;
  CpuScope cpu(kCRec);
  if (!fv.tgtChecked) CheckTarget(v);
  if (fv.tgtBad) return;
  if (t == fv.cur && !next) return;
  if (fv.cur) RunEnd(v, fv.cur);
  fv.elem = fv.next;
  fv.fixed = t == 2 && fv.fixedNext;
  if (t) RunStart(v, t);
  fv.cur = t;
}
// The replay's end (ovl_cpu.h), and the pass end as a backstop: an open type 1 / 2 run ends.
void ReplayEnd(int v) {
  if (v < 0 || v >= kViews) return;
  FrameView& fv = g_fv[v];
  if (!fv.cur) return;
  if (fv.armed && !fv.tgtBad && Ready()) {
    CpuScope cpu(kCRec);
    if (v == g_lateView) RunEndLate(v, fv.cur);
    else RunEnd(v, fv.cur);
  }
  fv.cur = 0;
}

// fixation_depth.h's boundary callback, every kOther pass (begin and end) with the HMD ordinal at the time.
void Boundary(void* pass, bool begin, int v) {
  if (v < 0 || v >= kViews) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (begin) {
    if (strcmp(n, "OverlayHDRPass") == 0) {
      PassBegin(v);
      return;
    }
    if (strcmp(n, "OverlayLDRPass") == 0) {
      LateBegin(v);
      return;
    }
    if (strcmp(n, "OverlayHDRPassDLSS") == 0) {  // HUD_MFD_after_DLSS = false: the HUD went through DLSS
      g_fv[v].preDlss = true;
      return;
    }
    if (g_watch == v) {
      if (strcmp(n, "ToneMappingPass") == 0) {
        g_watch = -1;
      } else if (!strstr(n, "Histogram") && !strstr(n, "Luminance") && !strstr(n, "Adaptation") && !strstr(n, "Exposure")) {
        g_fv[v].untouched = false;  // a pass that may write the HDR between the overlay and the tone map (NVG?)
      }
    }
    return;
  }
  if (strcmp(n, "OverlayHDRPass") == 0 && g_fv[v].seen && !g_fv[v].overlayEnded) {
    ReplayEnd(v);
    g_fv[v].overlayEnded = true;
    ckipd::ocpu::g_symViews &= ~(1u << v);
    g_watch = v;
  }
  if (v == g_lateView && strcmp(n, "OverlayLDRPass") == 0) {
    ReplayEnd(v);
    g_lateView = -1;
    ckipd::ocpu::g_symViews &= ~(1u << (v + ckipd::ocpu::kSymLate));
  }
}
// A GBufferPass began with an overlay pass of ours still open (its end never came).
void Abort() {
  for (int v = 0; v < kViews; ++v)
    if (g_fv[v].cur) g_fv[v].cur = 0;
  g_lateView = -1;
  ckipd::ocpu::g_symViews = 0;
  g_watch = -1;
}

// color_pass.h, before view v's tone-map draw: its bindings when the view has E to evaluate this frame. t0: the
// draw's HDR source (DCS's tone map reads the target the overlay pass drew into: R94 pre_same).
bool ToneQuery(int v, ID3D11Resource* t0, cpass::SymBind* out) {
  if (v < 0 || v >= kViews || !Ready()) return false;
  FrameView& fv = g_fv[v];
  if (!fv.win || !fv.accInit || fv.tgtBad) return false;
  if (!fv.untouched) {
    g_touched++;
    return false;
  }
  if (fv.preDlss) {
    g_preDlss++;
    return false;
  }
  if (!t0 || t0 != g_l[v].tex) {
    g_preSame++;
    return false;
  }
  out->cb = g_b.psCb[v];
  out->acc = g_r.sAccSrv;
  out->out = g_r.suav[g_f.slot];
  return true;
}
// R97: color_pass.h, right before the draw with the second evaluation (its slots bound): the draw's GPU time.
void ToneDrawBegin(int v) {
  if (v < 0 || v >= kViews || !g_timed || !Ready() || !g_fv[v].win) return;
  TsBegin(g_fv[v].toneOp, kGTone);
}
// E = dec(F) - dec(C) over the window (cb: the view's compute constants; ldr: DCS's target, UNORM view). R97: only at
// the texels the class atlas marks (a type 1 / 2 run changed them; acc != 0 implies it): the 16-byte accumulator is
// read at ~8 % of the window instead of all of it.
void FinalizeE(ID3D11Buffer* cb, ID3D11ShaderResourceView* ldr, ID3D11Resource* ldrRes, ID3D11ShaderResourceView* acc,
               ID3D11UnorderedAccessView* atlas, ID3D11UnorderedAccessView* cls, uint32_t w, uint32_t h) {
  RunSym(g_b.cs[7], cb, ldr, acc, atlas, cls, nullptr, (w + 7) / 8, (h + 7) / 8, ldrRes != nullptr);  // R99
}
std::atomic<uint64_t> g_finalized{0}, g_noLdr{0};
// The target the tone map wrote (RTV 0, still bound right after the draw) as a UNORM shader resource.
ID3D11ShaderResourceView* LdrSrv(int v, ID3D11Resource** resOut) {
  Learn& L = g_l[v];
  ID3D11RenderTargetView* rtv = nullptr;
  g_s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  if (!rtv) return nullptr;
  ID3D11Resource* res = nullptr;
  rtv->GetResource(&res);
  rtv->Release();
  if (!res) return nullptr;
  if (res != L.ldr) {
    RelP(L.ldrSrv);
    RelP(L.ldr);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    if (FAILED(g_r.dev->CreateShaderResourceView(res, &sd, &L.ldrSrv)) || !L.ldrSrv) {
      res->Release();
      return nullptr;
    }
    L.ldr = res;
    res->AddRef();
  }
  *resOut = res;
  res->Release();  // (L.ldr holds it)
  return L.ldrSrv;
}
// color_pass.h, right after the swapped draw and its slots back: E finalized from DCS's bytes (else no E this frame).
void ToneDone(int v, bool written) {
  if (v < 0 || v >= kViews) return;
  FrameView& fv = g_fv[v];
  TsEnd(fv.toneOp);
  fv.toneOp = -1;
  fv.written = false;
  if (!written || !fv.win || !Ready()) return;
  CpuScope cpu(kCTone);
  ID3D11Resource* ldrRes = nullptr;
  ID3D11ShaderResourceView* ldr = LdrSrv(v, &ldrRes);
  if (!ldr) {
    g_noLdr++;
    return;
  }
  int op;
  TsBegin(op, kGFinal);
  FinalizeE(g_b.cb[v], ldr, ldrRes, g_r.sAccSrv, g_r.suav[g_f.slot], g_r.scuav[g_f.slot], fv.ww, fv.wh);
  TsEnd(op);
  fv.written = fv.toned = true;
  g_finalized++;
}
