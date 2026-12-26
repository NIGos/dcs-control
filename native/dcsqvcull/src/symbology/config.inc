// Config thread: Quad Views' settings, the focus layout, statistics text
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Config thread (cockpit_mask.h Tick, once per second): Quad Views' settings and the pupil shift layer's block
// ---------------------------------------------------------------------------
struct FileStamp {
  std::wstring path;
  FILETIME t{};
  uint64_t size = 0;
  bool exists = false;
};
FileStamp g_qvFiles[2];
ULONGLONG g_qvLastCheck = 0;

inline FileStamp StampOf(const std::wstring& p) {
  FileStamp s;
  s.path = p;
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if (!p.empty() && GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) &&
      !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
    s.exists = true;
    s.t = a.ftLastWriteTime;
    s.size = (static_cast<uint64_t>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
  }
  return s;
}
inline bool SameStamp(const FileStamp& a, const FileStamp& b) {
  return a.path == b.path && a.exists == b.exists && a.size == b.size && a.t.dwLowDateTime == b.t.dwLowDateTime &&
         a.t.dwHighDateTime == b.t.dwHighDateTime;
}
inline std::string ReadSmallFile(const std::wstring& p) {
  std::string s;
  FILE* f = nullptr;
  if (_wfopen_s(&f, p.c_str(), L"rb") != 0 || !f) return s;
  char b[4096];
  size_t n;
  while ((n = fread(b, 1, sizeof(b), f)) > 0 && s.size() < (1u << 20)) s.append(b, n);
  fclose(f);
  return s;
}
// Quad Views' two configuration files, in its order: the layer's own folder, then %DCSVR_QUAD_SETTINGS% (or
// %LocalAppData%\Quad-Views-Foveated\settings.cfg without it). profile: the environment variable named the second.
inline void QvPaths(std::wstring out[2], bool* profile) {
  out[0].clear(), out[1].clear();
  *profile = false;
  if (HMODULE m = GetModuleHandleW(L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll")) {
    wchar_t p[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(m, p, MAX_PATH);
    if (n && n < MAX_PATH) {
      std::wstring d(p);
      const size_t sl = d.find_last_of(L"\\/");
      if (sl != std::wstring::npos) out[0] = d.substr(0, sl + 1) + L"settings.cfg";
    }
  }
  wchar_t e[32768];
  const DWORD n = GetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", e, 32768);
  if (n > 0 && n < 32768) {
    out[1] = e;
    *profile = true;
  } else {
    const DWORD k = GetEnvironmentVariableW(L"LOCALAPPDATA", e, 32768);
    if (k > 0 && k < 32768) out[1] = std::wstring(e) + L"\\Quad-Views-Foveated\\settings.cfg";
  }
}
inline std::string ExeName() {
  wchar_t p[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
  std::wstring w(p, n);
  const size_t sl = w.find_last_of(L"\\/");
  if (sl != std::wstring::npos) w = w.substr(sl + 1);
  std::string s;
  for (wchar_t c : w) s += static_cast<char>(c < 128 ? c : '?');
  return s;
}
// force: re-read whatever the files' stamps say (the install).
void TickQv(bool force) {
  const ULONGLONG now = GetTickCount64();
  if (!force && now - g_qvLastCheck < 1000) return;
  g_qvLastCheck = now;
  std::wstring p[2];
  bool profile = false;
  QvPaths(p, &profile);
  FileStamp st[2] = {StampOf(p[0]), StampOf(p[1])};
  if (!force && SameStamp(st[0], g_qvFiles[0]) && SameStamp(st[1], g_qvFiles[1])) return;
  g_qvFiles[0] = st[0], g_qvFiles[1] = st[1];
  QvVals v;
  const std::string exe = ExeName();
  std::string app = exe;  // DCS's XrApplicationInfo name is not visible here: [app:x] matches the executable's name
  const size_t dot = app.rfind('.');
  if (dot != std::string::npos) app = app.substr(0, dot);
  for (int i = 0; i < 2; ++i)
    if (st[i].exists) QvParseText(ReadSmallFile(p[i]), app, exe, v);
  const csy::QvSettings s = QvSettingsOf(v, profile && st[1].exists);
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(g_qvMu);
    const uint32_t gen = g_qvGen.load();
    csy::QvSettings ns = s;
    ns.settingsGen = gen;
    changed = memcmp(&ns, &g_qv, sizeof(ns)) != 0;
    if (changed) {
      ns.settingsGen = gen + 1;
      g_qv = ns;
      g_qvGen = gen + 1;
    }
  }
  g_qvOk = st[0].exists || st[1].exists;
  if (changed)
    Log("symbology: Quad Views settings: sharpen_focus_view %.2f, dcsvr_periphery_sharpen %.2f, "
        "smoothen_focus_view_edges %.2f, focus_view_shape %.1f, flags 0x%x (files: layer %s, %s %s)",
        s.sharpenFocusView, s.peripherySharpen, s.smoothenFocusViewEdges, s.focusViewShape, s.flags,
        st[0].exists ? "read" : "absent", profile ? "profile" : "LocalAppData", st[1].exists ? "read" : "absent");
}
void TickPupil() {
  if (g_pupil.load()) return;
  static ULONGLONG last = 0;
  const ULONGLONG now = GetTickCount64();
  if (now - last < 1000) return;
  last = now;
  if (g_pupilName.empty()) g_pupilName = std::wstring(dcsvr_pupil_fov::block_name) + perc_sfx::SuffixW();
  HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, g_pupilName.c_str());
  if (!m) return;
  void* v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof(dcsvr_pupil_fov::Block));
  if (!v) {
    CloseHandle(m);
    return;
  }
  g_pupilMap = m;
  g_pupil.store(static_cast<const dcsvr_pupil_fov::Block*>(v), std::memory_order_release);
  Log("symbology: %ls mapped (the pupil shift layer's original FOVs for the focus layout)", g_pupilName.c_str());
}
// R97: the record render point's state, logged once it is known (R96 §2.1: the install line said "NOT hooked" because
// ovl_cpu.h's install ran after it in the same millisecond). Hooked: logged at the first config tick that sees it;
// not hooked: logged once after kRpGraceMs (the dual camera's install has had its chance), and again on any change.
constexpr ULONGLONG kRpGraceMs = 10000;
std::atomic<int> g_rpLogged{-1};  // -1 nothing logged since the install, 0 / 1 the state logged
ULONGLONG g_rpSince = 0;
void NoteInstall() {
  g_rpLogged = -1;
  g_rpSince = GetTickCount64();
  g_fault = false;  // R115: a latched fault lasts until the next install
  g_faultLogged = false;
}
void TickRenderPoint() {
  if (g_fault.load() && !g_faultLogged) {  // R115
    g_faultLogged = true;
    Log("symbology: a fault in the record render point (%llu so far): the export is off until its next install (R115)",
        static_cast<unsigned long long>(ckipd::ocpu::g_symFaults.load()));
  }
  const int now = RenderPoint() ? 1 : 0;
  const int last = g_rpLogged.load();
  if (now == last) return;
  if (!now && last < 0 && GetTickCount64() - g_rpSince < kRpGraceMs) return;
  g_rpLogged = now;
  if (now)
    Log("symbology: record render point hooked (ovl_cpu.h: the dual camera's cpu overlay path, or its own install "
        "without the dual camera): E per view");
  else
    Log("symbology: record render point NOT hooked (DCS build not verified, or the cpu overlay path off)%s: no E",
        last == 1 ? " any more" : "");
}

// R97: the export's VRAM in MB (decimal), for its creation line.
struct Vram {
  double e = 0, cls = 0, shared = 0, pre = 0, acc = 0, sig = 0, priv = 0, stats = 0, total = 0;
  uint32_t snap = 0;
};
// sigW / sigH: the scan signature texture in tiles (f7: made at the first scan, sized to the views; 0 before).
inline Vram VramOf(uint32_t atlasW, uint32_t atlasH, uint32_t capP, uint32_t capF, uint32_t sigW = 512,
                   uint32_t sigH = 512) {
  Vram v;
  const double MB = 1e6;
  v.e = double(atlasW) * atlasH * 8 / MB;
  v.cls = double(atlasW) * atlasH / MB;
  v.shared = csy::slot_count * (v.e + v.cls);
  v.snap = std::max(capP, capF);
  v.pre = double(v.snap) * v.snap * 8 / MB;
  v.acc = double(v.snap) * v.snap * 16 / MB;
  v.sig = double(sigW) * sigH * 4 / MB;
  v.priv = v.pre + v.acc + v.sig;
  v.stats = double(kViews) * kStatU * 4 * (1 + kRing) / MB + double(kViews) * (kCbBytes + 64) / MB;
  v.total = v.shared + v.priv + v.stats;
  return v;
}

// The uninstall (config thread, after the render thread left the module): the pupil block unmapped.
void ClosePupil() {
  if (const dcsvr_pupil_fov::Block* b = g_pupil.exchange(nullptr)) UnmapViewOfFile(b);
  if (g_pupilMap) CloseHandle(g_pupilMap);
  g_pupilMap = nullptr;
  g_pupilName.clear();
}

// The views' last cut-window centres (g_ctrX / g_ctrY / g_ctrSrc): "0 periphery head (512, 400), ..., 2 focus gaze
// (900, 800)"; with quad views (a view 2 or 3 seen) views 0 / 1 are the periphery and 2 / 3 the focus, else "eye".
std::string CentresText() {
  static const char* const kSrc[] = {"", "head", "gaze", "view axis"};
  bool quad = false;
  for (int v = 2; v < kViews; ++v) quad = quad || g_ctrSrc[v].load(std::memory_order_relaxed) > 0;
  std::string t;
  for (int v = 0; v < kViews; ++v) {
    const int s = g_ctrSrc[v].load(std::memory_order_relaxed);
    if (s <= 0 || s > 3) continue;
    char one[80];
    sprintf_s(one, "%s%d %s %s (%d, %d)", t.empty() ? "" : ", ", v, !quad ? "eye" : v >= 2 ? "focus" : "periphery", kSrc[s],
              g_ctrX[v].load(std::memory_order_relaxed), g_ctrY[v].load(std::memory_order_relaxed));
    t += one;
  }
  return t.empty() ? std::string("none yet") : t;
}
// The helmet symbols and crew menus DCS drew after the tone map (George's and Petrovich's VR menus are HELMET indicators
// too): taken by view, seen but not taken by reason. Empty while the aircraft drew none. Not a measure of what the image
// kept: a view without a known place reports its runs on scan frames only (LateBegin), also when it shows nothing of them,
// and a window cut to the capacity counts as taken (g_helClipViews).
std::string LateText() {
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load(std::memory_order_relaxed)); };
  unsigned long long refused = u(g_lateBad);
  for (const auto& n : g_lateLeft) refused += u(n);
  if (!refused && !u(g_lateRuns)) return {};
  char b[960];
  sprintf_s(b,
            "helmet symbols and crew menus after the tone map: frames taken by view: left eye %llu, right eye %llu, "
            "left eye's focus %llu, right eye's focus %llu; runs taken %llu, seen but not taken %llu (no place known in the view, or "
            "nothing shown there, counted on scan frames only %llu; a tinted glass looked for %llu; larger than the window %llu; "
            "the HUD kept instead %llu; no memory %llu; another target %llu)",
            u(g_lateOf[0]), u(g_lateOf[1]), u(g_lateOf[2]), u(g_lateOf[3]), u(g_lateRuns), refused, u(g_lateLeft[kLeftNew]),
            u(g_lateLeft[kLeftSearch]), u(g_lateLeft[kLeftLarge]), u(g_lateLeft[kLeftHud]), u(g_lateLeft[kLeftMemory]),
            u(g_lateBad));
  return b;
}
// extra (R97): the cost breakdown and the alpha votes (a second log line: the first stays R96's format).
std::string StatsText(std::string* extra = nullptr) {
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  double g[kGCats] = {}, c[kCCats] = {}, gMax, cMax;
  unsigned long long gN, cN;
  {
    std::lock_guard<std::mutex> lock(g_statMu);
    for (int k = 0; k < kGCats; ++k) g[k] = g_gpuN ? g_gpuCat[k] / double(g_gpuN) : 0.0, g_gpuCat[k] = 0;
    for (int k = 0; k < kCCats; ++k) c[k] = g_cpuN ? g_cpuCat[k] / double(g_cpuN) : 0.0, g_cpuCat[k] = 0;
    gMax = g_gpuUsMax, cMax = g_cpuUsMax;
    gN = g_gpuN, cN = g_cpuN;
    g_gpuUsMax = g_cpuUsMax = 0;
    g_gpuN = g_cpuN = 0;
  }
  const double gOps = g[kGCopy] + g[kGAcc] + g[kGScan] + g[kGFinal];
  double cTot = 0;
  for (double x : c) cTot += x;
  char b[1100], x[2200];
  sprintf_s(b,
            "symbology: %llu commits, views present %llu (window %llu, overflow %llu), alpha valid %llu / not %llu; "
            "type runs %llu, scans %llu, learnt rectangle %llu / helmet %llu, edge hits %llu, read-backs %llu; not "
            "evaluated: no tone map %llu, HDR touched before the tone map %llu, another tone-map source %llu, pre-DLSS "
            "HUD %llu; no render point %llu, no target %llu (learnt %llu); pose located %llu / last commit %llu; "
            "pupil FOVs %llu; focus layout repeated %llu; coverage alpha %s; resets %llu; ring full %llu; cost GPU %.1f "
            "us/frame avg / %.1f max (%llu timed; copies and dispatches; the tone-map draws with the second evaluation "
            "below), render thread %.1f us/frame avg / %.1f max (%llu frames)",
            u(g_commits), u(g_viewsPresent), u(g_viewsWin), u(g_overflows), u(g_alphaValid), u(g_alphaInvalid), u(g_runs),
            u(g_scans), u(g_learnCol), u(g_learnHel), u(g_edges), u(g_readbacks), u(g_noTone), u(g_touched),
            u(g_preSame), u(g_preDlss), u(g_noRenderPoint), u(g_noTarget), u(g_tgtLearns), u(g_predicted),
            u(g_predictFallback), u(g_pupilFrames), u(g_focusRepeats), g_alphaHold.on ? "valid" : "not valid",
            u(g_resets), u(g_ringFull), gOps, gMax, gN, cTot, cMax, cN);
  sprintf_s(x,
            "symbology cost (R97): GPU by kind (timed frames) copies %.1f, accumulation %.1f, scans %.1f, finalize %.1f, "
            "tone-map draws with the second evaluation %.1f (whole draws; they replace DCS's own draw), export + draws "
            "%.1f us/frame; render thread by stage windows %.1f, records %.1f, tone %.1f, commit %.1f, frame end %.1f "
            "us/frame; constant writes %llu; HUD-only view-frames %llu; coverage alpha votes valid / neutral / invalid "
            "%llu / %llu / %llu, flips %u%s; recent-field view-frames %llu (R101); read-backs from before a reset %llu, "
            "views without a submitted pose %llu, record render point faults %llu%s (R115); helmet windows cut to the "
            "capacity %llu view-frames, helmet kept over the HUD %llu view-frames, %s (#64); helmet drawn after the tone "
            "map: runs %llu (%llu with records after), view-frames %llu, target not taken %llu; views published empty beside their "
            "other eye's %llu; scene overlays (#79): searches %llu, found %llu, runs left in the image %llu, over symbols %llu, taken back %llu; cut-window centre by view (REVIEW_R3 #1) %s; "
            "focus views drawn with a FOV DCS did not locate %llu; helmet symbols that stand still: %d in the last of %llu "
            "frames, runs of them %llu",
            g[kGCopy], g[kGAcc], g[kGScan], g[kGFinal], g[kGTone], gOps + g[kGTone], c[kCWin], c[kCRec], c[kCTone],
            c[kCCommit], c[kCEnd], u(g_cbWrites), u(g_hudOnlyViews), u(g_alphaVotes[2]), u(g_alphaVotes[1]),
            u(g_alphaVotes[0]), g_alphaHold.flips, g_alphaHold.latched ? ", latched off for this generation" : "",
            u(g_recentViews), u(g_staleReadbacks), u(g_noPoseViews), u(ckipd::ocpu::g_symFaults),
            g_fault.load() ? ", latched off until the next install" : "", u(g_helClipViews), u(g_helFirstViews),
            g_symHelmetOnly.load() ? "helmet symbols only" : "HUD and helmet symbols", u(g_lateRuns), u(g_lateAfter), u(g_lateViews),
            u(g_lateBad), u(g_viewsEmpty), u(g_veilSearches), u(g_veilFound), u(g_veilRuns), u(g_veilDims), u(g_veilWrong), CentresText().c_str(),
            u(g_fovMoved), g_fixedNow.load(), u(g_fixedFrames), u(g_fixedRuns));
  if (extra) *extra = x;
  return b;
}
