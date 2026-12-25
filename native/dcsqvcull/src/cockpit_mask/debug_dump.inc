// [Perception] CockpitMaskDump and CockpitMaskLog (developer)
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Debug: [Perception] CockpitMaskDump (N committed frames as PGM + text) and CockpitMaskLog (N commit lines)
// ---------------------------------------------------------------------------

std::atomic<int> g_dumpLeft{0}, g_logLeft{0};
std::wstring g_dumpDir;  // config thread (before g_dumpLeft is raised)
// R91 (R90 7.3): a new CockpitMaskDump / CockpitDepthDump / CockpitMotionDump request empties its folder before its
// first file is written (the files are named by maskSeq, which starts again at every load: old ones would mix in).
std::atomic<bool> g_clearMaskDir{false}, g_clearDepthDir{false}, g_clearMotionDir{false};
// The files directly in `dir` (no subfolder, no reparse point followed; config thread). Returns how many went.
size_t ClearDumpDir(const std::wstring& dir) {
  size_t n = 0;
  for (const prune::Entry& e : prune::List(dir + L"\\", L"*", false))
    if (DeleteFileW(e.path.c_str())) ++n;
  if (n) Log("cockpit mask: a new dump: %zu old file(s) removed from %ls", n, dir.c_str());
  return n;
}
struct DumpSlot {
  ID3D11Texture2D* st = nullptr;
  UINT w = 0, h = 0;
  bool busy = false;
  uint64_t at = 0;  // g_commitN at the copy
  cm::MaskSlot meta{};
  uint32_t gen = 0;
};
DumpSlot g_dump[3];
uint64_t g_commitN = 0;
int64_t g_prevDt = 0;
struct DumpFile {
  std::wstring name;
  std::string text;
  std::vector<uint8_t> pgm;
};
std::mutex g_dbgMutex;
std::vector<DumpFile> g_dumpOut;  // render thread fills, Tick writes
std::vector<std::string> g_logOut;

// R69: [Perception] CockpitDepthDump: N committed depth atlases (raw R16G16_FLOAT rows, little-endian, w * 4 bytes per
// row, no padding) as cockpit_depth_<seq>.r16g16f plus a text file of the slot and its view records.
std::atomic<int> g_ddumpLeft{0};
struct DepthDumpSlot {
  ID3D11Texture2D* st = nullptr;
  UINT w = 0, h = 0;
  bool busy = false;
  uint64_t at = 0;
  cdp::DepthSlot meta{};
  uint32_t gen = 0;
};
DepthDumpSlot g_ddump[3];
std::vector<DumpFile> g_ddumpOut;  // under g_dbgMutex
// R70: [Perception] CockpitMotionDump: N committed motion slots: the MV atlas as raw R16G16_FLOAT rows
// (cockpit_motion_<seq>.r16g16f), the class atlas as raw bytes (.r8) and a text file (the slot, its views, and for the
// live checks DCS's submitted pose / FOV of this frame and of the previous committed one per view).
std::atomic<int> g_mdumpLeft{0};
// Revision 4 (review HIGH-2): the focus views' records (Header::focusView[slot], views 2 / 3, not in the MotionSlot)
// are written too ("view 2" / "view 3" lines), and with the depth plane published for the slot the plane as raw
// R16_FLOAT rows (cockpit_motion_<seq>.r16f, same atlas size and rects as the MV atlas).
struct MotionDumpSlot {
  ID3D11Texture2D* st = nullptr;
  ID3D11Texture2D* stc = nullptr;
  ID3D11Texture2D* stp = nullptr;  // revision 4: the depth plane's staging copy
  UINT w = 0, h = 0;
  bool busy = false;
  bool plane = false;              // revision 4: stp holds this slot's plane
  uint64_t at = 0;
  cmv::MotionSlot meta{};
  cmv::MotionView focus[2]{};      // revision 4: Header::focusView[slot] at the copy
  std::string poses;
  uint32_t gen = 0;
};
MotionDumpSlot g_mdump[3];
std::vector<DumpFile> g_mdumpOut;  // under g_dbgMutex; DumpFile.pgm holds the MV bytes, .text the record
std::vector<std::vector<uint8_t>> g_mdumpCls;  // the class bytes of g_mdumpOut's entries (same order)
std::vector<std::vector<uint8_t>> g_mdumpPlane;  // revision 4: the depth plane bytes (same order; empty: none)

// The text line of one motion view record (views 0-3).
std::string MotionViewLine(int v, const cmv::MotionView& mv) {
  char b2[400];
  sprintf_s(b2, "view %d flags 0x%x rect %u,%u %ux%u src %ux%u fov L %+.6f R %+.6f U %+.6f D %+.6f jitterCur %+.4f %+.4f "
                "jitterPrev %+.4f %+.4f\n",
            v, mv.flags, mv.x, mv.y, mv.w, mv.h, mv.srcW, mv.srcH, mv.fovTan[0], mv.fovTan[1], mv.fovTan[2],
            mv.fovTan[3], mv.jitterCurPx[0], mv.jitterCurPx[1], mv.jitterPrevPx[0], mv.jitterPrevPx[1]);
  return b2;
}

void FgRelease();  // R71 (below)
void ReleaseDumps() {
  FgRelease();  // R71: CockpitFgDump's staging ring
  for (DumpSlot& d : g_dump) {
    RelP(d.st);
    d = DumpSlot{};
  }
  for (DepthDumpSlot& d : g_ddump) {  // R69
    RelP(d.st);
    d = DepthDumpSlot{};
  }
  for (MotionDumpSlot& d : g_mdump) {  // R70
    RelP(d.st);
    RelP(d.stc);
    RelP(d.stp);  // revision 4
    d = MotionDumpSlot{};
  }
}

std::string DepthViewText(const cdp::DepthSlot& sl) {
  std::string t;
  char b[720];
  for (int v = 0; v < 4; ++v) {
    if (!(sl.viewMask & (1u << v))) continue;
    const cdp::DepthView& m = sl.view[v];
    sprintf_s(b,
              "view %d flags 0x%x rect %u,%u %ux%u src %ux%u div %u near %.2f fov L %+.5f R %+.5f U %+.5f D %+.5f "
              "boost %+.5f wmc %+.5f %+.5f %+.5f jitter %+.4f %+.4f q %+.6f %+.6f %+.6f %+.6f p %+.5f %+.5f %+.5f "
              "xrFov %+.5f %+.5f %+.5f %+.5f\n",
              v, m.flags, m.x, m.y, m.w, m.h, m.srcW, m.srcH, m.divisor, m.nearM, m.fovTan[0], m.fovTan[1], m.fovTan[2],
              m.fovTan[3], m.boostShiftM, m.worldMinusCockpitM[0], m.worldMinusCockpitM[1], m.worldMinusCockpitM[2],
              m.jitterPx[0], m.jitterPx[1], m.poseOrientation[0], m.poseOrientation[1], m.poseOrientation[2],
              m.poseOrientation[3], m.posePosition[0], m.posePosition[1], m.posePosition[2], m.xrFov[0], m.xrFov[1],
              m.xrFov[2], m.xrFov[3]);
    t += b;
  }
  return t;
}

std::string ViewText(const cm::MaskSlot& sl) {
  std::string t;
  char b[320];
  for (int v = 0; v < 4; ++v) {
    if (!(sl.viewMask & (1u << v))) continue;
    const cm::MaskView& m = sl.view[v];
    sprintf_s(b, "view %d flags 0x%x rect %u,%u %ux%u src %ux%u div %u dilate %u near %.2f fov L %+.4f R %+.4f U %+.4f D %+.4f\n",
              v, m.flags, m.x, m.y, m.w, m.h, m.srcW, m.srcH, m.divisor, m.dilate, m.nearM, m.fovTan[0], m.fovTan[1],
              m.fovTan[2], m.fovTan[3]);
    t += b;
  }
  return t;
}

// Staging copies mapped >= 2 commits later (DO_NOT_WAIT; render thread).
void PollDumps() {
  ID3D11DeviceContext* c = g_s.ctx;
  if (!c) return;
  for (DumpSlot& d : g_dump) {
    if (!d.busy || g_commitN < d.at + 2) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(d.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
    d.busy = false;
    if (FAILED(hr)) continue;
    DumpFile f;
    char hdr[200];
    sprintf_s(hdr, "P5\n# DcsQvCull cockpit mask seq %llu frame %llu displayTime %lld\n%u %u\n255\n",
              static_cast<unsigned long long>(d.meta.maskSeq), static_cast<unsigned long long>(d.meta.engineFrame),
              static_cast<long long>(d.meta.displayTime), d.w, d.h);
    f.pgm.assign(hdr, hdr + strlen(hdr));
    const uint8_t* b = static_cast<const uint8_t*>(m.pData);
    for (UINT y = 0; y < d.h; ++y)
      f.pgm.insert(f.pgm.end(), b + static_cast<size_t>(y) * m.RowPitch, b + static_cast<size_t>(y) * m.RowPitch + d.w);
    c->Unmap(d.st, 0);
    wchar_t name[96];
    swprintf_s(name, L"cockpit_mask_%06llu", static_cast<unsigned long long>(d.meta.maskSeq));
    f.name = name;
    char line[200];
    sprintf_s(line, "seq %llu engine frame %llu displayTime %lld slot flags 0x%x views 0x%x generation %u\n",
              static_cast<unsigned long long>(d.meta.maskSeq), static_cast<unsigned long long>(d.meta.engineFrame),
              static_cast<long long>(d.meta.displayTime), d.meta.flags, d.meta.viewMask, d.gen);
    f.text = std::string(line) + ViewText(d.meta);
    std::lock_guard<std::mutex> lock(g_dbgMutex);
    if (g_dumpOut.size() < 64) g_dumpOut.push_back(std::move(f));
  }
  for (DepthDumpSlot& d : g_ddump) {  // R69
    if (!d.busy || g_commitN < d.at + 2) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(d.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
    d.busy = false;
    if (FAILED(hr)) continue;
    DumpFile f;
    const uint8_t* b = static_cast<const uint8_t*>(m.pData);
    f.pgm.reserve(static_cast<size_t>(d.w) * d.h * 4);
    for (UINT y = 0; y < d.h; ++y)
      f.pgm.insert(f.pgm.end(), b + static_cast<size_t>(y) * m.RowPitch, b + static_cast<size_t>(y) * m.RowPitch + d.w * 4);
    c->Unmap(d.st, 0);
    wchar_t name[96];
    swprintf_s(name, L"cockpit_depth_%06llu", static_cast<unsigned long long>(d.meta.seq));
    f.name = name;
    char line[300];
    sprintf_s(line, "seq %llu engine frame %llu displayTime %lld slot flags 0x%x views 0x%x generation %u atlas %ux%u "
                    "R16G16_FLOAT space 0x%llx\n",
              static_cast<unsigned long long>(d.meta.seq), static_cast<unsigned long long>(d.meta.engineFrame),
              static_cast<long long>(d.meta.displayTime), d.meta.flags, d.meta.viewMask, d.gen, d.w, d.h,
              static_cast<unsigned long long>(d.meta.xrSpace));
    f.text = std::string(line) + DepthViewText(d.meta);
    std::lock_guard<std::mutex> lock(g_dbgMutex);
    if (g_ddumpOut.size() < 64) g_ddumpOut.push_back(std::move(f));
  }
  for (MotionDumpSlot& d : g_mdump) {  // R70
    if (!d.busy || g_commitN < d.at + 2) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(d.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
    if (FAILED(hr)) {
      d.busy = false;
      continue;
    }
    DumpFile f;
    const uint8_t* b = static_cast<const uint8_t*>(m.pData);
    for (UINT y = 0; y < d.h; ++y)
      f.pgm.insert(f.pgm.end(), b + static_cast<size_t>(y) * m.RowPitch, b + static_cast<size_t>(y) * m.RowPitch + d.w * 4);
    c->Unmap(d.st, 0);
    std::vector<uint8_t> cls;
    if (d.stc && SUCCEEDED(c->Map(d.stc, 0, D3D11_MAP_READ, 0, &m))) {
      const uint8_t* cb = static_cast<const uint8_t*>(m.pData);
      for (UINT y = 0; y < d.h; ++y)
        cls.insert(cls.end(), cb + static_cast<size_t>(y) * m.RowPitch, cb + static_cast<size_t>(y) * m.RowPitch + d.w);
      c->Unmap(d.stc, 0);
    }
    std::vector<uint8_t> plane;  // revision 4: the depth plane, raw R16_FLOAT rows
    if (d.plane && d.stp && SUCCEEDED(c->Map(d.stp, 0, D3D11_MAP_READ, 0, &m))) {
      const uint8_t* pb = static_cast<const uint8_t*>(m.pData);
      for (UINT y = 0; y < d.h; ++y)
        plane.insert(plane.end(), pb + static_cast<size_t>(y) * m.RowPitch,
                     pb + static_cast<size_t>(y) * m.RowPitch + static_cast<size_t>(d.w) * 2);
      c->Unmap(d.stp, 0);
    }
    d.busy = false;
    wchar_t name[96];
    swprintf_s(name, L"cockpit_motion_%06llu", static_cast<unsigned long long>(d.meta.seq));
    f.name = name;
    char line[400];
    sprintf_s(line, "seq %llu engine frame %llu displayTime %lld prevSeq %llu prevDisplayTime %lld slot flags 0x%x views 0x%x "
                    "generation %u atlas %ux%u R16G16_FLOAT class %s\n",
              static_cast<unsigned long long>(d.meta.seq), static_cast<unsigned long long>(d.meta.engineFrame),
              static_cast<long long>(d.meta.displayTime), static_cast<unsigned long long>(d.meta.prevSeq),
              static_cast<long long>(d.meta.prevDisplayTime), d.meta.flags, d.meta.viewMask, d.gen, d.w, d.h,
              cls.empty() ? "none" : "R8_UINT");
    std::string t = line;
    for (int v = 0; v < 2; ++v) {
      if (!(d.meta.viewMask & (1u << v))) continue;
      t += MotionViewLine(v, d.meta.view[v]);
    }
    for (int v = 2; v < 4; ++v) {  // revision 4 (review HIGH-2): the focus views' records
      if (!(d.meta.viewMask & (1u << v))) continue;
      t += MotionViewLine(v, d.focus[v - 2]);
    }
    if (!plane.empty()) t += "depth plane R16_FLOAT (.r16f), linear view depth in metres, 65504 = sky\n";
    f.text = t + d.poses;
    std::lock_guard<std::mutex> lock(g_dbgMutex);
    if (g_mdumpOut.size() < 64) {
      g_mdumpOut.push_back(std::move(f));
      g_mdumpCls.push_back(std::move(cls));
      g_mdumpPlane.push_back(std::move(plane));
    }
  }
}

// After a commit of slot `slot` (render thread): the log line, the dump copy.
void DebugCommit(int slot, const cm::MaskSlot& sl) {
  ++g_commitN;
  if (g_logLeft.load(std::memory_order_relaxed) > 0) {
    g_logLeft--;
    char line[240];
    sprintf_s(line, "frame: seq %llu engine frame %llu displayTime %lld (+%.3f ms) slot %d flags 0x%x views 0x%x",
              static_cast<unsigned long long>(sl.maskSeq), static_cast<unsigned long long>(sl.engineFrame),
              static_cast<long long>(sl.displayTime),
              g_prevDt && sl.displayTime ? (sl.displayTime - g_prevDt) / 1e6 : 0.0, slot, sl.flags, sl.viewMask);
    std::string text = line;
    if (ctime::g_rec.seq == sl.maskSeq) text += ctime::LogText(sl.qpcCommit);  // R74a
    text += OverlayLogText(sl);  // R74b
    std::lock_guard<std::mutex> lock(g_dbgMutex);
    if (g_logOut.size() < 1024) g_logOut.push_back(text);
  }
  if (sl.displayTime) g_prevDt = sl.displayTime;
  if (g_dumpLeft.load(std::memory_order_relaxed) <= 0 || !g_r.tex[slot]) return;
  DumpSlot* d = nullptr;
  for (DumpSlot& x : g_dump)
    if (!x.busy) {
      d = &x;
      break;
    }
  if (!d) return;
  const Layout& L = g_r.layout;
  if (!d->st || d->w != L.atlasW || d->h != L.atlasH) {
    RelP(d->st);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = L.atlasW;
    td.Height = L.atlasH;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_r.dev->CreateTexture2D(&td, nullptr, &d->st))) return;
    d->w = L.atlasW;
    d->h = L.atlasH;
  }
  g_s.ctx->CopyResource(d->st, g_r.tex[slot]);
  d->busy = true;
  d->at = g_commitN;
  d->meta = sl;
  d->gen = g_gen;
  g_dumpLeft--;
}

// R69: after a depth commit of slot `slot`: the dump copy.
void DebugCommitDepth(int slot, const cdp::DepthSlot& sl) {
  if (g_ddumpLeft.load(std::memory_order_relaxed) <= 0 || !g_r.dtex[slot]) return;
  DepthDumpSlot* d = nullptr;
  for (DepthDumpSlot& x : g_ddump)
    if (!x.busy) {
      d = &x;
      break;
    }
  if (!d) return;
  const Layout& L = g_r.layout;
  if (!d->st || d->w != L.atlasW || d->h != L.atlasH) {
    RelP(d->st);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = L.atlasW;
    td.Height = L.atlasH;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_r.dev->CreateTexture2D(&td, nullptr, &d->st))) return;
    d->w = L.atlasW;
    d->h = L.atlasH;
  }
  g_s.ctx->CopyResource(d->st, g_r.dtex[slot]);
  d->busy = true;
  d->at = g_commitN;
  d->meta = sl;
  d->gen = g_gen;
  g_ddumpLeft--;
}

// The camera of view 0 jumped or turned beyond any head or aircraft motion between two frames (R70 reset): more than
// 50 m (2 km/s at 40 fps) or more than 30 degrees. R71: a jump explained by DCS's floating-origin rebase is not a cut.
// gViewInv's position is relative to gOrigin, so a rebase moves it by +-(gOrigin_a - gOrigin_b) while the world camera
// moved normally (live R71: in flight at 200 m/s about 1 frame in 34 was flagged; its MVs were continuous). The jump
// is then the residual after the origin delta (either sign), when both frames' gOrigin are known.
// R76: with both origins known and different, the 50 m limit applies to that residual (the world jump), never to the
// raw relative jump: a teleport that DCS's rebase follows in the same frame (F-key / F11 jump, respawn) leaves the
// relative camera within its rebase cell, so the raw jump can be under 50 m while the world jump is kilometres.
// Either sign is still accepted (the sign is not live-proven): a world jump of exactly -2 x the origin delta passes.
std::atomic<uint64_t> g_mRebaseNoCut{0};  // R71: jumps > 50 m explained by the gOrigin delta (no reset)
bool CameraCut(const MotionPrev& a, const Frame& b, bool* rebased = nullptr) {
  if (rebased) *rebased = false;
  if (!a.camOk || !b.camOk) return false;
  double d[3], od[3], dot = 0, na = 0, nb = 0;
  for (int k = 0; k < 3; ++k) {
    d[k] = b.camC[k] - a.camC[k];
    od[k] = a.camO[k] - b.camO[k];
    dot += a.camF[k] * b.camF[k];
    na += a.camF[k] * a.camF[k];
    nb += b.camF[k] * b.camF[k];
  }
  if (na > 0 && nb > 0 && dot / std::sqrt(na * nb) < 0.866) return true;
  const double lim2 = 50.0 * 50.0;
  const double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
  if (a.camOOk && b.camOOk && (od[0] != 0 || od[1] != 0 || od[2] != 0)) {
    for (const double s : {1.0, -1.0}) {
      double e2 = 0;
      for (int k = 0; k < 3; ++k) {
        const double e = d[k] - s * od[k];
        e2 += e * e;
      }
      if (e2 <= lim2) {
        if (rebased) *rebased = d2 > lim2;  // counted only when the raw jump alone would have been a cut
        return false;
      }
    }
    return true;  // R76: the world jump (either sign) is beyond 50 m, whatever the raw jump
  }
  return d2 > lim2;
}

void DebugCommitMotion(int slot, const cmv::MotionSlot& sl, const XrFrameInfo* xr) {
  if (g_mdumpLeft.load(std::memory_order_relaxed) <= 0 || !g_r.mtex[slot]) return;
  MotionDumpSlot* d = nullptr;
  for (MotionDumpSlot& x : g_mdump)
    if (!x.busy) {
      d = &x;
      break;
    }
  if (!d) return;
  if (!d->st || d->w != g_r.mW || d->h != g_r.mH) {
    RelP(d->st);
    RelP(d->stc);
    RelP(d->stp);  // revision 4: made again below when the plane is there
    D3D11_TEXTURE2D_DESC td{};
    td.Width = g_r.mW;
    td.Height = g_r.mH;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16_FLOAT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_r.dev->CreateTexture2D(&td, nullptr, &d->st))) return;
    td.Format = DXGI_FORMAT_R8_UINT;
    if (g_r.haveClass && FAILED(g_r.dev->CreateTexture2D(&td, nullptr, &d->stc))) d->stc = nullptr;
    d->w = g_r.mW;
    d->h = g_r.mH;
  }
  g_s.ctx->CopyResource(d->st, g_r.mtex[slot]);
  if (d->stc && g_r.ctex[slot]) g_s.ctx->CopyResource(d->stc, g_r.ctex[slot]);
  // Revision 4 (review HIGH-2): the plane when this slot publishes it (same size as the MV atlas), and the focus records.
  d->plane = false;
  if ((sl.flags & cmv::slot_flags::depth_plane) && g_r.ptex[slot]) {
    if (!d->stp) {
      D3D11_TEXTURE2D_DESC pd{};
      pd.Width = g_r.mW;
      pd.Height = g_r.mH;
      pd.MipLevels = pd.ArraySize = 1;
      pd.Format = DXGI_FORMAT_R16_FLOAT;
      pd.SampleDesc.Count = 1;
      pd.Usage = D3D11_USAGE_STAGING;
      pd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(g_r.dev->CreateTexture2D(&pd, nullptr, &d->stp))) d->stp = nullptr;
    }
    if (d->stp) {
      g_s.ctx->CopyResource(d->stp, g_r.ptex[slot]);
      d->plane = true;
    }
  }
  d->focus[0] = g_mhdr.focusView[slot][0];
  d->focus[1] = g_mhdr.focusView[slot][1];
  d->busy = true;
  d->at = g_commitN;
  d->meta = sl;
  d->gen = g_gen;
  d->poses.clear();
  char b[400];
  for (int v = 0; v < 2; ++v) {
    if (xr && xr->poses && static_cast<uint32_t>(v) < xr->viewCount) {
      sprintf_s(b, "pose %d cur q %+.7f %+.7f %+.7f %+.7f p %+.6f %+.6f %+.6f fov %+.6f %+.6f %+.6f %+.6f\n", v,
                xr->q[v][0], xr->q[v][1], xr->q[v][2], xr->q[v][3], xr->p[v][0], xr->p[v][1], xr->p[v][2],
                xr->fov[v][0], xr->fov[v][1], xr->fov[v][2], xr->fov[v][3]);
      d->poses += b;
    }
    if (g_mPrev.valid && g_mPrev.poseOk[v]) {
      sprintf_s(b, "pose %d prev q %+.7f %+.7f %+.7f %+.7f p %+.6f %+.6f %+.6f fov %+.6f %+.6f %+.6f %+.6f\n", v,
                g_mPrev.q[v][0], g_mPrev.q[v][1], g_mPrev.q[v][2], g_mPrev.q[v][3], g_mPrev.p[v][0], g_mPrev.p[v][1],
                g_mPrev.p[v][2], g_mPrev.fov[v][0], g_mPrev.fov[v][1], g_mPrev.fov[v][2], g_mPrev.fov[v][3]);
      d->poses += b;
    }
  }
  g_mdumpLeft--;
}
