// A view's capture on the render thread; a new set taken in, the layout
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// The frame (render thread)
// ---------------------------------------------------------------------------

// R69: what the commit needs to derive a view's DLSS jitter (this frame's gProj on the CPU, the viewport).
struct ProjNote {
  bool ok = false;
  double ox = 0, oy = 0, p00 = 0, p11 = 0, vw = 0, vh = 0;
};
struct Frame {
  bool begun = false, skipped = false;
  bool depth = false;  // R69: this frame writes the depth companion (both heartbeats fresh, depth textures made)
  bool motion = false;  // R70: this frame writes the motion companion
  bool sym = false;     // R95: this frame writes the symbology companion
  uint32_t motionMask = 0;
  cmv::MotionView mview[4] = {};  // revision 4: 2 / 3 the focus views
  bool focus = false, plane = false;  // revision 4: this frame copies the focus views' MVs / writes the depth plane
  bool camOk = false;   // R70: view 0's DCS camera (gViewInv: position row 3, forward row 2), for the cut check
  double camC[3] = {}, camF[3] = {};
  bool camOOk = false;  // R71: view 0's gOrigin (DCS's floating render origin), for the rebase check
  double camO[3] = {};
  int slot = -1, tsFrame = -1;
  uint64_t engineFrame = 0;
  uint32_t viewMask = 0, wantMask = 0, depthMask = 0;
  uint32_t motionOnlyMask = 0;  // review MEDIUM-1: focus views captured for their MVs alone (no mask / depth record)
  cm::MaskView view[4] = {};
  cdp::DepthView dview[4] = {};  // R69
  ProjNote proj[4] = {};         // R69
  double cpuUs = 0;
  uint32_t ovlDone = 0, ovlPre = 0, ovlMask = 0;  // R74b: overlay pass seen / pre signature taken / 128 applied, per view
};

// R69: DCS's submitted frame as the xrEndFrame hook read it (XrFrameEndInfo and its first projection layer).
struct XrFrameInfo {
  int64_t displayTime = 0;
  bool poses = false;  // space and the views below were read
  uint64_t space = 0;
  uint32_t viewCount = 0;
  float q[4][4] = {}, p[4][3] = {}, fov[4][4] = {};
};
Frame g_f;
#include "cockpit_time.h"  // R74a: content time per slot (xrLocateViews hook, model time)
#include "cockpit_overlay.h"  // R74b: mask v1.1, 128 = overlay symbology over the world
#include "symbology.h"  // R95: the symbology emission companion (windows, accumulation, the second tone map, commit)
// R70: what the next motion commit compares against (render thread): the previous committed motion slot.
struct MotionPrev {
  bool valid = false;
  uint64_t seq = 0, engineFrame = 0;
  int64_t displayTime = 0;
  uint32_t gen = 0;
  uint64_t cuts = 0;
  uint64_t ckBreaks = 0;  // ckipd::g_mvBreaks at the slot (the dual camera's stored previous shift dropped)
  float jit[4][2] = {};  // revision 4: the focus views' too
  bool jitOk[4] = {};
  bool camOk = false;
  double camC[3] = {}, camF[3] = {};
  bool camOOk = false;  // R71
  double camO[3] = {};
  bool poseOk[2] = {};
  float q[2][4] = {}, p[2][3] = {}, fov[2][4] = {};
};
MotionPrev g_mPrev;
uint32_t g_srcW[4] = {}, g_srcH[4] = {};  // the views' source sizes as last seen
bool g_relayout = false;
int g_tsNext = 0;
Run g_pend[4];
bool g_hasPend[4] = {};
ID3D11RenderTargetView* g_pendMv[4] = {};  // R70: the pending run's MV target (reference)

// The configured views the previous frame had (two HMD views: the periphery pair only).
// Revision 4: once CockpitMotionFocus was on, the focus views too (their runs give the focus MVs; 15. at the top).
uint32_t EffectiveViews() {
  const int n = g_s.lastHmdCount;
  const uint32_t views = g_views.load(std::memory_order_relaxed) | (g_focusViewsKept.load(std::memory_order_relaxed) ? 12u : 0u);
  return views & (n == 4 ? 15u : n == 2 ? 3u : 0u);
}

// Review MEDIUM-1: the views the mask and depth blocks publish: the configured ones of EffectiveViews. A focus view in
// EffectiveViews only because CockpitMotionFocus kept it is captured for the motion copy alone.
uint32_t MaskViews() { return EffectiveViews() & g_views.load(std::memory_order_relaxed); }

bool HasPending() { return g_hasPend[0] || g_hasPend[1] || g_hasPend[2] || g_hasPend[3]; }

void DropPending() {
  for (int i = 0; i < 4; ++i) {
    if (g_hasPend[i]) {
      ReleaseRun(g_pend[i]);
      g_hasPend[i] = false;
    }
    RelP(g_pendMv[i]);  // R70
  }
}

// CloseRun: HMD view idx's G-buffer run (hmdCount HMD views in the previous frame).
void NoteRun(const Run& r, int idx, int hmdCount, ID3D11RenderTargetView* mvRtv = nullptr) {
  // R102: the G-buffer camera in this engine frame, before view selection
  // for mask textures. Never carry axes across a missing CPU projection.
  if (symtr::Helmet() && symtr::g_frameNo == g_s.frame && r.cpuProj && idx >= 0 &&
      (hmdCount == 2 || hmdCount == 4) && idx < hmdCount && g_hmdOffset.load() == 0) {
    const auto& m = r.viewInv;
    symtr::Line("A %llu %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
                static_cast<unsigned long long>(g_s.frame), idx, m[0],m[1],m[2], m[4],m[5],m[6],
                m[8],m[9],m[10], m[12],m[13],m[14]);
  }
  if (!g_sIdle && hmdCount == 4 && r.cpuProj && g_hmdOffset.load() == 0) sym::NoteDrawnFov(idx, r.proj);
  const uint32_t cfgViews = g_views.load(std::memory_order_relaxed) | (g_focusViewsKept.load(std::memory_order_relaxed) ? 12u : 0u);
  if (g_idle || !Active() || idx < 0 || idx > 3 || !(cfgViews & (1u << idx))) return;
  if ((hmdCount != 2 && hmdCount != 4) || idx >= hmdCount || g_hmdOffset.load() != 0) {
    g_skipIdentity++;
    // #64 round 5: which rule, for which view and frame (rate-limited: 16 lines, then one every 30 s with the count of
    // those not logged; REVIEW_R3 #4: was one a second, ~3600 lines an hour in a persistent state such as a real HMD
    // offset or a steady CopyToHMDPass count other than 2 / 4)
    static uint32_t logged = 0;
    static uint64_t notLogged = 0;
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    if (logged < 16 || now - last >= 30000) {
      Log("cockpit mask: view %d of engine frame %llu not kept (identity): HMD views in the previous frame %d, HMD "
          "offset %d, this frame's CopyToHMDPass so far %d (%llu skips, %llu not logged since the last line)",
          idx, static_cast<unsigned long long>(g_s.frame), hmdCount, g_hmdOffset.load(), g_s.hmdOrd,
          static_cast<unsigned long long>(g_skipIdentity.load()), static_cast<unsigned long long>(notLogged));
      ++logged;
      notLogged = 0;
      last = now;
    } else {
      ++notLogged;
    }
    return;
  }
  if (g_hasPend[idx]) ReleaseRun(g_pend[idx]);
  g_pend[idx] = r;
  if (r.dsv) r.dsv->AddRef();
  if (r.cb) r.cb->AddRef();
  g_hasPend[idx] = true;
  RelP(g_pendMv[idx]);  // R70: the run's MV target, for the motion copy of views 0 / 1 (revision 4: 2 / 3 too)
  if (mvRtv && (idx < 2 || FocusMotionWanted()) && MotionWanted()) {
    g_pendMv[idx] = mvRtv;
    mvRtv->AddRef();
  }
}

// GPU timing of older frames (DONOTFLUSH; never waits).
void PollTiming() {
  ID3D11DeviceContext* c = g_s.ctx;
  if (!c) return;
  for (int f = 0; f < kTsFrames; ++f) {
    if (!g_r.tsPending[f] || !g_r.dj[f]) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    if (c->GetData(g_r.dj[f], &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    double us = 0;
    bool ok = !dj.Disjoint && dj.Frequency > 0;
    for (int v = 0; v < 4 && ok; ++v) {
      if (!g_r.tsUsed[f][v]) continue;
      UINT64 a = 0, b = 0;
      if (c->GetData(g_r.ts[f][v][0], &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
          c->GetData(g_r.ts[f][v][1], &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) {
        ok = false;
        break;
      }
      us += (b >= a ? b - a : 0) * 1e6 / static_cast<double>(dj.Frequency);
    }
    g_r.tsPending[f] = false;
    for (bool& u : g_r.tsUsed[f]) u = false;
    if (!ok) continue;
    std::lock_guard<std::mutex> lock(g_statMutex);
    g_gpuUsSum += us;
    g_gpuUsMax = std::max(g_gpuUsMax, us);
    ++g_gpuN;
  }
}

// The frame's slot, at its first capture.
bool BeginFrame() {
  if (g_f.begun) return !g_f.skipped;
  g_f = Frame{};
  g_f.begun = true;
  g_f.engineFrame = g_s.frame;
  g_f.wantMask = MaskViews();  // review MEDIUM-1
  g_f.depth = !g_dIdle && DepthWanted() && g_r.haveDepth && g_dview.load() != nullptr;  // R69
  g_f.motion = !g_mIdle && MotionWanted() && g_r.haveMotion && g_mview.load() != nullptr;  // R70
  g_f.focus = g_f.motion && g_r.haveFocus && FocusMotionWanted();  // revision 4
  g_f.plane = g_f.motion && g_r.havePlane && PlaneWanted();
  g_f.sym = !g_sIdle && SymWanted() && g_r.haveSym && g_sview.load() != nullptr;  // R95
  sym::g_two = g_s.lastHmdCount == 2;
  if (const int note = g_symVramNote.exchange(0)) {  // R97 (Dev): DXGI's local usage when the export turned on / off
    const int64_t u = LocalUsageBytes(g_r.dev);
    Log("cockpit mask: SymbologyExport %s; DXGI local usage %.1f MB (process-wide; the set is made / held by the next "
        "install)",
        note == 1 ? "on" : "off", u >= 0 ? u / 1e6 : -1.0);
  }
  sym::FrameBegin();
  uint64_t seqs[kSlots];
  for (int i = 0; i < kSlots; ++i) seqs[i] = g_hdr.slot[i].maskSeq;
  const uint64_t released = g_r.rel ? g_r.rel->GetCompletedValue() : 0;
  g_f.slot = PickSlot(seqs, released == UINT64_MAX ? 0 : released);  // UINT64_MAX: device removed
  if (g_f.slot < 0) {
    g_f.skipped = true;
    g_skipBusy++;
    return false;
  }
  const int f = g_tsNext;
  if (qvcost::On() && !g_r.tsPending[f] && g_r.dj[f]) {
    g_f.tsFrame = f;
    g_tsNext = (g_tsNext + 1) % kTsFrames;
    g_s.ctx->Begin(g_r.dj[f]);
  }
  return true;
}

// Samples pending view idx into the frame's slot. point: 0 WaterSeaPass end, 1 GBufferLightingPass begin, 2 a
// Transparent* pass begin, 3 another flush point.
// R70: DCS's MV target as an SRV (cached per resource); null when it is not a 2D texture with a shader-resource bind.
ID3D11ShaderResourceView* MvSrvOf(ID3D11RenderTargetView* rtv, UINT& w, UINT& h, bool& rgba) {
  ID3D11Resource* res = nullptr;
  rtv->GetResource(&res);
  if (!res) return nullptr;
  static uint64_t useClock = 0;
  ++useClock;
  for (auto& m : g_r.mvSrv)
    if (m.res == res && m.srv) {
      res->Release();
      m.used = useClock;
      w = m.w;
      h = m.h;
      rgba = m.rgba;
      return m.srv;
    }
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rtv->GetDesc(&rd);
  ID3D11Texture2D* t = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) {
    res->Release();
    return nullptr;
  }
  t->GetDesc(&td);
  t->Release();
  if (!(td.BindFlags & D3D11_BIND_SHADER_RESOURCE) || td.SampleDesc.Count != 1) {
    res->Release();
    return nullptr;
  }
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.Format = rd.Format;
  sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sd.Texture2D.MostDetailedMip = 0;
  sd.Texture2D.MipLevels = 1;
  ID3D11ShaderResourceView* srv = nullptr;
  if (FAILED(g_r.dev->CreateShaderResourceView(res, &sd, &srv)) || !srv) {
    res->Release();
    return nullptr;
  }
  auto* slot = &g_r.mvSrv[0];
  for (auto& m : g_r.mvSrv)
    if (m.used < slot->used) slot = &m;
  RelP(slot->srv);
  RelP(slot->res);
  slot->res = res;  // the reference from GetResource
  slot->srv = srv;
  slot->w = td.Width;
  slot->h = td.Height;
  slot->rgba = rd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
  slot->used = useClock;
  w = slot->w;
  h = slot->h;
  rgba = slot->rgba;
  return srv;
}

void Capture(const Run& r, int idx, int point, ID3D11RenderTargetView* mvRtv = nullptr) {
  State& s = g_s;
  if (!Active() || !s.ctx || !s.dev) return;
  LARGE_INTEGER t0{}, t1{};
  const bool timed = qvcost::On();  // [Log] CostTiming: the capture's CPU time (cost line only)
  if (timed) QueryPerformanceCounter(&t0);
  if (!EnsureBase(s.dev, s.ctx)) {
    g_skipNoRes++;
    return;
  }
  if (r.variant < 0 || r.texFmt == DXGI_FORMAT_UNKNOWN || !r.tex) {
    g_skipFormat++;
    return;
  }
  const uint32_t vx = static_cast<uint32_t>(std::max(0.0f, r.vp.TopLeftX)),
                 vy = static_cast<uint32_t>(std::max(0.0f, r.vp.TopLeftY));
  const uint32_t vw = static_cast<uint32_t>(r.vp.Width), vh = static_cast<uint32_t>(r.vp.Height);
  if (!vw || !vh) {
    g_skipFormat++;
    return;
  }
  // The learnt size; a change re-lays the atlas at the commit.
  if (g_srcW[idx] != vw || g_srcH[idx] != vh) {
    g_srcW[idx] = vw;
    g_srcH[idx] = vh;
    g_relayout = true;
  }
  const int cfgDiv = g_div.load(std::memory_order_relaxed) > 0 ? ClampDiv(g_div.load(std::memory_order_relaxed)) : 0;
  const uint32_t views = EffectiveViews();
  // R85: a held set is not written before Relayout republished it; a companion of the set not wanted now is kept.
  if (g_held || !g_r.haveLayout || g_r.layout.div != cfgDiv || g_r.layout.views != views || g_r.layout.srcW[idx] != vw ||
      g_r.layout.srcH[idx] != vh || (DepthWanted() && g_dview.load() != nullptr && !g_r.haveDepth) ||
      (MotionWanted() && g_mview.load() != nullptr && (views & 3u) && !g_r.haveMotion) ||
      (g_mview.load() != nullptr && (views & 3u) && !g_extFailed.load(std::memory_order_relaxed) &&  // revision 4
       ((FocusMotionWanted() && (views & 12u) && !g_r.haveFocus) || (PlaneWanted() && !g_r.havePlane))) ||
      (SymWanted() && g_sview.load() != nullptr &&
       (!g_r.haveSym || g_r.sCap[0] != sym::g_capPeri.load(std::memory_order_relaxed) ||
        g_r.sCap[1] != sym::g_capFocus.load(std::memory_order_relaxed)))) {  // R95 (capacities: tests)
    g_relayout = true;
    g_skipSize++;
    return;
  }
  // The rect's FOV: this pass's gProj on the CPU, else the Perception layer's view FOV.
  const Layout& L = g_r.layout;
  const int div = L.dv[idx];
  cm::MaskView mv{};
  const Viewport vpd{r.vp.TopLeftX, r.vp.TopLeftY, r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth};
  bool fov = false;
  if (r.cpuProj) fov = RectFov(ParseProj(r.proj), vpd, L.w[idx], L.h[idx], div, mv.fovTan);
  if (!fov) {
    if (void* gv = g_gazeView.load()) {
      GazeOut g{};
      if (SeqRead(gv, g) && g.viewCount > static_cast<uint32_t>(idx) &&
          RectFovFromFov(g.fovTan[idx], r.vp.Width, r.vp.Height, L.w[idx], L.h[idx], div, mv.fovTan)) {
        fov = true;
        g_fovGaze++;
      }
    }
  }
  if (!fov) {
    g_skipNoFov++;
    return;
  }
  const SrvEntry* se = FindSrv(r);
  if (!se) {
    g_skipNoSrv++;
    return;
  }
  if (!BeginFrame()) return;
  // Review MEDIUM-1: a focus view kept only for its MVs: the motion copy alone (no mask / depth dispatch or record).
  const bool motionOnly = (MaskViews() & (1u << idx)) == 0;
  if (motionOnly) g_f.motionOnlyMask |= 1u << idx;
  const float nearM = std::max(0.0f, g_nearM.load(std::memory_order_relaxed));
  const int dilate = std::clamp(g_dilate.load(std::memory_order_relaxed), 0, kMaxDilate);
  const bool nearTest = nearM > 0 && r.cb != nullptr;
  if (!se->stencil) g_noStencil++;
  if (!se->stencil && !nearTest) {
    g_skipFormat++;
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(g_r.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
  MaskParams p{};
  p.srcOrg[0] = static_cast<int32_t>(vx);
  p.srcOrg[1] = static_cast<int32_t>(vy);
  p.srcEnd[0] = static_cast<int32_t>(std::min(vx + vw, r.texW));
  p.srcEnd[1] = static_cast<int32_t>(std::min(vy + vh, r.texH));
  p.dstOrg[0] = static_cast<int32_t>(L.x[idx]);
  p.dstOrg[1] = 0;
  p.dstSize[0] = static_cast<int32_t>(L.w[idx]);
  p.dstSize[1] = static_cast<int32_t>(L.h[idx]);
  p.div = div;
  p.apron = dilate * div;
  p.flags = (se->stencil ? 1u : 0u) | (nearTest ? 2u : 0u);
  p.nearM = nearM;
  p.minD = r.vp.MinDepth;
  p.maxD = r.vp.MaxDepth;
  memcpy(m.pData, &p, sizeof(p));
  c->Unmap(g_r.params, 0);
  ID3D11ShaderResourceView* srvs[2] = {se->srv, se->stencil};
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  const int tf = g_f.tsFrame;
  if (tf >= 0) c->End(g_r.ts[tf][idx][0]);
  // R69: the depth variant (second UAV) when this frame writes depth and the view's cPerView is known (gProj).
  const bool depthView = !motionOnly && g_f.depth && r.cb != nullptr && g_r.duav[g_f.slot] != nullptr;
  if (g_f.depth && !r.cb && !motionOnly) g_dNoCb++;
  if (!motionOnly)  // review MEDIUM-1
    RunCs(r, g_r.params, g_r.cs[r.variant + (depthView ? 4 : 0)], srvs, g_r.uav[g_f.slot], (L.w[idx] + 7) / 8,
          (L.h[idx] + 7) / 8, depthView ? g_r.duav[g_f.slot] : nullptr);
  // R70: the motion copy of a periphery view (render resolution, verbatim) and its class byte. Revision 4: of a focus
  // view too (its own rect), and the view's depth into the plane (u2) when gProj is bound.
  bool motionView = false;
  bool motionRgba = false;
  bool planeView = false;
  if (g_f.motion && (idx < 2 || g_f.focus) && g_r.muav[g_f.slot] && g_r.mw[idx] == vw && g_r.mh[idx] == vh) {
    UINT tw = 0, th = 0;
    ID3D11ShaderResourceView* mvSrv = mvRtv ? MvSrvOf(mvRtv, tw, th, motionRgba) : nullptr;
    if (!mvRtv) {
      g_mNoMv++;
    } else if (!mvSrv) {
      g_mNoSrv++;
    } else if (tw < vx + vw || th < vy + vh) {
      g_mBadFmt++;
    } else {
      D3D11_MAPPED_SUBRESOURCE mm{};
      if (SUCCEEDED(c->Map(g_r.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &mm))) {
        MaskParams q = p;
        q.dstOrg[0] = static_cast<int32_t>(g_r.mx[idx]);
        q.dstOrg[1] = static_cast<int32_t>(g_r.my[idx]);  // revision 4 (0 in revision 3's layout)
        q.dstSize[0] = static_cast<int32_t>(vw);
        q.dstSize[1] = static_cast<int32_t>(vh);
        q.srcEnd[0] = static_cast<int32_t>(std::min({vx + vw, r.texW, tw}));
        q.srcEnd[1] = static_cast<int32_t>(std::min({vy + vh, r.texH, th}));
        q.div = 1;
        q.apron = 0;
        const bool cls = g_r.haveClass && g_r.cuav[g_f.slot] != nullptr;
        planeView = g_f.plane && r.cb != nullptr && g_r.puav[g_f.slot] != nullptr;  // revision 4: needs gProj
        q.flags = (se->stencil ? 1u : 0u) | (r.cb ? 2u : 0u) | (cls ? 4u : 0u) | (planeView ? 8u : 0u);
        memcpy(mm.pData, &q, sizeof(q));
        c->Unmap(g_r.params, 0);
        RunCs(r, g_r.params, g_r.mcs[r.variant], srvs, g_r.muav[g_f.slot], (vw + 7) / 8, (vh + 7) / 8,
              cls ? g_r.cuav[g_f.slot] : nullptr, mvSrv, planeView ? g_r.puav[g_f.slot] : nullptr);
        motionView = true;
      }
    }
  }
  if (tf >= 0) {
    c->End(g_r.ts[tf][idx][1]);
    g_r.tsUsed[tf][idx] = true;
  }
  if (check) {
    g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) g_stateDiffs++;
  }
  mv.flags = cm::view_flags::valid | (point == 0 ? cm::view_flags::after_water : 0) |
             (se->stencil ? cm::view_flags::stencil : 0) | (nearTest ? cm::view_flags::near_depth : 0) |
             (idx >= 2 ? cm::view_flags::focus : 0);
  mv.x = L.x[idx];
  mv.y = 0;
  mv.w = L.w[idx];
  mv.h = L.h[idx];
  mv.srcW = vw;
  mv.srcH = vh;
  mv.divisor = static_cast<uint32_t>(div);
  mv.nearM = nearTest ? nearM : 0.0f;
  mv.dilate = static_cast<uint32_t>(dilate);
  if (!motionOnly) {  // review MEDIUM-1: no mask record for a view kept for its MVs alone
    g_f.view[idx] = mv;
    g_f.viewMask |= 1u << idx;
  }
  if (depthView) {  // R69: the depth view record (pose, xrFov and jitter are added at the commit)
    cdp::DepthView dv{};
    dv.flags = cdp::view_flags::valid | cdp::view_flags::same_grid_as_mask |
               (point == 0 ? cdp::view_flags::after_water : 0u) | (idx >= 2 ? cdp::view_flags::focus : 0u);
    dv.x = mv.x;
    dv.y = mv.y;
    dv.w = mv.w;
    dv.h = mv.h;
    dv.srcW = mv.srcW;
    dv.srcH = mv.srcH;
    dv.divisor = mv.divisor;
    memcpy(dv.fovTan, mv.fovTan, sizeof(dv.fovTan));
    dv.nearM = mv.nearM;
    dv.boostShiftM = NAN;
    dv.jitterPx[0] = dv.jitterPx[1] = NAN;
    // The dual camera (cockpit_ipd.h): this view's frame shift, fixed at its cockpit G-buffer upload (before now).
    if (ckipd::g_on.load(std::memory_order_relaxed)) {
      const ckipd::Frame& cf = ckipd::g_f;
      FrameBoost(cf, idx, &dv.boostShiftM, &dv.flags);  // R77: the record's boost, not the applied shift
      const ckipd::ViewFrame& vf = cf.v[idx];
      if (!cf.observe && vf.patched && vf.dwReady &&
          (vf.dw[0] != 0 || vf.dw[1] != 0 || vf.dw[2] != 0)) {
        WorldMinusCockpit(vf.dw, vf.R, ckipd::g_match.K(), dv.worldMinusCockpitM);
        dv.flags |= cdp::view_flags::dual_camera;
        g_dDual++;
      }
    }
    g_f.dview[idx] = dv;
    g_f.depthMask |= 1u << idx;
    g_dViews++;
  }
  {  // R69 / R70: what the commit needs for the jitter (depth and motion)
    ProjNote& pn = g_f.proj[idx];
    pn = ProjNote{};
    if (r.cpuProj) {
      const Proj pp = ParseProj(r.proj);
      if (pp.ok) {
        pn.ok = true;
        pn.ox = pp.ox;
        pn.oy = pp.oy;
        pn.p00 = pp.P[0][0];
        pn.p11 = pp.P[1][1];
        pn.vw = r.vp.Width;
        pn.vh = r.vp.Height;
      }
    }
  }
  if (motionView) {  // R70: the motion view record (the jitters are added at the commit)
    cmv::MotionView mrec{};
    // Revision 4: focus (2 / 3), depth_plane (written this frame), jitter_proven (views 0 / 1 with the R70 T1 proof;
    // 2 / 3 only with [Dev] CockpitMotionFocusAssumeJitterFree until the same check passed live on them).
    const bool proven = idx < 2 ? kMvJitterFree : g_focusJitterAssumed.load(std::memory_order_relaxed);
    mrec.flags = cmv::view_flags::valid | (point == 0 ? cmv::view_flags::after_water : 0u) |
              (motionRgba ? cmv::view_flags::from_rgba16f : 0u) | (se->stencil ? 0u : cmv::view_flags::no_stencil) |
              (idx >= 2 ? cmv::view_flags::focus : 0u) | (planeView ? cmv::view_flags::depth_plane : 0u) |
              (proven ? cmv::view_flags::jitter_proven : 0u);
    mrec.x = g_r.mx[idx];
    mrec.y = g_r.my[idx];
    mrec.w = vw;
    mrec.h = vh;
    mrec.srcW = vw;
    mrec.srcH = vh;
    if (!(r.cpuProj && RectFov(ParseProj(r.proj), vpd, vw, vh, 1, mrec.fovTan)))
      memcpy(mrec.fovTan, mv.fovTan, sizeof(mrec.fovTan));  // GazeOut path: the mask rect's (its last partial block
                                                            // included); its jitter is unknown, so the slot is a reset
    mrec.jitterCurPx[0] = mrec.jitterCurPx[1] = mrec.jitterPrevPx[0] = mrec.jitterPrevPx[1] = NAN;
    g_f.mview[idx] = mrec;
    g_f.motionMask |= 1u << idx;
    g_mViews++;
    if (idx >= 2) g_mFocusViews++;
    if (planeView) g_mPlaneViews++;
  }
  if (idx == 0 && r.cpuProj) {  // R70: view 0's DCS camera for the cut check (gViewInv row 3 position, row 2 forward)
    g_f.camOk = true;
    for (int k = 0; k < 3; ++k) {
      g_f.camC[k] = r.viewInv[12 + k];
      g_f.camF[k] = r.viewInv[8 + k];
      g_f.camO[k] = r.origin[k];
    }
    g_f.camOOk = r.originOk;
  }
  g_captures++;
  (point == 0 ? g_afterWater : point == 1 ? g_atLighting : point == 2 ? g_atTransparent : g_atOther)++;
  if (timed) {
    QueryPerformanceCounter(&t1);
    g_f.cpuUs += (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  }
}

// Flushes every pending view (point as Capture).
void Flush(int point) {
  for (int i = 0; i < 4; ++i)
    if (g_hasPend[i]) {
      g_hasPend[i] = false;
      Capture(g_pend[i], i, point, g_pendMv[i]);
      ReleaseRun(g_pend[i]);
      RelP(g_pendMv[i]);  // R70
    }
}

const char* HoldBlocker();  // (below)
// R88: the flight gate holds the set (12. at the top): the blocks stay mapped, their records go inactive with the same
// generation and handles (slots invalid, maskSeq kept). Render thread, at a relayout; never with a hold blocker.
void MapHold(const Layout& L) {
  g_held = true;
  g_heldForMap = true;
  g_mapHolds++;
  g_mPrev.valid = false;  // R70: the first motion commit after it is a reset
  g_hdr.flags &= ~cm::header_flags::active;
  for (cm::MaskSlot& sl : g_hdr.slot) {
    const uint64_t k = sl.maskSeq;
    sl = cm::MaskSlot{};
    sl.maskSeq = k;
  }
  if (g_sview.load()) {  // R95
    g_shdr.flags &= ~csy::header_flags::active;
    for (csy::EmissionSlot& sl : g_shdr.slot) sl = csy::EmissionSlot{};
    PublishSymHeader();
  }
  if (g_mview.load()) {
    g_mhdr.flags &= ~cmv::header_flags::active;
    for (cmv::MotionSlot& sl : g_mhdr.slot) sl = cmv::MotionSlot{};
    for (cmv::SlotTime& t : g_mhdr.slotTime) t = cmv::SlotTime{};
    PublishMotionHeader();
  }
  if (g_dview.load()) {
    g_dhdr.flags &= ~cdp::header_flags::active;
    for (cdp::DepthSlot& sl : g_dhdr.slot) sl = cdp::DepthSlot{};
    for (cdp::SlotTime& t : g_dhdr.slotTime) t = cdp::SlotTime{};
    PublishDepthHeader();
  }
  PublishHeader();
  Log("cockpit mask: no flight frame (no Quad Views world culling: F10 map, loading or menu) and another layout (atlas "
      "%ux%u, views 0x%x: %ux%u %ux%u %ux%u %ux%u): shared set of generation %u held, inactive, the same textures, "
      "fences and NT handles; re-checked every frame (R88)",
      L.atlasW, L.atlasH, L.views, L.srcW[0], L.srcH[0], L.srcW[1], L.srcH[1], L.srcW[2], L.srcH[2], L.srcW[3],
      L.srcH[3], g_gen);
}

// R91: the made set replaces the old one (render thread, at a commit): the old set released (its handles buried), the
// new one cleared and published under a new generation. What CreateAtlas did after its creates (and the relayout's
// release accounting and log lines), now at the swap. b's objects move into g_r (b empty afterwards).
// Revision 4: the larger motion atlases could not be made: revision 3's until a key turns on or the layout changes
// (LOW-1); no build loop.
void LatchExtFailed(const BuildKey& key) {
  g_extFailed = true;
  g_extFailedAt = key.L;
  g_extFailedAtSet = true;
  if (g_mExtFails++ == 0)
    Log("cockpit mask: the larger motion atlases (focus views %s, depth plane %s) could not be made; revision 3's "
        "motion set is used (views 0 / 1, no depth plane) until CockpitMotionFocus / CockpitMotionDepth change "
        "(logged once)", key.focus ? "on" : "off", key.plane ? "on" : "off");
}
void SwapIn(Built& b) {
  const Layout L = b.key.L;
  if (g_held) {
    g_heldReleases++;
    if (g_heldForMap) g_mapRelayouts++;  // R88: flight again with another layout
    Log("cockpit mask: held shared set of generation %u released (layout change)", g_gen);
  }
  g_relayouts++;
  g_mPrev.valid = false;  // R70
  ReleaseAtlas();  // the old set (R85: a held one too); its handles buried
  if (!b.ok) {
    ReleaseBuilt(b);
    g_buildsFailed++;
    g_held = false;
    g_heldForMap = false;
    // R86: the released set's handles (buried) leave the records, and they carry a new generation (R76's record):
    // before, flags 0 went out under the old generation with the old texture handles, which a reader keeping its set
    // by generation (OFXR 0044) could take for the held set.
    BumpGen();
    RetireUnmapped();  // R85
    RetireSymRec();  // R95
    PublishSymHeader();
    RetireMotionRec();  // R70
    PublishMotionHeader();
    RetireDepthRec();  // R69
    PublishDepthHeader();
    g_hdr.generation = g_gen;
    g_hdr.flags = 0;
    for (auto& h : g_hdr.textureHandle) h = 0;
    g_hdr.fenceHandle = g_hdr.releaseFenceHandle = 0;
    for (cm::MaskSlot& ms : g_hdr.slot) {
      const uint64_t k = ms.maskSeq;
      ms = cm::MaskSlot{};
      ms.maskSeq = k;
    }
    PublishHeader();
    LatchFault();  // R76 (HB-2)
    Log("cockpit mask: shared R8 textures (%ux%u, NT handles) could not be created; export off for this load",
        L.atlasW, L.atlasH);
    return;
  }
  EnsureLuid();
  if (b.haveSym) b.sUse1 = LocalUsageBytes(b.key.dev);  // R97
  ID3D11DeviceContext* ctx = g_s.ctx;
  const float zero[4] = {};
  const UINT zu[4] = {};
  for (int i = 0; i < kSlots; ++i) {
    g_r.tex[i] = b.tex[i];
    g_r.uav[i] = b.uav[i];
    g_r.texH[i] = b.texH[i];
    ctx->ClearUnorderedAccessViewFloat(g_r.uav[i], zero);
    if (b.haveDepth) {
      g_r.dtex[i] = b.dtex[i];
      g_r.duav[i] = b.duav[i];
      g_r.dtexH[i] = b.dtexH[i];
      ctx->ClearUnorderedAccessViewFloat(g_r.duav[i], zero);
    }
    if (b.haveMotion) {
      g_r.mtex[i] = b.mtex[i];
      g_r.muav[i] = b.muav[i];
      g_r.mtexH[i] = b.mtexH[i];
      ctx->ClearUnorderedAccessViewFloat(g_r.muav[i], zero);
      if (b.haveClass) {
        g_r.ctex[i] = b.ctex[i];
        g_r.cuav[i] = b.cuav[i];
        g_r.ctexH[i] = b.ctexH[i];
        ctx->ClearUnorderedAccessViewUint(g_r.cuav[i], zu);
      }
      if (b.havePlane) {  // revision 4: the depth plane (sky until written)
        const float sky[4] = {cmv::sky_depth_m, 0, 0, 0};
        g_r.ptex[i] = b.ptex[i];
        g_r.puav[i] = b.puav[i];
        g_r.ptexH[i] = b.ptexH[i];
        ctx->ClearUnorderedAccessViewFloat(g_r.puav[i], sky);
      }
    }
    if (b.haveSym) {  // R95
      // #64 R2 #1: the symbology atlases are not cleared here (R95 did): a view's window is written whole in every
      // frame that publishes it (the tone map's E, 0 outside the symbols; the class at the accumulation), and a reader
      // reads only the windows of present views. So an aircraft without HUD or helmet records never writes them, and
      // they are never made resident (WDDM commits an allocation at its first use).
      g_r.stex[i] = b.stex[i];
      g_r.suav[i] = b.suav[i];
      g_r.stexH[i] = b.stexH[i];
      g_r.sctex[i] = b.sctex[i];
      g_r.scuav[i] = b.scuav[i];
      g_r.sctexH[i] = b.sctexH[i];
    }
  }
  if (b.haveSym) g_sUse0 = b.sUse0, g_sUse1 = b.sUse1;  // R97
  if (b.haveSym) {  // R95: the private textures
    g_r.sPre = b.sPre, g_r.sPreSrv = b.sPreSrv;
    g_r.sAcc = b.sAcc, g_r.sAccSrv = b.sAccSrv, g_r.sAccUav = b.sAccUav;
    g_r.sSig = b.sSig, g_r.sSigUav = b.sSigUav;
    g_r.wide = b.wide;
    g_r.sCap[0] = b.sCap[0], g_r.sCap[1] = b.sCap[1], g_r.sW = b.sW, g_r.sH = b.sH;
  }
  g_r.haveSym = b.haveSym;
  g_texCreates += static_cast<uint64_t>(b.made);
  g_r.haveDepth = b.haveDepth;
  g_r.haveMotion = b.haveMotion;
  g_r.haveClass = b.haveClass;
  g_r.haveFocus = b.haveFocus;  // revision 4
  g_r.havePlane = b.havePlane;
  for (int v = 0; v < 4; ++v) {
    g_r.mx[v] = b.mx[v];
    g_r.my[v] = b.my[v];
    g_r.mw[v] = b.mw[v];
    g_r.mh[v] = b.mh[v];
  }
  g_r.mW = b.mW;
  g_r.mH = b.mH;
  if (b.extFailed) LatchExtFailed(b.key);
  RelP(b.key.dev);
  b = Built{};  // the objects are g_r's now
  g_r.layout = L;
  g_r.haveLayout = true;
  BumpGen();
  g_held = false;  // R85: a held set was released above (ReleaseAtlas: its handles buried)
  g_heldForMap = false;
  PublishSet(g_r.haveDepth, g_r.haveMotion, g_r.haveSym);
  if (!g_r.haveSym && g_sview.load()) {  // R95 (as R86's below)
    RetireSymRec();
    PublishSymHeader();
  }
  // R86: a companion block we map that this set has no atlas for (motion with neither view 0 nor 1): R76's record of
  // this generation, not the released set's handles.
  if (!g_r.haveMotion && g_mview.load()) {
    RetireMotionRec();
    PublishMotionHeader();
  }
  if (!g_r.haveDepth && g_dview.load()) {
    RetireDepthRec();
    PublishDepthHeader();
  }
  RetireUnmapped();  // R85: the old set's companion whose block is not mapped (its export off) gets R76's record
  Log("cockpit mask: atlas %ux%u (divisor %d%s, views 0x%x: %ux%u /%d %ux%u /%d %ux%u /%d %ux%u /%d), generation %u, "
      "fence %s, release fence %s%s",
      L.atlasW, L.atlasH, L.div, L.div ? "" : " = auto", L.views, L.w[0], L.h[0], L.dv[0], L.w[1], L.h[1], L.dv[1],
      L.w[2], L.h[2], L.dv[2], L.w[3], L.h[3], L.dv[3], g_gen,
      g_r.fenceH ? "shared" : "none", g_r.relH ? "shared" : "none",
      g_r.haveDepth ? "; depth companion R16G16_FLOAT atlas of the same size" : "");
  if (g_r.haveMotion && !g_r.haveFocus && !g_r.havePlane)
    Log("cockpit mask: motion companion atlas %ux%u R16G16_FLOAT (views 0 / 1 at render resolution: %ux%u at %u, %ux%u at %u)%s",
        g_r.mW, g_r.mH, g_r.mw[0], g_r.mh[0], g_r.mx[0], g_r.mw[1], g_r.mh[1], g_r.mx[1],
        g_r.haveClass ? " + class atlas R8_UINT" : "");
  else if (g_r.haveMotion)  // revision 4
    Log("cockpit mask: motion companion atlas %ux%u R16G16_FLOAT%s%s (render resolution: view 0 %ux%u at %u,%u, 1 "
        "%ux%u at %u,%u, 2 %ux%u at %u,%u, 3 %ux%u at %u,%u); %.1f MB per slot, %d slots",
        g_r.mW, g_r.mH, g_r.haveClass ? " + class R8_UINT" : "", g_r.havePlane ? " + depth plane R16_FLOAT" : "",
        g_r.mw[0], g_r.mh[0], g_r.mx[0], g_r.my[0], g_r.mw[1], g_r.mh[1], g_r.mx[1], g_r.my[1], g_r.mw[2], g_r.mh[2],
        g_r.mx[2], g_r.my[2], g_r.mw[3], g_r.mh[3], g_r.mx[3], g_r.my[3],
        double(g_r.mW) * g_r.mH * (4.0 + (g_r.haveClass ? 1.0 : 0.0) + (g_r.havePlane ? 2.0 : 0.0)) / 1e6, kSlots);
  if (g_r.haveSym) {  // R95; R97: its VRAM (R96 measured ON - OFF +591 ... +804 MB for us and OFXR together)
    uint32_t sigW = 0, sigH = 0;  // f7: made at the first scan (sym::EnsureSig): 0 x 0 until then
    if (g_r.sSig) {
      D3D11_TEXTURE2D_DESC sd{};
      g_r.sSig->GetDesc(&sd);
      sigW = sd.Width, sigH = sd.Height;
    }
    const sym::Vram vr = sym::VramOf(g_r.sW, g_r.sH, g_r.sCap[0], std::max(g_r.sCap[1], g_r.wide.side), sigW, sigH);
    Log("cockpit mask: symbology companion atlas %ux%u RGBA16F + class R8_UINT (capacities periphery %u, focus %u); "
        "VRAM: shared %.1f MB (%d slots x (E %.1f + class %.1f)), private %.1f MB (the run-start snapshot %ux%u "
        "RGBA16F %.1f, the accumulator RGBA32F %.1f, the scan signatures %.1f (made at the first scan, sized to the views); "
        "one each, reused view by view), "
        "statistics and read-back %.3f MB: %.1f MB in all",
        g_r.sW, g_r.sH, g_r.sCap[0], g_r.sCap[1], vr.shared, kSlots, vr.e, vr.cls, vr.priv, vr.snap, vr.snap, vr.pre,
        vr.acc, vr.sig, vr.stats, vr.total);
    // R97 (Dev): the allocation estimates (64 KiB placement) and DXGI's local usage around the making of the
    // whole set (process-wide: other allocations in that interval count too).
    const double MB = 1e6;
    const uint64_t eA = TexAlloc64k(g_r.sW, g_r.sH, 8), cA = TexAlloc64k(g_r.sW, g_r.sH, 1);
    const uint32_t sn = std::max(g_r.sCap[0], std::max(g_r.sCap[1], g_r.wide.side));
    const uint64_t pA = TexAlloc64k(sn, sn, 8), aA = TexAlloc64k(sn, sn, 16), gA = TexAlloc64k(512, 512, 4);
    Log("cockpit mask: symbology VRAM (generation %u): allocations (64 KiB placement estimate; D3D11 has no "
        "GetResourceAllocationInfo) E %llu B x %d, class %llu B x %d, snapshot %llu B, accumulator %llu B, signatures "
        "%llu B: %.1f MB; DXGI local usage %.1f MB before / %.1f MB after the whole set was made (delta %+.1f MB)",
        g_gen, static_cast<unsigned long long>(eA), kSlots, static_cast<unsigned long long>(cA), kSlots,
        static_cast<unsigned long long>(pA), static_cast<unsigned long long>(aA), static_cast<unsigned long long>(gA),
        (double(eA + cA) * kSlots + double(pA + aA + gA)) / MB, g_sUse0 >= 0 ? g_sUse0 / MB : -1.0,
        g_sUse1 >= 0 ? g_sUse1 / MB : -1.0, g_sUse0 >= 0 && g_sUse1 >= 0 ? double(g_sUse1 - g_sUse0) / MB : 0.0);
  }
}

// A new layout from the learnt sizes (render thread, between frames).
void Relayout() {
  State& s = g_s;
  g_relayout = false;
  if (!s.dev || !s.ctx || !EnsureBase(s.dev, s.ctx)) return;
  Layout L;
  if (!MakeLayout(g_srcW, g_srcH, EffectiveViews(), g_div.load(std::memory_order_relaxed), L))
    return;  // a configured view not seen yet: retried at the next commit
  const bool wantDepth = DepthWanted() && g_dview.load() != nullptr;  // R69
  const bool wantMotion = MotionWanted() && g_mview.load() != nullptr && (L.views & 3u);  // R70
  // Revision 4: the focus rects / the depth plane (unless the larger set failed: 15. at the top).
  // Review LOW-1: the larger set failed at another layout: tried again at this one.
  if (g_extFailed.load(std::memory_order_relaxed) && g_extFailedAtSet && !g_extFailedAt.Same(L)) {
    g_extFailed = false;
    Log("cockpit mask: the larger motion set is tried again (the layout changed)");
  }
  const bool extOk = wantMotion && !g_extFailed.load(std::memory_order_relaxed);
  const bool wantFocus = extOk && FocusMotionWanted() && (L.views & 12u);
  const bool wantPlane = extOk && PlaneWanted();
  const bool wantSym = SymWanted() && g_sview.load() != nullptr;  // R95
  const uint32_t capP = sym::g_capPeri.load(), capF = sym::g_capFocus.load();
  // R85: the set as it is (held or not) when it has this layout and every companion wanted now; a companion it has
  // that is not wanted now stays in it (its block inactive), so its re-enable needs nothing new either.
  const bool cls = g_motionClass.load(std::memory_order_relaxed);
  const bool clsChange = wantMotion && g_r.haveMotion && g_r.haveClass != cls;
  const bool capChange = wantSym && g_r.haveSym && (g_r.sCap[0] != capP || g_r.sCap[1] != capF || !(g_r.wide == sym::g_wanted));
  if (g_r.haveLayout && g_r.layout.Same(L) && (!wantDepth || g_r.haveDepth) && (!wantMotion || g_r.haveMotion) &&
      (!wantFocus || g_r.haveFocus) && (!wantPlane || g_r.havePlane) && (!wantSym || g_r.haveSym) && !clsChange &&
      !capChange) {
    DiscardBuild();  // R91: back to the set's layout before a requested one was swapped in
    if (g_held) {
      const bool map = g_heldForMap;  // R88: flight frames again with the held layout
      g_held = false;
      g_heldForMap = false;
      (map ? g_mapResumes : g_republished)++;
      g_mPrev.valid = false;  // R70: the first motion commit after it is a reset
      PublishSet(wantDepth && g_r.haveDepth, wantMotion && g_r.haveMotion, wantSym && g_r.haveSym);
      if (map)
        Log("cockpit mask: the held layout again: shared set republished, generation %u, the same textures, fences and "
            "NT handles (atlas %ux%u%s%s; R88)", g_gen, L.atlasW, L.atlasH, wantDepth ? ", depth" : "",
            wantMotion ? ", motion" : "");
      else
        Log("cockpit mask: held shared set republished: generation %u, the same textures, fences and NT handles "
            "(atlas %ux%u%s%s; R85)", g_gen, L.atlasW, L.atlasH, wantDepth ? ", depth" : "", wantMotion ? ", motion" : "");
    }
    return;
  }
  // R88: another layout while no flight frame is drawn: the set is held (made: MapHold once) or, with nothing made,
  // nothing is made; re-checked at every commit (Capture asks for a relayout while the layout differs). A hold blocker
  // (a fault, a removed device) releases as before.
  if (!FlightGateOpen()) {
    const char* blocker = HoldBlocker();
    if (!blocker || strcmp(blocker, "nothing made") == 0) {
      DiscardBuild();
      if (blocker) {
        g_mapWaitFrames++;
      } else {
        if (!g_held) MapHold(L);
        g_mapHeldFrames++;
      }
      return;
    }
  }
  BuildKey key{s.dev, L, wantDepth, wantMotion, wantMotion && cls};
  if (wantSym) key.wide = sym::g_wanted, key.sym = true, key.sCap[0] = capP, key.sCap[1] = capF;  // R95
  // Revision 4: what is wanted, and what the set has now although its key is off (the larger set stays larger: an off
  // key never costs a generation by itself, 15. at the top).
  key.focus = wantFocus || (extOk && g_r.haveFocus && (L.views & 12u));
  key.plane = wantPlane || (extOk && g_r.havePlane);
  Built b;
  bool noHandle = false;
  if (g_asyncBuild.load(std::memory_order_relaxed) && g_bRunning.load()) {
    // R91: the builder makes the set; swapped in at the commit that finds it made (Capture skips the views meanwhile:
    // the layout differs, so it asks for this relayout again).
    if (g_bPending && !g_bPendKey.Same(key)) DiscardBuild();
    if (!g_bPending) {
      if (!RequestBuild(key)) {
        g_relayout = true;  // the builder still finishes a discarded set
        return;
      }
      g_bPending = true;
      g_bPendKey = key;
      g_bUse0 = key.sym ? LocalUsageBytes(key.dev) : -1;  // R97
    }
    const int waitMs = g_buildWaitMs.load(std::memory_order_relaxed);
    if (!g_bTaken.key.dev) {
      if (waitMs) WaitBuild(waitMs);
      if (!TakeBuild(g_bTaken)) {
        g_buildWaits++;
        g_relayout = true;
        return;
      }
      if (!g_bTaken.key.Same(key)) {  // (not expected: a request for another key is discarded above)
        ReleaseBuilt(g_bTaken);
        g_bPending = false;
        g_relayout = true;
        return;
      }
      g_bTaken.sUse0 = g_bUse0;
    }
    if (g_bTaken.ok) {
      const int h = MakeHandles(g_bTaken, waitMs ? -1 : g_handleBudgetUs.load(std::memory_order_relaxed));
      if (h == 0) {  // the rest at the next commits; the set in use stays until then
        g_handleWaits++;
        g_relayout = true;
        return;
      }
      if (h < 0) noHandle = true, g_bTaken.ok = false;  // as a set that could not be made
    }
    b = g_bTaken;
    g_bTaken = Built{};
    g_bPending = false;
  } else {
    b.key = key;
    key.dev->AddRef();
    LARGE_INTEGER q0, q1;
    QueryPerformanceCounter(&q0);
    if (key.sym) b.sUse0 = LocalUsageBytes(key.dev);  // R97
    if (BuildSet(b) && MakeHandles(b, -1) < 0) noHandle = true, b.ok = false;
    QueryPerformanceCounter(&q1);
    NoteBuildTime(q0.QuadPart, q1.QuadPart);
    g_buildTid = GetCurrentThreadId();
    g_buildsInline++;
  }
  // A handle of a set with the larger motion atlases failed: laid out again with revision 3's at the next commit (the
  // set in use stays published). With those it is a failed set.
  if (!b.ok && key.wide.eyes) {
    // Never retire a working set because the optional upgrade failed.
    ReleaseBuilt(b);
    sym::g_wideFailed = true;
    sym::g_wanted = {};
    g_relayout = true;
    Log("helmet: whole allocation failed, reverting to standard capacity until mission reset");
    return;
  }
  if (noHandle && (b.haveFocus || b.havePlane)) {
    LatchExtFailed(b.key);
    ReleaseBuilt(b);
    g_relayout = true;
    return;
  }
  SwapIn(b);
}
