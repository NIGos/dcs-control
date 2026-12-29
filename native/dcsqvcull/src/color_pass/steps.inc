// Per frame: timing, readbacks, glare; [VrFx] steps and constants
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// Collects finished sets (never waits) and opens this frame's set.
inline void TimingFrameStart(ID3D11DeviceContext* c, Objects* o) {
  for (int i = 0; i < kQSets; ++i) {
    QSet& s = o->q[i];
    if (s.open) {  // the previous frame's set: no view 3 came
      c->End(s.disjoint);
      s.open = false;
      s.issued = true;
    }
  }
  const int next = static_cast<int>(++g_rt.qFrame % kQSets);
  QSet& n = o->q[next];
  if (n.issued) {
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    bool ok = c->GetData(n.disjoint, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
              dj.Frequency;
    double sum = 0, per[4] = {};
    for (int v = 0; ok && v < 4; ++v) {
      if (!(n.mask & (1u << v))) continue;
      UINT64 a = 0, b = 0;
      ok = c->GetData(n.ts[v * 2], &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
           c->GetData(n.ts[v * 2 + 1], &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && b >= a;
      per[v] = ok ? (b - a) * 1e6 / static_cast<double>(dj.Frequency) : 0;
      sum += per[v];
    }
    if (ok) {
      g_gpuUs.store(g_gpuUs.load() + sum);
      for (int v = 0; v < 4; ++v) g_gpuViewUs[v].store(g_gpuViewUs[v].load() + per[v]);
      g_timedFrames++;
    } else {
      g_lostSets++;
    }
    n.issued = false;
  }
  n.mask = 0;
  c->Begin(n.disjoint);
  n.open = true;
  g_rt.qCur = next;
}

// State readback for the log (render thread; never waits).
inline void ReadbackStep(ID3D11DeviceContext* c, Objects* o) {
  if (g_rt.rbPending >= 0 && ++g_rt.rbAge >= 3) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (c->Map(o->stStage[g_rt.rbPending], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) == S_OK) {
      const float* f = static_cast<const float*>(m.pData);
      g_rbAdapted = f[0], g_rbDcs = f[2], g_rbTarget = f[3], g_rbPeri = f[4], g_rbFocus = f[5], g_rbEc = f[11];
      g_rbValid = static_cast<const uint32_t*>(m.pData)[kStValid / 4], g_rbWaited = f[kStWaited / 4];
      g_rbStamp[0] = f[kStStamp / 4], g_rbStamp[1] = f[kStStamp / 4 + 1];
      g_rbFxLum = f[vrfx::kStFxLum / 4];
      for (int v = 0; v < 4; ++v) {  // logical P[r][c] at raw [c * 4 + r] (column-major cbuffer packing)
        const float* q = f + (kStProj + v * 64) / 4;
        g_rbProj[v][0] = q[0], g_rbProj[v][1] = q[5];
        g_rbProj[v][2] = q[14] != 0 ? q[2] / q[14] : 0.0f, g_rbProj[v][3] = q[14] != 0 ? q[6] / q[14] : 0.0f;
      }
      if (g_rt.rbEyes) {
        float eyes[2][16];
        memcpy(eyes, f + vrfx::kStFxEyes / 4, sizeof(eyes));
        vrfx::HeadForward(eyes, g_headForward);
      }
      c->Unmap(o->stStage[g_rt.rbPending], 0);
      g_rbFresh = true;
      g_rt.rbPending = -1;
    } else if (g_rt.rbAge > 30) {
      g_rt.rbPending = -1;
    }
  }
  if (g_rt.rbPending < 0 && g_rbWant.exchange(false)) {
    g_rt.rbSlot ^= 1;
    c->CopyResource(o->stStage[g_rt.rbSlot], o->state);
    g_rt.rbPending = g_rt.rbSlot;
    g_rt.rbAge = 0;
    g_rt.rbEyes = !g_eyesSplit;
  }
}

// R81: the adaptation reset log (render thread, at a new frame; never waits): the state before the reset dispatch
// and right after the next one (the snap), read back a few frames later. One line per reset, so a live check sees
// the reset itself (reason, adapted before -> after, target) instead of judging it from the mirror's brightness.
inline void ResetLogStep(ID3D11DeviceContext* c, Objects* o) {
  if (g_rt.rsPhase != 2 || ++g_rt.rsAge < 3) return;
  D3D11_MAPPED_SUBRESOURCE m0{}, m1{};
  const bool ok0 = c->Map(o->rsStage[0], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m0) == S_OK;
  const bool ok1 = ok0 && c->Map(o->rsStage[1], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m1) == S_OK;
  ResetLog& L = g_resetLog;
  L.why = g_rt.rsWhy, L.fromMode = g_rt.rsFrom, L.toMode = g_rt.rsTo, L.gapSec = g_rt.rsGap;
  if (ok1) {
    const float* b = static_cast<const float*>(m0.pData);
    const float* a = static_cast<const float*>(m1.pData);
    L.before = b[kStAdapted / 4], L.validBefore = reinterpret_cast<const uint32_t*>(b)[kStValid / 4];
    L.after = a[kStAdapted / 4], L.validAfter = reinterpret_cast<const uint32_t*>(a)[kStValid / 4];
    L.target = a[kStTarget / 4], L.dcs = a[kStDcs / 4], L.peri = a[kStPeri / 4], L.focus = a[kStFocus / 4];
  }
  if (ok0) c->Unmap(o->rsStage[0], 0);
  if (ok1) c->Unmap(o->rsStage[1], 0);
  if (!ok1 && g_rt.rsAge <= 60) return;  // not ready yet: the next frame tries again
  g_rt.rsPhase = 0;
  if (g_log) {
    char why[96];
    int n = 0;
    why[0] = 0;
    auto add = [&](const char* t) { n += snprintf(why + n, sizeof(why) - n, "%s%s", n ? " + " : "", t); };
    if (L.why & kRsStart) add("start");
    if (L.why & kRsMode) add("mode switch");
    if (L.why & kRsGap) add("gap");
    if (L.why & kRsMission) add("mission event");
    if (L.why & kRsParams) add("parameters");
    if (!ok1)
      g_log("colour: adaptation reset (%s; mode %d -> %d, gap %.2f s, frame %u): state not read back", why, L.fromMode,
            L.toMode, L.gapSec, g_rt.frame);
    else
      g_log("colour: adaptation reset (%s; mode %d -> %d, gap %.2f s, frame %u): adapted %.5f (valid %u) -> %.5f "
            "(valid %u) at the next frame, target %.5f (DCS's %.5f, log-avg periphery %.5f focus %.5f), after / target "
            "%.4f%s",
            why, L.fromMode, L.toMode, L.gapSec, g_rt.frame, L.before, L.validBefore, L.after, L.validAfter, L.target,
            L.dcs, L.peri, L.focus, L.target > 0 ? L.after / L.target : 0.0f,
            L.validAfter == 1 ? "" : "; DCS's value is used until it has settled");
  }
  g_resetLogged.fetch_add(1, std::memory_order_release);
}

// Saves the CS state we touch, runs `fn`, restores it.
// (CS t0-t2, u0-u2, b0-b2, s0: the superset of the glare chain (R50: t0-t1, u0-u2, b0-b2, s0) and the GazeDof prep
// (R51: t0-t2, u0-u1, b0).)
template <class F>
inline void WithCs(ID3D11DeviceContext* c, F fn) {
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[8] = {};
  UINT ni = 8;
  c->CSGetShader(&cs, inst, &ni);
  ID3D11ShaderResourceView* srv[3] = {};
  c->CSGetShaderResources(0, 3, srv);
  ID3D11UnorderedAccessView* uav[3] = {};
  c->CSGetUnorderedAccessViews(0, 3, uav);
  ID3D11Buffer* cb[3] = {};
  c->CSGetConstantBuffers(0, 3, cb);
  ID3D11SamplerState* smp = nullptr;
  c->CSGetSamplers(0, 1, &smp);
  fn();
  c->CSSetShader(cs, ni ? inst : nullptr, ni);
  c->CSSetShaderResources(0, 3, srv);
  const UINT keep[3] = {static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1)};
  c->CSSetUnorderedAccessViews(0, 3, uav, keep);
  c->CSSetConstantBuffers(0, 3, cb);
  c->CSSetSamplers(0, 1, &smp);
  if (cs) cs->Release();
  for (UINT i = 0; i < ni && i < 8; ++i)
    if (inst[i]) inst[i]->Release();
  for (auto* s : srv)
    if (s) s->Release();
  for (auto* u : uav)
    if (u) u->Release();
  for (auto* b : cb)
    if (b) b->Release();
  if (smp) smp->Release();
}

// R50: DCS's gProj of view v as its tone-map draw sees it (cPerView, VS b7, else PS b7: context.hlsl, gProj at
// byte 256) into our state, on the GPU (no read-back, no wait). Without such a buffer: zeros (no glare there).
inline void CopyProj(ID3D11DeviceContext* c, Objects* o, int v) {
  ID3D11Buffer* cb = nullptr;
  c->VSGetConstantBuffers(7, 1, &cb);
  if (!cb) c->PSGetConstantBuffers(7, 1, &cb);
  D3D11_BUFFER_DESC d{};
  if (cb) cb->GetDesc(&d);
  if (cb && d.ByteWidth >= 320) {
    const D3D11_BOX box{256, 0, 0, 320, 1, 1};
    c->CopySubresourceRegion(o->state, 0, kStProj + v * 64, 0, 0, cb, 0, &box);
    g_projCopied[v]++;
  } else {
    static const float zero[16] = {};
    const D3D11_BOX box{kStProj + v * 64, 0, 0, kStProj + v * 64 + 64, 1, 1};
    c->UpdateSubresource(o->state, 0, &box, zero, 0, 0);
    g_projMissing[v]++;
  }
  if (cb) cb->Release();
}

// R50: the glare / low-pass chain of eye e (its periphery view, W x H), inside WithCs.
inline void RunGlare(ID3D11DeviceContext* c, Objects* o, int e, UINT W, UINT H, ID3D11ShaderResourceView* hdr,
                     ID3D11ShaderResourceView* lum, ID3D11Buffer* dcsB0) {
  const UINT wide = GlareWide(W, H), f0 = 4 * wide;
  const UINT w0 = (W + f0 - 1) / f0, h0 = (H + f0 - 1) / f0;
  if (w0 > o->LevelAlloc(0) || h0 > o->LevelAlloc(0)) {
    g_glareTooBig++;
    return;
  }
  // C3: the textures on first use.
  if (!o->EnsureGlareTextures()) {
    if (g_glareTexFailed++ == 0 && g_log)
      g_log("colour: the glare / night-vision textures could not be made (%.1f MB); Glare and NightVisionBlur draw "
            "nothing until the pass is made again", o->GlareMb());
    return;
  }
  const UINT w1 =(w0 + 1) / 2, h1 = (h0 + 1) / 2, w2 = (w1 + 1) / 2, h2 = (h1 + 1) / 2;
  auto g8 = [](UINT n) { return (n + 7) / 8; };
  ID3D11ShaderResourceView* noSrv[2] = {};
  ID3D11UnorderedAccessView* noUav[2] = {};
  const UINT keep[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
  auto bindIo = [&](ID3D11ShaderResourceView* s, ID3D11UnorderedAccessView* u, ID3D11Buffer* disp) {
    c->CSSetShaderResources(0, 1, noSrv);
    c->CSSetUnorderedAccessViews(1, 2, noUav, keep);
    c->CSSetShaderResources(0, 1, &s);
    c->CSSetUnorderedAccessViews(1, 1, &u, keep);
    c->CSSetConstantBuffers(2, 1, &disp);
  };
  using O = Objects;
  ID3D11UnorderedAccessView* st = o->stateUav;
  c->CSSetUnorderedAccessViews(0, 1, &st, keep);
  c->CSSetConstantBuffers(0, 1, &o->cb);
  c->CSSetConstantBuffers(1, 1, &dcsB0);
  // down: level 0 glare + low-pass
  c->CSSetShader(o->glare[wide == 1 ? 0 : wide == 2 ? 5 : 6], nullptr, 0);
  if (wide > 1) g_glareWide++;
  bindIo(hdr, o->texUav[e][O::kTxG0], o->dispCb[e][6]);
  c->CSSetShaderResources(1, 1, &lum);
  c->CSSetUnorderedAccessViews(2, 1, &o->texUav[e][O::kTxLow], keep);
  c->Dispatch(g8(w0), g8(h0), 1);
  c->CSSetShaderResources(0, 2, noSrv);
  if (g_rt.lowOn) {  // the night low-pass to its angle, through the level 0 temporary
    c->CSSetShader(o->glare[4], nullptr, 0);
    bindIo(o->texSrv[e][O::kTxLow], o->tmpUav[0], o->dispCb[e][0]);
    c->Dispatch(g8(w0), g8(h0), 1);
    bindIo(o->tmpSrv[0], o->texUav[e][O::kTxLow], o->dispCb[e][1]);
    c->Dispatch(g8(w0), g8(h0), 1);
  }
  if (g_rt.glareOn) {
    c->CSSetShader(o->glare[1], nullptr, 0);  // levels 1 and 2
    bindIo(o->texSrv[e][O::kTxG0], o->texUav[e][O::kTxG1], o->dispCb[e][2]);
    c->Dispatch(g8(w1), g8(h1), 1);
    bindIo(o->texSrv[e][O::kTxG1], o->texUav[e][O::kTxG2], o->dispCb[e][4]);
    c->Dispatch(g8(w2), g8(h2), 1);
    c->CSSetShader(o->glare[2], nullptr, 0);  // separable blur of each level, through the temporaries
    const int tx[3] = {O::kTxG0, O::kTxG1, O::kTxG2};
    const UINT lw[3] = {w0, w1, w2}, lh[3] = {h0, h1, h2};
    for (int l = 0; l < 3; ++l) {
      bindIo(o->texSrv[e][tx[l]], o->tmpUav[l], o->dispCb[e][l * 2]);
      c->Dispatch(g8(lw[l]), g8(lh[l]), 1);
      bindIo(o->tmpSrv[l], o->texUav[e][tx[l]], o->dispCb[e][l * 2 + 1]);
      c->Dispatch(g8(lw[l]), g8(lh[l]), 1);
    }
    if (g_rt.streakOn) {  // from the blurred level 1
      c->CSSetShader(o->glare[3], nullptr, 0);
      c->CSSetSamplers(0, 1, &o->linClamp);
      bindIo(o->texSrv[e][O::kTxG1], o->texUav[e][O::kTxStreak], o->dispCb[e][6]);
      c->Dispatch(g8(w1), g8(h1), 1);
    }
  }
  c->CSSetShaderResources(0, 1, noSrv);
  c->CSSetUnorderedAccessViews(1, 2, noUav, keep);
  g_glareRuns[e]++;
}

// ---------------------------------------------------------------------------
// R51 VrFx (render thread): per-frame steps, per-view constants and the DoF prep, inside the tone-map draw hook
// ---------------------------------------------------------------------------
// Inputs the glue (fixation_depth.h: ColorBoundary and CloseRun, same thread) leaves before each HMD view's tone map:
// the view's depth (SRV on DCS's depth target of its G-buffer run; fixdepth's SRV cache keeps the reference) and its
// depth viewport; per frame (at view 0) the newest gaze and FixationDepth's newest published record.
struct FxViewIn {
  ID3D11ShaderResourceView* depth = nullptr;  // no reference (fixdepth's SRV cache holds it for >= 120 frames)
  ID3D11Resource* depthTex = nullptr;         // identity
  float dv[4] = {};
  bool valid = false;
};
struct FxFrameIn {
  bool gazeValid = false, saccade = false;
  int64_t displayTime = 0;  // GazeOut's, ns
  float gaze[4][2] = {};
  bool depthValid = false;
  double medianM = 0, conf = 0;
};
inline FxViewIn g_fxView[4];
inline FxFrameIn g_fxIn;
inline bool g_fxProjSeen[4] = {};
struct FxRt {
  vrfx::Params p;
  uint32_t ver = ~0u;
  vrfx::DofState dof;
  vrfx::GState g;
  vrfx::GClock gClock;
  vrfx::Shape shape;
  vrfx::GazeCentre centre;
  bool dofOn = false, gvOn = false;
  int gvMode = 1;
  double pupil = 4.0;
  uint64_t gSeq = 0;
  uint32_t resetGen = 0;  // R58: vrfx::g_fxResetGen at the last reset
  LARGE_INTEGER last{};
  // our PS slots saved around the swapped draw
  bool bound = false;
  ID3D11ShaderResourceView* oldSrv[3] = {};
  ID3D11Buffer* oldCb = nullptr;
};
inline FxRt g_fx;
inline bool g_fxHold = false;  // tests / previews: the state machines do not step (g_fx set by hand)
// Diagnostics (the render thread adds / stores, the config thread logs every 10 s).
inline std::atomic<uint64_t> g_fxPrep{0}, g_fxNoDepth{0}, g_fxNoProj{0}, g_fxDepthBound{0}, g_fxNoTargets{0};
inline std::atomic<float> g_fxGain{0}, g_fxFocusD{0}, g_fxPupil{0}, g_fxLoss{0}, g_fxRed{0}, g_fxGz{0};
inline std::atomic<float> g_fxGainMax{0}, g_fxLossMax{0};
inline std::atomic<uint64_t> g_fxSacc{0}, g_fxPlanes{0}, g_fxLowConf{0}, g_fxNoGaze{0}, g_fxFrames{0}, g_fxBlurFrames{0};

// Once per frame, at the first view's tone map (before its draw).
inline void FxFrame(bool sunValid, float sunY) {
  FxRt& f = g_fx;
  const uint32_t ver = vrfx::g_paramVer.load(std::memory_order_acquire);
  if (ver != f.ver) {
    while (vrfx::g_paramLock.test_and_set(std::memory_order_acquire)) YieldProcessor();
    f.p = vrfx::g_params;
    vrfx::g_paramLock.clear(std::memory_order_release);
    f.ver = ver;
  }
  LARGE_INTEGER now, fq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&fq);
  double dt = f.last.QuadPart ? (now.QuadPart - f.last.QuadPart) / static_cast<double>(fq.QuadPart) : 0.0;
  f.last = now;
  // regress-07: not outside flight (the main menu, loading, the F10 map): vrfx::g_inFlight.
  f.dofOn = f.p.dof && vrfx::g_wantDof.load(std::memory_order_relaxed) && vrfx::g_inFlight.load(std::memory_order_relaxed);
  if (g_fxHold) {
    f.gvOn = f.p.gv && vrfx::g_wantGv.load(std::memory_order_relaxed);
    return;
  }
  // R58: a mission load / stop / slot change drops the state (no frame steps it while DCS loads, so a blackout or
  // red-out of the previous aircraft carried into the next); G samples from before the event are not new.
  if (const uint32_t gen = vrfx::g_fxResetGen.load(std::memory_order_acquire); gen != f.resetGen) {
    f.resetGen = gen;
    f.g = vrfx::GState{};
    f.dof = vrfx::DofState{};
    f.gSeq = vrfx::g_gSeq.load(std::memory_order_acquire);
    dt = 0;
  }
  vrfx::StepGazeCentre(f.centre, g_fxIn.gazeValid, g_fxIn.gaze, g_headForward, dt);
  if (f.dofOn) {
    vrfx::DofIn in;
    in.dt = dt;
    in.displayTime = g_fxIn.displayTime;
    in.gazeValid = g_fxIn.gazeValid;
    in.saccade = g_fxIn.saccade;
    in.gazeX = g_fxIn.gaze[2][0], in.gazeY = g_fxIn.gaze[2][1];
    in.depthValid = g_fxIn.depthValid;
    in.medianM = g_fxIn.medianM;
    in.conf = g_fxIn.conf;
    vrfx::StepDof(f.dof, in, f.p);
    const double target = f.p.dofPupilMm > 0 ? f.p.dofPupilMm
                                             : vrfx::PupilMm(vrfx::SceneCdm2(sunValid, sunY, g_rbFxLum.load()));
    f.pupil += (target - f.pupil) * (1 - std::exp(-std::clamp(dt, 0.0, 0.25) / 0.8));  // pupil response ~0.8 s
  } else {
    f.dof = vrfx::DofState{};
  }
  f.gvOn = f.p.gv && vrfx::g_wantGv.load(std::memory_order_relaxed);
  if (f.gvOn) {
    const uint64_t sq = vrfx::g_gSeq.load(std::memory_order_acquire);
    const bool have = sq != f.gSeq;
    f.gSeq = sq;
    vrfx::StepGFrame(f.g, f.gClock, have, vrfx::g_gy.load(std::memory_order_relaxed), vrfx::g_gTime.load(std::memory_order_relaxed), dt, f.p);
    f.gvMode = vrfx::EffectiveGvMode(f.p.gvMode, vrfx::g_dcsGEffect.load(std::memory_order_relaxed));
    // R58: no field while the camera is not the cockpit's (the state keeps stepping for the return).
    f.shape = vrfx::g_gExternal.load(std::memory_order_relaxed) ? vrfx::Shape{}
                                                                 : vrfx::ShapeOf(f.g.loss, f.g.red, f.p.gvStrength, f.gvMode);
  } else {
    f.g = vrfx::GState{};
    f.shape = vrfx::Shape{};
  }
  g_fxGain = static_cast<float>(f.dof.gain), g_fxFocusD = static_cast<float>(f.dof.focusD);
  g_fxPupil = static_cast<float>(f.pupil), g_fxLoss = static_cast<float>(f.g.loss), g_fxRed = static_cast<float>(f.g.red);
  g_fxGz = vrfx::g_gy.load(std::memory_order_relaxed);
  if (f.dof.gain > g_fxGainMax.load()) g_fxGainMax = static_cast<float>(f.dof.gain);
  if (f.g.loss > g_fxLossMax.load()) g_fxLossMax = static_cast<float>(f.g.loss);
  g_fxSacc = f.dof.saccades, g_fxPlanes = f.dof.newPlanes, g_fxLowConf = f.dof.lowConf, g_fxNoGaze = f.dof.noGaze;
  g_fxFrames = f.dof.frames, g_fxBlurFrames = f.dof.framesBlur;
}
// R62: once per frame instead of FxFrame while neither effect is wanted. FxFrame's own "effect off" resets only run
// while it runs, i.e. while the other effect is on: with both off it stopped, the G / DoF state of the moment they
// were switched off stayed, and switching GVision back on in the same mission drew that blackout / red-out again
// (decaying over ~6 s, without any G). The state is dropped once here; G samples from before are not new.
inline void FxIdle() {
  FxRt& f = g_fx;
  if (g_fxHold || (!f.dofOn && !f.gvOn && !f.last.QuadPart)) return;  // tests set g_fx by hand / already idle
  f.g = vrfx::GState{};
  f.dof = vrfx::DofState{};
  f.shape = vrfx::Shape{};
  f.centre = vrfx::GazeCentre{};
  f.dofOn = f.gvOn = false;
  f.gSeq = vrfx::g_gSeq.load(std::memory_order_acquire);
  f.last = LARGE_INTEGER{};  // the first frame back steps with dt 0
  g_fxGain = 0, g_fxLoss = 0, g_fxRed = 0;
}
// The frame's VrFx step: FxFrame while an effect is wanted, else FxIdle.
inline void FxStep(bool sunValid, float sunY) {
  if (vrfx::Wanted()) FxFrame(sunValid, sunY);
  else FxIdle();
}

// The pass runs our shader with the effects this frame: GazeDof enabled (always while enabled, so the image does not
// switch between DCS's and our tone map at every saccade), or a non-neutral G vision field.
inline bool FxActive() { return g_fx.dofOn || (g_fx.gvOn && !vrfx::Neutral(g_fx.shape)); }

// The per-view constants (no D3D; tests use it).
inline vrfx::FxCb FxBuild(int v, UINT w, UINT h, bool depthOk) {
  const FxRt& f = g_fx;
  vrfx::FxCb cb{};
  cb.viewW = static_cast<float>(w), cb.viewH = static_cast<float>(h);
  const UINT hw = (w + 1) / 2, hh = (h + 1) / 2;
  cb.halfW = static_cast<float>(hw), cb.halfH = static_cast<float>(hh);
  cb.tilesX = static_cast<float>((hw + 7) / 8), cb.tilesY = static_cast<float>((hh + 7) / 8);
  if (v < 0 || v > 3) return cb;
  cb.projOff = static_cast<float>(vrfx::kStFxProj + 64 * v);
  const bool proj = g_fxProjSeen[v];
  cb.gazeX = f.centre.gaze[v][0], cb.gazeY = f.centre.gaze[v][1];  // while the gaze is lost, the last one
  if (f.dofOn && proj && depthOk && f.dof.gain > 0) {
    cb.dofOn = 1;
    cb.depthOk = 1;
    cb.dofAmt = static_cast<float>(f.p.dofStrength * f.dof.gain);
    cb.focusD = static_cast<float>(f.dof.focusD);
    cb.tolD = static_cast<float>(f.p.dofToleranceD);
    cb.pupilMm = static_cast<float>(f.pupil);
    cb.maxArcmin = static_cast<float>(f.p.dofMaxArcmin);
    cb.guardDeg = static_cast<float>(f.p.dofGuardDeg);
    const FxViewIn& vi = g_fxView[v];
    cb.dvX = vi.dv[0], cb.dvY = vi.dv[1], cb.dvW = vi.dv[2], cb.dvH = vi.dv[3];
  }
  if (f.gvOn && proj && !vrfx::Neutral(f.shape)) {
    const vrfx::Shape& s = f.shape;
    cb.gvOn = 1;
    cb.tunnel = s.tunnel, cb.edge = s.edge, cb.outside = s.outside, cb.global = s.global;
    cb.desatC = s.desatC, cb.colorEdge = s.colorEdge, cb.desatP = s.desatP, cb.red = s.red;
    const float* centre = f.p.gvUseGaze ? f.centre.at[v] : g_headForward[v & 1];
    cb.gvX = centre[0], cb.gvY = centre[1];
  }
  return cb;
}

// Before the swapped draw of HMD view v (b: the checked bound state): constants, the DoF prep dispatch (CS state
// saved and restored), our PS slots t22-t24 / b11 saved and bound (R50 owns b12, t17-t21, s15). False: no effects in this view.
inline bool FxViewPre(ID3D11DeviceContext* c, int v, Objects* o, const Bound& b) {
  FxRt& f = g_fx;
  bool depthOk = false;
  if (v >= 0 && v <= 3 && f.dofOn && f.dof.gain > 0) {
    const FxViewIn& vi = g_fxView[v];
    if (!g_fxProjSeen[v]) g_fxNoProj++;
    if (!vi.valid || !vi.depth) {
      g_fxNoDepth++;
    } else {
      ID3D11DepthStencilView* dsv = nullptr;
      c->OMGetRenderTargets(0, nullptr, &dsv);
      ID3D11Resource* dr = nullptr;
      if (dsv) dsv->GetResource(&dr), dsv->Release();
      if (dr) dr->Release();  // identity only
      if (dr && dr == vi.depthTex) g_fxDepthBound++;  // bound as DSV: d3d11 would null our SRV
      else depthOk = true;
    }
  }
  vrfx::FxCb cb = FxBuild(v, b.rtd.Width, b.rtd.Height, depthOk);
  // f7 vram-engine: GazeDof turned off (the key, not a momentary dofOn 0): its prep / tile targets (~7.6 MB at the
  // pilot's sizes) go; EnsureFxTargets makes them again at the next DoF view. Nothing reads them while the key is off.
  if (!vrfx::g_wantDof.load(std::memory_order_relaxed) && o->prepTex) o->ReleaseFxTargets();
  if (cb.dofOn > 0 &&
      !o->EnsureFxTargets(static_cast<UINT>(cb.halfW), static_cast<UINT>(cb.halfH), static_cast<UINT>(cb.tilesX),
                          static_cast<UINT>(cb.tilesY))) {
    g_fxNoTargets++;
    cb.dofOn = 0;
  }
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(o->fxCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  memcpy(m.pData, &cb, sizeof(cb));
  c->Unmap(o->fxCb, 0);
  if (v == 0 && b.srv[1]) {  // DCS's adapted luminance (t1[1].x) for the pupil estimate (read back every 2 s)
    ID3D11Resource* lr = nullptr;
    b.srv[1]->GetResource(&lr);
    if (lr) {
      const D3D11_BOX box{8, 0, 0, 12, 1, 1};
      c->CopySubresourceRegion(o->state, 0, vrfx::kStFxLum, 0, 0, lr, 0, &box);
      lr->Release();
    }
  }
  if (cb.dofOn > 0) {
    WithCs(c, [&] {  // the CS state saved and restored by WithCs (its superset covers t0-t2, u0-u1, b0)
      ID3D11ShaderResourceView* ns[3] = {b.srv[0], g_fxView[v].depth, o->stateSrv};
      ID3D11UnorderedAccessView* nu[2] = {o->prepUav, o->tileUav};
      const UINT keep[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
      c->CSSetShader(o->prep, nullptr, 0);
      c->CSSetShaderResources(0, 3, ns);
      c->CSSetUnorderedAccessViews(0, 2, nu, keep);
      c->CSSetConstantBuffers(0, 1, &o->fxCb);
      c->Dispatch(static_cast<UINT>(cb.tilesX), static_cast<UINT>(cb.tilesY), 1);
      g_fxPrep++;
    });
  }
  c->PSGetShaderResources(vrfx::kPsFxSrvSlot, 3, f.oldSrv);
  c->PSGetConstantBuffers(vrfx::kPsFxCbSlot, 1, &f.oldCb);
  ID3D11ShaderResourceView* ps[3] = {cb.dofOn > 0 ? o->prepSrv : nullptr, cb.dofOn > 0 ? g_fxView[v].depth : nullptr,
                                     cb.dofOn > 0 ? o->tileSrv : nullptr};
  c->PSSetShaderResources(vrfx::kPsFxSrvSlot, 3, ps);
  c->PSSetConstantBuffers(vrfx::kPsFxCbSlot, 1, &o->fxCb);
  f.bound = true;
  return true;
}
inline void FxViewPost(ID3D11DeviceContext* c) {
  FxRt& f = g_fx;
  if (!f.bound) return;
  c->PSSetShaderResources(vrfx::kPsFxSrvSlot, 3, f.oldSrv);
  c->PSSetConstantBuffers(vrfx::kPsFxCbSlot, 1, &f.oldCb);
  for (auto*& s : f.oldSrv)
    if (s) s->Release(), s = nullptr;
  if (f.oldCb) f.oldCb->Release(), f.oldCb = nullptr;
  f.bound = false;
}
// At an HMD view's G-buffer run close (render thread, glue): DCS's cPerView gProj (byte 256 of the view's b7, at its
// first-constant offset) and, of the two eyes' first views, gViewInv (byte 192) into our state, copied on the GPU
// (DCS's buffer; no CPU read, no stall).
inline void FxNoteProj(ID3D11DeviceContext* c, int v, ID3D11Buffer* perView, UINT firstConst) {
  Objects* o = g_obj.load(std::memory_order_acquire);
  if (!o || !c || !perView || v < 0 || v > 3) return;
  D3D11_BUFFER_DESC d{};
  perView->GetDesc(&d);
  const UINT off = firstConst * 16 + 256;
  if (d.ByteWidth < off + 64) return;
  const D3D11_BOX box{off, 0, 0, off + 64, 1, 1};
  c->CopySubresourceRegion(o->state, 0, vrfx::kStFxProj + 64 * v, 0, 0, perView, 0, &box);
  if (v < 2) {
    const D3D11_BOX pose{off - 64, 0, 0, off, 1, 1};
    c->CopySubresourceRegion(o->state, 0, vrfx::kStFxEyes + 64 * v, 0, 0, perView, 0, &pose);
    g_eyesSplit = v == 0;
  }
  g_fxProjSeen[v] = true;
}
