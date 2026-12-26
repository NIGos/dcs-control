// Which run is sampled and with which gaze (Decide, Sample), the readback (Poll)
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// #64 round 5 (declared above ProcessJob): the last kLocatedLook records of the cockpit mask's xrLocateViews ring.
constexpr int kLocatedLook = 8;
int LocatedViewHasFov(uint32_t view, const double dcs[4], int convention) {
  namespace ct = cmask::ctime;
  if (view > 3) return -1;
  ct::Rec recs[kLocatedLook];
  int n = 0;
  AcquireSRWLockShared(&ct::g_lock);
  const uint32_t total = ct::g_ringN;
  for (uint32_t i = 0; i < static_cast<uint32_t>(kLocatedLook) && i < total; ++i)
    recs[n++] = ct::g_ring[(total - 1 - i) % ct::kRing];
  ReleaseSRWLockShared(&ct::g_lock);
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  int seen = 0;
  for (int i = 0; i < n; ++i) {
    // (calls of the last half second only: the ring keeps old records while the hook does not record)
    if (!recs[i].q0 || recs[i].rc < 0 || recs[i].vn <= view || now.QuadPart - recs[i].q0 > freq.QuadPart / 2) continue;
    ++seen;
    if (FovEqualsLocated(dcs, recs[i].vfov[view], convention)) return 1;
  }
  return seen ? 0 : -1;
}

bool SubmittedViewHasFov(uint32_t view, const double dcs[4], int convention) {
  if (view > 3) return false;
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  bool found = false;
  AcquireSRWLockShared(&cmask::g_subLock);
  for (const cmask::Submitted& s : cmask::g_sub)
    found = found || (s.qpc && now.QuadPart - s.qpc <= freq.QuadPart / 2 && FovEqualsLocated(dcs, s.fov[view], convention));
  ReleaseSRWLockShared(&cmask::g_subLock);
  return found;
}

// Debug (with a dump request): the whole depth texture copied and read back
// right away (one stall), to check the shader's samples against the truth.
void DebugWholeTexture(const Run& r) {
  State& s = g_s;
  ID3D11Texture2D* t = nullptr;
  if (FAILED(r.tex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return;
  D3D11_TEXTURE2D_DESC d{};
  t->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (SUCCEEDED(s.dev->CreateTexture2D(&d, nullptr, &st)) && st) {
    s.ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m{};
    const UINT sub = D3D11CalcSubresource(0, r.slice, d.MipLevels);
    if (SUCCEEDED(s.ctx->Map(st, sub, D3D11_MAP_READ, 0, &m))) {
      uint64_t nonzero = 0;
      uint32_t lo = 0xffffffff, hi = 0;
      for (UINT y = 0; y < d.Height; ++y) {
        const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m.pData) + y * m.RowPitch);
        for (UINT x = 0; x < d.Width; ++x) {
          const uint32_t v = d.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? row[x * 2] : row[x];
          const uint32_t depthBits = d.Format == DXGI_FORMAT_R24G8_TYPELESS ? (v & 0xffffff) : v;
          nonzero += depthBits != 0;
          lo = std::min(lo, depthBits);
          hi = std::max(hi, depthBits);
        }
      }
      s.ctx->Unmap(st, sub);
      Log("fixation depth: debug copy of the depth target %ux%u fmt %u: %llu of %u texels non-zero, depth bits "
          "0x%x..0x%x",
          d.Width, d.Height, static_cast<unsigned>(d.Format), static_cast<unsigned long long>(nonzero),
          d.Width * d.Height, lo, hi);
    }
    st->Release();
  }
  t->Release();
}

// Samples the closed run (the frame's target).
// The frame's sampling decision, taken once (at its first G-buffer run, so
// before the periphery views render): the newest gaze, the GazeOut view to
// sample (2 = left focus with four views, else 0) and the periphery
// fallback: when the 1° cone around the gaze is not inside the left focus
// view's FOV (GazeOut's fovTan when sane, else DCS's own from an earlier
// readback), the left periphery view (0) is sampled instead.
void Decide() {
  State& s = g_s;
  if (s.decided) return;
  s.decided = true;
  s.haveGaze = ReadGaze(s.gaze);
  s.focus = s.haveGaze && s.gaze.viewCount >= 4;
  s.want = s.focus ? 2u : 0u;
  s.periphery = false;
  if (!s.focus || s.lastHmdCount < 4 || g_verify.load()) return;
  const GazeOut& g = s.gaze;
  float fov[4] = {g.fovTan[2][0], g.fovTan[2][1], g.fovTan[2][2], g.fovTan[2][3]};
  if (!(fov[1] > fov[0] && fov[2] > fov[3])) {
    const int hi = std::clamp(2 + g_hmdOffset.load(), 0, 7);
    if (!g_haveDcsFov[hi].load()) return;  // nothing to test against: focus
    for (int k = 0; k < 4; ++k) fov[k] = g_dcsFov[hi][k].load();
  }
  if (!ConeInside(fov, g.gazeTan[2][0], g.gazeTan[2][1], kConeDeg)) {
    s.want = 0;
    s.focus = false;
    s.periphery = true;
    g_periphFrames++;
  }
}

// Half the rendered eye distance for the cyclopean correction (g_eyeBoostView's comment): BoostOut's renderedIpdM when
// its display time is within 1 s of the gaze's (*src 1), else the dual camera's eye pair when fresh (*src 2), else 0
// (*src 0: no correction).
inline double CyclopeanHalfEye(const ckipd::psh::BoostOut* b, int64_t gazeTime, bool pairFresh,
                               const double eye[2][3], int* src) {
  *src = 0;
  if (b && gazeTime != 0 && b->displayTime != 0 && std::llabs(gazeTime - b->displayTime) < 1000000000ll &&
      b->renderedIpdM > 0.03f && b->renderedIpdM < 0.2f) {
    *src = 1;
    return 0.5 * b->renderedIpdM;
  }
  if (pairFresh) {
    double e2 = 0;
    for (int k = 0; k < 3; ++k) e2 += (eye[1][k] - eye[0][k]) * (eye[1][k] - eye[0][k]);
    const double d = std::sqrt(e2);
    if (d > 0.03 && d < 0.2) {
      *src = 2;
      return 0.5 * d;
    }
  }
  return 0;
}

void Sample(const Run& r, int rank, int w, int h, bool hmd, bool afterWater) {
  State& s = g_s;
  LARGE_INTEGER t0{}, t1{};
  const bool timed = qvcost::On();  // [Log] CostTiming: CPU time per sample (cost line only)
  if (timed) QueryPerformanceCounter(&t0);
  Decide();
  const GazeOut& g = s.gaze;
  const bool haveGaze = s.haveGaze;
  const uint32_t view = s.want;
  const bool focus = s.focus;
  if (!haveGaze) {
    QueueInvalid(nullptr, view, focus);
    return;
  }
  if (r.variant < 0 || !CbBigEnough(r)) {
    if (!CbBigEnough(r)) g_badCb++;
    QueueInvalid(&g, view, focus);
    return;
  }
  if (afterWater) g_afterWater++;
  if (s.count == 3) {
    g_ringFull++;
    return;
  }
  Slot& sl = s.ring[(s.head + s.count) % 3];
  sl.gaze = g;
  sl.view = view;
  sl.wantFocus = focus;
  sl.frame = s.frame;
  sl.rank = rank;
  sl.hmdMode = hmd;
  sl.afterWater = afterWater;
  sl.periphery = s.periphery;
  sl.w = w;
  sl.h = h;
  sl.gx = g.gazeTan[view][0];
  sl.gy = g.gazeTan[view][1];
  if (!(g.flags & kGazePerEye)) {  // one combined gaze: sample along the cyclopean ray (audit item 4)
    ckipd::psh::BoostOut b{};
    const void* bv = g_eyeBoostView.load(std::memory_order_relaxed);
    const bool haveBoost = bv && ckipd::psh::seqlock_read(static_cast<const ckipd::psh::BoostOut*>(bv), b, 3);
    int src = 0;
    const double halfEye = CyclopeanHalfEye(haveBoost ? &b : nullptr, g.displayTime, ckipd::DcsEyePairFresh(),
                                            ckipd::g_dcsEye, &src);
    (src == 1 ? g_cyclopeanFromBoost : src == 2 ? g_cyclopeanFromPair : g_cyclopeanNoEye)++;
    const double before = sl.gx;
    sl.gx = CyclopeanTanX(sl.gx, (view & 1u) == 0, halfEye, g_lastMedianM.load(std::memory_order_relaxed));
    if (sl.gx != before) g_cyclopeanSamples++;
  }
  sl.vp = Viewport{r.vp.TopLeftX, r.vp.TopLeftY, r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth};
  // Pixels per tangent: DCS's own FOV from the last readback, else GazeOut's.
  double fl = g.fovTan[view][0], fr = g.fovTan[view][1], fu = g.fovTan[view][2], fdn = g.fovTan[view][3];
  if (g_haveDcsFov[rank & 7].load()) {
    fl = g_dcsFov[rank & 7][0];
    fr = g_dcsFov[rank & 7][1];
    fu = g_dcsFov[rank & 7][2];
    fdn = g_dcsFov[rank & 7][3];
  }
  double sx = fr - fl, sy = fu - fdn;
  if (!(sx > 0.05 && sx < 50)) sx = 1.25;
  if (!(sy > 0.05 && sy < 50)) sy = 1.25;
  // Cone and ring for this view's texel density (the periphery has about a
  // third of the focus density at DLSS render size).
  sl.coneDeg = ConeDegFor(std::min(r.vp.Width / sx, r.vp.Height / sy));
  sl.ringDeg = sl.coneDeg * (kRingDeg / kConeDeg);
  const Plan pl = PlanWindow(r.vp.Width / sx, r.vp.Height / sy, sl.gx, sl.gy, sl.ringDeg + 0.1);
  sl.G = pl.G;
  sl.half = pl.half;
  sl.stride = pl.stride;
  if (g_dumpWanted.load()) DebugWholeTexture(r);
  if (!Dispatch(r, sl)) {
    QueueInvalid(&g, view, focus);
    return;
  }
  sl.busy = true;
  sl.gpu = true;
  ++s.count;
  g_dispatches++;
  if (timed) {
    QueryPerformanceCounter(&t1);
    sl.cpuUs = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  } else {
    sl.cpuUs = 0;
  }
}

// Maps the oldest slots (in order) with DO_NOT_WAIT.
void Poll() {
  State& s = g_s;
  while (s.count > 0) {
    Slot& sl = s.ring[s.head];
    Job j;
    j.meta = sl;
    j.meta.staging = nullptr;
    j.meta.ts0 = j.meta.ts1 = j.meta.dj = nullptr;
    j.latency = static_cast<double>(s.frame - sl.frame);
    if (sl.gpu) {
      if (s.frame - sl.frame < 2) break;
      D3D11_MAPPED_SUBRESOURCE m{};
      const HRESULT hr = s.ctx->Map(sl.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
      if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        g_mapLate++;
        break;
      }
      if (SUCCEEDED(hr)) {
        const size_t n = static_cast<size_t>(kHeader) + 2 * static_cast<size_t>(sl.G) * sl.G;
        const float* f = static_cast<const float*>(m.pData);
        j.data = TakeData();  // R91 (M4): a buffer of an earlier frame
        j.data.assign(f, f + n);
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
      if (qvcost::On()) {  // [Log] CostTiming: the sample's CPU time (cost line only)
        std::lock_guard<std::mutex> lock(g_statMutex);
        g_cpuUsSum += sl.cpuUs;
        g_cpuUsMax = std::max(g_cpuUsMax, sl.cpuUs);
        ++g_cpuN;
      }
    }
    sl.busy = false;
    sl.gpu = false;
    s.head = (s.head + 1) % 3;
    --s.count;
    PushJob(std::move(j));
  }
}

void PassName(void* pass, char* out, size_t cap) {
  out[0] = 0;
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n > 0 && n < 40) {
      const size_t m = static_cast<size_t>(n) < cap - 1 ? static_cast<size_t>(n) : cap - 1;
      memcpy(out, b + 0x10, m);
      out[m] = 0;
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out[0] = 0;
  }
}

void FlushPending(bool afterWater, bool seaEnd = false);
void FarCapture(const Run& r, int idx, bool seaEnd);

// R51 VrFx: keeps HMD view idx's run (references) and copies its gProj into the colour pass's state on the GPU.
void FxKeepRun(const Run& r, int idx) {
  if (idx < 0 || idx > 3) return;
  if (g_fxRunValid[idx]) ReleaseRun(g_fxRun[idx]);
  g_fxRun[idx] = r;
  if (r.dsv) r.dsv->AddRef();
  if (r.cb) r.cb->AddRef();
  g_fxRunValid[idx] = true;
  cpass::FxNoteProj(g_s.ctx, idx, r.cb, r.cbFirst);
}
