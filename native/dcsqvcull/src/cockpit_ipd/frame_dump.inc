// [Perception] CockpitTrueIpdFrameDump: consecutive frames written to disk (developer)
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// [Perception] CockpitTrueIpdFrameDump=N (dev only, default 0): N consecutive
// frames of HMD views 2 and 3 (the focus views; [Perception]
// CockpitTrueIpdFrameDumpViews picks others: digits 0-3, m = DCS's desktop
// mirror target as bound at view 3's CopyToHMDPass begin, written as view 4), each as
// its own post-tonemap LDR image with the HUD / MFD symbology, copied at its CopyToHMDPass
// begin, plus one CSV row per view and frame with what cockpit ipd did to that view.
// The image of an HMD view is the render target its OverlayLDRPass (or GUIPass) bound
// inside the pass (fixation_depth.h's OM / viewport hooks, armed for these passes while a
// dump captures: DumpPassOpen / DumpOmBind / DumpVpSet), whatever cockpit ipd's overlays do
// (inert, off, test shift 0); never what is bound at the CopyToHMDPass begin: between passes DCS has its default frame buffer (the desktop
// mirror) bound, the same for every view (live 2026-10-14: views 1-3 dumped as the mirror,
// view 0 black, once the overlays were inert and no overlay arm recorded the target). A
// view-frame without a known target is not written (counted "no target").
// Validation in the CSV: the texture size, the box, src (where the image came from),
// dup_of (another view of the frame copied from the same texture box), the image's FNV-1a
// hash, mean and black flag (tools\flicker_check.py refuses a dump whose distinct views
// are byte-identical or black).
// Written to <log folder>\cockpit_frames\<date-time>\ as 24-bit BMP files and
// frames.csv; tools\flicker_check.py and tools\onoff_check.py analyse them.
// Cost: nothing while N is 0 (one relaxed load per CopyToHMDPass). While
// dumping: the OM / viewport hooks in the views' OverlayLDRPass / GUIPass (an arm of
// their own when no other feature holds one), one CopySubresourceRegion of the viewport
// box into a staging texture of an 8-slot ring per view and frame; each slot is mapped
// (DO_NOT_WAIT) at least 2 frames later and copied into memory, a worker
// thread converts and writes the files. Nothing DCS renders changes.
// ---------------------------------------------------------------------------

std::atomic<int> g_cfgFrameDump{0};  // Configure: a new value starts a dump of that many frames
std::atomic<int> g_dumpReq{0};       // frames requested (config thread), taken by the render thread
std::atomic<int> g_cfgDumpViews{0x0C};  // Configure: bit v = HMD view v (0-3), bit 4 = the desktop mirror
int g_dumpViews = 0x0C;                 // render thread: this dump's views (taken at its start)
std::mutex g_dumpDirMutex;
std::wstring g_dumpBase;             // <log folder>\cockpit_frames\ (Configure)
std::atomic<uint64_t> g_dumpWritten{0}, g_dumpDropped{0}, g_dumpSkipped{0};

struct DumpMeta {
  uint64_t frame = 0;
  int view = 0;
  double hMm = 0;
  int path = 0;
  bool carried = false, off = false, patched = false, tail = false, lit = false;
  int fwdN = 0, ovlN = 0, mvpN = 0, mvpRejN = 0, ovlLostN = 0, ovlDraws = 0, ovlDrawsUnseen = 0, ovlMaps = 0;
  double dwMm = 0;
  char passes[400] = {};  // the view's top-level passes after its G-buffer (names, with our overlay draws)
  UINT w = 0, h = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  // Where the image came from (kDumpSrc*), the render targets the view's OverlayLDRPass / GUIPass bound, the
  // texture's size, the box's origin in it, another view of this frame captured from the same texture box (-1).
  int src = 0, binds = 0, dupOf = -1;
  UINT texW = 0, texH = 0, boxX = 0, boxY = 0;
  // Pixel scale (focal length in pixels of the captured box, 0 unknown) and Dw along the camera's right axis.
  double fxPx = 0, fyPx = 0, dwRightMm = 0;
  // The overlay cpu path (ViewFrame's cpu* fields) and the learner's committed keys T / B, overlays inert.
  int cpuWhy = -1, cpuReplays = 0, cpuMoved = 0, cpuRecs = 0, cpuRecT = 0, cpuRecB = 0, cpuFails = 0, cpuKeyFails = 0;
  int keysT = 0, keysB = 0;
  bool inert = false;
  // The view's camera (its cockpit G-buffer struct, DCS's own): FOV tangents (left, right, up, down) and the axes
  // (gViewInv rows 0..2, world). With them tools\onoff_check.py maps a pixel to the other eye's view at infinity
  // (the far world's exact disparity, not a guessed horizon). camOk false: not known (the columns stay empty).
  bool camOk = false;
  double fov[4] = {}, R[3][3] = {};
  int helmetN = 0;  // helmet-model runs drawn with their eye's camera (ViewFrame::helmetN)
};
// The image source of a dumped view: its OverlayLDRPass / GUIPass render target (bound inside the pass, seen by the
// OM hook), or the bound target at view 3's CopyToHMDPass begin (the desktop mirror, view 4 only).
enum : int { kDumpSrcNone = 0, kDumpSrcBind = 1, kDumpSrcMirror = 2 };
const char* const kDumpSrcNames[4] = {"none", "ldr_bind", "mirror", "?"};
// ovl_cpu.h's Why codes (the view's first replay), as the CSV writes them.
const char* const kCpuWhyNames[13] = {"moved",      "not_hmd", "outside",  "cockpit_off", "view_not_moved",
                                      "off_inert",  "reset",   "frame_stop", "no_filter", "observe",
                                      "latched",    "fail_cam", "fail_split"};
struct DumpSlot {
  ID3D11Texture2D* st = nullptr;
  UINT w = 0, h = 0;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  bool busy = false;
  uint64_t copiedAt = 0;  // g_frame of the copy
  DumpMeta meta;
};
constexpr int kDumpRing = 8;
DumpSlot g_dumpRing[kDumpRing];
int g_dumpFramesLeft = 0;     // render thread: frames still to capture
bool g_dumpActive = false;    // render thread: a dump runs (capturing or draining the ring)
char g_dumpPasses[4][400] = {};  // views 0-3: this frame's top-level pass names after the G-buffer (DumpNotePass)
// The view's render target as its OverlayLDRPass / GUIPass bound it (fixation_depth.h's OM hook while the pass
// runs): the last bound target other than the one bound at the pass begin (DCS's default frame buffer), with the
// first viewport set after that bind.
struct DumpBindTarget {
  ID3D11Resource* res = nullptr;  // reference
  D3D11_VIEWPORT vp{};
  bool vpSet = false;
  int binds = 0;  // binds of a target other than the previous one in the view's watched passes this frame
  uint64_t frame = ~0ull;
};
DumpBindTarget g_dumpBind[4];
int g_dumpPassView = -1;                    // render thread: the watched pass's HMD view (-1: none open)
ID3D11Resource* g_dumpPassBegin = nullptr;  // identity: the target bound at that pass's begin
bool g_dumpBindPending = false;             // a bind of the open pass waits for its viewport
int g_dumpBindLogs = 0;                     // per dump: the first binds logged (diagnostics)
// This frame's captured texture boxes per view (identity only), for dup_of.
struct DumpIdent {
  ID3D11Resource* res = nullptr;
  D3D11_BOX box{};
  uint64_t frame = ~0ull;
};
DumpIdent g_dumpIdent[5];
std::atomic<uint64_t> g_dumpNoTarget{0}, g_dumpDup{0}, g_dumpBlack{0};
uint64_t g_dumpSession = 0;   // render thread: frame of the dump's start (folder name)
// ResetRender sets g_frame back to 0, so a frame number kept from the run before reads as a frame far in the future
// (review 2026-11-29, item 1: after a dual-camera restart the helmet fallback waited as many frames as the previous
// run had lasted, g_helmetPairSeen still at its last frame). Every frame stamp goes back to "never".
void ResetFrameStamps() {
  g_dcsEyeFrame[0] = g_dcsEyeFrame[1] = ~0ull;
  g_helmetPairSeen = ~0ull;
  for (HelmetInst& h : g_helmetInst) h = HelmetInst{};
  g_helmetInstNext = 0;
  for (uint64_t& f : g_worldTraceNext) f = 0;
  for (DumpBindTarget& d : g_dumpBind) d.frame = ~0ull;
  for (DumpIdent& d : g_dumpIdent) d.frame = ~0ull;
  g_pageCount = PageCountCache{};
}

struct DumpJob {
  DumpMeta meta;
  UINT rowPitch = 0;
  std::vector<uint8_t> px;  // h rows of rowPitch bytes
  std::wstring dir;
};
std::mutex g_dumpQMutex;
std::condition_variable g_dumpQCv;
std::condition_variable g_dumpQSpace;  // the worker took a job (a full queue has room again)
std::deque<DumpJob> g_dumpQ;
// A pointer (never destroyed at process exit): a joinable std::thread static destructed by the CRT at ExitProcess
// calls std::terminate, which left DCS.exe lingering at quit (user report, Werewolf_fs). Joined in DumpWorkerStop.
std::thread* g_dumpWorker = nullptr;
// Caller holds g_dumpQMutex (DumpWorkerStop takes the pointer out under it).
inline bool DumpWorkerRunning() { return g_dumpWorker && g_dumpWorker->joinable(); }
std::atomic<bool> g_dumpStop{false};
std::wstring g_dumpDir;  // render thread: this dump's folder (copied into each job)
constexpr size_t kDumpQMax = 64;  // ~16 MB per focus frame (2028 x 2004): at most ~1 GB queued
// A full queue makes the render thread wait for the worker (dev only, while dumping: DCS slows down, no image of
// the dump is lost; live 2026-10-14 the focus views' 12 MB images outran the worker and 386 of 537 were dropped).
// Dropped only when the worker makes no room for this long.
constexpr int kDumpQWaitMs = 10000;

inline float HalfToFloat(uint16_t h) {
  const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
  float v;
  if (e == 0)
    v = std::ldexp(static_cast<float>(m), -24);
  else if (e == 31)
    v = m ? 0.0f : 65504.0f;
  else
    v = std::ldexp(static_cast<float>(m + 1024), static_cast<int>(e) - 25);
  return s ? -v : v;
}
inline float SmallFloat(uint32_t bits, int mantBits) {  // R11G11B10's 6 / 5-bit-mantissa floats (no sign)
  const uint32_t e = bits >> mantBits, m = bits & ((1u << mantBits) - 1);
  if (e == 0) return std::ldexp(static_cast<float>(m), -14 - mantBits);
  if (e == 31) return 65504.0f;
  return std::ldexp(static_cast<float>(m + (1u << mantBits)), static_cast<int>(e) - 15 - mantBits);
}
inline uint8_t U8(float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }
// One texel of a supported format as 8-bit B, G, R; false: format not supported.
bool TexelBgr(DXGI_FORMAT f, const uint8_t* p, uint8_t out[3]) {
  switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
      out[0] = p[2], out[1] = p[1], out[2] = p[0];
      return true;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
      out[0] = p[0], out[1] = p[1], out[2] = p[2];
      return true;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
      uint32_t v;
      memcpy(&v, p, 4);
      out[2] = static_cast<uint8_t>((v & 1023) >> 2);
      out[1] = static_cast<uint8_t>(((v >> 10) & 1023) >> 2);
      out[0] = static_cast<uint8_t>(((v >> 20) & 1023) >> 2);
      return true;
    }
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT: {
      uint16_t h[3];
      memcpy(h, p, 6);
      out[2] = U8(HalfToFloat(h[0])), out[1] = U8(HalfToFloat(h[1])), out[0] = U8(HalfToFloat(h[2]));
      return true;
    }
    case DXGI_FORMAT_R11G11B10_FLOAT: {
      uint32_t v;
      memcpy(&v, p, 4);
      out[2] = U8(SmallFloat(v & 2047, 6));
      out[1] = U8(SmallFloat((v >> 11) & 2047, 6));
      out[0] = U8(SmallFloat((v >> 22) & 1023, 5));
      return true;
    }
    default:
      return false;
  }
}
UINT TexelBytes(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
      return 8;
    default:
      return 4;
  }
}
// Worker: one BMP (24-bit, bottom-up) and its CSV row.
bool WriteDumpJob(const DumpJob& j) {
  const DumpMeta& m = j.meta;
  CreateDirectoryW(j.dir.c_str(), nullptr);
  wchar_t name[64];
  swprintf_s(name, L"f%06llu_v%d.bmp", static_cast<unsigned long long>(m.frame), m.view);
  const std::wstring path = j.dir + name;
  const UINT row = (m.w * 3 + 3) & ~3u;
  std::vector<uint8_t> img(static_cast<size_t>(row) * m.h, 0);
  const UINT tb = TexelBytes(m.fmt);
  const bool rgba8 = m.fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS || m.fmt == DXGI_FORMAT_R8G8B8A8_UNORM ||
                     m.fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
  for (UINT y = 0; y < m.h; ++y) {
    const uint8_t* srcRow = j.px.data() + static_cast<size_t>(y) * j.rowPitch;
    uint8_t* dst = img.data() + static_cast<size_t>(m.h - 1 - y) * row;
    if (rgba8) {  // the usual LDR format: a plain swizzle
      for (UINT x = 0; x < m.w; ++x) {
        dst[x * 3] = srcRow[x * 4 + 2];
        dst[x * 3 + 1] = srcRow[x * 4 + 1];
        dst[x * 3 + 2] = srcRow[x * 4];
      }
      continue;
    }
    for (UINT x = 0; x < m.w; ++x)
      if (!TexelBgr(m.fmt, srcRow + x * tb, dst + x * 3)) return false;
  }
  // Validation: FNV-1a 64 of the image bytes (as written, rows bottom-up with their padding), mean, black.
  uint64_t hash = 0xcbf29ce484222325ull;
  uint64_t sum = 0;
  uint8_t mx = 0;
  for (size_t i = 0; i < img.size(); ++i) {
    hash ^= img[i];
    hash *= 0x100000001b3ull;
  }
  for (UINT y = 0; y < m.h; ++y) {
    const uint8_t* r = img.data() + static_cast<size_t>(y) * row;
    for (UINT x = 0; x < m.w * 3; ++x) {
      sum += r[x];
      mx = std::max(mx, r[x]);
    }
  }
  const double mean = m.w && m.h ? static_cast<double>(sum) / (3.0 * m.w * m.h) : 0.0;
  const bool black = mx < 16 && mean < 1.0;
  if (black) g_dumpBlack++;
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"wb") || !f) return false;
  uint8_t hdr[54] = {'B', 'M'};
  auto put32 = [&](int at, uint32_t v) { memcpy(hdr + at, &v, 4); };
  put32(2, static_cast<uint32_t>(54 + img.size()));
  put32(10, 54);
  put32(14, 40);
  put32(18, m.w);
  put32(22, m.h);
  hdr[26] = 1;
  hdr[28] = 24;
  put32(34, static_cast<uint32_t>(img.size()));
  fwrite(hdr, 1, sizeof(hdr), f);
  fwrite(img.data(), 1, img.size(), f);
  fclose(f);
  // frames.csv (header written with the first row of a folder).
  const std::wstring csv = j.dir + L"frames.csv";
  const bool fresh = GetFileAttributesW(csv.c_str()) == INVALID_FILE_ATTRIBUTES;
  FILE* c = nullptr;
  if (!_wfopen_s(&c, csv.c_str(), L"a") && c) {
    if (fresh)
      fprintf(c, "frame,view,h_mm,dw_mm,path,carried,off,gbuffer,tail,lit,fwd_passes,overlay_passes,mvp_uploads,"
                 "mvp_refused_uploads,overlay_arm_lost,overlay_draws,overlay_draws_unuploaded,overlay_cb_maps,width,"
                 "height,format,src,binds,tex_w,tex_h,box_x,box_y,dup_of,hash,mean,black,fx_px,fy_px,dw_right_mm,"
                 "cpu_decision,cpu_replays,cpu_replays_moved,cpu_records,cpu_records_true,cpu_records_dcs,"
                 "cpu_failures,cpu_key_failures,keys_t,keys_b,overlays_inert,helmet_switches,fov_l,fov_r,fov_u,fov_d,r00,r01,r02,r10,"
                 "r11,r12,r20,r21,r22,file,passes\n");
    char cam[320] = ",,,,,,,,,,,,";  // 13 columns, empty when the camera is not known
    if (m.camOk)
      snprintf(cam, sizeof(cam), "%.7f,%.7f,%.7f,%.7f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f", m.fov[0], m.fov[1],
               m.fov[2], m.fov[3], m.R[0][0], m.R[0][1], m.R[0][2], m.R[1][0], m.R[1][1], m.R[1][2], m.R[2][0],
               m.R[2][1], m.R[2][2]);
    fprintf(c,
            "%llu,%d,%.4f,%.4f,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%u,%d,%s,%d,%u,%u,%u,%u,%d,%016llx,%.3f,%d,"
            "%.2f,%.2f,%.4f,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s,f%06llu_v%d.bmp,%s\n",
            static_cast<unsigned long long>(m.frame), m.view, m.hMm, m.dwMm, kPathNames[m.path], m.carried, m.off,
            m.patched, m.tail, m.lit, m.fwdN, m.ovlN, m.mvpN, m.mvpRejN, m.ovlLostN, m.ovlDraws, m.ovlDrawsUnseen,
            m.ovlMaps, m.w, m.h, static_cast<int>(m.fmt), kDumpSrcNames[m.src & 3], m.binds, m.texW, m.texH, m.boxX,
            m.boxY, m.dupOf, static_cast<unsigned long long>(hash), mean, black ? 1 : 0, m.fxPx, m.fyPx, m.dwRightMm,
            m.cpuWhy >= 0 && m.cpuWhy < 13 ? kCpuWhyNames[m.cpuWhy] : "none", m.cpuReplays, m.cpuMoved, m.cpuRecs,
            m.cpuRecT, m.cpuRecB, m.cpuFails, m.cpuKeyFails, m.keysT, m.keysB, m.inert ? 1 : 0, m.helmetN, cam,
            static_cast<unsigned long long>(m.frame), m.view, m.passes);
    fclose(c);
  }
  return true;
}
void DumpWorker() {
  for (;;) {
    DumpJob j;
    {
      std::unique_lock<std::mutex> lock(g_dumpQMutex);
      g_dumpQCv.wait(lock, [] { return g_dumpStop.load() || !g_dumpQ.empty(); });
      if (g_dumpQ.empty()) return;  // stopping, nothing left
      j = std::move(g_dumpQ.front());
      g_dumpQ.pop_front();
    }
    g_dumpQSpace.notify_all();
    if (WriteDumpJob(j))
      g_dumpWritten++;
    else
      g_dumpDropped++;
  }
}
// g_dumpWorker is read and replaced only under g_dumpQMutex: the render thread reads it in DumpPoll and replaces it in
// DumpStart, and a stop whose render thread did not leave our hooks (Stop's "lighting objects kept" path) runs while
// it may still be in either. The thread is taken out under the lock and joined and deleted outside it.
void DumpWorkerStop() {
  std::thread* worker = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_dumpQMutex);
    g_dumpStop = true;
    worker = g_dumpWorker;
    g_dumpWorker = nullptr;
  }
  g_dumpQCv.notify_all();
  g_dumpQSpace.notify_all();
  if (worker) {
    if (worker->joinable()) worker->join();
    delete worker;
  }
  std::lock_guard<std::mutex> lock(g_dumpQMutex);
  g_dumpStop = false;
}
// Render thread: slots copied at least 2 frames ago are read back (never waiting on the GPU).
void DumpPoll(bool force) {
  State& s = g_s;
  if (!s.ctx) return;
  for (DumpSlot& d : g_dumpRing) {
    if (!d.busy || (!force && g_frame - d.copiedAt < 2)) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = s.ctx->Map(d.st, 0, D3D11_MAP_READ, force ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
    d.busy = false;
    if (FAILED(hr)) {
      g_dumpDropped++;
      continue;
    }
    DumpJob j;
    j.meta = d.meta;
    j.rowPitch = d.w * TexelBytes(d.fmt);
    j.px.resize(static_cast<size_t>(j.rowPitch) * d.h);
    for (UINT y = 0; y < d.h; ++y)
      memcpy(j.px.data() + static_cast<size_t>(y) * j.rowPitch, static_cast<const uint8_t*>(m.pData) + y * m.RowPitch,
             j.rowPitch);
    s.ctx->Unmap(d.st, 0);
    j.dir = g_dumpDir;
    {
      std::unique_lock<std::mutex> lock(g_dumpQMutex);
      if (g_dumpQ.size() >= kDumpQMax && DumpWorkerRunning())
        g_dumpQSpace.wait_for(lock, std::chrono::milliseconds(kDumpQWaitMs),
                              [] { return g_dumpQ.size() < kDumpQMax || g_dumpStop.load(); });
      if (g_dumpQ.size() >= kDumpQMax) {
        g_dumpDropped++;
        continue;
      }
      g_dumpQ.push_back(std::move(j));
    }
    g_dumpQCv.notify_one();
  }
}
void ReleaseDumpRing() {
  for (DumpSlot& d : g_dumpRing) {
    if (d.st) d.st->Release();
    d = DumpSlot{};
  }
  for (DumpBindTarget& d : g_dumpBind) {
    if (d.res) d.res->Release();
    d = DumpBindTarget{};
  }
  for (DumpIdent& d : g_dumpIdent) d = DumpIdent{};
  g_dumpPassView = -1;
  g_dumpPassBegin = nullptr;
  g_dumpBindPending = false;
}
bool DumpWants(int view) { return view >= 0 && view <= 4 && (g_dumpViews >> view & 1); }
// fixation_depth.h, each top-level pass begin / end of an HMD view 0-3 while a dump captures: the pass names
// (and, at an overlay pass end, our draw count in it) for the CSV.
void DumpNotePass(int view, const char* name, bool begin) {
  if (!g_dumpActive || g_dumpFramesLeft <= 0 || view < 0 || view > 3 || !DumpWants(view)) return;
  char* b = g_dumpPasses[view];
  if (begin && strcmp(name, "GBufferLightingPass") == 0) b[0] = 0;  // from the lighting on: the late passes
  const size_t n = strlen(b);
  if (n + 40 >= sizeof(g_dumpPasses[0])) return;
  if (begin)
    snprintf(b + n, sizeof(g_dumpPasses[0]) - n, "%s%.24s", n ? " " : "", name);
  else if (t_cls == kClsOvl || IsOverlayName(name))
    snprintf(b + n, sizeof(g_dumpPasses[0]) - n, "(%d)", t_view == view ? g_f.v[view].ovlDraws : -1);
}
// fixation_depth.h, a top-level pass of HMD view `view` begins: true when it is one whose render target is the
// view's image (OverlayLDRPass, GUIPass) and a dump captures that view now. The caller arms the OM / viewport hooks
// (its own arm when none is held) and calls DumpPassOpen.
bool DumpStart();  // below
bool DumpPassWanted(int view, const char* name) {
  if (!g_dumpActive && (view != 0 || g_dumpReq.load(std::memory_order_relaxed) <= 0)) return false;
  if (!g_dumpActive && (strcmp(name, "OverlayLDRPass") != 0 || !DumpStart())) return false;
  return g_dumpActive && g_dumpFramesLeft > 0 && view >= 0 && view <= 3 && DumpWants(view) &&
         (strcmp(name, "OverlayLDRPass") == 0 || strcmp(name, "GUIPass") == 0);
}
void DumpPassOpen(int view) {
  g_dumpPassView = view;
  g_dumpBindPending = false;
  g_dumpPassBegin = nullptr;
  if (!g_s.ctx) return;
  ID3D11RenderTargetView* rtv = nullptr;
  g_s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  if (rtv) {
    rtv->GetResource(&g_dumpPassBegin);
    if (g_dumpPassBegin) g_dumpPassBegin->Release();  // identity only: DCS keeps it bound
    rtv->Release();
  }
}
void DumpPassClose() {
  g_dumpPassView = -1;
  g_dumpBindPending = false;
}
// fixation_depth.h's OMSetRenderTargets* hooks (DCS's context, before the call) while a watched pass is open.
void DumpOmBind(ID3D11RenderTargetView* rtv) {
  const int v = g_dumpPassView;
  if (v < 0 || v > 3) return;
  g_dumpBindPending = false;
  if (!rtv) return;
  ID3D11Resource* res = nullptr;
  rtv->GetResource(&res);
  if (!res) return;
  if (res == g_dumpPassBegin) {  // DCS's default frame buffer bound back: not the view's image
    res->Release();
    return;
  }
  DumpBindTarget& d = g_dumpBind[v];
  if (d.frame != g_frame) d.binds = 0;
  if (d.frame != g_frame || d.res != res) ++d.binds;
  if (g_dumpBindLogs < 24) {
    ++g_dumpBindLogs;
    ID3D11Texture2D* t = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&td);
      t->Release();
    }
    Log("cockpit ipd: frame dump: frame %llu HMD view %d binds render target %p (%ux%u, format %d) in its overlay "
        "pass",
        static_cast<unsigned long long>(g_frame), v, static_cast<void*>(res), td.Width, td.Height,
        static_cast<int>(td.Format));
  }
  if (d.res) d.res->Release();
  d.res = res;  // the reference GetResource took
  d.vp = D3D11_VIEWPORT{};
  d.vpSet = false;
  d.frame = g_frame;
  g_dumpBindPending = true;
}
// fixation_depth.h's RSSetViewports hook: the first viewport after a bind of the open watched pass.
void DumpVpSet(const D3D11_VIEWPORT& vp) {
  const int v = g_dumpPassView;
  if (v < 0 || v > 3 || !g_dumpBindPending) return;
  g_dumpBindPending = false;
  DumpBindTarget& d = g_dumpBind[v];
  if (d.frame != g_frame) return;
  d.vp = vp;
  d.vpSet = true;
}
// fixation_depth.h, at CopyToHMDPass begin of HMD view `view` (render thread).
// A requested dump starts (render thread: view 0's first watched pass, or a CopyToHMDPass begin). False: none.
bool DumpStart() {
  {
    const int req = g_dumpReq.exchange(0);
    if (req <= 0) return false;
    std::wstring base;
    {
      std::lock_guard<std::mutex> lock(g_dumpDirMutex);
      base = g_dumpBase;
    }
    if (base.empty()) return false;
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t sub[64];
    swprintf_s(sub, L"%04u%02u%02u_%02u%02u%02u\\", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CreateDirectoryW(base.c_str(), nullptr);
    g_dumpDir = base + sub;
    g_dumpFramesLeft = std::clamp(req, 1, 600);
    g_dumpActive = true;
    g_dumpActiveFlag = true;
    g_dumpFramesLeftFlag = g_dumpFramesLeft;
    g_dumpSession = g_frame;
    g_dumpViews = g_cfgDumpViews.load() & 0x1F;
    if (!g_dumpViews) g_dumpViews = 0x0C;
    g_dumpBindLogs = 0;
    {
      std::lock_guard<std::mutex> lock(g_dumpQMutex);  // DumpWorkerStop may run on another thread
      if (!DumpWorkerRunning()) {
        delete g_dumpWorker;
        g_dumpWorker = new std::thread([] { qvexit::RunVoid(&DumpWorker); });
      }
    }
    char vs[16] = {};
    int n = 0;
    for (int v = 0; v < 5; ++v)
      if (DumpWants(v)) vs[n++] = v == 4 ? 'm' : static_cast<char>('0' + v);
    Log("cockpit ipd: frame dump of %d frames (views %s, m = desktop mirror as view 4) to %ls", g_dumpFramesLeft, vs,
        g_dumpDir.c_str());
  }
  return true;
}
void DumpAtHmd(int view) {
  if (!g_dumpActive && !DumpStart()) return;
  DumpPoll(false);
  if (g_dumpFramesLeft <= 0 || view < 0 || view > 3) return;
  State& s = g_s;
  if (!s.ctx || !s.dev) return;
  if (DumpWants(4) && view == 3) {  // the mirror: bound at the focus views' CopyToHMDPass begin, captured now
    ID3D11RenderTargetView* rtv = nullptr;
    s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv) {
      ID3D11Resource* r = nullptr;
      rtv->GetResource(&r);
      rtv->Release();
      DumpCapture(r, D3D11_VIEWPORT{}, 4, kDumpSrcMirror, 0);  // the whole target
      if (r) r->Release();
    }
  }
  if (!DumpWants(view)) return;
  // The view's own image: the target its OverlayLDRPass / GUIPass bound this frame. Never the target bound now
  // (DCS's default frame buffer: the desktop mirror, the same for every view).
  const DumpBindTarget& db = g_dumpBind[view];
  if (db.res && db.frame == g_frame) {
    DumpCapture(db.res, db.vpSet ? db.vp : D3D11_VIEWPORT{}, view, kDumpSrcBind, db.binds);
  } else {
    g_dumpNoTarget++;
    static int logged = 0;
    if (logged < 4) {
      ++logged;
      Log("cockpit ipd: frame dump: frame %llu HMD view %d: no render target of its overlay pass seen (not armed, or "
          "no OverlayLDRPass / GUIPass); not written",
          static_cast<unsigned long long>(g_frame), view);
    }
  }
}
// One capture of `res` (the viewport box of it) as view `view` (4: the mirror, with view 0's CSV fields).
void DumpCapture(ID3D11Resource* res, const D3D11_VIEWPORT& vp, int view, int src, int binds) {
  State& s = g_s;
  ID3D11Texture2D* tex = nullptr;
  if (res) res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
  if (!tex) {
    g_dumpSkipped++;
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  tex->GetDesc(&td);
  uint8_t probe[3];
  const uint8_t zero8[8] = {};
  if (td.SampleDesc.Count != 1 || !TexelBgr(td.Format, zero8, probe)) {
    static bool logged = false;
    if (!logged) Log("cockpit ipd: frame dump: target format %d / %u samples not supported", static_cast<int>(td.Format),
                     td.SampleDesc.Count);
    logged = true;
    tex->Release();
    g_dumpSkipped++;
    return;
  }
  D3D11_BOX box{0, 0, 0, td.Width, td.Height, 1};
  if (vp.Width >= 16 && vp.Height >= 16) {
    box.left = static_cast<UINT>(std::clamp(vp.TopLeftX, 0.0f, static_cast<float>(td.Width)));
    box.top = static_cast<UINT>(std::clamp(vp.TopLeftY, 0.0f, static_cast<float>(td.Height)));
    box.right = static_cast<UINT>(std::clamp(vp.TopLeftX + vp.Width, 0.0f, static_cast<float>(td.Width)));
    box.bottom = static_cast<UINT>(std::clamp(vp.TopLeftY + vp.Height, 0.0f, static_cast<float>(td.Height)));
    if (box.right <= box.left + 8 || box.bottom <= box.top + 8) box = D3D11_BOX{0, 0, 0, td.Width, td.Height, 1};
  }
  const UINT w = box.right - box.left, h = box.bottom - box.top;
  DumpSlot* slot = nullptr;
  for (DumpSlot& d : g_dumpRing)
    if (!d.busy) {
      slot = &d;
      break;
    }
  if (!slot) {
    DumpPoll(true);  // all slots in flight: wait for the oldest (dev only, while dumping)
    for (DumpSlot& d : g_dumpRing)
      if (!d.busy) {
        slot = &d;
        break;
      }
  }
  if (!slot) {
    tex->Release();
    g_dumpSkipped++;
    return;
  }
  if (!slot->st || slot->w != w || slot->h != h || slot->fmt != td.Format) {
    if (slot->st) slot->st->Release();
    slot->st = nullptr;
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = w;
    sd.Height = h;
    sd.MipLevels = sd.ArraySize = 1;
    sd.Format = td.Format;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(s.dev->CreateTexture2D(&sd, nullptr, &slot->st)) || !slot->st) {
      slot->st = nullptr;
      tex->Release();
      g_dumpSkipped++;
      return;
    }
    slot->w = w, slot->h = h, slot->fmt = td.Format;
  }
  s.ctx->CopySubresourceRegion(slot->st, 0, 0, 0, 0, tex, 0, &box);
  tex->Release();
  // Another view of this frame copied from the same texture box (identity: the resource and the box).
  int dupOf = -1;
  for (int o = 0; o < 5 && dupOf < 0; ++o) {
    const DumpIdent& id = g_dumpIdent[o];
    if (o != view && id.frame == g_frame && id.res == res && !memcmp(&id.box, &box, sizeof(box))) dupOf = o;
  }
  if (dupOf >= 0 && view < 4 && dupOf < 4) g_dumpDup++;
  g_dumpIdent[view] = DumpIdent{res, box, g_frame};
  slot->busy = true;
  slot->copiedAt = g_frame;
  DumpMeta& m = slot->meta;
  m = DumpMeta{};
  const Frame& f = g_f;
  const ViewFrame& vf = f.v[view < 4 ? view : 0];
  m.frame = g_frame;
  m.view = view;
  m.hMm = (vf.dwReady && !f.off ? vf.h : 0.0) * 1e3;
  m.dwMm = Norm3(vf.dw) * 1e3;
  m.path = f.path;
  m.carried = f.lo.carried;
  m.off = f.off;
  m.patched = vf.patched && !vf.tailOff;
  m.tail = vf.tailOff || (vf.patched && !NonZero(vf.dw));
  m.lit = vf.lit;
  m.fwdN = vf.fwdN, m.ovlN = vf.ovlN, m.mvpN = vf.mvpN, m.mvpRejN = vf.mvpRejN, m.ovlLostN = vf.ovlLostN;
  m.ovlDraws = vf.ovlDraws, m.ovlDrawsUnseen = vf.ovlDrawsUnseen, m.ovlMaps = vf.ovlMaps;
  m.src = src, m.binds = binds, m.dupOf = dupOf;
  m.texW = td.Width, m.texH = td.Height, m.boxX = box.left, m.boxY = box.top;
  if (view < 4 && vf.fovOk && vf.fov[1] > vf.fov[0] && vf.fov[2] > vf.fov[3]) {
    m.fxPx = w / (vf.fov[1] - vf.fov[0]);
    m.fyPx = h / (vf.fov[2] - vf.fov[3]);
  }
  if (view < 4) m.dwRightMm = (vf.dw[0] * vf.R[0][0] + vf.dw[1] * vf.R[0][1] + vf.dw[2] * vf.R[0][2]) * 1e3;
  if (view < 4) m.helmetN = vf.helmetN;
  if (view < 4 && vf.fovOk && vf.haveOrig) {
    m.camOk = true;
    memcpy(m.fov, vf.fov, sizeof(m.fov));
    memcpy(m.R, vf.R, sizeof(m.R));
  }
  m.cpuWhy = vf.cpuWhy, m.cpuReplays = vf.cpuReplays, m.cpuMoved = vf.cpuMoved, m.cpuRecs = vf.cpuRecs;
  m.cpuRecT = vf.cpuRecT, m.cpuRecB = vf.cpuRecB, m.cpuFails = vf.cpuFails, m.cpuKeyFails = vf.cpuKeyFails;
  m.keysT = ocpu::g_learn.keysT, m.keysB = ocpu::g_learn.keysB;
  m.inert = g_ovlInert.load(std::memory_order_relaxed);
  if (view < 4) {
    strncpy_s(m.passes, g_dumpPasses[view], _TRUNCATE);
    for (char* q = m.passes; *q; ++q)
      if (*q == ',') *q = ';';
    g_dumpPasses[view][0] = 0;  // the next frame's list
  }
  m.w = w, m.h = h, m.fmt = td.Format;
}
// At the frame end (render thread): one frame of the dump done; when all are, the ring is drained.
void DumpEndFrame() {
  if (!g_dumpActive) return;
  if (g_dumpFramesLeft > 0) --g_dumpFramesLeft;
  g_dumpFramesLeftFlag = g_dumpFramesLeft;
  DumpPoll(false);
  if (g_dumpFramesLeft > 0) return;
  bool any = false;
  for (const DumpSlot& d : g_dumpRing) any = any || d.busy;
  if (any && g_frame - g_dumpSession < 100000) return;  // drained over the next frames
  g_dumpActive = false;
  g_dumpActiveFlag = false;
  ReleaseDumpRing();
  Log("cockpit ipd: frame dump done (%llu images written so far, %llu dropped, %llu skipped, %llu view-frames "
      "without a target of their own, %llu copied from another view's texture box, %llu black)",
      static_cast<unsigned long long>(g_dumpWritten.load()), static_cast<unsigned long long>(g_dumpDropped.load()),
      static_cast<unsigned long long>(g_dumpSkipped.load()), static_cast<unsigned long long>(g_dumpNoTarget.load()),
      static_cast<unsigned long long>(g_dumpDup.load()), static_cast<unsigned long long>(g_dumpBlack.load()));
}
