// A G-buffer run captured, the gaze, DCS's state kept around our dispatch, the dispatch
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// Captures the G-buffer's depth target (bound inside the pass), viewport and
// cPerView at a GBufferPass end.
bool CaptureRun(Run& r) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  ID3D11DepthStencilView* dsv = g_passDsv;  // reference moves to the run
  g_passDsv = nullptr;
  if (dsv) g_passDsvSeen++;
  if (!dsv) return false;
  r.dsv = dsv;
  D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
  dsv->GetDesc(&dd);
  ID3D11Resource* res = nullptr;
  dsv->GetResource(&res);
  r.tex = res;
  if (res) res->Release();  // dsv keeps it alive
  r.variant = -1;
  switch (dd.ViewDimension) {
    case D3D11_DSV_DIMENSION_TEXTURE2D: r.variant = 0; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY: r.variant = 1; r.slice = dd.Texture2DArray.FirstArraySlice; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMS: r.variant = 2; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY: r.variant = 3; r.slice = dd.Texture2DMSArray.FirstArraySlice; break;
    default: break;
  }
  if (r.variant == 1 && dd.Texture2DArray.MipSlice != 0) r.variant = -1;
  if (r.variant == 0 && dd.Texture2D.MipSlice != 0) r.variant = -1;
  ID3D11Texture2D* t = nullptr;
  if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
    D3D11_TEXTURE2D_DESC td{};
    t->GetDesc(&td);
    t->Release();
    r.texFmt = td.Format;
    r.rawFmt = td.Format;
    r.mipLevels = td.MipLevels ? td.MipLevels : 1;
    r.texW = td.Width;
    r.texH = td.Height;
    if (!(td.BindFlags & D3D11_BIND_SHADER_RESOURCE)) r.texFmt = DXGI_FORMAT_UNKNOWN;
  }
  // The viewport set with the G-buffer's DSV; else the whole texture.
  r.vp = g_passVp;
  if (r.vp.Width <= 0 || r.vp.Height <= 0 || r.vp.TopLeftX + r.vp.Width > r.texW + 0.5f ||
      r.vp.TopLeftY + r.vp.Height > r.texH + 0.5f)
    r.vp = D3D11_VIEWPORT{0, 0, static_cast<float>(r.texW), static_cast<float>(r.texH), 0, 1};
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  if (s.ctx1) {
    s.ctx1->VSGetConstantBuffers1(7, 1, &cb, &first, &num);
    if (!cb) s.ctx1->PSGetConstantBuffers1(7, 1, &cb, &first, &num);
  } else {
    c->VSGetConstantBuffers(7, 1, &cb);
    if (!cb) c->PSGetConstantBuffers(7, 1, &cb);
    num = 4096;
  }
  r.cb = cb;
  r.cbFirst = first;
  r.cbNum = num;
  // Far depth: this pass's matrices on the CPU (far_depth.h 3).
  // The OM entries must have held (the DSV and viewport are this pass's); the
  // upload entries need not: cpuProj requires this pass's upload, and every
  // upload of a view's cPerView in one pass carries the same gViewInv/gProj.
  r.armOk = g_lastArmOk;
  UINT cbBytes = 0;  // R71: a whole-buffer binding's span (gOrigin at byte 0x610 is read only inside it)
  if (cb && fdexport::WantUploads()) {
    D3D11_BUFFER_DESC bd{};
    cb->GetDesc(&bd);
    cbBytes = bd.ByteWidth;
  }
  r.cpuProj = fdexport::WantUploads() &&
              fdexport::TakeProj(cb, first, num, r.proj, r.viewInv, r.origin, &r.originOk, cbBytes);
  ID3D11DepthStencilState* dss = nullptr;
  UINT ref = 0;
  c->OMGetDepthStencilState(&dss, &ref);
  if (dss) {
    D3D11_DEPTH_STENCIL_DESC d{};
    dss->GetDesc(&d);
    r.depthFunc = d.DepthFunc;
    dss->Release();
  }
  r.open = true;
  return true;
}

bool SameTarget(const Run& a, ID3D11Resource* tex, UINT slice, const D3D11_VIEWPORT& vp) {
  return a.tex == tex && a.slice == slice && a.vp.TopLeftX == vp.TopLeftX && a.vp.TopLeftY == vp.TopLeftY &&
         a.vp.Width == vp.Width && a.vp.Height == vp.Height;
}

bool CbBigEnough(const Run& r) {
  if (!r.cb) return false;
  D3D11_BUFFER_DESC d{};
  r.cb->GetDesc(&d);
  if (!(d.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return false;
  const bool offsets = !(r.cbFirst == 0 && (r.cbNum == 4096 || r.cbNum == 0));
  if (!offsets) return d.ByteWidth >= 384;
  return r.cbNum >= 24 && (static_cast<uint64_t>(r.cbFirst) + 24) * 16 <= d.ByteWidth;
}

// Queues a frame that cannot be sampled (valid = 0), in order.
void QueueInvalid(const GazeOut* g, uint32_t view, bool focus) {
  State& s = g_s;
  if (s.count == 3) {
    g_ringFull++;
    return;
  }
  Slot& sl = s.ring[(s.head + s.count) % 3];
  sl.busy = true;
  sl.gpu = false;
  sl.frame = s.frame;
  sl.gaze = g ? *g : GazeOut{};
  sl.view = view;
  sl.wantFocus = focus;
  sl.periphery = s.periphery;
  sl.afterWater = false;
  sl.coneDeg = kConeDeg;
  sl.ringDeg = kRingDeg;
  ++s.count;
}

// Reads GazeOut; false = no usable gaze (counted).
bool ReadGaze(GazeOut& g) {
  State& s = g_s;
  void* v = g_gazeView.load();
  // Test writer: only while nobody else writes the block. Once a seq we did
  // not write appears (the pupil shift layer started after we created the
  // block), our writes stop for good and its records are read.
  if (g_testGaze.load() && v && g_gazeOwned && !g_testWriterYielded.load()) {
    const uint64_t cur = *static_cast<const volatile uint64_t*>(v);
    if (g_testWriterSeq != 0 && cur != g_testWriterSeq) {
      g_testWriterYielded = true;
      Log("fixation depth: another writer updates %ls (seq %llu, ours %llu): test gaze writes stopped",
          GazeName().c_str(), static_cast<unsigned long long>(cur), static_cast<unsigned long long>(g_testWriterSeq));
    }
  }
  if (g_testGaze.load() && v && g_gazeOwned && !g_testWriterYielded.load()) {
    GazeOut t{};
    t.displayTime = 0;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    t.displayTime = q.QuadPart;
    t.flags = kGazeValid;
    t.viewCount = 4;
    for (int i = 0; i < 4; ++i) {
      t.gazeTan[i][0] = g_testGx.load();
      t.gazeTan[i][1] = g_testGy.load();
    }
    const float def[4] = {-0.6f, 0.6f, 0.6f, -0.6f};
    for (int i = 0; i < 4; ++i)
      for (int k = 0; k < 4; ++k) t.fovTan[i][k] = g_haveDcsFov[i].load() ? g_dcsFov[i][k].load() : def[k];
    t.vergenceM = -1;
    SeqWrite(v, t);
    g_testWriterSeq = *static_cast<const volatile uint64_t*>(v);
  }
  if (!v) {
    g_noGaze++;
    return false;
  }
  if (!SeqRead(v, g)) {
    g_noGaze++;
    return false;
  }
  if (g.seq != s.lastGazeSeq) {
    s.lastGazeSeq = g.seq;
    s.gazeSeqFrame = s.frame;
  } else if (s.frame - s.gazeSeqFrame > 30) {
    g_staleGaze++;
    return false;
  }
  if (!(g.flags & kGazeValid) || g.viewCount < 1) {
    g_noGaze++;
    return false;
  }
  return true;
}

// Saved CS/OM state.
struct Saved {
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  ID3D11Buffer* cb[2] = {};
  UINT cbFirst[2] = {}, cbNum[2] = {};
  bool cbOffsets = false;
  ID3D11ShaderResourceView* srv[2] = {};
  ID3D11UnorderedAccessView* uav = nullptr;
  bool om = false;
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  ID3D11DepthStencilView* dsv = nullptr;
};

void SaveState(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, Saved& sv) {
  c->CSGetShader(&sv.cs, sv.inst, &sv.nInst);
  if (c1) {
    c1->CSGetConstantBuffers1(0, 2, sv.cb, sv.cbFirst, sv.cbNum);
    for (int i = 0; i < 2; ++i)
      if (sv.cb[i] && !(sv.cbFirst[i] == 0 && (sv.cbNum[i] == 4096 || sv.cbNum[i] == 0))) sv.cbOffsets = true;
  } else {
    c->CSGetConstantBuffers(0, 2, sv.cb);
  }
  c->CSGetShaderResources(0, 2, sv.srv);
  c->CSGetUnorderedAccessViews(0, 1, &sv.uav);
}

void RestoreState(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, Saved& sv) {
  const UINT keep = static_cast<UINT>(-1);
  c->CSSetUnorderedAccessViews(0, 1, &sv.uav, &keep);
  c->CSSetShaderResources(0, 2, sv.srv);
  if (sv.cbOffsets && c1)
    c1->CSSetConstantBuffers1(0, 2, sv.cb, sv.cbFirst, sv.cbNum);
  else
    c->CSSetConstantBuffers(0, 2, sv.cb);
  c->CSSetShader(sv.cs, sv.nInst ? sv.inst : nullptr, sv.nInst);
  if (sv.om) {
    UINT n = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
      if (sv.rtv[i]) n = i + 1;
    c->OMSetRenderTargetsAndUnorderedAccessViews(n, sv.rtv, sv.dsv, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
                                                 nullptr);
  }
  if (sv.cs) sv.cs->Release();
  for (UINT i = 0; i < sv.nInst && i < 256; ++i)
    if (sv.inst[i]) sv.inst[i]->Release();
  for (auto* b : sv.cb)
    if (b) b->Release();
  for (auto* v : sv.srv)
    if (v) v->Release();
  if (sv.uav) sv.uav->Release();
  for (auto* r : sv.rtv)
    if (r) r->Release();
  if (sv.dsv) sv.dsv->Release();
}

// Runs one of our compute shaders on DCS's context: our parameters as b0,
// the run's cPerView as b1 (with its *1 range), `srvs` as t0-t1, `uav` as
// u0. Every binding touched is saved before and put back after (see 5).
// R69: uav1 (optional) is bound as u1 too; DCS's CS UAV 1 is saved and put back exactly.
// R70: srv2 (optional) is bound as t2 too; DCS's CS SRV 2 is saved and put back exactly.
// uav2 (motion contract revision 4: the depth plane) binds u0-u2 (u1 null without uav1); every extra slot is put back.
void RunCs(const Run& r, ID3D11Buffer* params, ID3D11ComputeShader* cs, ID3D11ShaderResourceView* const* srvs,
           ID3D11UnorderedAccessView* uav, UINT groupsX, UINT groupsY, ID3D11UnorderedAccessView* uav1 = nullptr,
           ID3D11ShaderResourceView* srv2 = nullptr, ID3D11UnorderedAccessView* uav2 = nullptr) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  Saved sv;
  SaveState(c, s.ctx1, sv);
  const UINT extraU = uav2 ? 2u : uav1 ? 1u : 0u;  // UAV slots 1.. bound besides u0
  ID3D11UnorderedAccessView* savedU[2] = {};
  if (extraU) c->CSGetUnorderedAccessViews(1, extraU, savedU);
  ID3D11ShaderResourceView* savedT2 = nullptr;
  if (srv2) c->CSGetShaderResources(2, 1, &savedT2);
  // DCS's DSV on the sampled texture would make d3d11 null our SRV: unbind
  // the output targets for the dispatch (OM UAVs kept), put them back after.
  {
    ID3D11DepthStencilView* cur = nullptr;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &cur);
    bool conflict = false;
    if (cur) {
      ID3D11Resource* res = nullptr;
      cur->GetResource(&res);
      conflict = res == r.tex;
      if (res) res->Release();
    }
    if (conflict) {
      sv.om = true;
      memcpy(sv.rtv, rtv, sizeof(rtv));
      sv.dsv = cur;
      c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
                                                   nullptr);
      g_omUnbinds++;
    } else {
      for (auto* v : rtv)
        if (v) v->Release();
      if (cur) cur->Release();
    }
  }
  ID3D11Buffer* cbs[2] = {params, r.cb};
  const bool cbOffsets = !(r.cbFirst == 0 && (r.cbNum == 4096 || r.cbNum == 0));
  if (cbOffsets && s.ctx1) {
    UINT first[2] = {0, r.cbFirst}, num[2] = {16, r.cbNum};
    s.ctx1->CSSetConstantBuffers1(0, 2, cbs, first, num);
  } else {
    c->CSSetConstantBuffers(0, 2, cbs);
  }
  c->CSSetShader(cs, nullptr, 0);
  c->CSSetShaderResources(0, 2, srvs);
  if (srv2) c->CSSetShaderResources(2, 1, &srv2);
  const UINT keep = static_cast<UINT>(-1);
  {
    ID3D11UnorderedAccessView* all[3] = {uav, uav1, uav2};
    const UINT keep3[3] = {keep, keep, keep};
    c->CSSetUnorderedAccessViews(0, 1 + extraU, all, keep3);
  }
  c->Dispatch(groupsX, groupsY, 1);
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);  // before OM restore re-binds the DSV
  if (extraU) {
    const UINT keep2[2] = {keep, keep};
    c->CSSetUnorderedAccessViews(1, extraU, savedU, keep2);
    for (ID3D11UnorderedAccessView* u : savedU)
      if (u) u->Release();
  }
  if (srv2) {
    c->CSSetShaderResources(2, 1, &savedT2);
    if (savedT2) savedT2->Release();
  }
  RestoreState(c, s.ctx1, sv);
}

// Verify mode: the bindings we touch, read before and after our work on
// DCS's context (pointers and *1 offsets; no references kept).
struct Bind {
  void* p[24] = {};
  UINT u[8] = {};
  bool operator==(const Bind& o) const { return !memcmp(p, o.p, sizeof(p)) && !memcmp(u, o.u, sizeof(u)); }
};
std::atomic<uint64_t> g_stateChecks{0}, g_stateDiffs{0};
Bind ReadBind(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1) {
  Bind b;
  int n = 0;
  auto put = [&](IUnknown* x) {
    b.p[n++] = x;
    if (x) x->Release();
  };
  ID3D11ComputeShader* cs = nullptr;
  c->CSGetShader(&cs, nullptr, nullptr);
  put(cs);
  ID3D11ShaderResourceView* srv[3] = {};  // t2: the motion copy's MV target (R70)
  c->CSGetShaderResources(0, 3, srv);
  put(srv[0]), put(srv[1]), put(srv[2]);
  ID3D11UnorderedAccessView* uav[3] = {};  // u2: the motion copy's depth plane (revision 4)
  c->CSGetUnorderedAccessViews(0, 3, uav);
  put(uav[0]), put(uav[1]), put(uav[2]);
  ID3D11Buffer* cb[3] = {};
  if (c1)
    c1->CSGetConstantBuffers1(0, 3, cb, b.u, b.u + 3);
  else
    c->CSGetConstantBuffers(0, 3, cb);
  put(cb[0]), put(cb[1]), put(cb[2]);
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  c->OMGetRenderTargets(8, rtv, &dsv);
  for (auto* r : rtv) put(r);
  put(dsv);
  return b;
}

// The dispatch on DCS's context: window of `run` around gaze (gx, gy).
// Returns false (nothing queued on the GPU, state untouched) on any setup
// failure.
bool Dispatch(const Run& r, Slot& sl) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  const SrvEntry* se = FindSrv(r);
  if (!se) {
    g_noSrv++;
    return false;
  }
  ID3D11ShaderResourceView* srvs[2] = {se->srv, se->stencil};
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(s.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  Params p{};
  p.gaze[0] = static_cast<float>(sl.gx);
  p.gaze[1] = static_cast<float>(sl.gy);
  p.vpOrg[0] = r.vp.TopLeftX;
  p.vpOrg[1] = r.vp.TopLeftY;
  p.vpSize[0] = r.vp.Width;
  p.vpSize[1] = r.vp.Height;
  p.tex[0] = static_cast<int32_t>(r.texW);
  p.tex[1] = static_cast<int32_t>(r.texH);
  p.slice = 0;  // the SRV covers only the DSV's slice
  p.stride = sl.stride;
  p.half = sl.half;
  p.G = sl.G;
  memcpy(m.pData, &p, sizeof(p));
  c->Unmap(s.params, 0);

  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  const bool tm = qvcost::On();  // [Log] CostTiming: the dispatch's GPU timestamps (cost line only)
  if (tm && sl.dj) c->Begin(sl.dj);
  if (tm && sl.ts0) c->End(sl.ts0);
  RunCs(r, s.params, s.cs[r.variant], srvs, s.uav, static_cast<UINT>((sl.G + 7) / 8),
        static_cast<UINT>((sl.G + 7) / 8));
  D3D11_BOX box{0, 0, 0, static_cast<UINT>((kHeader + 2 * sl.G * sl.G) * 4), 1, 1};
  c->CopySubresourceRegion(sl.staging, 0, 0, 0, 0, s.out, 0, &box);
  if (tm && sl.ts1) c->End(sl.ts1);
  if (tm && sl.dj) c->End(sl.dj);
  sl.timed = tm && sl.ts0 && sl.ts1 && sl.dj;
  if (check) {
    g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) g_stateDiffs++;
  }
  return true;
}
