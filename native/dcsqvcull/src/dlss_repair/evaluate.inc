// Around DCS's DLSS call: Cheeky's status, the inputs, what is due, the dispatches (Before, After)
// Part of dlss_repair.h, included there in its place (inside its namespace); not a header of its own.

// Worker (each tick until found): Cheeky creates the block when it attaches; opened read-only.
inline void OpenCheekyStatus() {
  if (g_cheekyView.load()) return;
  wchar_t name[64];
  swprintf_s(name, L"Local\\DcsVrControlStatus-%lu", GetCurrentProcessId());
  HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
  if (!m) return;
  void* p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 128);
  if (!p) {
    CloseHandle(m);
    return;
  }
  g_cheekyMap = m;
  g_cheekyView.store(static_cast<const volatile uint8_t*>(p));
  Log("dlss repair: Cheeky's status block found: with DLSS 5 on, the repair rebuilds in DLSS 5's tones");
}
// Payload stop, with no evaluation in flight (under g_evalLock).
inline void CloseCheekyStatus() {
  const volatile uint8_t* p = g_cheekyView.exchange(nullptr);
  if (p) UnmapViewOfFile(const_cast<uint8_t*>(p));
  if (g_cheekyMap) CloseHandle(g_cheekyMap), g_cheekyMap = nullptr;
}
// Tests: a block of their own in place of Cheeky's (null: none).
inline const CheekyStatusHead* g_testCheeky = nullptr;
// The block's flags, DLSS-NR evaluations per second and age (seqlock: an even sequence unchanged around the copy; the
// first 40 bytes of the 128-byte block).
inline bool ReadCheekyStatus(uint32_t* flags, uint32_t* nrEvalsPerSec, uint64_t* ageMs) {
  CheekyStatusHead h{};
  if (g_testCheeky) {
    h = *g_testCheeky;
  } else {
    const volatile uint8_t* p = g_cheekyView.load(std::memory_order_acquire);
    if (!p) return false;
    bool ok = false;
    for (int i = 0; i < 8 && !ok; ++i) {
      const uint32_t s0 = *reinterpret_cast<const volatile uint32_t*>(p + 12);
      if (s0 & 1u) continue;
      std::atomic_thread_fence(std::memory_order_acquire);
      for (size_t k = 0; k < sizeof(h); ++k) reinterpret_cast<uint8_t*>(&h)[k] = p[k];
      std::atomic_thread_fence(std::memory_order_acquire);
      ok = *reinterpret_cast<const volatile uint32_t*>(p + 12) == s0;
    }
    if (!ok) return false;
  }
  if (h.magic != kCheekyStatusMagic || h.version != 1 || h.size != 128) return false;
  *flags = h.flags;
  *nrEvalsPerSec = h.nrEvalsPerSec;
  const uint64_t now = GetTickCount64();
  *ageMs = now >= h.publishMs ? now - h.publishMs : 0;
  return true;
}
inline int g_dlss5Logged[3] = {-1, -1, -1};  // render thread: the last DLSS 5 state logged per Dlss5LogClass (-1: none yet)

struct CsState {
  UINT cbFirst = 0, cbNum = 0;  // CS b0's constant range (cbRange: bound with a range)
  bool cbRange = false;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  ID3D11Buffer* cb = nullptr;
  ID3D11ShaderResourceView* srv[9] = {};  // t0..t8 (the blend binds nine)
  ID3D11UnorderedAccessView* uav[4] = {};  // u0..u3 (the age pass binds four)
};
inline void Save(ID3D11DeviceContext* c, CsState& s) {
  c->CSGetShader(&s.cs, s.inst, &s.nInst);
  ID3D11DeviceContext1* c1 = nullptr;  // CS b0 with its constant range (DCS may bind a range with *1)
  if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
    c1->CSGetConstantBuffers1(0, 1, &s.cb, &s.cbFirst, &s.cbNum);
    s.cbRange = s.cb && s.cbNum != 0;
    c1->Release();
  } else {
    c->CSGetConstantBuffers(0, 1, &s.cb);
  }
  c->CSGetShaderResources(0, 9, s.srv);
  c->CSGetUnorderedAccessViews(0, 4, s.uav);
}
inline void Restore(ID3D11DeviceContext* c, CsState& s) {
  c->CSSetShader(s.cs, s.nInst ? s.inst : nullptr, s.nInst);
  ID3D11DeviceContext1* c1 = nullptr;
  if (s.cbRange && SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
    c1->CSSetConstantBuffers1(0, 1, &s.cb, &s.cbFirst, &s.cbNum);
    c1->Release();
  } else {
    c->CSSetConstantBuffers(0, 1, &s.cb);
  }
  c->CSSetShaderResources(0, 9, s.srv);
  const UINT keep[4] = {static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1)};
  c->CSSetUnorderedAccessViews(0, 4, s.uav, keep);
  Rel(s.cs), Rel(s.cb);
  for (auto*& u : s.uav) Rel(u);
  for (UINT i = 0; i < s.nInst && i < 256; ++i) Rel(s.inst[i]);
  for (auto*& v : s.srv) Rel(v);
}

// What one evaluation of ours holds (render thread): the device, the masks (AddRef'd), and DCS's compute state while
// ours is bound. ReleaseHeld runs at the end of After / Before, and from EvalHook's fault handler, so a fault releases
// what was taken so far and puts DCS's compute state back. (The views of DCS's textures are the slot's cache.)
struct Held {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11ShaderResourceView* mask[3] = {};  // the emitter, alpha-effect and cockpit-glass masks
  CsState st;
  bool saved = false;                      // st holds DCS's compute state (ours is bound)
};
inline Held g_held;
inline void ReleaseHeld() {
  Held& hd = g_held;
  if (hd.saved && hd.c) Restore(hd.c, hd.st);
  hd.saved = false;
  hd.st = CsState{};
  for (auto*& s : hd.mask) Rel(s);
  Rel(hd.dev);
  hd.c = nullptr;
}
inline void ReleaseHeldSeh() {
  __try {
    ReleaseHeld();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_held.saved = false;  // given up: what is left is leaked, never used again
  }
}

// The inputs Before and After read alike: the render size of this evaluation (else the creation's), the subrect bases,
// DCS's textures and their views (the slot's cache), and whether every subrect fits its texture.
struct EvalInputs {
  const Sizes* sz = nullptr;
  uint32_t w = 0, hh = 0, bx = 0, by = 0, mx = 0, my = 0, dx = 0, dy = 0;
  D3D11Res *colorR = nullptr, *mvR = nullptr, *depthR = nullptr;
  ID3D11ShaderResourceView *colorSrv = nullptr, *mvSrv = nullptr, *depthSrv = nullptr;
};
inline bool ReadInputs(const void* h, const NgxParam* p, EvalInputs& in) {
  in.sz = FindSizes(h);
  in.w = in.sz ? in.sz->inW : 0, in.hh = in.sz ? in.sz->inH : 0;
  uint32_t rw = 0, rh = 0;
  if (p->Get("DLSS.Render.Subrect.Dimensions.Width", &rw) == 1 && p->Get("DLSS.Render.Subrect.Dimensions.Height", &rh) == 1 && rw && rh)
    in.w = rw, in.hh = rh;
  p->Get("DLSS.Input.Color.Subrect.Base.X", &in.bx);
  p->Get("DLSS.Input.Color.Subrect.Base.Y", &in.by);
  p->Get("DLSS.Input.MV.Subrect.Base.X", &in.mx);
  p->Get("DLSS.Input.MV.Subrect.Base.Y", &in.my);
  p->Get("DLSS.Input.Depth.Subrect.Base.X", &in.dx);
  p->Get("DLSS.Input.Depth.Subrect.Base.Y", &in.dy);
  p->Get("Color", &in.colorR);
  p->Get("MotionVectors", &in.mvR);
  p->Get("Depth", &in.depthR);
  return in.w && in.hh && in.colorR && in.mvR && in.depthR;
}
inline bool ResolveViews(ID3D11Device* dev, ViewState& v, EvalInputs& in) {
  in.colorSrv = CachedSrv(dev, v.color, reinterpret_cast<ID3D11Resource*>(in.colorR), false);
  in.mvSrv = CachedSrv(dev, v.mv, reinterpret_cast<ID3D11Resource*>(in.mvR), false);
  in.depthSrv = CachedSrv(dev, v.depth, reinterpret_cast<ID3D11Resource*>(in.depthR), true);
  const D3D11_TEXTURE2D_DESC &cd = v.color.desc, &md = v.mv.desc, &dd = v.depth.desc;
  return in.colorSrv && in.mvSrv && in.depthSrv && in.bx + in.w <= cd.Width && in.by + in.hh <= cd.Height &&
         in.mx + in.w <= md.Width && in.my + in.hh <= md.Height && in.dx + in.w <= dd.Width && in.dy + in.hh <= dd.Height;
}

// What After resolved for one evaluation (render thread): DCS's inputs and their views, the feature's slot, DLSS's
// output (its UAV, subrect and size), whether the blend reads that output in place, and DLSS 5 in it.
struct AfterPlan {
  EvalInputs in;
  int vi = -1;
  ViewState* v = nullptr;
  D3D11Res* outR = nullptr;
  ID3D11UnorderedAccessView* outUav = nullptr;
  uint32_t ox = 0, oy = 0, outW = 0, outH = 0;
  bool inPlace = false;  // the blend reads DLSS's output in place (InPlaceFor), else from v->old
  bool dlss5 = false;    // DLSS 5 in this view's output (Dlss5Output)
  bool tone = false;     // DLSS 5 rebuilt in its tones (the tone pass and the toned blend are available)
};

// The output copy the blend reads where it cannot read DLSS's output in place: made on first need, at the output's size
// and format; a copy left from another size or format goes. False when it cannot be created (logged once).
inline bool EnsureOutputCopy(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH, DXGI_FORMAT fmt) {
  if (v.old && v.oldW == outW && v.oldH == outH && v.oldFmt == fmt) return true;
  Rel(v.oldSrv), Rel(v.old);
  D3D11_TEXTURE2D_DESC d{};
  d.Width = outW, d.Height = outH, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
  d.Format = fmt;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.old)) || FAILED(dev->CreateShaderResourceView(v.old, nullptr, &v.oldSrv))) {
    Rel(v.oldSrv), Rel(v.old);
    static bool logged = false;
    if (!logged) {
      logged = true;
      Log("dlss repair: the copy of DLSS's output (fmt %d %ux%u) could not be created: those evaluations are left as they are",
          fmt, outW, outH);
    }
    return false;
  }
  v.oldW = outW, v.oldH = outH, v.oldFmt = fmt;
  return true;
}

// DLSS 5 in this view's output (Cheeky's status block, Dlss5Output) and whether the toned path is available (its
// shaders and the slot's tone buffer); without DLSS 5 the slot's tone buffer goes. Each view class's state is logged
// at its changes (Dlss5LogChange).
inline void DecideDlss5(ID3D11Device* dev, const void* h, AfterPlan& pl) {
  ViewState& v = *pl.v;
  uint32_t cf = 0, nrEvals = 0;
  uint64_t age = 0;
  const bool st = ReadCheekyStatus(&cf, &nrEvals, &age);
  const bool standIn = IsCheekyStandIn(h);
  const int cls = pl.in.sz ? pl.in.sz->cls : 0;
  pl.dlss5 = Dlss5Output(st, cf, nrEvals, age, standIn, cls);
  if (pl.dlss5)
    pl.tone = (pl.inPlace ? g_toneInCs && g_blendToneInCs : g_toneCs && g_blendToneCs) && EnsureTone(dev, v, pl.outW, pl.outH);
  else if (v.tone)
    Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone), v.toneN = 0;  // DLSS 5 off: its VRAM back
  const int state = pl.dlss5 ? (pl.tone ? 2 : 1) : 0;
  const int logCls = Dlss5LogClass(standIn, cls);
  if (Dlss5LogChange(g_dlss5Logged, logCls, state))
    Log("dlss repair: %s views: %s", logCls == 2 ? "focus" : logCls == 1 ? "periphery" : "unknown",
        state == 2 ? "DLSS 5 in the output (Cheeky NR on): repaired pixels and the light clamp in DLSS 5's tones (local colour transfer)"
        : state == 1 ? "DLSS 5 in the output but the colour transfer is not available: its output is left alone"
                     : "DLSS 5 off: the plain repair");
}

// After, step 1 (resolve): DCS's parameters and textures, the slot, the shaders and textures of the repair, DLSS's
// output and how the blend reads it, DLSS 5. False: this evaluation is left as DLSS made it (counted as skipped when
// its parameters are missing; a view that cannot be used is logged once). g_held.dev holds the device once it is had.
inline bool ResolveAfter(ID3D11DeviceContext* c, const void* h, const NgxParam* p, int64_t now, AfterPlan& pl) {
  EvalInputs& in = pl.in;
  p->Get("Output", &pl.outR);
  p->Get("DLSS.Output.Subrect.Base.X", &pl.ox);
  p->Get("DLSS.Output.Subrect.Base.Y", &pl.oy);
  const bool have = ReadInputs(h, p, in);
  pl.outW = in.sz ? in.sz->outW : 0, pl.outH = in.sz ? in.sz->outH : 0;
  if (!pl.outW || !pl.outH) {
    p->Get("OutWidth", &pl.outW);
    p->Get("OutHeight", &pl.outH);
  }
  if (!have || !pl.outR || !pl.outW || !pl.outH) {
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  ID3D11Device*& dev = g_held.dev;
  c->GetDevice(&dev);
  if (!dev) return false;
  pl.vi = SlotOf(h);
  ViewState& v = g_v[pl.vi];
  pl.v = &v;
  v.lastUse = now;
  const uint32_t w = in.w, hh = in.hh, outW = pl.outW, outH = pl.outH, ox = pl.ox, oy = pl.oy;
  // f7: a parked view (the low-light gate closed for EdgeRepairParkAfter evaluations) makes none of the repair's own
  // textures here; Unpark makes them when the gate opens (After).
  const bool base = EnsureBase(dev), texs = base && (v.parked || EnsureView(dev, v, w, hh));
  bool ok = texs && ResolveViews(dev, v, in);
  pl.outUav = ok ? CachedUav(dev, v.out, reinterpret_cast<ID3D11Resource*>(pl.outR)) : nullptr;
  const D3D11_TEXTURE2D_DESC& od = v.out.desc;
  ok = ok && pl.outUav && ox + outW <= od.Width && oy + outH <= od.Height;
  if (!ok && !g_badLogged) {
    g_badLogged = true;
    Log("dlss repair: view %d not usable: shaders %d, own textures %d (%ux%u); color fmt %d %ux%u (srv %d), mv fmt %d %ux%u "
        "(srv %d), depth fmt %d %ux%u (srv %d), output fmt %d %ux%u bind 0x%x (uav %d), out %ux%u at %u,%u, render %ux%u at %u,%u",
        pl.vi, base, texs, w, hh, v.color.desc.Format, v.color.desc.Width, v.color.desc.Height, in.colorSrv != nullptr,
        v.mv.desc.Format, v.mv.desc.Width, v.mv.desc.Height, in.mvSrv != nullptr, v.depth.desc.Format, v.depth.desc.Width,
        v.depth.desc.Height, in.depthSrv != nullptr, od.Format, od.Width, od.Height, od.BindFlags, pl.outUav != nullptr, outW,
        outH, ox, oy, w, hh, in.bx, in.by);
  }
  // The blend reads DLSS's output in place where the device can (no copy: about 83 MB less with Quad Views), else
  // from the slot's copy; reading in place, a copy left from before goes.
  pl.inPlace = ok && InPlaceFor(dev, v, od.Format);
  if (pl.inPlace && v.old) {
    Rel(v.oldSrv), Rel(v.old);
    v.oldW = v.oldH = 0, v.oldFmt = DXGI_FORMAT_UNKNOWN;
  }
  if (v.parked) return ok;  // f7: the output copy, the lists and DLSS 5's tone sums too (Unpark)
  if (ok && !pl.inPlace) ok = EnsureOutputCopy(dev, v, outW, outH, od.Format);
  ok = ok && EnsureList(dev, v, outW, outH);
  if (ok) DecideDlss5(dev, h, pl);
  return ok;
}

// f7 VRAM ([DLSS] EdgeRepairParkAfter): the bytes of the repair's own textures in this slot (the log lines).
inline double ParkBytes(const ViewState& v) {
  auto buf = [](ID3D11Buffer* b) -> double {
    if (!b) return 0.0;
    D3D11_BUFFER_DESC d{};
    b->GetDesc(&d);
    return d.ByteWidth;
  };
  double n = 0.0;
  if (v.age[0]) n += 2.0 * v.w * v.h * (2 + 2) + static_cast<double>(TileCount(v.w)) * TileCount(v.h) + 8;
  if (v.old) n += static_cast<double>(v.oldW) * v.oldH * 8;  // the copy path (formats up to 8 bytes; in place: none)
  n += buf(v.tone);
  for (ID3D11Buffer* b : v.list) n += buf(b);
  n += buf(v.args) + buf(v.argsAll) + buf(v.counts) + buf(v.countsAll);
  return n;
}
// The low-light gate closed for EdgeRepairParkAfter evaluations in a row (render thread, after this evaluation's
// dispatch, which left DLSS's output alone): the repair's own textures go. Exact: while the gate is closed nothing reads
// them (havePrev and ageValid are already false), and when it opens the first evaluation has no history, so it writes
// this frame's depth, ages and count before anything reads them (only the meter's buffers and the views of DCS's
// textures stay).
inline void Park(ViewState& v, int vi, uint32_t after) {
  const double mb = ParkBytes(v) / 1048576.0;
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  Rel(v.oldSrv), Rel(v.old);
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  FreeList(v);
  v.w = v.h = v.oldW = v.oldH = 0;
  v.oldFmt = DXGI_FORMAT_UNKNOWN;
  v.havePrev = false, v.ageValid = false;
  v.parked = true;
  g_parks.fetch_add(1, std::memory_order_relaxed);
  Log("dlss repair: view %d parked: the low-light gate closed for %u evaluations, its repair textures freed (%.1f MB: ages, "
      "depth copies, tiles, tone sums, tile lists; [DLSS] EdgeRepairParkAfter=%u, 0 keeps them)",
      vi, after, mb, after);
}
// The gate open again on a parked view (render thread, before this evaluation's dispatch): the textures ResolveAfter
// skipped. False: not made (this evaluation is left as DLSS made it; the next one tries again).
inline bool Unpark(ID3D11Device* dev, const void* h, AfterPlan& pl) {
  ViewState& v = *pl.v;
  const D3D11_TEXTURE2D_DESC& od = v.out.desc;
  const bool ok = EnsureView(dev, v, pl.in.w, pl.in.hh) && (pl.inPlace || EnsureOutputCopy(dev, v, pl.outW, pl.outH, od.Format)) &&
                  EnsureList(dev, v, pl.outW, pl.outH);
  if (!ok) {
    if (g_unparkFailed.fetch_add(1, std::memory_order_relaxed) == 0)
      Log("dlss repair: view %d: the gate opened but its repair textures could not be made again: left as DLSS made it, "
          "retried each evaluation", pl.vi);
    return false;
  }
  DecideDlss5(dev, h, pl);
  v.parked = false, v.closedN = 0;
  v.havePrev = false, v.ageValid = false;  // (already: the history starts over)
  g_unparks.fetch_add(1, std::memory_order_relaxed);
  Log("dlss repair: view %d unparked: the low-light gate opened, its repair textures made again (%.1f MB)", pl.vi,
      ParkBytes(v) / 1048576.0);
  return true;
}

// After, step 2 (bind): the passes' constant buffer for this evaluation (the tuning, DCS's subrects, jitter and MV
// scale, the flags).
inline Params AfterParams(const AfterPlan& pl, const Tuning& tu, float jx, float jy, float sx, float sy, bool maskExpected) {
  const EvalInputs& in = pl.in;
  const ViewState& v = *pl.v;
  Params prm{};
  prm.size[0] = static_cast<int32_t>(in.w), prm.size[1] = static_cast<int32_t>(in.hh);
  prm.mvBase[0] = static_cast<int32_t>(in.mx), prm.mvBase[1] = static_cast<int32_t>(in.my);
  prm.mvScale[0] = sx, prm.mvScale[1] = sy;
  namespace K = ::dkeys;
  prm.flags = AfterFlags(v.ageValid, tu[K::kEdgeRepair], maskExpected,
                         AfterEmittersInjected(::dmask::g_lightOn.load(std::memory_order_relaxed), g_injOn.load(std::memory_order_relaxed),
                                               g_injDead.load(std::memory_order_relaxed)),
                         DepthNotInverted(in.sz));
  prm.depthBase[0] = static_cast<int32_t>(in.dx), prm.depthBase[1] = static_cast<int32_t>(in.dy);
  prm.zRatio = static_cast<float>(tu[K::kEdgeRepairDepthRatio]) / 100.f;
  const int lr = tu[K::kEdgeRepairLights];
  prm.lightRatio = lr > 0 ? static_cast<float>(std::max(lr, kLightRatioOnMin)) / 100.f : 0.f;
  prm.frames = static_cast<uint32_t>(tu[K::kEdgeRepairFrames]);
  prm.flatFrames = static_cast<uint32_t>(tu[K::kEdgeRepairFlatFrames]);
  prm.ratio[0] = static_cast<float>(in.w) / static_cast<float>(pl.outW);
  prm.ratio[1] = static_cast<float>(in.hh) / static_cast<float>(pl.outH);
  // gJitter is the sample's offset from the texel centre (the shaders read the unjittered position p at texel p - gJitter
  // - 0.5). DCS's Jitter.Offset is the image's shift (+x right, +y down): the same Halton(2,3) - 0.5 values as its gProj
  // shift (DcsQvCull cockpit_motion jitterCur) and DLSS's own convention (the real-DLSS harness: the opposite sign gives
  // 3.5x the error on a still scene). So a texel samples the scene at its centre minus Jitter.Offset: the negation.
  prm.jitter[0] = -jx;
  prm.jitter[1] = -jy;
  prm.colorBase[0] = static_cast<int32_t>(in.bx), prm.colorBase[1] = static_cast<int32_t>(in.by);
  prm.outBase[0] = static_cast<int32_t>(pl.ox), prm.outBase[1] = static_cast<int32_t>(pl.oy);
  prm.outSize[0] = static_cast<int32_t>(pl.outW), prm.outSize[1] = static_cast<int32_t>(pl.outH);
  prm.strength = static_cast<float>(tu[K::kEdgeRepairStrength]) / 100.f;
  return prm;
}

// The 'first view' line: once per feature handle, and again after a mission change (dlssv::life::NoteMissionEvent).
inline void LogFirstView(const AfterPlan& pl, const void* h, const Params& prm, float jx, float jy, float sx, float sy) {
  ViewState& v = *pl.v;
  const uint32_t gen = g_missionGen.load(std::memory_order_relaxed);
  if (v.loggedGen == gen) return;
  v.loggedGen = gen;
  g_firstLogged = true;
  const EvalInputs& in = pl.in;
  Log("dlss repair: first view %d (handle 0x%llx%s, %s): render %ux%u (color at %u,%u fmt %d, mv at %u,%u fmt %d, mv "
      "scale %.2f,%.2f), output %ux%u at %u,%u fmt %d, Jitter.Offset %.3f,%.3f, frames %u; depth fmt %d at %u,%u, create flags "
      "0x%x; output read %s; DLSS 5 %s",
      pl.vi, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), IsCheekyStandIn(h) ? ", Cheeky stand-in" : "",
      in.sz && in.sz->cls == 1 ? "periphery" : in.sz && in.sz->cls == 2 ? "focus" : "view class unknown", in.w, in.hh, in.bx,
      in.by, v.color.desc.Format, in.mx, in.my, v.mv.desc.Format, sx, sy, pl.outW, pl.outH, pl.ox, pl.oy, v.out.desc.Format, jx,
      jy, prm.frames, v.depth.desc.Format, in.dx, in.dy, in.sz ? in.sz->createFlags : 0u,
      pl.inPlace ? "in place (typed UAV load)" : "from a copy (the device cannot load its format from a UAV)",
      pl.dlss5 ? (pl.tone ? "on (toned)" : "on (left alone)") : "off");
}

// The scene meter's buffers of a view (the low-light gate): made on first need, kept with the view.
inline bool EnsureMeter(ID3D11Device* dev, ViewState& v) {
  if (v.meter && v.meterUav && v.meterStage[0] && v.meterStage[1] && v.meterStage[2]) return true;
  Rel(v.meterUav), Rel(v.meter);
  for (ID3D11Buffer*& b : v.meterStage) Rel(b);
  v.meterN = 0;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 8, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  D3D11_UNORDERED_ACCESS_VIEW_DESC bu{};
  bu.Format = DXGI_FORMAT_R32_UINT, bu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, bu.Buffer.NumElements = 2;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.meter)) || FAILED(dev->CreateUnorderedAccessView(v.meter, &bu, &v.meterUav)))
    return false;
  D3D11_BUFFER_DESC sd{};
  sd.ByteWidth = 8, sd.Usage = D3D11_USAGE_STAGING, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  for (ID3D11Buffer*& b : v.meterStage)
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &b))) return false;
  return true;
}
// The view's meter reading from two evaluations ago (no wait: a copy still in flight is skipped), into g_gateRd.
// 1: a reading; 0: none due yet; -1: failed (gate::Read).
inline int ReadMeter(ID3D11DeviceContext* c, ViewState& v, int vi, bool focus, int64_t now) {
  if (!v.meter || v.meterN < 2) return 0;
  ID3D11Buffer* st = v.meterStage[(v.meterN + 1) % 3];  // copied at evaluation meterN - 2
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) || !m.pData) return -1;
  const uint32_t* u = static_cast<const uint32_t*>(m.pData);
  const uint32_t sum = u[0], n = u[1];
  c->Unmap(st, 0);
  double mean = 0.0;
  if (!gate::MeterMean(sum, n, &mean)) return -1;
  g_gateRd[vi] = gate::Reading{mean, n, now, focus};
  return 1;
}
// The gate's weight for this evaluation (render thread): the meter read (rd, ReadMeter's result), the readings into the
// scene level, one step of the gate. -1 while nothing is known (gate::Weight).
inline double GateWeight(const Tuning& tu, int rd, int64_t now, int64_t freq) {
  const uint32_t gen = g_missionGen.load(std::memory_order_relaxed);
  if (gen != g_gateGen) {  // a new mission: its first reading sets the state at once
    g_gateGen = gen;
    g_gate = gate::Ctl{};
    for (gate::Reading& r : g_gateRd) r = gate::Reading{};
  }
  const bool lowLight = tu[::dkeys::kEdgeRepairLowLight] != 0;
  if (lowLight) gate::Read(g_gate, rd, now, freq);
  else g_gate.miss = 0, g_gate.blind = false;  // Always: the meter's reads do not matter
  double level = 0.0, all = 0.0;
  const bool have = gate::SceneLevel(g_gateRd, 8, now, freq, &level, &all);
  if (have) {
    g_gateLevel.store(static_cast<float>(level), std::memory_order_relaxed);
    g_gateLevelAll.store(static_cast<float>(all), std::memory_order_relaxed);
  }
  const double dt = g_gate.qpc ? static_cast<double>(now - g_gate.qpc) / static_cast<double>(freq) : 0.0;
  g_gate.qpc = now;
  const double w = gate::Weight(g_gate, lowLight, have, level, tu[::dkeys::kEdgeRepairLowLightLevel] * gate::kLevelUnit,
                                (std::min)(dt, 0.25));
  g_gateBlind.store(g_gate.blind ? 1 : 0, std::memory_order_relaxed);
  g_gateW.store(lowLight ? static_cast<float>(w) : -1.f, std::memory_order_relaxed);
  g_gateOpen.store(lowLight && !g_gate.blind && g_gate.s.w >= 0.0 ? (g_gate.s.open ? 1 : 0) : -1, std::memory_order_relaxed);
  // Every change is counted here, on the render thread: the worker's log samples the state and would miss a quick
  // blind / reading / blind cycle (REVIEW_R5 #1).
  const int state = !lowLight ? -1 : g_gate.blind ? 2 : g_gate.s.w >= 0.0 ? (g_gate.s.open ? 1 : 0) : -1;
  if (state != g_gateState) {
    if (state >= 0) g_gateChanges.fetch_add(1, std::memory_order_relaxed);
    g_gateState = state;
  }
  return w;
}

// After, step 3 (dispatch), with the constant buffer mapped: the age pass, then (with history) the output copy, the
// tone pass and the blend. DCS's compute state is saved before and put back after (g_held while ours is bound).
// light: the view's emitter mask (null: none found; the age pass then reads 0, no emitter).
// repair false (the low-light gate closed): the scene meter alone, DLSS's output untouched.
inline void DispatchAfter(ID3D11DeviceContext* c, ID3D11Device* dev, const AfterPlan& pl, ID3D11ShaderResourceView* light,
                          bool histOk, bool everyTile, bool repair = true, bool meter = false) {
  ViewState& v = *pl.v;
  const EvalInputs& in = pl.in;
  const bool inPlace = pl.inPlace, tone = pl.tone;
  ID3D11UnorderedAccessView* outUav = pl.outUav;
  CsState& st = g_held.st;
  Save(c, st);
  g_held.c = c, g_held.saved = true;
  Timing* tm = BeginTiming(dev, c, true);
  ID3D11ShaderResourceView* none[9] = {};
  ID3D11UnorderedAccessView* noUav[4] = {};
  const int cur = v.cur ^ 1, prv = v.cur;
  c->CSSetConstantBuffers(0, 1, &g_cb);
  if (meter) {  // the scene meter (the low-light gate): its sum and count, copied for the read two evaluations later
    const UINT zero[4] = {};
    c->ClearUnorderedAccessViewUint(v.meterUav, zero);
    c->CSSetShader(g_meterCs, nullptr, 0);
    c->CSSetUnorderedAccessViews(0, 1, &v.meterUav, nullptr);
    c->CSSetShaderResources(0, 1, &in.colorSrv);
    c->Dispatch(TileCount(TileCount(in.w)), TileCount(TileCount(in.hh)), 1);
    c->CSSetShaderResources(0, 1, none);
    c->CSSetUnorderedAccessViews(0, 1, noUav, nullptr);
    c->CopyResource(v.meterStage[v.meterN % 3], v.meter);
    ++v.meterN;
  }
  if (repair) {
    // Pass 1: this frame's depth into dz[cur] (dz[prv] holds the previous frame's), the ages, the count of uncovered
    // texels (u1, from 0; t5: the previous frame's, a cut there: no history) and the tiles. Without history (the first
    // frame, a gap, a reset) only the depth counts: the ages and the count are not read next frame (ageValid false).
    {
      const UINT zero[4] = {};
      c->ClearUnorderedAccessViewUint(v.cutUav[cur], zero);
      ID3D11ShaderResourceView* s1[7] = {in.depthSrv, v.dzSrv[prv], v.ageSrv[prv], in.mvSrv, light, v.cutSrv[prv], in.colorSrv};
      ID3D11UnorderedAccessView* u1[4] = {v.ageUav[cur], v.cutUav[cur], v.dzUav[cur], v.tilesUav};
      c->CSSetShader(g_ageCs, nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 4, u1, nullptr);
      c->CSSetShaderResources(0, 7, s1);
      c->Dispatch(TileCount(in.w), TileCount(in.hh), 1);
      c->CSSetShaderResources(0, 7, none);
      c->CSSetUnorderedAccessViews(0, 4, noUav, nullptr);
      MarkTiming(c, tm, kSegAge);
    }
    if (histOk && pl.dlss5 && !tone) {
      g_toneMissed.fetch_add(1, std::memory_order_relaxed);  // DLSS 5 without the transfer: its output left alone
    } else if (histOk) {
      // Pass 2: the blend, over DLSS's output in place or over its copy (t5: the count, a cut repairs nothing; t6: the tiles).
      if (!inPlace) {
        const D3D11_BOX box = {pl.ox, pl.oy, 0, pl.ox + pl.outW, pl.oy + pl.outH, 1};
        c->CopySubresourceRegion(v.old, 0, 0, 0, 0, reinterpret_cast<ID3D11Resource*>(pl.outR), 0, &box);
        MarkTiming(c, tm, kSegCopy);
      }
      const TileDispatch td = BuildTileLists(c, v, g_listCs, tone ? g_listToneCs : nullptr, v.tilesSrv, pl.outW, pl.outH, everyTile);
      if (tone) {
        // The tone pass (DLSS 5's output against the current frame, per 8x8 output tile of its list), read by the toned
        // blend (t7).
        ID3D11ShaderResourceView* st3[4] = {inPlace ? nullptr : v.oldSrv, in.colorSrv, v.ageSrv[cur], td.counts};
        ID3D11UnorderedAccessView* ut3[3] = {inPlace ? outUav : nullptr, v.toneUav, td.toneList};
        c->CSSetShader(inPlace ? g_toneInCs : g_toneCs, nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 3, ut3, nullptr);
        c->CSSetShaderResources(0, 4, st3);
        c->DispatchIndirect(td.args, 12);
        c->CSSetShaderResources(0, 4, none);
        c->CSSetUnorderedAccessViews(0, 3, noUav, nullptr);
      }
      ID3D11ShaderResourceView* s2[9] = {inPlace ? nullptr : v.oldSrv, in.colorSrv, v.ageSrv[cur], v.dzSrv[cur], light, v.cutSrv[cur],
                                         v.tilesSrv, tone ? v.toneSrv : nullptr, td.counts};
      ID3D11UnorderedAccessView* ub[2] = {outUav, td.blendList};
      c->CSSetShader(tone ? (inPlace ? g_blendToneInCs : g_blendToneCs) : (inPlace ? g_blendInCs : g_blendCs), nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 2, ub, nullptr);
      c->CSSetShaderResources(0, 9, s2);
      c->DispatchIndirect(td.args, 0);
      c->CSSetShaderResources(0, 9, none);
      c->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
      MarkTiming(c, tm, kSegBlend);
      g_applied.fetch_add(1, std::memory_order_relaxed);
      (inPlace ? g_inPlaceN : g_copyN).fetch_add(1, std::memory_order_relaxed);
      (inPlace ? g_inPlaceAll : g_copyAll).fetch_add(1, std::memory_order_relaxed);
      if (tone) g_toned.fetch_add(1, std::memory_order_relaxed);
    }
  }  // repair
  EndTiming(c, tm);
  Restore(c, st);
  g_held.saved = false, g_held.st = CsState{};
}

// After a successful DLSS evaluation (render thread): resolve, bind, dispatch. Plain pointers and COM only (the caller
// wraps it in SEH); what it holds is released at its end (ReleaseHeld), or by the caller's fault handler.
inline void After(void* ctxv, const void* h, const NgxParam* p) {
  ReleaseHeld();
  if (!g_on.load(std::memory_order_relaxed) || g_dead.load(std::memory_order_relaxed) || !ctxv || !p) return;
  ID3D11DeviceContext* c = static_cast<ID3D11DeviceContext*>(ctxv);
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  LARGE_INTEGER now, f;
  now.QuadPart = NowQpc();
  QueryPerformanceFrequency(&f);
  FreeIdleSlots(now.QuadPart, f.QuadPart);
  AfterPlan pl;
  const bool ok = ResolveAfter(c, h, p, now.QuadPart, pl);
  if (!g_held.dev) return;  // (no device: nothing held)
  if (ok) {
    ViewState& v = *pl.v;
    const Tuning tu = g_tuning.Load();
    int reset = 0;
    p->Get("Reset", &reset);
    // History: the previous evaluation of this feature less than 100 ms ago, no reset.
    const int64_t gap = g_testHistoryGap ? g_testHistoryGap : f.QuadPart / 10;
    const bool histOk = v.havePrev && !reset && now.QuadPart - v.lastQpc < gap;
    float jx = 0.f, jy = 0.f, sx = 1.f, sy = 1.f;
    p->Get("Jitter.Offset.X", &jx);
    p->Get("Jitter.Offset.Y", &jy);
    p->Get("MV.Scale.X", &sx);
    p->Get("MV.Scale.Y", &sy);
    // The view's emitter mask, as Before finds it (AddRef'd), whenever the emitter coverage is drawn (kEmitterAges:
    // the emitter ages gate the light clamp; a missing mask reads 0). kLeaveLitEmitters only while the lights' motion
    // is injected (the repair then leaves those emitters to DLSS); otherwise the lights are repaired like the rest.
    ID3D11ShaderResourceView*& light = g_held.mask[0];
    const bool maskExpected = AfterMaskExpected(::dmask::g_masksOn.load(std::memory_order_relaxed),
                                                ::dmask::g_emOn.load(std::memory_order_relaxed));
    if (maskExpected)
      FindViewMasks(static_cast<const void*>(pl.in.colorR), pl.in.bx, pl.in.by, pl.in.w, pl.in.hh, &light, nullptr, nullptr);
    Params prm = AfterParams(pl, tu, jx, jy, sx, sy, maskExpected);
    LogFirstView(pl, h, prm, jx, jy, sx, sy);
    // The low-light gate ([DLSS] EdgeRepairLowLight): this view's meter reading, the scene level, the weight. Closed
    // (0): only the meter runs and DLSS's output stays as DLSS made it.
    // Without the meter (its shader or buffers not made) the gate cannot see the scene: the repair runs as without it
    // (logged once by the worker). With it, until the first reading (two evaluations) the gate counts as closed: a day
    // mission is stock from its first frame; a readback that never lands in time opens it (gate::kBlindReads).
    const bool meter = g_meterCs && EnsureMeter(g_held.dev, v);
    if (tu[::dkeys::kEdgeRepairLowLight] && !meter) g_gateNoMeter.store(g_meterCs ? 2 : 1, std::memory_order_relaxed);
    // The view's class when it is known (final audit B1: every Cheeky stand-in counted as focus, so the periphery-only
    // scene level was never used); a stand-in of unknown class still counts as focus.
    const bool focusView = GateFocusView(IsCheekyStandIn(h), pl.in.sz ? pl.in.sz->cls : 0);
    const int rd = meter ? ReadMeter(c, v, pl.vi, focusView, now.QuadPart) : 0;
    double gw = GateWeight(tu, rd, now.QuadPart, f.QuadPart);
    if (tu[::dkeys::kEdgeRepairLowLight] && meter && gw < 0.0) gw = 0.0;
    bool repair = !(gw >= 0.0 && gw <= 0.0);
    if (repair && v.parked && !Unpark(g_held.dev, h, pl)) repair = false;  // f7: the gate opened on a parked view
    if (gw >= 0.0) gate::Apply(gw, &prm.strength, &prm.lightRatio);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &prm, sizeof(prm));
      c->Unmap(g_cb, 0);
      DispatchAfter(c, g_held.dev, pl, light, histOk, EveryTile(prm), repair, meter);
      if (repair) {
        v.cur ^= 1;            // dz[cur] is this frame's depth (the ages in age[cur] only when the blend ran: ageValid)
        v.ageValid = histOk;   // a gap or a reset: the ages start over as old (255) next frame
        v.havePrev = true;
        v.closedN = 0;
        if (gw >= 0.0 && gw < 1.0) g_gateFading.fetch_add(1, std::memory_order_relaxed);
      } else {
        v.ageValid = false, v.havePrev = false;  // the ages start over when the gate opens again
        g_gateStock.fetch_add(1, std::memory_order_relaxed);
        // f7 VRAM: the gate closed this long: the repair's own textures go until it opens (exact: see Park).
        const uint32_t parkAfter = static_cast<uint32_t>(tu[::dkeys::kEdgeRepairParkAfter]);
        if (!v.parked && parkAfter && ++v.closedN >= parkAfter) Park(v, pl.vi, parkAfter);
      }
      v.lastQpc = now.QuadPart;
    }
  }
  ReleaseHeld();
}

// Injection, before DLSS's evaluation (render thread, under SEH): the view's MV copy with the emitters' motion, handed
// to DLSS in place of DCS's for this call. RestoreParams() puts DCS's parameters back right after NGX returns (DCS reuses
// its parameter block).
struct Saved {
  bool set = false;
  D3D11Res* mv = nullptr;
  uint32_t mx = 0, my = 0;
};
inline void Before(void* ctxv, const void* h, NgxParam* p, Saved* sv) {
  sv->set = false;
  const Tuning tu = g_tuning.Load();
  const int ratio = tu[::dkeys::kEdgeRepairInject];  // 0 off, else 110..2000
  // The injection runs without the repair ([DLSS] EdgeRepair): its own switch (g_injOn) and its own fault (g_injDead).
  if (!g_injOn.load(std::memory_order_relaxed) || g_injDead.load(std::memory_order_relaxed) || ratio <= 0 || !ctxv || !p) return;
  ID3D11DeviceContext* c = static_cast<ID3D11DeviceContext*>(ctxv);
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  EvalInputs in;
  if (!ReadInputs(h, p, in)) return;
  ReleaseHeld();
  ID3D11Device*& dev = g_held.dev;
  c->GetDevice(&dev);
  if (!dev) return;
  LARGE_INTEGER now, freq;
  now.QuadPart = NowQpc();
  QueryPerformanceFrequency(&freq);
  FreeIdleSlots(now.QuadPart, freq.QuadPart);  // (After does it too; with the repair off, only here)
  ViewState& v = g_v[SlotOf(h)];
  v.lastUse = now.QuadPart;
  // [DLSS] EdgeRepairLightMotion: lights and afterburner flames (the emitter mask, else the brightness test).
  const bool lights = ::dmask::g_lightOn.load(std::memory_order_relaxed);
  const uint32_t w = in.w, hh = in.hh;
  // [DLSS] EdgeRepairLightMask: the view's emitter, alpha-effect and cockpit-glass masks (fresh: this frame's; AddRef'd).
  ID3D11ShaderResourceView*& lightSrv = g_held.mask[0];
  ID3D11ShaderResourceView*& partSrv = g_held.mask[1];
  ID3D11ShaderResourceView*& glassSrv = g_held.mask[2];
  if (::dmask::g_masksOn.load(std::memory_order_relaxed)) {
    FindViewMasks(static_cast<const void*>(in.colorR), in.bx, in.by, w, hh, &lightSrv, &partSrv, &glassSrv);
    (lightSrv ? g_lmMatched : g_lmUnmatched).fetch_add(1, std::memory_order_relaxed);
  }
  // Lights off and no alpha-effect or glass mask for this view this frame: nothing to inject, DCS's vectors stay.
  if (!lights && !partSrv && !glassSrv) {
    ReleaseHeld();
    return;
  }
  const bool base = EnsureBase(dev);
  bool ok = base && ResolveViews(dev, v, in);
  static bool viewsLogged = false, copyLogged = false;  // (render thread; once each per session)
  if (!ok && !viewsLogged) {
    viewsLogged = true;
    Log("dlss repair: injection: DCS's textures cannot be read for this view (shaders %d; color fmt %d %ux%u srv %d, mv fmt "
        "%d %ux%u srv %d, depth fmt %d %ux%u srv %d, render %ux%u): DCS's vectors kept",
        base, v.color.desc.Format, v.color.desc.Width, v.color.desc.Height, in.colorSrv != nullptr, v.mv.desc.Format,
        v.mv.desc.Width, v.mv.desc.Height, in.mvSrv != nullptr, v.depth.desc.Format, v.depth.desc.Width, v.depth.desc.Height,
        in.depthSrv != nullptr, w, hh);
  }
  const DXGI_FORMAT mvFmt = v.mv.desc.Format;
  if (ok && (!v.inj || v.injW != w || v.injH != hh || v.injFmt != mvFmt)) {
    Rel(v.injUav), Rel(v.inj);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w, d.Height = hh, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = mvFmt;
    d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.inj)) || FAILED(dev->CreateUnorderedAccessView(v.inj, nullptr, &v.injUav))) {
      Rel(v.injUav), Rel(v.inj);
      ok = false;
      if (!copyLogged) {
        copyLogged = true;
        Log("dlss repair: injection: its motion-vector copy (fmt %d %ux%u) could not be created: DCS's vectors kept", mvFmt, w, hh);
      }
    } else {
      v.injW = w, v.injH = hh, v.injFmt = mvFmt;
    }
  }
  if (ok) {
    Params prm{};
    prm.size[0] = static_cast<int32_t>(w), prm.size[1] = static_cast<int32_t>(hh);
    prm.mvBase[0] = static_cast<int32_t>(in.mx), prm.mvBase[1] = static_cast<int32_t>(in.my);
    prm.colorBase[0] = static_cast<int32_t>(in.bx), prm.colorBase[1] = static_cast<int32_t>(in.by);
    prm.depthBase[0] = static_cast<int32_t>(in.dx), prm.depthBase[1] = static_cast<int32_t>(in.dy);
    // kInjExactMask: the exact emitter mask of this view (else the brightness fallback); kInjNoLights without the
    // lights. The alpha-effect and glass masks (kInjAlphaFx, kInjGlass) come with their view's emitter mask
    // (FindViewMasks: the registry entry they hang off), whether or not the lights' motion is injected.
    prm.flags = InjectFlags(DepthNotInverted(in.sz), lightSrv != nullptr, lights, partSrv != nullptr, glassSrv != nullptr);
    prm.zRatio = static_cast<float>(tu[::dkeys::kEdgeRepairDepthRatio]) / 100.f;
    prm.injRatio = static_cast<float>(ratio) / 100.f;  // ratio > 0 here: 110..2000
    prm.reach = InjectReach(tu[::dkeys::kEdgeRepairInjectReach], w);
    if (partSrv) {  // the opacity (percent) from which an alpha effect takes its object's motion
      prm.partThr = static_cast<uint32_t>(std::clamp(::dmask::g_pmThr.load(std::memory_order_relaxed), 1, 100));
    }
    if (glassSrv) {  // the glass edge step (percent)
      prm.glassThr = static_cast<uint32_t>(std::clamp(::dmask::g_glThr.load(std::memory_order_relaxed), 1, 100));
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &prm, sizeof(prm));
      c->Unmap(g_cb, 0);
      CsState& st = g_held.st;
      Save(c, st);
      g_held.c = c, g_held.saved = true;
      ID3D11ShaderResourceView* s[6] = {in.colorSrv, in.depthSrv, in.mvSrv, lightSrv, (prm.flags & flag::kInjAlphaFx) ? partSrv : nullptr,
                                        (prm.flags & flag::kInjGlass) ? glassSrv : nullptr};
      ID3D11ShaderResourceView* none[6] = {};
      ID3D11UnorderedAccessView* noUav = nullptr;
      Timing* tm = BeginTiming(dev, c, false);
      c->CSSetShader(g_injCs, nullptr, 0);
      c->CSSetConstantBuffers(0, 1, &g_cb);
      c->CSSetUnorderedAccessViews(0, 1, &v.injUav, nullptr);
      c->CSSetShaderResources(0, 6, s);
      c->Dispatch((w + 7) / 8, (hh + 7) / 8, 1);
      c->CSSetShaderResources(0, 6, none);
      c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      MarkTiming(c, tm, kSegInject);
      EndTiming(c, tm);
      Restore(c, st);
      g_held.saved = false, g_held.st = CsState{};
      sv->set = true, sv->mv = in.mvR, sv->mx = in.mx, sv->my = in.my;
      p->Set("MotionVectors", reinterpret_cast<D3D11Res*>(static_cast<ID3D11Resource*>(v.inj)));
      p->Set("DLSS.Input.MV.Subrect.Base.X", 0u);
      p->Set("DLSS.Input.MV.Subrect.Base.Y", 0u);
      g_injected.fetch_add(1, std::memory_order_relaxed);
      if (lights) g_injLights.fetch_add(1, std::memory_order_relaxed);
    }
  }
  ReleaseHeld();
}
inline void RestoreParams(NgxParam* p, const Saved& sv) {
  if (!sv.set || !p) return;
  p->Set("MotionVectors", sv.mv);
  p->Set("DLSS.Input.MV.Subrect.Base.X", sv.mx);
  p->Set("DLSS.Input.MV.Subrect.Base.Y", sv.my);
}
