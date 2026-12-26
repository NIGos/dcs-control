// D3D resources and the shared blocks: atlases, the builder thread, the sets handed to readers
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// D3D resources, the shared block (render thread; install / uninstall on the config thread)
// ---------------------------------------------------------------------------

struct Res {
  ID3D11Device* dev = nullptr;  // referenced
  ID3D11DeviceContext4* ctx4 = nullptr;
  ID3D11ComputeShader* cs[8] = {};  // R69: 4-7 the depth variants
  ID3D11Buffer* params = nullptr;
  ID3D11Texture2D* tex[kSlots] = {};
  ID3D11UnorderedAccessView* uav[kSlots] = {};
  HANDLE texH[kSlots] = {};
  // R69: the depth companion's R16G16_FLOAT atlas (made with the mask's when the depth export is configured).
  ID3D11Texture2D* dtex[kSlots] = {};
  ID3D11UnorderedAccessView* duav[kSlots] = {};
  HANDLE dtexH[kSlots] = {};
  bool haveDepth = false;
  // R70: the motion companion: its copy shaders, the MV atlas (R16G16_FLOAT) and the class atlas (R8_UINT), periphery
  // views 0 / 1 left to right at render resolution.
  ID3D11ComputeShader* mcs[4] = {};
  ID3D11Texture2D* mtex[kSlots] = {};
  ID3D11UnorderedAccessView* muav[kSlots] = {};
  HANDLE mtexH[kSlots] = {};
  ID3D11Texture2D* ctex[kSlots] = {};
  ID3D11UnorderedAccessView* cuav[kSlots] = {};
  HANDLE ctexH[kSlots] = {};
  bool haveMotion = false, haveClass = false;
  uint32_t mx[4] = {}, my[4] = {}, mw[4] = {}, mh[4] = {}, mW = 0, mH = 0;  // revision 4: views 2 / 3 with haveFocus
  // Revision 4 (15. at the top): the focus views' rects in the motion atlases, the depth plane (R16_FLOAT, its size).
  ID3D11Texture2D* ptex[kSlots] = {};
  ID3D11UnorderedAccessView* puav[kSlots] = {};
  HANDLE ptexH[kSlots] = {};
  bool haveFocus = false, havePlane = false;
  // R95: the symbology companion (symbology.h): the emission atlases (RGBA16F) and class atlases (R8_UINT), shared
  // (NT handles); private: the run-start copy of a window (RGBA16F), the accumulator (RGBA32F), the scan signatures.
  ID3D11Texture2D* stex[kSlots] = {};
  ID3D11UnorderedAccessView* suav[kSlots] = {};
  HANDLE stexH[kSlots] = {};
  ID3D11Texture2D* sctex[kSlots] = {};
  ID3D11UnorderedAccessView* scuav[kSlots] = {};
  HANDLE sctexH[kSlots] = {};
  ID3D11Texture2D* sPre = nullptr;
  ID3D11ShaderResourceView* sPreSrv = nullptr;
  ID3D11Texture2D* sAcc = nullptr;
  ID3D11ShaderResourceView* sAccSrv = nullptr;
  ID3D11UnorderedAccessView* sAccUav = nullptr;
  ID3D11Texture2D* sSig = nullptr;
  ID3D11UnorderedAccessView* sSigUav = nullptr;
  bool haveSym = false;
  sym::Wide wide{};
  uint32_t sCap[2] = {}, sW = 0, sH = 0;  // the capacities (periphery, focus) and the atlas size of this set
  // DCS's MV targets as SRVs (keyed by the resource; references held).
  struct MvSrv {
    ID3D11Resource* res = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    UINT w = 0, h = 0;
    bool rgba = false;
    uint64_t used = 0;
  } mvSrv[4];
  ID3D11Fence* fence = nullptr;
  HANDLE fenceH = nullptr;
  ID3D11Fence* rel = nullptr;  // the reader's release fence (we create it; the reader signals it)
  HANDLE relH = nullptr;
  uint64_t luid = 0;
  Layout layout;
  bool haveLayout = false, baseOk = false, baseFailed = false;
  // GPU timing: per frame of a 4-frame ring, a disjoint query and a timestamp pair per view.
  ID3D11Query* dj[kTsFrames] = {};
  ID3D11Query* ts[kTsFrames][4][2] = {};
  bool tsUsed[kTsFrames][4] = {};
  bool tsPending[kTsFrames] = {};
};
Res g_r;

// R85: the shared set (g_r's textures, fences, NT handles) is held across an export uninstall: its last record went
// out inactive with this generation and these handles; the next Relayout of the same layout republishes it (config
// thread at the uninstall / install, render thread in between: the install boundary orders them).
bool g_held = false;
std::atomic<uint64_t> g_holds{0}, g_republished{0}, g_heldReleases{0};
// R88: the set is held by the flight gate (no flight frame, a new layout; 12. at the top), not by an uninstall.
bool g_heldForMap = false;  // as g_held
std::atomic<uint64_t> g_mapHolds{0}, g_mapResumes{0}, g_mapRelayouts{0}, g_mapHeldFrames{0}, g_mapWaitFrames{0},
    g_mapTimeouts{0};
std::atomic<bool> g_flightGate{true};              // tests: false = before R88 (a layout change relays at once)
std::atomic<uint32_t> g_mapHoldMaxMs{15u * 60000u};  // a hold longer than this takes the layout (a dead signal)
uint64_t g_quadSeen = 0;      // render thread: g_quadFrame (main.cpp) at the previous commit
uint32_t g_flightBits = 0;    // render thread: bit 0 = a quad frame was culled for this commit, bit 1 the one before
ULONGLONG g_gateClosedMs = 0;  // render thread: since when FlightGateOpen has said no (0: open)
bool g_gateTimedOut = false;   // render thread: this closed stretch passed g_mapHoldMaxMs (the backstop)
// R91: where EnsureBase made the base objects (Install on the config thread, or a capture on the render thread).
std::atomic<uint64_t> g_baseAtInstall{0}, g_baseAtCapture{0};
bool g_baseFromInstall = false;  // config thread, around Install's EnsureBase
uint64_t g_flightNoted = ~0ull;  // render thread: the engine frame (g_s.frame) last sampled
// Once per engine frame, at its first commit (render thread): its xrEndFrame's, or, without the hook or when that one
// did not come, the late one at the next frame's first pass (OnEndFrame commits every frame while a reader is there,
// so a frame can see two commits: only the first samples). DCS culls a frame's world before its passes (R39), so the
// quad frames counted since the previous sample are this frame's.
void NoteFlightFrame() {
  if (g_s.frame == g_flightNoted) return;
  g_flightNoted = g_s.frame;
  const uint64_t q = g_quadFrame.load(std::memory_order_relaxed);
  g_flightBits = (g_flightBits << 1) | (q != g_quadSeen ? 1u : 0u);
  g_quadSeen = q;
  if ((g_flightBits & 3u) == 3u) {
    g_gateClosedMs = 0;
    g_gateTimedOut = false;
  }
}
// A layout change may be made now: a flight frame (this commit and the one before culled a Quad Views world frame),
// or no signal (gate off, no quad frame culled yet in this payload), or a hold past g_mapHoldMaxMs.
bool FlightGateOpen() {
  if (!g_flightGate.load(std::memory_order_relaxed) || g_quadFrame.load(std::memory_order_relaxed) == 0) return true;
  if ((g_flightBits & 3u) == 3u) return true;
  const ULONGLONG now = GetTickCount64();
  if (!g_gateClosedMs) g_gateClosedMs = now;
  if (now - g_gateClosedMs <= g_mapHoldMaxMs.load(std::memory_order_relaxed)) return false;
  if (!g_gateTimedOut) {
    g_gateTimedOut = true;
    if (g_mapTimeouts++ == 0)
      Log("cockpit mask: no flight frame (no Quad Views world culling) for %u s with another layout: the layout is "
          "taken as it is until the next flight frames (R88 backstop; logged once)", g_mapHoldMaxMs.load() / 1000u);
  }
  return true;
}

// NT handles of older generations, closed kHandleGraceMs after they were replaced (config thread).
std::mutex g_graveMutex;
std::vector<std::pair<HANDLE, ULONGLONG>> g_grave;
void Bury(HANDLE h) {
  if (!h) return;
  std::lock_guard<std::mutex> lock(g_graveMutex);
  g_grave.emplace_back(h, GetTickCount64() + kHandleGraceMs);
}
void CloseBuried(bool all) {
  std::lock_guard<std::mutex> lock(g_graveMutex);
  const ULONGLONG now = GetTickCount64();
  for (size_t i = 0; i < g_grave.size();) {
    if (all || now >= g_grave[i].second) {
      CloseHandle(g_grave[i].first);
      g_grave[i] = g_grave.back();
      g_grave.pop_back();
    } else {
      ++i;
    }
  }
}

// Audit 2026-12-12 F10: calls inside H_EndFrame, which commits into the blocks below (declared here for UnmapBlock).
std::atomic<int> g_xeBusy{0};
// Unmaps a block view once no H_EndFrame call is inside (UninstallXr waits only 200 ms; fixation depth's Uninstall asks XrInside). A call
// still inside after 2 s: the view stays mapped for the session (logged), as the frame contract's CloseBlock does,
// instead of a write into an unmapped view that latched the export off.
void UnmapBlock(void* v, const char* what) {
  for (int i = 0; i < 2000 && g_xeBusy.load(std::memory_order_acquire) != 0; ++i) Sleep(1);
  if (g_xeBusy.load(std::memory_order_acquire) != 0) {
    Log("cockpit mask: an xrEndFrame commit did not finish in 2 s; the %s block stays mapped for the session", what);
    return;
  }
  UnmapViewOfFile(v);
}
// The block (mapped at install; the render thread is its only writer while installed).
HANDLE g_map = nullptr;
std::atomic<cm::Header*> g_view{nullptr};
cm::Header g_hdr{};  // the writer's copy (render thread; config thread at install / uninstall)
uint32_t g_gen = 0;
uint64_t g_seq = 0;  // the last maskSeq committed
// R86: the first generation of this payload is random (a reader cannot mistake it for a previous payload's); every
// later one is +1 (never 0). Before R86 a release before the first Install (g_gen 0) published generation 1.
uint32_t SeedGen() { return (GetTickCount() ^ (GetCurrentProcessId() << 16)) | 1u; }
void BumpGen() {
  if (!g_gen)
    g_gen = SeedGen();
  else if (++g_gen == 0)
    g_gen = 1;
}
// R86 (tests): GetDeviceRemovedReason as seen by the held-set checks (a removed device cannot be made on WARP).
std::atomic<bool> g_testRemoved{false};
bool DevRemoved(ID3D11Device* d) { return g_testRemoved.load() || d->GetDeviceRemovedReason() != S_OK; }
bool g_cmInstalled = false;  // R86: Install ran (the export on) and its Uninstall has not

// final: the uninstall's last record (flags as they are: 0).
ULONGLONG g_hdrPubMs = 0;  // R76: GetTickCount64 of the last header write (render thread; the busy skip's refresh)
std::atomic<uint64_t> g_busyBeats{0};  // R76: header refreshes during release-fence busy skips
void PublishHeader(bool final = false) {
  cm::Header* v = g_view.load();
  if (!v) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  constexpr uint32_t hbFlags = cm::header_flags::reader_heartbeat | cm::header_flags::idle;
  if (!final)
    g_hdr.flags = (g_hdr.flags & ~hbFlags) | cm::header_flags::reader_heartbeat | (g_idle ? cm::header_flags::idle : 0u);
  g_hdr.magic = cm::block_magic;
  g_hdr.version = cm::block_version;
  g_hdr.structSize = sizeof(cm::Header);
  g_hdr.slotCount = cm::slot_count;
  g_hdr.format = cm::format_r8_unorm;
  g_hdr.ownerPid = GetCurrentProcessId();
  g_hdr.heartbeatQpc = q.QuadPart;
  g_hdr.qpcFrequency = f.QuadPart;
  cm::seqlock_write(v, g_hdr);
  g_hdrPubMs = GetTickCount64();  // R76
}

// existingOnly (R85 ReleaseHeld): only a block a reader still maps (none is created).
bool OpenBlock(bool existingOnly = false) {
  if (g_view.load()) return true;
  g_map = existingOnly ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, g_blockName.c_str())
                       : CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, g_blockName.c_str());
  if (!g_map) return false;
  void* v = MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(cm::Header));
  if (!v) {
    CloseHandle(g_map);
    g_map = nullptr;
    return false;
  }
  g_view = static_cast<cm::Header*>(v);
  return true;
}

// The block back to "inactive" (a last record) and unmapped. keep (R85, the set held): the record keeps its
// generation and handles, only active goes (no slot valid; maskSeq kept: the release fence still gates the slots).
void CloseBlock(bool keep = false) {
  if (cm::Header* v = g_view.load()) {
    if (keep) {
      g_hdr.flags &= ~cm::header_flags::active;
      for (cm::MaskSlot& s : g_hdr.slot) {
        const uint64_t k = s.maskSeq;
        s = cm::MaskSlot{};
        s.maskSeq = k;
      }
    } else {
      g_hdr.flags = 0;
      for (auto& h : g_hdr.textureHandle) h = 0;
      g_hdr.fenceHandle = g_hdr.releaseFenceHandle = 0;
      for (cm::MaskSlot& s : g_hdr.slot) s = cm::MaskSlot{};
    }
    PublishHeader(true);
    g_view = nullptr;
    UnmapBlock(v, "mask");
  }
  if (g_map) CloseHandle(g_map);
  g_map = nullptr;
}

// R69: the depth companion block (mapped at install when CockpitDepthExport=1; render thread writes it).
HANDLE g_dmap = nullptr;
std::atomic<cdp::Header*> g_dview{nullptr};
cdp::Header g_dhdr{};

// Idle (no header_flags::active-gated production) while this block's heartbeat or the mask's is not fresh.
void PublishDepthHeader(bool final = false) {
  cdp::Header* v = g_dview.load();
  if (!v) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  constexpr uint32_t hbFlags = cdp::header_flags::reader_heartbeat | cdp::header_flags::idle;
  if (!final)
    g_dhdr.flags = (g_dhdr.flags & ~hbFlags) | cdp::header_flags::reader_heartbeat |
                   ((g_idle || g_dIdle) ? cdp::header_flags::idle : 0u);
  if (!final)  // R74a: slotTime is filled while the xrLocateViews hook is in
    g_dhdr.flags = (g_dhdr.flags & ~cdp::header_flags::slot_time) |
                   (ctime::g_hooked.load(std::memory_order_relaxed) ? cdp::header_flags::slot_time : 0u);
  if (!final)  // revision 3 hint: the per-pixel depth is in the motion block's depth plane while it is published
    g_dhdr.flags = (g_dhdr.flags & ~cdp::header_flags::per_pixel_in_motion) |
                   ((g_dhdr.flags & cdp::header_flags::active) && g_r.havePlane && PlaneWanted()
                        ? cdp::header_flags::per_pixel_in_motion
                        : 0u);
  g_dhdr.magic = cdp::block_magic;
  g_dhdr.version = cdp::block_version;
  g_dhdr.structSize = sizeof(cdp::Header);
  g_dhdr.slotCount = cdp::slot_count;
  g_dhdr.format = cdp::format_r16g16_float;
  g_dhdr.ownerPid = GetCurrentProcessId();
  g_dhdr.revision = cdp::contract_revision;
  g_dhdr.heartbeatQpc = q.QuadPart;
  g_dhdr.qpcFrequency = f.QuadPart;
  cdp::seqlock_write(v, g_dhdr);
}

bool OpenDepthBlock(bool existingOnly = false) {
  if (g_dview.load()) return true;
  g_dmap = existingOnly ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, g_dBlockName.c_str())
                        : CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, g_dBlockName.c_str());
  if (!g_dmap) return false;
  void* v = MapViewOfFile(g_dmap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(cdp::Header));
  if (!v) {
    CloseHandle(g_dmap);
    g_dmap = nullptr;
    return false;
  }
  g_dview = static_cast<cdp::Header*>(v);
  return true;
}

// R70: the motion companion block (mapped at install when CockpitMotionExport=1; render thread writes it).
HANDLE g_mmap = nullptr;
std::atomic<cmv::Header*> g_mview{nullptr};
cmv::Header g_mhdr{};
void ClearMotionExt() {  // revision 4: the focus records and the depth plane's handles (no set describes them)
  for (auto& s : g_mhdr.focusView)
    for (cmv::MotionView& m : s) m = cmv::MotionView{};
  g_mhdr.depthFormat = 0;
  for (auto& h : g_mhdr.depthTextureHandle) h = 0;
}

void PublishMotionHeader(bool final = false) {
  cmv::Header* v = g_mview.load();
  if (!v) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  constexpr uint32_t hbFlags = cmv::header_flags::reader_heartbeat | cmv::header_flags::idle;
  if (!final)
    g_mhdr.flags = (g_mhdr.flags & ~hbFlags) | cmv::header_flags::reader_heartbeat |
                   ((g_idle || g_mIdle) ? cmv::header_flags::idle : 0u);
  if (!final)  // R74a
    g_mhdr.flags = (g_mhdr.flags & ~cmv::header_flags::slot_time) |
                   (ctime::g_hooked.load(std::memory_order_relaxed) ? cmv::header_flags::slot_time : 0u);
  if (!final) {  // revision 4: the focus records / the depth plane are written while the set has them and the key is on
    constexpr uint32_t ext = cmv::header_flags::focus_views | cmv::header_flags::depth_plane;
    const bool act = (g_mhdr.flags & cmv::header_flags::active) != 0;
    g_mhdr.flags = (g_mhdr.flags & ~ext) |
                   (act && g_r.haveFocus && FocusMotionWanted() ? cmv::header_flags::focus_views : 0u) |
                   (act && g_r.havePlane && PlaneWanted() ? cmv::header_flags::depth_plane : 0u);
  }
  g_mhdr.magic = cmv::block_magic;
  g_mhdr.version = cmv::block_version;
  g_mhdr.structSize = sizeof(cmv::Header);
  g_mhdr.slotCount = cmv::slot_count;
  g_mhdr.format = cmv::format_r16g16_float;
  g_mhdr.ownerPid = GetCurrentProcessId();
  g_mhdr.revision = cmv::contract_revision;
  g_mhdr.heartbeatQpc = q.QuadPart;
  g_mhdr.qpcFrequency = f.QuadPart;
  cmv::seqlock_write(v, g_mhdr);
}

bool OpenMotionBlock(bool existingOnly = false) {
  if (g_mview.load()) return true;
  g_mmap = existingOnly ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, g_mBlockName.c_str())
                        : CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, g_mBlockName.c_str());
  if (!g_mmap) return false;
  void* v = MapViewOfFile(g_mmap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(cmv::Header));
  if (!v) {
    CloseHandle(g_mmap);
    g_mmap = nullptr;
    return false;
  }
  g_mview = static_cast<cmv::Header*>(v);
  return true;
}

void CloseMotionBlock(bool keep = false) {  // keep: R85 (CloseBlock)
  if (cmv::Header* v = g_mview.load()) {
    if (keep) {
      g_mhdr.flags &= ~cmv::header_flags::active;
    } else {
      g_mhdr.flags = 0;
      for (auto& h : g_mhdr.textureHandle) h = 0;
      for (auto& h : g_mhdr.classTextureHandle) h = 0;
      g_mhdr.fenceHandle = 0;
      g_mhdr.classFormat = 0;
      ClearMotionExt();
    }
    for (auto& s : g_mhdr.focusView)  // revision 4: no slot is valid, so no focus record either
      for (cmv::MotionView& m : s) m = cmv::MotionView{};
    for (cmv::MotionSlot& s : g_mhdr.slot) s = cmv::MotionSlot{};
    for (cmv::SlotTime& t : g_mhdr.slotTime) t = cmv::SlotTime{};  // R74a
    PublishMotionHeader(true);
    g_mview = nullptr;
    UnmapBlock(v, "motion");
  }
  if (g_mmap) CloseHandle(g_mmap);
  g_mmap = nullptr;
}

// The depth block back to "inactive" (a last record) and unmapped.
void CloseDepthBlock(bool keep = false) {  // keep: R85 (CloseBlock)
  if (cdp::Header* v = g_dview.load()) {
    if (keep) {
      g_dhdr.flags &= ~cdp::header_flags::active;
    } else {
      g_dhdr.flags = 0;
      for (auto& h : g_dhdr.textureHandle) h = 0;
      g_dhdr.fenceHandle = 0;
    }
    for (cdp::DepthSlot& s : g_dhdr.slot) s = cdp::DepthSlot{};
    for (cdp::SlotTime& t : g_dhdr.slotTime) t = cdp::SlotTime{};  // R74a
    PublishDepthHeader(true);
    g_dview = nullptr;
    UnmapBlock(v, "depth");
  }
  if (g_dmap) CloseHandle(g_dmap);
  g_dmap = nullptr;
}

#include "symbology_block.h"  // R95: the symbology companion's configuration and block (as the motion block)

// R85: a release while a block is not mapped by us (its export off, its record the held one): R76's record (this
// generation, flags 0, no handles) into it when a reader still maps it (none is created).
// R86: our copy of such a record becomes R76's too whether or not a reader maps the block: before, a block no reader
// mapped kept the old generation and the released set's (buried, later closed) NT handles in g_dhdr / g_mhdr, and
// an Install while a newer set was held (no reset of the copy) published them into the block made anew.
void RetireMotionRec() {
  g_mhdr.generation = g_gen;
  g_mhdr.flags = 0;
  for (auto& h : g_mhdr.textureHandle) h = 0;
  for (auto& h : g_mhdr.classTextureHandle) h = 0;
  g_mhdr.fenceHandle = 0;
  g_mhdr.classFormat = 0;
  ClearMotionExt();
  for (cmv::MotionSlot& s : g_mhdr.slot) s = cmv::MotionSlot{};
  for (cmv::SlotTime& t : g_mhdr.slotTime) t = cmv::SlotTime{};
}
void RetireDepthRec() {
  g_dhdr.generation = g_gen;
  g_dhdr.flags = 0;
  for (auto& h : g_dhdr.textureHandle) h = 0;
  g_dhdr.fenceHandle = 0;
  for (cdp::DepthSlot& s : g_dhdr.slot) s = cdp::DepthSlot{};
  for (cdp::SlotTime& t : g_dhdr.slotTime) t = cdp::SlotTime{};
}
void RetireUnmapped() {
  if (!g_sview.load()) {  // R95
    RetireSymRec();
    if (OpenSymBlock(true)) CloseSymBlock();
  }
  if (!g_mview.load()) {
    RetireMotionRec();
    if (OpenMotionBlock(true)) CloseMotionBlock();
  }
  if (!g_dview.load()) {
    RetireDepthRec();
    if (OpenDepthBlock(true)) CloseDepthBlock();
  }
  if (!g_view.load()) {
    g_hdr.generation = g_gen;
    g_hdr.flags = 0;
    for (auto& h : g_hdr.textureHandle) h = 0;
    g_hdr.fenceHandle = g_hdr.releaseFenceHandle = 0;
    for (cm::MaskSlot& s : g_hdr.slot) {
      const uint64_t k = s.maskSeq;
      s = cm::MaskSlot{};
      s.maskSeq = k;
    }
    if (OpenBlock(true)) CloseBlock();
  }
}

template <class T>
void RelP(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

namespace covl {
void ReleaseAtlasRes();  // R74b (cockpit_overlay.h)
void ReleaseAllRes();
}
void ReleaseAtlas() {
  covl::ReleaseAtlasRes();  // R74b: its SRVs of the slot textures and the scratch atlas first
  for (int i = 0; i < kSlots; ++i) {
    RelP(g_r.uav[i]);
    RelP(g_r.tex[i]);
    Bury(g_r.texH[i]);
    g_r.texH[i] = nullptr;
    RelP(g_r.duav[i]);  // R69
    RelP(g_r.dtex[i]);
    Bury(g_r.dtexH[i]);
    g_r.dtexH[i] = nullptr;
    RelP(g_r.muav[i]);  // R70
    RelP(g_r.mtex[i]);
    Bury(g_r.mtexH[i]);
    g_r.mtexH[i] = nullptr;
    RelP(g_r.cuav[i]);
    RelP(g_r.ctex[i]);
    Bury(g_r.ctexH[i]);
    g_r.ctexH[i] = nullptr;
    RelP(g_r.puav[i]);  // revision 4: the depth plane
    RelP(g_r.ptex[i]);
    Bury(g_r.ptexH[i]);
    g_r.ptexH[i] = nullptr;
    RelP(g_r.suav[i]);  // R95
    RelP(g_r.stex[i]);
    Bury(g_r.stexH[i]);
    g_r.stexH[i] = nullptr;
    RelP(g_r.scuav[i]);
    RelP(g_r.sctex[i]);
    Bury(g_r.sctexH[i]);
    g_r.sctexH[i] = nullptr;
  }
  RelP(g_r.sPreSrv);  // R95: the private textures
  RelP(g_r.sPre);
  RelP(g_r.sAccUav);
  RelP(g_r.sAccSrv);
  RelP(g_r.sAcc);
  RelP(g_r.sSigUav);
  RelP(g_r.sSig);
  g_r.haveSym = false;
  g_r.wide = {};
  g_r.sCap[0] = g_r.sCap[1] = g_r.sW = g_r.sH = 0;
  g_r.haveDepth = false;
  g_r.haveMotion = g_r.haveClass = false;
  g_r.haveFocus = g_r.havePlane = false;  // revision 4
  g_r.haveLayout = false;
  g_r.layout = Layout{};
}

// Every D3D object and handle (the uninstall, a device change). The header keeps describing nothing afterwards.
void ReleaseDumps();
void DiscardBuild();  // R91 (below)
void ReleaseAll() {
  DiscardBuild();  // R91: a set being made for this device is not wanted any more
  g_heldForMap = false;  // R88
  covl::ReleaseAllRes();  // R74b: DCS's HDR targets it holds too
  sym::ReleaseTargets();  // R95: DCS's HDR targets too
  ReleaseDumps();
  ReleaseAtlas();
  sym::ReleaseBase();  // R95
  for (auto*& c : g_r.cs) RelP(c);
  for (auto*& c : g_r.mcs) RelP(c);  // R70
  for (auto& m : g_r.mvSrv) {
    RelP(m.srv);
    RelP(m.res);
  }
  RelP(g_r.params);
  RelP(g_r.fence);
  Bury(g_r.fenceH);
  RelP(g_r.rel);
  Bury(g_r.relH);
  for (int f = 0; f < kTsFrames; ++f) {
    RelP(g_r.dj[f]);
    for (int v = 0; v < 4; ++v)
      for (auto*& q : g_r.ts[f][v]) RelP(q);
  }
  RelP(g_r.ctx4);
  RelP(g_r.dev);
  g_r = Res{};
  g_hdr.flags = 0;
  for (auto& h : g_hdr.textureHandle) h = 0;
  g_hdr.fenceHandle = g_hdr.releaseFenceHandle = 0;
  g_dhdr.flags = 0;  // R69
  for (auto& h : g_dhdr.textureHandle) h = 0;
  g_dhdr.fenceHandle = 0;
  g_mhdr.flags = 0;  // R70
  for (auto& h : g_mhdr.textureHandle) h = 0;
  for (auto& h : g_mhdr.classTextureHandle) h = 0;
  g_mhdr.fenceHandle = 0;
  ClearMotionExt();  // revision 4
  g_shdr.flags = 0;  // R95
  ClearSymSet();
}

std::atomic<int> g_testFailHandle{0};  // tests: the n-th handle from now on cannot be made
std::atomic<void (*)()> g_testInHandle{nullptr};  // tests: called once, inside the next handle's making
HANDLE SharedHandleOf(ID3D11Resource* r) {
  NoteDxgiCall();
  if (g_testInHandle.load(std::memory_order_relaxed))
    if (auto f = g_testInHandle.exchange(nullptr)) f();
  if (g_testFailHandle.load(std::memory_order_relaxed) > 0 && --g_testFailHandle == 0) return nullptr;
  IDXGIResource1* d = nullptr;
  HANDLE h = nullptr;
  if (SUCCEEDED(r->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&d))) && d) {
    if (FAILED(d->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h)))
      h = nullptr;
    d->Release();
  }
  return h;
}

// The GPU timing queries (EnsureBase; R85 HoldRes makes them anew: a frame begun at the uninstall left one begun).
void MakeQueries(ID3D11Device* dev) {
  D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  for (int f = 0; f < kTsFrames; ++f) {
    dev->CreateQuery(&qd, &g_r.dj[f]);
    for (int v = 0; v < 4; ++v)
      for (auto*& t : g_r.ts[f][v])
        if (FAILED(dev->CreateQuery(&q, &t)) || !t) RelP(g_r.dj[f]);  // refused: this set is never timed (BeginFrame asks for dj)
  }
}
void ReleaseQueries() {
  for (int f = 0; f < kTsFrames; ++f) {
    RelP(g_r.dj[f]);
    for (int v = 0; v < 4; ++v)
      for (auto*& q : g_r.ts[f][v]) RelP(q);
    g_r.tsPending[f] = false;
    for (bool& u : g_r.tsUsed[f]) u = false;
  }
}

// Shaders, parameters, fences, timing queries on `dev` (render thread at the first capture, or the install).
bool EnsureBase(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
  if (g_r.dev == dev && g_r.baseOk) return true;
  if (g_r.dev == dev && g_r.baseFailed) return false;
  if (g_r.dev) {
    // A device change releases everything (a held set too, R85) with R76's record first: a new generation, flags 0.
    if (g_held) {
      g_held = false;
      g_heldReleases++;
      Log("cockpit mask: held shared set of generation %u released (device change)", g_gen);
    }
    ReleaseAll();
    BumpGen();
    g_hdr.generation = g_dhdr.generation = g_mhdr.generation = g_shdr.generation = g_gen;
    PublishSymHeader(true);  // R95
    PublishMotionHeader(true);
    PublishDepthHeader(true);
    PublishHeader(true);
    RetireUnmapped();  // a companion whose export is off (its held record)
  }
  dev->AddRef();
  g_r.dev = dev;
  g_r.baseFailed = true;
  if (!Compile()) return false;
  for (int v = 0; v < 8; ++v)
    if (FAILED(dev->CreateComputeShader(g_blob[v].data(), g_blob[v].size(), nullptr, &g_r.cs[v]))) return false;
  for (int v = 0; v < 4; ++v)  // R70
    if (FAILED(dev->CreateComputeShader(g_mblob[v].data(), g_mblob[v].size(), nullptr, &g_r.mcs[v]))) return false;
  if (!sym::MakeBase(dev)) return false;  // R95: its compute shaders, constants, statistics and queries
  D3D11_BUFFER_DESC pd{};
  pd.ByteWidth = 256;  // 16 constants: a whole *SetConstantBuffers1 range (RunCs binds 0..16)
  pd.Usage = D3D11_USAGE_DYNAMIC;
  pd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  pd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateBuffer(&pd, nullptr, &g_r.params))) return false;
  // The fences (D3D11.4): optional; without them a reader must read on DCS's device.
  ID3D11Device5* d5 = nullptr;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&d5))) && d5) {
    if (ctx) ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&g_r.ctx4));
    if (g_r.ctx4 &&
        SUCCEEDED(d5->CreateFence(g_seq, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&g_r.fence))) &&
        g_r.fence) {
      if (FAILED(g_r.fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &g_r.fenceH))) g_r.fenceH = nullptr;
      if (SUCCEEDED(d5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&g_r.rel))) &&
          g_r.rel && FAILED(g_r.rel->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &g_r.relH)))
        g_r.relH = nullptr;
    }
    d5->Release();
  }
  if (!g_r.fenceH) {
    RelP(g_r.fence);
    RelP(g_r.ctx4);
  }
  if (!g_r.relH) RelP(g_r.rel);
  MakeQueries(dev);
  g_r.baseOk = true;
  g_r.baseFailed = false;
  (g_baseFromInstall ? g_baseAtInstall : g_baseAtCapture)++;  // R91
  return true;
}

// The adapter's LUID for the records (DXGI: the render thread, before the first set is published).
void EnsureLuid() {
  if (g_r.luid || !g_r.dev) return;
  NoteDxgiCall();
  IDXGIDevice* dx = nullptr;
  if (SUCCEEDED(g_r.dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && dx) {
    IDXGIAdapter* a = nullptr;
    if (SUCCEEDED(dx->GetAdapter(&a)) && a) {
      DXGI_ADAPTER_DESC ad{};
      if (SUCCEEDED(a->GetDesc(&ad)))
        g_r.luid = static_cast<uint64_t>(ad.AdapterLuid.LowPart) | (static_cast<uint64_t>(static_cast<uint32_t>(ad.AdapterLuid.HighPart)) << 32);
      a->Release();
    }
    dx->Release();
  }
}

void PublishSet(bool depth, bool motion, bool sym = false);
// R91 (R90 phase 2, F9): a new set's objects (three slot textures with their UAVs per atlas: mask, and
// depth / motion / class when wanted) are made by the builder thread (13. at the top), or inline with g_asyncBuild 0;
// the render thread makes their NT handles (MakeHandles), clears and publishes them (SwapIn). Before R91 CreateAtlas made them on the render thread.
std::atomic<bool> g_testFailAtlas{false};  // R86 (tests): the set's creation fails (SwapIn: after the old set's release)
std::atomic<int> g_testBuildFault{0};  // R115 (tests): BuildSet raises an access violation on the builder thread
std::atomic<DWORD> g_bLoopTid{0};      // R115: the builder thread's id (BuilderLoop)
struct BuildKey {
  ID3D11Device* dev = nullptr;  // referenced by the Built that carries it
  Layout L;
  bool depth = false, motion = false, cls = false;
  bool sym = false;           // R95: the symbology atlases (capacities sCap: periphery, focus)
  sym::Wide wide{};
  uint32_t sCap[2] = {};
  bool focus = false, plane = false;  // revision 4: the focus views' rects, the depth plane (with motion)
  bool Same(const BuildKey& o) const {
    return dev == o.dev && L.Same(o.L) && depth == o.depth && motion == o.motion && cls == o.cls && sym == o.sym &&
           wide == o.wide && sCap[0] == o.sCap[0] && sCap[1] == o.sCap[1] && focus == o.focus && plane == o.plane;
  }
};
struct Built {
  BuildKey key;
  bool ok = false;
  int made = 0;  // textures made
  ID3D11Texture2D* tex[kSlots] = {};
  ID3D11UnorderedAccessView* uav[kSlots] = {};
  HANDLE texH[kSlots] = {};
  ID3D11Texture2D* dtex[kSlots] = {};
  ID3D11UnorderedAccessView* duav[kSlots] = {};
  HANDLE dtexH[kSlots] = {};
  ID3D11Texture2D* mtex[kSlots] = {};
  ID3D11UnorderedAccessView* muav[kSlots] = {};
  HANDLE mtexH[kSlots] = {};
  ID3D11Texture2D* ctex[kSlots] = {};
  ID3D11UnorderedAccessView* cuav[kSlots] = {};
  HANDLE ctexH[kSlots] = {};
  bool haveDepth = false, haveMotion = false, haveClass = false;
  uint32_t mx[4] = {}, my[4] = {}, mw[4] = {}, mh[4] = {}, mW = 0, mH = 0;
  ID3D11Texture2D* ptex[kSlots] = {};  // revision 4: the depth plane
  ID3D11UnorderedAccessView* puav[kSlots] = {};
  HANDLE ptexH[kSlots] = {};
  bool haveFocus = false, havePlane = false;
  bool extFailed = false;  // revision 4: the larger motion atlases were asked for and could not be made (revision 3's)
  // R95: as Res's symbology objects.
  ID3D11Texture2D* stex[kSlots] = {};
  ID3D11UnorderedAccessView* suav[kSlots] = {};
  HANDLE stexH[kSlots] = {};
  ID3D11Texture2D* sctex[kSlots] = {};
  ID3D11UnorderedAccessView* scuav[kSlots] = {};
  HANDLE sctexH[kSlots] = {};
  ID3D11Texture2D* sPre = nullptr;
  ID3D11ShaderResourceView* sPreSrv = nullptr;
  ID3D11Texture2D* sAcc = nullptr;
  ID3D11ShaderResourceView* sAccSrv = nullptr;
  ID3D11UnorderedAccessView* sAccUav = nullptr;
  ID3D11Texture2D* sSig = nullptr;
  ID3D11UnorderedAccessView* sSigUav = nullptr;
  bool haveSym = false;
  sym::Wide wide{};
  uint32_t sCap[2] = {}, sW = 0, sH = 0;
  int64_t sUse0 = -1, sUse1 = -1;  // R97: DXGI local CurrentUsage at the request / the swap-in of a set with symbology
};
int64_t g_sUse0 = -1, g_sUse1 = -1;  // R97: the published set's
// A set that was never published (failed, discarded or stale): its NT handles were in no record, so they close now.
void ReleaseBuilt(Built& b) {
  auto closeH = [](HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
  };
  for (int i = 0; i < kSlots; ++i) {
    RelP(b.uav[i]);
    RelP(b.tex[i]);
    closeH(b.texH[i]);
    RelP(b.duav[i]);
    RelP(b.dtex[i]);
    closeH(b.dtexH[i]);
    RelP(b.muav[i]);
    RelP(b.mtex[i]);
    closeH(b.mtexH[i]);
    RelP(b.cuav[i]);
    RelP(b.ctex[i]);
    closeH(b.ctexH[i]);
    RelP(b.puav[i]);  // revision 4
    RelP(b.ptex[i]);
    closeH(b.ptexH[i]);
    RelP(b.suav[i]);  // R95
    RelP(b.stex[i]);
    closeH(b.stexH[i]);
    RelP(b.scuav[i]);
    RelP(b.sctex[i]);
    closeH(b.sctexH[i]);
  }
  RelP(b.sPreSrv);
  RelP(b.sPre);
  RelP(b.sAccUav);
  RelP(b.sAccSrv);
  RelP(b.sAcc);
  RelP(b.sSigUav);
  RelP(b.sSig);
  RelP(b.key.dev);
  b = Built{};
}
// The objects of b.key's set (any thread: D3D11 resource creation is free-threaded; nothing of g_r is read or
// written). False: what was made stays in b (ReleaseBuilt).
bool BuildSet(Built& b) {
  const Layout& L = b.key.L;
  ID3D11Device* dev = b.key.dev;
  if (!dev || g_testFailAtlas.load()) return false;
  if (g_testBuildFault.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_bLoopTid.load())
    RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);  // R115 (tests): a driver fault inside the creates
  D3D11_TEXTURE2D_DESC td{};
  td.Width = L.atlasW;
  td.Height = L.atlasH;
  td.MipLevels = td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
  td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
  for (int i = 0; i < kSlots; ++i) {
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &b.tex[i])) || !b.tex[i]) return false;
    ++b.made;
    if (FAILED(dev->CreateUnorderedAccessView(b.tex[i], nullptr, &b.uav[i])) || !b.uav[i]) return false;
  }
  // R69: the depth companion's textures, the same size, made with the mask's (one generation for both).
  if (b.key.depth) {
    D3D11_TEXTURE2D_DESC dd = td;
    dd.Format = DXGI_FORMAT_R16G16_FLOAT;
    for (int i = 0; i < kSlots; ++i) {
      if (FAILED(dev->CreateTexture2D(&dd, nullptr, &b.dtex[i])) || !b.dtex[i]) return false;
      ++b.made;
      if (FAILED(dev->CreateUnorderedAccessView(b.dtex[i], nullptr, &b.duav[i])) || !b.duav[i]) return false;
    }
    b.haveDepth = true;
  }
  // R70: the motion atlases: views 0 / 1 (when configured) at their render resolution, left to right. Revision 4: with
  // key.focus the focus views' rects too (MotionRectsOf), with key.plane the depth plane (R16_FLOAT, the same size).
  if (b.key.motion) {
    // One attempt at a layout; false: what it made is released again (b's motion objects empty).
    auto makeMotion = [&](bool focus, bool plane) -> bool {
      MotionRects mr;
      bool ok = MotionRectsOf(L, focus, mr) && !((focus || plane) && g_testFailExt.load());
      if (ok) {
        for (int v = 0; v < 4; ++v) b.mx[v] = mr.x[v], b.my[v] = mr.y[v], b.mw[v] = mr.w[v], b.mh[v] = mr.h[v];
        b.mW = mr.W;
        b.mH = mr.H;
        D3D11_TEXTURE2D_DESC md = td;
        md.Width = mr.W;
        md.Height = mr.H;
        md.Format = DXGI_FORMAT_R16G16_FLOAT;
        D3D11_TEXTURE2D_DESC cd = md;
        cd.Format = DXGI_FORMAT_R8_UINT;
        D3D11_TEXTURE2D_DESC pd = md;
        pd.Format = DXGI_FORMAT_R16_FLOAT;
        auto one = [&](const D3D11_TEXTURE2D_DESC& d, ID3D11Texture2D*& t, ID3D11UnorderedAccessView*& u) {
          if (FAILED(dev->CreateTexture2D(&d, nullptr, &t)) || !t) return false;
          ++b.made;
          return SUCCEEDED(dev->CreateUnorderedAccessView(t, nullptr, &u)) && u;
        };
        for (int i = 0; ok && i < kSlots; ++i) {
          ok = one(md, b.mtex[i], b.muav[i]) && (!b.key.cls || one(cd, b.ctex[i], b.cuav[i])) &&
               (!plane || one(pd, b.ptex[i], b.puav[i]));
        }
      }
      if (ok) {
        b.haveMotion = true;
        b.haveClass = b.key.cls;
        b.haveFocus = mr.focus;
        b.havePlane = plane;
        return true;
      }
      for (int i = 0; i < kSlots; ++i)
        RelP(b.muav[i]), RelP(b.mtex[i]), RelP(b.cuav[i]), RelP(b.ctex[i]), RelP(b.puav[i]), RelP(b.ptex[i]);
      for (int v = 0; v < 4; ++v) b.mx[v] = b.my[v] = b.mw[v] = b.mh[v] = 0;
      b.mW = b.mH = 0;
      return false;
    };
    if (!makeMotion(b.key.focus, b.key.plane)) {
      if (!(b.key.focus || b.key.plane)) return false;
      // Revision 4 fallback (VRAM): revision 3's atlases under the same set; SwapIn latches it (no build loop).
      b.extFailed = true;
      if (!makeMotion(false, false)) return false;
    }
  }
  // R95: the symbology atlases (the contract's packing: the periphery windows stacked, the focus windows beside them)
  // and the private textures sized for the larger capacity.
  if (b.key.sym) {
    const uint32_t cp = b.key.sCap[0], cf = b.key.sCap[1];
    b.wide = b.key.wide;
    const auto pk = sym::MakePack(cp, cf, b.wide);
    const uint32_t W = pk.W, H = pk.H, cmax = std::max(std::max(cp, cf), b.wide.side);
    if (!cp || !cf || W > 16384 || H > 16384) return false;
    D3D11_TEXTURE2D_DESC ed = td;
    ed.Width = W;
    ed.Height = H;
    ed.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    D3D11_TEXTURE2D_DESC cd = ed;
    cd.Format = DXGI_FORMAT_R8_UINT;
    for (int i = 0; i < kSlots; ++i) {
      if (FAILED(dev->CreateTexture2D(&ed, nullptr, &b.stex[i])) || !b.stex[i]) return false;
      ++b.made;
      if (FAILED(dev->CreateUnorderedAccessView(b.stex[i], nullptr, &b.suav[i])) || !b.suav[i]) return false;
      if (FAILED(dev->CreateTexture2D(&cd, nullptr, &b.sctex[i])) || !b.sctex[i]) return false;
      ++b.made;
      if (FAILED(dev->CreateUnorderedAccessView(b.sctex[i], nullptr, &b.scuav[i])) || !b.scuav[i]) return false;
    }
    D3D11_TEXTURE2D_DESC pd{};
    pd.Width = pd.Height = cmax;
    pd.MipLevels = pd.ArraySize = 1;
    pd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    pd.SampleDesc.Count = 1;
    pd.Usage = D3D11_USAGE_DEFAULT;
    pd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&pd, nullptr, &b.sPre)) || FAILED(dev->CreateShaderResourceView(b.sPre, nullptr, &b.sPreSrv)))
      return false;
    pd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    pd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(dev->CreateTexture2D(&pd, nullptr, &b.sAcc)) || FAILED(dev->CreateShaderResourceView(b.sAcc, nullptr, &b.sAccSrv)) ||
        FAILED(dev->CreateUnorderedAccessView(b.sAcc, nullptr, &b.sAccUav)))
      return false;
    // f7 vram-engine-2: the scan signatures are made at the first scan, sized to the views (symbology.h EnsureSig).
    b.haveSym = true;
    b.sCap[0] = cp, b.sCap[1] = cf, b.sW = W, b.sH = H;
  }
  b.ok = true;
  return true;
}

// The NT handles of a made set (render thread only: a DXGI call), at least one per call and no more once budgetUs is
// used up (< 0: all). 1: every texture has its handle; 0: more at the next call; -1: one could not be made.
// RTX 5090, 2026-12-16: 2-3 us a handle (90 % under 5), so a full set (21) fits one commit as a rule.
std::atomic<int> g_handleBudgetUs{100};
std::atomic<uint64_t> g_handleWaits{0}, g_handleUsMax{0};  // commits that left handles for the next one; the longest call
int MakeHandles(Built& b, int64_t budgetUs) {
  LARGE_INTEGER q0, q1, f;
  QueryPerformanceCounter(&q0);
  QueryPerformanceFrequency(&f);
  auto us = [&] {
    QueryPerformanceCounter(&q1);
    return (q1.QuadPart - q0.QuadPart) * 1000000 / (f.QuadPart ? f.QuadPart : 1);
  };
  int r = 1;
  auto one = [&](ID3D11Texture2D* t, HANDLE& h) {
    if (r != 1 || !t || h) return;
    if (budgetUs >= 0 && us() >= budgetUs) {
      r = 0;
      return;
    }
    h = SharedHandleOf(t);
    if (!h) r = -1;
  };
  for (int i = 0; i < kSlots; ++i) {
    one(b.tex[i], b.texH[i]);
    one(b.dtex[i], b.dtexH[i]);
    one(b.stex[i], b.stexH[i]);
    one(b.sctex[i], b.sctexH[i]);
    one(b.mtex[i], b.mtexH[i]);
    one(b.ctex[i], b.ctexH[i]);
    one(b.ptex[i], b.ptexH[i]);
  }
  const uint64_t took = static_cast<uint64_t>(us());
  if (took > g_handleUsMax.load()) g_handleUsMax = took;
  return r;
}

// The builder thread (R91): one request at a time. g_bState (under g_bMutex): 0 idle, 1 requested, 2 being made,
// 3 made (g_bJob holds the result until the render thread takes it, or a discard releases it).
std::mutex g_bMutex;
std::condition_variable g_bCv;
// Config thread (EnsureBuilder / StopBuilder). A pointer, never destroyed at unload: a joinable std::thread destroyed
// by the DLL's static destructors (DCS exiting without a payload stop) would call std::terminate.
std::thread* g_bThread = nullptr;
std::atomic<bool> g_bRunning{false};
bool g_bStop = false;             // under g_bMutex
bool g_bCancel = false;           // under g_bMutex: the set being made is not wanted any more
int g_bState = 0;                 // under g_bMutex
Built g_bJob;                     // under g_bMutex: the request (1) / the result (3)
// Render thread (config thread while the module's render paths are out: Install, Uninstall, a device change there):
// a set was requested and is not swapped in yet, and for what.
bool g_bPending = false;
BuildKey g_bPendKey;
Built g_bTaken;        // the pending set taken from the builder, its handles being made (MakeHandles)
int64_t g_bUse0 = -1;  // R97: DXGI's local usage at the request of a set with symbology textures
std::atomic<int> g_asyncBuild{1};   // 0: SwapIn's set made inline on the render thread (before R91)
std::atomic<int> g_buildWaitMs{0};  // tests: the render thread waits up to this for the builder in the same commit
std::atomic<uint64_t> g_buildN{0}, g_buildUsSum{0}, g_buildUsMax{0}, g_buildsInline{0}, g_buildWaits{0},
    g_buildsDiscarded{0}, g_buildsFailed{0};
std::atomic<uint64_t> g_buildFaults{0};  // R115: contained faults inside BuildSet on the builder thread
std::atomic<DWORD> g_buildTid{0};          // the thread that made the last set (tests, diagnostics)
std::atomic<int> g_testBuildDelayMs{0};    // tests: the builder waits this long before it makes a set

void NoteBuildTime(int64_t q0, int64_t q1) {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const uint64_t us = static_cast<uint64_t>((q1 - q0) * 1000000 / (f.QuadPart ? f.QuadPart : 1));
  g_buildN++;
  g_buildUsSum += us;
  uint64_t m = g_buildUsMax.load();
  while (us > m && !g_buildUsMax.compare_exchange_weak(m, us)) {
  }
}

// R115 (H2): BuildSet on the builder thread under its own SEH frame (no C++ objects with destructors here: C2712).
// A contained fault (exit_guard.h's Filter: an access violation in the driver, ...) returns false instead of ending
// the thread under qvexit::RunVoid with g_bState stuck at 2 (every later RequestBuild refused, the export silently
// never relaid).
bool BuildSetSeh(Built& b, qvexit::Fault* f) {
  __try {
    BuildSet(b);
    return true;
  } __except (qvexit::Filter(GetExceptionInformation(), f)) {
    return false;
  }
}

void BuilderLoop() {
  g_bLoopTid = GetCurrentThreadId();
  std::unique_lock<std::mutex> lock(g_bMutex);
  for (;;) {
    g_bCv.wait(lock, [] { return g_bStop || g_bState == 1; });
    if (g_bState != 1) return;  // stopped with nothing requested
    Built b = g_bJob;
    g_bJob = Built{};
    g_bState = 2;
    g_bCancel = false;
    lock.unlock();
    if (const int ms = g_testBuildDelayMs.load()) Sleep(static_cast<DWORD>(ms));
    LARGE_INTEGER q0, q1;
    QueryPerformanceCounter(&q0);
    qvexit::Fault fault;
    if (!BuildSetSeh(b, &fault)) {
      // R115 (H2): the set is a failed one (b.ok false): SwapIn's failure path (R76's record under a new generation,
      // flags 0, no handles; the fault latched) or a discard. What was made before the fault is leaked on purpose:
      // the driver faulted inside a create, so those objects and handles are not trusted to release. The device
      // reference (the request's) is kept in b.key and released with it as usual.
      const BuildKey key = b.key;
      b = Built{};
      b.key = key;
      if (g_buildFaults++ == 0) {
        char at[160];
        qvexit::Where(fault.at, at, sizeof(at));
        Log("cockpit mask: exception 0x%08lx at %s while the builder thread made a set; the set counts as failed, the "
            "builder thread goes on (R115; logged once)", fault.code, at);
      }
    }
    QueryPerformanceCounter(&q1);
    NoteBuildTime(q0.QuadPart, q1.QuadPart);
    g_buildTid = GetCurrentThreadId();
    lock.lock();
    if (g_bCancel || g_bStop) {
      ReleaseBuilt(b);
      g_bState = 0;
    } else {
      g_bJob = b;
      g_bState = 3;
    }
    g_bCancel = false;
    g_bCv.notify_all();
  }
}

// Config thread (Install): the builder runs from the first install to the payload stop (an idle wait otherwise).
void EnsureBuilder() {
  if (g_bRunning.load()) return;
  {
    std::lock_guard<std::mutex> lock(g_bMutex);
    g_bStop = false;
  }
  try {
    g_bThread = new std::thread([] { qvexit::RunVoid(&BuilderLoop); });
  } catch (...) {  // no thread: the render thread makes the sets (the path before R91)
    g_bThread = nullptr;
    Log("cockpit mask: the builder thread could not be started; sets are made on the render thread");
    return;
  }
  g_bRunning = true;
}

// Config thread (fixation_depth.h Shutdown, after the uninstall): the builder ends; a set it made is released. kept:
// a commit of the render thread is still inside (fixdepth::g_keptInside), maybe making the taken set's handles: that
// set stays as it is (the uninstall's end releases it: DiscardBuild).
void StopBuilder(bool kept) {
  if (!g_bRunning.load()) return;
  {
    std::lock_guard<std::mutex> lock(g_bMutex);
    g_bStop = true;
    g_bCancel = true;
    if (g_bState == 1) {
      ReleaseBuilt(g_bJob);
      g_bState = 0;
    }
  }
  g_bCv.notify_all();
  if (g_bThread) {
    if (g_bThread->joinable()) g_bThread->join();
    delete g_bThread;
    g_bThread = nullptr;
  }
  g_bRunning = false;
  std::lock_guard<std::mutex> lock(g_bMutex);
  if (g_bState == 3) ReleaseBuilt(g_bJob);
  if (!kept && g_bTaken.key.dev) ReleaseBuilt(g_bTaken);  // its handles were being made
  g_bState = 0;
  g_bStop = false;
  g_bCancel = false;
  if (!kept) g_bPending = false;
}

// Render thread: a set for key (its device referenced by the request). False: the builder is still busy with one
// that was discarded (retried at the next commit).
bool RequestBuild(const BuildKey& key) {
  std::lock_guard<std::mutex> lock(g_bMutex);
  if (g_bState != 0) return false;
  g_bJob = Built{};
  g_bJob.key = key;
  key.dev->AddRef();
  g_bState = 1;
  g_bCv.notify_all();
  return true;
}

// Render thread: the made set, when there is one (moved into out).
bool TakeBuild(Built& out) {
  std::lock_guard<std::mutex> lock(g_bMutex);
  if (g_bState != 3) return false;
  out = g_bJob;
  g_bJob = Built{};
  g_bState = 0;
  return true;
}

// Tests (g_buildWaitMs): until the builder made the set (or nothing is requested).
void WaitBuild(int ms) {
  std::unique_lock<std::mutex> lock(g_bMutex);
  g_bCv.wait_for(lock, std::chrono::milliseconds(ms), [] { return g_bState == 3 || g_bState == 0; });
}

// The requested set is not wanted (another layout, a device change, the uninstall): released when made, else when
// the builder finishes it (any thread; the render thread's g_bPending, see above).
void DiscardBuild() {
  if (g_bTaken.key.dev) ReleaseBuilt(g_bTaken);
  if (!g_bPending) return;
  g_bPending = false;
  g_buildsDiscarded++;
  std::lock_guard<std::mutex> lock(g_bMutex);
  if (g_bState == 1 || g_bState == 3) {
    ReleaseBuilt(g_bJob);
    g_bState = 0;
  } else if (g_bState == 2) {
    g_bCancel = true;
  }
}

// The set's records active with generation g_gen: motion, depth (each when published), then the mask (CreateAtlas;
// R85 Relayout: the held set again, the same generation and handles).
void PublishSet(bool depth, bool motion, bool sym) {
  const Layout& L = g_r.layout;
  g_hdr.generation = g_gen;
  g_hdr.flags = cm::header_flags::active | (g_r.fenceH ? cm::header_flags::fence : 0) |
                (g_r.relH ? cm::header_flags::release_fence : 0);
  g_hdr.atlasW = L.atlasW;
  g_hdr.atlasH = L.atlasH;
  g_hdr.adapterLuid = g_r.luid;
  for (int i = 0; i < kSlots; ++i) g_hdr.textureHandle[i] = reinterpret_cast<uint64_t>(g_r.texH[i]);
  g_hdr.fenceHandle = reinterpret_cast<uint64_t>(g_r.fenceH);
  g_hdr.releaseFenceHandle = reinterpret_cast<uint64_t>(g_r.relH);
  for (cm::MaskSlot& s : g_hdr.slot) {  // new textures: nothing in them; the maskSeq counter keeps growing
    const uint64_t keep = s.maskSeq;
    s = cm::MaskSlot{};
    s.maskSeq = keep;
  }
  if (sym) {  // R95: published first, as the other companions
    g_shdr.generation = g_gen;
    g_shdr.flags = csy::header_flags::active | csy::header_flags::class_atlas |
                   (g_r.fenceH ? csy::header_flags::fence | csy::header_flags::shares_mask_fence : 0u);
    g_shdr.atlasW = g_r.sW;
    g_shdr.atlasH = g_r.sH;
    g_shdr.adapterLuid = g_r.luid;
    for (int i = 0; i < kSlots; ++i) {
      g_shdr.textureHandle[i] = reinterpret_cast<uint64_t>(g_r.stexH[i]);
      g_shdr.classTextureHandle[i] = reinterpret_cast<uint64_t>(g_r.sctexH[i]);
    }
    g_shdr.classFormat = csy::format_r8_uint;
    g_shdr.fenceHandle = reinterpret_cast<uint64_t>(g_r.fenceH);
    // (#64: class_collimated without SymbologyHelmetOnly; the commits keep it in step with the key, symbology.h Commit)
    g_shdr.emissionFlags = csy::emission_flags::hdr_overlay |
                           (g_symHelmetOnly.load(std::memory_order_relaxed) ? 0u : csy::emission_flags::class_collimated) |
                           csy::emission_flags::class_head_locked | csy::emission_flags::common_excluded;
    // (emission_flags::alpha_valid: set by the commits once the read-backs agree, symbology.h AlphaVote)
    for (csy::EmissionSlot& s : g_shdr.slot) s = csy::EmissionSlot{};
    PublishSymHeader();
  }
  if (motion) {  // R70: published first, as the depth
    g_mhdr.generation = g_gen;
    g_mhdr.flags = cmv::header_flags::active |
                   (g_r.fenceH ? cmv::header_flags::fence | cmv::header_flags::shares_mask_fence : 0u) |
                   (g_r.haveClass ? cmv::header_flags::class_atlas : 0u);
    g_mhdr.atlasW = g_r.mW;
    g_mhdr.atlasH = g_r.mH;
    g_mhdr.adapterLuid = g_r.luid;
    for (int i = 0; i < kSlots; ++i) {
      g_mhdr.textureHandle[i] = reinterpret_cast<uint64_t>(g_r.mtexH[i]);
      g_mhdr.classTextureHandle[i] = reinterpret_cast<uint64_t>(g_r.ctexH[i]);
    }
    g_mhdr.classFormat = g_r.haveClass ? cmv::format_r8_uint : 0u;
    g_mhdr.fenceHandle = reinterpret_cast<uint64_t>(g_r.fenceH);
    // Revision 4: the depth plane's handles whenever the set has it (the same generation and handles while its key is
    // off: header_flags::depth_plane says whether it is written); the focus records describe nothing yet.
    ClearMotionExt();
    if (g_r.havePlane) {
      g_mhdr.depthFormat = cmv::format_r16_float;
      for (int i = 0; i < kSlots; ++i) g_mhdr.depthTextureHandle[i] = reinterpret_cast<uint64_t>(g_r.ptexH[i]);
    }
    for (cmv::MotionSlot& s : g_mhdr.slot) s = cmv::MotionSlot{};
    PublishMotionHeader();
  }
  if (depth) {  // R69: published first (a reader that finds the new mask generation finds this one too)
    g_dhdr.generation = g_gen;
    g_dhdr.flags = cdp::header_flags::active |
                   (g_r.fenceH ? cdp::header_flags::fence | cdp::header_flags::shares_mask_fence : 0u);
    g_dhdr.atlasW = L.atlasW;
    g_dhdr.atlasH = L.atlasH;
    g_dhdr.adapterLuid = g_r.luid;
    for (int i = 0; i < kSlots; ++i) g_dhdr.textureHandle[i] = reinterpret_cast<uint64_t>(g_r.dtexH[i]);
    g_dhdr.fenceHandle = reinterpret_cast<uint64_t>(g_r.fenceH);
    for (cdp::DepthSlot& s : g_dhdr.slot) s = cdp::DepthSlot{};
    PublishDepthHeader();
  }
  PublishHeader();
}
