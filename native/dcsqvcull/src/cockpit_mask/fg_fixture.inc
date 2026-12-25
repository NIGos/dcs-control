// [Perception] CockpitFgDump: consecutive frames as a frame generation fixture (developer)
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// R71: [Perception] CockpitFgDump=N (dev only, default 0): a frame-generation fixture of N CONSECUTIVE committed DCS
// frames. Per frame, all from the same commit (the same seq, engineFrame and displayTime):
//   fNNN_mv.f16        the motion atlas: DCS's MVs of views 0 / 1 at render resolution, R16G16_FLOAT raw rows
//                      (mvW x mvH x 4 bytes, little-endian, no padding); rects, jitters, prevSeq in the sidecar
//   fNNN_class.r8      the class atlas (R8_UINT, mvW x mvH): stencil composition (bits 0-2) + sky (bit 7)
//   fNNN_depth.f16     the depth atlas (R16G16_FLOAT, atlasW x atlasH x 4: .x nearest cockpit, .y farthest; metres,
//                      65504 = sky), on the mask's grid (divisor in the sidecar)
//   fNNN_color0.rgba8  views 0 / 1 as DCS submitted them to the HMD: the viewport box of the swapchain image DCS's
//   fNNN_color1.rgba8  CopyToHMDPass wrote, read at that pass's end (4 bytes per texel, w x h; the order and format
//                      in the sidecar); the pass's source image when the target is not readable
//   fNNN.json          every header and per-view field: mask, depth and motion slots, DCS's submitted poses / FOVs
// plus index.json (the session: frames, gaps, stalls), in <dev folder>\fg_dump\<date_time>\.
// Gap-free: the session starts at the first commit whose views 0 / 1 both have their colour, then keeps EVERY
// commit. A 16-record staging ring is mapped >= 2 commits later without waiting; when it is full, the oldest record
// is mapped waiting (a stall, counted; never a dropped frame). The bytes stay in memory until Tick writes them (once
// per second). A DCS frame that commits nothing (slot busy, no view) is counted as a gap; the sidecar's seq,
// engineFrame and motion.prevSeq show any break. Needs the mask, depth and motion exports with their readers alive.
// Cost: nothing while N is 0 (one relaxed load per commit and per boundary of fixation depth's probes).
// ---------------------------------------------------------------------------

constexpr int kFgRing = 16;
constexpr int kFgTex = 5;  // 0 mv, 1 class, 2 depth, 3 colour view 0, 4 colour view 1
const wchar_t* const kFgSuffix[kFgTex] = {L"_mv.f16", L"_class.r8", L"_depth.f16", L"_color0.rgba8", L"_color1.rgba8"};
std::atomic<int> g_fgReq{0};       // config thread: frames requested; taken by the render thread at the session start
std::mutex g_fgBaseMutex;
std::wstring g_fgBase;             // <dev folder> (ConfigureFg)
struct FgColour {
  bool ok = false;
  int src = 0;                     // 1 the swapchain image (CopyToHMDPass's target), 2 its source image
  uint64_t frame = 0;              // g_s.frame at the copy
  UINT w = 0, h = 0, texW = 0, texH = 0, boxX = 0, boxY = 0, sub = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
};
struct FgTex {
  ID3D11Texture2D* st = nullptr;
  UINT w = 0, h = 0, bpp = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  bool used = false, done = false;
};
struct FgRec {
  FgTex t[kFgTex];
  bool open = false;               // colour copied for `frame`, not committed yet
  bool busy = false;               // committed: waiting for its maps
  uint64_t frame = 0, at = 0;
  int index = 0;
  FgColour col[2];
  std::wstring dir, name;
  std::string json;
  std::vector<uint8_t> bytes[kFgTex];
};
FgRec g_fgRing[kFgRing];
struct FgOut {
  std::wstring dir, name;
  std::string json;
  std::vector<uint8_t> bytes[kFgTex];
  bool end = false;                // the session's end: json holds index.json
};
std::vector<FgOut> g_fgOut;        // under g_dbgMutex; Tick writes
// Render thread: the running session.
bool g_fgActive = false, g_fgEnding = false;
int g_fgLeft = 0, g_fgIndex = 0, g_fgWait = 0, g_fgN = 0;
uint64_t g_fgPrevSeq = 0, g_fgPrevFrame = 0;
uint64_t g_fgGaps = 0, g_fgNoCommit = 0, g_fgStalls = 0, g_fgNoColour = 0, g_fgFirstSeq = 0, g_fgLastSeq = 0;
uint64_t g_fgFromSource = 0;  // colours of committed frames taken from the copy source (fixation_depth.h's fallback)
std::wstring g_fgDir;
std::atomic<uint64_t> g_fgSessions{0}, g_fgFrames{0};  // tests / stats

bool FgColourWanted() {
  return Active() && (g_fgActive || g_fgReq.load(std::memory_order_relaxed) > 0);
}

// JSON helpers: numbers (non-finite as null) and arrays.
void FgJ(std::string& s, const char* key, double v) {
  char b[64];
  if (std::isfinite(v))
    sprintf_s(b, "\"%s\":%.9g,", key, v);
  else
    sprintf_s(b, "\"%s\":null,", key);
  s += b;
}
void FgJu(std::string& s, const char* key, unsigned long long v) {
  char b[64];
  sprintf_s(b, "\"%s\":%llu,", key, v);
  s += b;
}
void FgJi(std::string& s, const char* key, long long v) {
  char b[64];
  sprintf_s(b, "\"%s\":%lld,", key, v);
  s += b;
}
void FgJa(std::string& s, const char* key, const float* v, int n) {
  s += "\"";
  s += key;
  s += "\":[";
  for (int i = 0; i < n; ++i) {
    char b[32];
    if (std::isfinite(v[i]))
      sprintf_s(b, "%.9g", static_cast<double>(v[i]));
    else
      strcpy_s(b, "null");
    s += b;
    s += i + 1 < n ? "," : "";
  }
  s += "],";
}
void FgJs(std::string& s, const char* key, const char* v) {
  s += "\"";
  s += key;
  s += "\":\"";
  s += v;
  s += "\",";
}
// Closes an object / array opened by the caller: drops the trailing comma.
void FgClose(std::string& s, char c) {
  if (!s.empty() && s.back() == ',') s.pop_back();
  s += c;
  s += ',';
}

bool FgStage(FgTex& t, UINT w, UINT h, DXGI_FORMAT fmt, UINT bpp) {
  if (!g_r.dev || !w || !h) return false;
  if (!t.st || t.w != w || t.h != h || t.fmt != fmt) {
    RelP(t.st);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_r.dev->CreateTexture2D(&td, nullptr, &t.st))) {
      t = FgTex{};
      return false;
    }
    t.w = w;
    t.h = h;
    t.fmt = fmt;
  }
  t.bpp = bpp;
  t.used = true;
  t.done = false;
  return true;
}

// Maps a committed record's textures into memory (render thread). wait: blocking (the ring is full). True: done.
bool FgMap(FgRec& r, bool wait) {
  ID3D11DeviceContext* c = g_s.ctx;
  if (!c) return false;
  for (int k = 0; k < kFgTex; ++k) {
    FgTex& t = r.t[k];
    if (!t.used || t.done) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(t.st, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return false;
    t.done = true;
    if (FAILED(hr)) continue;  // written without this file (the sidecar lists the files)
    const size_t row = static_cast<size_t>(t.w) * t.bpp;
    std::vector<uint8_t>& o = r.bytes[k];
    o.resize(row * t.h);
    const uint8_t* b = static_cast<const uint8_t*>(m.pData);
    for (UINT y = 0; y < t.h; ++y) memcpy(o.data() + row * y, b + static_cast<size_t>(y) * m.RowPitch, row);
    c->Unmap(t.st, 0);
  }
  FgOut out;
  out.dir = r.dir;
  out.name = r.name;
  out.json.swap(r.json);
  for (int k = 0; k < kFgTex; ++k) {
    out.bytes[k].swap(r.bytes[k]);
    r.t[k].used = r.t[k].done = false;
  }
  r.busy = false;
  g_fgFrames++;
  std::lock_guard<std::mutex> lock(g_dbgMutex);
  g_fgOut.push_back(std::move(out));
  return true;
}

void FgPushEnd(bool aborted) {
  std::string s = "{";
  FgJi(s, "frames", g_fgIndex);
  FgJi(s, "requested", g_fgN);
  FgJu(s, "firstSeq", g_fgFirstSeq);
  FgJu(s, "lastSeq", g_fgLastSeq);
  FgJu(s, "seqGaps", g_fgGaps);
  FgJu(s, "framesWithoutCommit", g_fgNoCommit);
  FgJu(s, "framesWithoutColour", g_fgNoColour);
  FgJu(s, "coloursFromCopySource", g_fgFromSource);
  FgJu(s, "stalls", g_fgStalls);
  s += aborted ? "\"aborted\":true," : "\"aborted\":false,";
  s += "\"gapFree\":";
  s += !aborted && g_fgGaps == 0 && g_fgNoCommit == 0 ? "true," : "false,";
  FgJs(s, "mvFormat", "R16G16_FLOAT, render pixels, +x right, +y down, current -> previous (jitter-free)");
  FgJs(s, "depthFormat", "R16G16_FLOAT metres along the view axis: .x nearest cockpit (0 none), .y farthest (65504 sky)");
  FgJs(s, "classFormat", "R8_UINT: bits 0-2 stencil composition (0 surface 1 model 2 water 3 foliage 4 grass 5 cockpit "
                         "6 underwater 7 empty), bit 7 sky");
  FgJs(s, "colorFormat", "8-bit 4-channel bytes as submitted to the HMD (channelOrder in each frame's sidecar)");
  FgClose(s, '}');
  s.pop_back();
  FgOut out;
  out.dir = g_fgDir;
  out.end = true;
  out.json = s;
  Log("cockpit mask: frame-generation dump %s: %d of %d frames (seq %llu..%llu), seq gaps %llu, frames without a "
      "commit %llu, without colour %llu, ring stalls %llu, colours from the copy source %llu",
      aborted ? "ABORTED" : "done", g_fgIndex, g_fgN, static_cast<unsigned long long>(g_fgFirstSeq),
      static_cast<unsigned long long>(g_fgLastSeq), static_cast<unsigned long long>(g_fgGaps),
      static_cast<unsigned long long>(g_fgNoCommit), static_cast<unsigned long long>(g_fgNoColour),
      static_cast<unsigned long long>(g_fgStalls), static_cast<unsigned long long>(g_fgFromSource));
  std::lock_guard<std::mutex> lock(g_dbgMutex);
  g_fgOut.push_back(std::move(out));
}

// Committed records whose copies are at least 2 commits old (render thread, each Commit).
void PollFg() {
  for (FgRec& r : g_fgRing)
    if (r.busy && g_commitN >= r.at + 2) FgMap(r, false);
  if (g_fgEnding) {
    for (const FgRec& r : g_fgRing)
      if (r.busy) return;
    g_fgEnding = false;
    FgPushEnd(false);
  }
}

// The record of DCS frame `frame` (render thread): the one its colour opened, or a free one. A full ring maps its
// oldest record waiting (a stall: never a dropped frame).
FgRec* FgRecFor(uint64_t frame) {
  for (FgRec& r : g_fgRing)
    if (r.open && r.frame == frame) return &r;
  for (FgRec& r : g_fgRing)
    if (r.open) {  // a frame that never committed: its colour is dropped
      r.open = false;
      for (FgTex& t : r.t) t.used = t.done = false;
    }
  for (int pass = 0; pass < 2; ++pass) {
    for (FgRec& r : g_fgRing)
      if (!r.open && !r.busy) {
        r.open = true;
        r.frame = frame;
        r.col[0] = r.col[1] = FgColour{};
        for (FgTex& t : r.t) t.used = t.done = false;
        return &r;
      }
    FgRec* oldest = nullptr;
    for (FgRec& r : g_fgRing)
      if (r.busy && (!oldest || r.at < oldest->at)) oldest = &r;
    if (!oldest) return nullptr;
    g_fgStalls++;
    FgMap(*oldest, true);
  }
  return nullptr;
}

bool FgColourFormat(DXGI_FORMAT f, const char** order) {
  switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
      if (order) *order = "RGBA";
      return true;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
      if (order) *order = "BGRA";
      return true;
    default:
      return false;
  }
}

// fixation_depth.h, at CopyToHMDPass end of HMD view `view` (0 / 1; render thread): DCS's copy into the swapchain
// image `dst` (subresource dstSub, viewport vp) is in the command stream; the submitted box is copied. `src` (the
// pass's PS SRV 0, the view's image) when the target is not a readable 8-bit 4-channel texture.
void FgNoteColour(int view, ID3D11Resource* dst, UINT dstSub, const D3D11_VIEWPORT& vp, ID3D11Resource* src,
                  UINT srcSub) {
  if (view < 0 || view > 1 || !FgColourWanted() || !g_s.ctx || !g_r.dev) return;
  ID3D11Texture2D* tex = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  int kind = 0;
  UINT sub = 0;
  D3D11_BOX box{};
  if (dst && SUCCEEDED(dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
    tex->GetDesc(&td);
    if (td.SampleDesc.Count == 1 && FgColourFormat(td.Format, nullptr) && vp.Width >= 1 && vp.Height >= 1) {
      kind = 1;
      sub = dstSub;
      const UINT mip = td.MipLevels ? sub % td.MipLevels : 0;
      const UINT mw = std::max(1u, td.Width >> mip), mh = std::max(1u, td.Height >> mip);
      box.left = static_cast<UINT>(std::clamp(vp.TopLeftX, 0.0f, static_cast<float>(mw)));
      box.top = static_cast<UINT>(std::clamp(vp.TopLeftY, 0.0f, static_cast<float>(mh)));
      box.right = static_cast<UINT>(std::clamp(vp.TopLeftX + vp.Width, 0.0f, static_cast<float>(mw)));
      box.bottom = static_cast<UINT>(std::clamp(vp.TopLeftY + vp.Height, 0.0f, static_cast<float>(mh)));
      box.back = 1;
      if (box.right <= box.left || box.bottom <= box.top) kind = 0;
    }
    if (!kind) RelP(tex);
  }
  if (!kind && src && SUCCEEDED(src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
    tex->GetDesc(&td);
    if (td.SampleDesc.Count == 1 && FgColourFormat(td.Format, nullptr)) {
      kind = 2;
      sub = srcSub;
      const UINT mip = td.MipLevels ? sub % td.MipLevels : 0;
      box = D3D11_BOX{0, 0, 0, std::max(1u, td.Width >> mip), std::max(1u, td.Height >> mip), 1};
    } else {
      RelP(tex);
    }
  }
  if (!kind || !tex) return;
  FgRec* r = FgRecFor(g_s.frame);
  if (r && FgStage(r->t[3 + view], box.right - box.left, box.bottom - box.top, td.Format, 4)) {
    g_s.ctx->CopySubresourceRegion(r->t[3 + view].st, 0, 0, 0, 0, tex, sub, &box);
    FgColour& c = r->col[view];
    c.ok = true;
    c.src = kind;
    c.frame = g_s.frame;
    c.w = box.right - box.left;
    c.h = box.bottom - box.top;
    c.texW = td.Width;
    c.texH = td.Height;
    c.boxX = box.left;
    c.boxY = box.top;
    c.sub = sub;
    c.fmt = td.Format;
  }
  tex->Release();
}

// The sidecar of one frame (render thread, at its commit).
std::string FgJson(const FgRec& r, const Frame& f, const cm::MaskSlot& sl, const cdp::DepthSlot* ds,
                   const cmv::MotionSlot* ms, const XrFrameInfo* xr, bool gapBefore) {
  std::string s = "{";
  FgJi(s, "index", r.index);
  FgJu(s, "seq", sl.maskSeq);
  FgJu(s, "engineFrame", sl.engineFrame);
  FgJi(s, "displayTime", sl.displayTime);
  FgJi(s, "qpcCommit", sl.qpcCommit);
  FgJu(s, "generation", g_gen);
  s += gapBefore ? "\"gapBefore\":true," : "\"gapBefore\":false,";
  FgJi(s, "slot", f.slot);
  if (ctime::g_rec.seq == sl.maskSeq) {  // R74a: the slot's content time (as written into slotTime)
    s += "\"time\":{";
    FgJu(s, "flags", ctime::g_rec.flags);
    FgJi(s, "poseQpc", ctime::g_rec.poseQpc);
    FgJi(s, "poseReturnQpc", ctime::g_rec.poseReturnQpc);
    FgJi(s, "poseDisplayTime", ctime::g_rec.poseDisplayTime);
    {
      char st[64];
      sprintf_s(st, "\"simTime\":%.6f,", ctime::g_rec.simTime);
      s += st;
    }
    FgJu(s, "locateCalls", ctime::g_rec.locateCalls);
    FgJi(s, "qpcFrequency", g_qpcFreq);
    FgClose(s, '}');
  }
  // The mask slot (the commit's reference: seq, frame, displayTime).
  s += "\"mask\":{";
  FgJu(s, "flags", sl.flags);
  FgJu(s, "viewMask", sl.viewMask);
  FgJu(s, "atlasW", g_r.layout.atlasW);
  FgJu(s, "atlasH", g_r.layout.atlasH);
  s += "\"views\":[";
  for (int v = 0; v < 4; ++v) {
    if (!(sl.viewMask & (1u << v))) continue;
    const cm::MaskView& m = sl.view[v];
    s += "{";
    FgJi(s, "view", v);
    FgJu(s, "flags", m.flags);
    FgJu(s, "x", m.x), FgJu(s, "y", m.y), FgJu(s, "w", m.w), FgJu(s, "h", m.h);
    FgJu(s, "srcW", m.srcW), FgJu(s, "srcH", m.srcH), FgJu(s, "divisor", m.divisor);
    FgJa(s, "fovTan", m.fovTan, 4);
    FgJ(s, "nearM", m.nearM);
    FgJu(s, "dilate", m.dilate);
    FgClose(s, '}');
  }
  FgClose(s, ']');
  FgClose(s, '}');
  // The depth slot.
  if (ds) {
    s += "\"depth\":{";
    FgJs(s, "file", "depth");
    FgJu(s, "seq", ds->seq);
    FgJu(s, "flags", ds->flags);
    FgJu(s, "viewMask", ds->viewMask);
    FgJu(s, "xrSpace", ds->xrSpace);
    FgJu(s, "atlasW", r.t[2].w);
    FgJu(s, "atlasH", r.t[2].h);
    s += "\"views\":[";
    for (int v = 0; v < 4; ++v) {
      if (!(ds->viewMask & (1u << v))) continue;
      const cdp::DepthView& d = ds->view[v];
      s += "{";
      FgJi(s, "view", v);
      FgJu(s, "flags", d.flags);
      FgJu(s, "x", d.x), FgJu(s, "y", d.y), FgJu(s, "w", d.w), FgJu(s, "h", d.h);
      FgJu(s, "srcW", d.srcW), FgJu(s, "srcH", d.srcH), FgJu(s, "divisor", d.divisor);
      FgJa(s, "fovTan", d.fovTan, 4);
      FgJ(s, "nearM", d.nearM);
      FgJ(s, "boostShiftM", d.boostShiftM);
      FgJa(s, "worldMinusCockpitM", d.worldMinusCockpitM, 3);
      FgJa(s, "jitterPx", d.jitterPx, 2);
      FgJa(s, "poseOrientation", d.poseOrientation, 4);
      FgJa(s, "posePosition", d.posePosition, 3);
      FgJa(s, "xrFov", d.xrFov, 4);
      FgClose(s, '}');
    }
    FgClose(s, ']');
    FgClose(s, '}');
  } else {
    s += "\"depth\":null,";
  }
  // The motion slot.
  if (ms) {
    s += "\"motion\":{";
    FgJs(s, "file", "mv");
    s += r.t[1].used ? "\"classFile\":\"class\"," : "\"classFile\":null,";
    FgJu(s, "seq", ms->seq);
    FgJu(s, "prevSeq", ms->prevSeq);
    FgJi(s, "prevDisplayTime", ms->prevDisplayTime);
    FgJu(s, "flags", ms->flags);
    s += "\"flagNames\":[";
    const char* const names[8] = {"valid", "display_time", "late_commit", "partial", "reset", "includes_jitter",
                                  "sky_is_infinity", "jitter_free"};
    bool any = false;
    for (int b = 0; b < 8; ++b)
      if (ms->flags & (1u << b)) {
        s += any ? ",\"" : "\"";
        s += names[b];
        s += "\"";
        any = true;
      }
    s += "],";
    FgJu(s, "viewMask", ms->viewMask);
    FgJu(s, "atlasW", r.t[0].w);
    FgJu(s, "atlasH", r.t[0].h);
    s += "\"views\":[";
    for (int v = 0; v < 2; ++v) {
      if (!(ms->viewMask & (1u << v))) continue;
      const cmv::MotionView& m = ms->view[v];
      s += "{";
      FgJi(s, "view", v);
      FgJu(s, "flags", m.flags);
      FgJu(s, "x", m.x), FgJu(s, "y", m.y), FgJu(s, "w", m.w), FgJu(s, "h", m.h);
      FgJu(s, "srcW", m.srcW), FgJu(s, "srcH", m.srcH);
      FgJa(s, "fovTan", m.fovTan, 4);
      FgJa(s, "jitterCurPx", m.jitterCurPx, 2);
      FgJa(s, "jitterPrevPx", m.jitterPrevPx, 2);
      FgClose(s, '}');
    }
    FgClose(s, ']');
    FgClose(s, '}');
  } else {
    s += "\"motion\":null,";
  }
  // DCS's submitted frame (its xrEndFrame, before any layer).
  if (xr && xr->poses) {
    s += "\"xr\":{";
    FgJu(s, "space", xr->space);
    FgJu(s, "viewCount", xr->viewCount);
    s += "\"views\":[";
    for (uint32_t v = 0; v < xr->viewCount && v < 4; ++v) {
      s += "{";
      FgJi(s, "view", v);
      FgJa(s, "orientation", xr->q[v], 4);
      FgJa(s, "position", xr->p[v], 3);
      FgJa(s, "fov", xr->fov[v], 4);
      FgClose(s, '}');
    }
    FgClose(s, ']');
    FgClose(s, '}');
  } else {
    s += "\"xr\":null,";
  }
  // The colour of views 0 / 1.
  s += "\"color\":[";
  for (int v = 0; v < 2; ++v) {
    const FgColour& c = r.col[v];
    s += "{";
    FgJi(s, "view", v);
    if (c.ok) {
      const char* order = "RGBA";
      FgColourFormat(c.fmt, &order);
      FgJs(s, "file", v ? "color1" : "color0");
      FgJs(s, "source", c.src == 1 ? "swapchain" : "copy_source");
      FgJu(s, "w", c.w), FgJu(s, "h", c.h);
      FgJu(s, "dxgiFormat", static_cast<unsigned>(c.fmt));
      FgJs(s, "channelOrder", order);
      FgJu(s, "texW", c.texW), FgJu(s, "texH", c.texH), FgJu(s, "boxX", c.boxX), FgJu(s, "boxY", c.boxY);
      FgJu(s, "subresource", c.sub);
      FgJu(s, "captureEngineFrame", c.frame);
      s += c.frame == sl.engineFrame ? "\"paired\":true," : "\"paired\":false,";
    } else {
      s += "\"file\":null,";
    }
    FgClose(s, '}');
  }
  FgClose(s, ']');
  s.pop_back();  // "...]," -> "...]"
  s += "}";
  return s;
}

// After a commit (render thread): the frame's record, when a session runs or starts. committed: false when the frame
// committed nothing (a gap).
void FgCommit(const Frame& f, bool committed, const cm::MaskSlot* sl, bool withDepth, bool withMotion,
              const XrFrameInfo* xr) {
  if (!g_fgActive) {
    if (!committed || g_fgReq.load(std::memory_order_relaxed) <= 0 || g_fgEnding) return;
    FgRec* open = nullptr;
    for (FgRec& r : g_fgRing)
      if (r.open && r.frame == f.engineFrame) open = &r;
    const bool both = open && open->col[0].ok && open->col[1].ok;
    if (!both && ++g_fgWait < 30) return;  // the first frame with both colours (or after 30 frames: without)
    std::wstring base;
    {
      std::lock_guard<std::mutex> lock(g_fgBaseMutex);
      base = g_fgBase;
    }
    const int n = g_fgReq.exchange(0);
    if (n <= 0 || base.empty()) return;
    if (base.back() != L'\\' && base.back() != L'/') base += L"\\";
    base += L"fg_dump\\";
    CreateDirectoryW(base.c_str(), nullptr);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t sub[48];
    swprintf_s(sub, L"%04u%02u%02u_%02u%02u%02u_%03u\\", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               st.wMilliseconds);
    g_fgDir = base + sub;
    CreateDirectoryW(g_fgDir.c_str(), nullptr);
    g_fgActive = true;
    g_fgN = g_fgLeft = n;
    g_fgIndex = g_fgWait = 0;
    g_fgPrevSeq = g_fgPrevFrame = 0;
    g_fgGaps = g_fgNoCommit = g_fgStalls = g_fgNoColour = g_fgFirstSeq = g_fgLastSeq = g_fgFromSource = 0;
    g_fgSessions++;
    Log("cockpit mask: frame-generation dump of %d consecutive frames to %ls (mask, depth %s, motion %s)", n,
        g_fgDir.c_str(), withDepth ? "on" : "OFF", withMotion ? "on" : "OFF");
  }
  if (!committed || !sl) {
    g_fgNoCommit++;
    return;
  }
  FgRec* r = FgRecFor(f.engineFrame);
  if (!r) {
    g_fgNoCommit++;
    return;
  }
  ID3D11DeviceContext* c = g_s.ctx;
  const int s = f.slot;
  const cdp::DepthSlot* ds = nullptr;
  const cmv::MotionSlot* ms = nullptr;
  if (withMotion && g_r.mtex[s] && FgStage(r->t[0], g_r.mW, g_r.mH, DXGI_FORMAT_R16G16_FLOAT, 4)) {
    c->CopyResource(r->t[0].st, g_r.mtex[s]);
    ms = &g_mhdr.slot[s];
    if (g_r.haveClass && g_r.ctex[s] && FgStage(r->t[1], g_r.mW, g_r.mH, DXGI_FORMAT_R8_UINT, 1))
      c->CopyResource(r->t[1].st, g_r.ctex[s]);
  }
  if (withDepth && g_r.dtex[s] &&
      FgStage(r->t[2], g_r.layout.atlasW, g_r.layout.atlasH, DXGI_FORMAT_R16G16_FLOAT, 4)) {
    c->CopyResource(r->t[2].st, g_r.dtex[s]);
    ds = &g_dhdr.slot[s];
  }
  if (!r->col[0].ok || !r->col[1].ok) g_fgNoColour++;
  for (const FgColour& fc : r->col)
    if (fc.ok && fc.src == 2) g_fgFromSource++;
  const bool gap = g_fgIndex > 0 && (sl->maskSeq != g_fgPrevSeq + 1 || f.engineFrame != g_fgPrevFrame + 1);
  if (gap) g_fgGaps++;
  r->index = g_fgIndex++;
  if (r->index == 0) g_fgFirstSeq = sl->maskSeq;
  g_fgLastSeq = sl->maskSeq;
  g_fgPrevSeq = sl->maskSeq;
  g_fgPrevFrame = f.engineFrame;
  wchar_t name[48];
  swprintf_s(name, L"f%03d", r->index);
  r->dir = g_fgDir;
  r->name = name;
  r->json = FgJson(*r, f, *sl, ds, ms, xr, gap);
  r->open = false;
  r->busy = true;
  r->at = g_commitN;
  if (--g_fgLeft <= 0) {
    g_fgActive = false;
    g_fgEnding = true;  // PollFg pushes the end once every record is out
  }
}

// Every staging texture (ReleaseDumps: uninstall, device change). A running session ends as aborted.
void FgRelease() {
  if (g_fgActive || g_fgEnding) {
    g_fgActive = g_fgEnding = false;
    FgPushEnd(true);
  }
  for (FgRec& r : g_fgRing) {
    for (FgTex& t : r.t) RelP(t.st);
    r = FgRec{};
  }
}

// Tick (config thread): the records and the session's index.json.
void FgWrite(std::vector<FgOut>& outs) {
  static std::wstring indexDir;
  static std::string indexFrames;
  for (FgOut& o : outs) {
    if (o.dir.empty()) continue;
    if (o.end) {
      std::string idx = o.json;
      idx.pop_back();  // '}'
      idx += ",\"files\":[" + (o.dir == indexDir ? indexFrames : std::string()) + "]}";
      if (FILE* f = _wfsopen((o.dir + L"index.json").c_str(), L"wb", _SH_DENYWR)) {
        fwrite(idx.data(), 1, idx.size(), f);
        fclose(f);
      }
      Log("cockpit mask: frame-generation dump written to %ls", o.dir.c_str());
      indexDir.clear();
      indexFrames.clear();
      continue;
    }
    if (o.dir != indexDir) {
      indexDir = o.dir;
      indexFrames.clear();
    }
    const std::wstring base = o.dir + o.name;
    for (int k = 0; k < kFgTex; ++k) {
      if (o.bytes[k].empty()) continue;
      if (FILE* f = _wfsopen((base + kFgSuffix[k]).c_str(), L"wb", _SH_DENYWR)) {
        fwrite(o.bytes[k].data(), 1, o.bytes[k].size(), f);
        fclose(f);
      }
    }
    if (FILE* f = _wfsopen((base + L".json").c_str(), L"wb", _SH_DENYWR)) {
      fwrite(o.json.data(), 1, o.json.size(), f);
      fclose(f);
    }
    char nm[48];
    sprintf_s(nm, "\"%ls\"", o.name.c_str());
    if (!indexFrames.empty()) indexFrames += ",";
    indexFrames += nm;
  }
}
