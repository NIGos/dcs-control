// Frame contract ([Contract] Enable, default kContractDefault; contract_frame.h): the worker's side. Once a second
// (worker.inc, after TickDiag): install / uninstall the render-thread side and its taps when the key changes, open the
// shared block, keep its header (idle / heartbeat) when no reader is alive, and log the "frame contract:" line every
// [Contract] LogSec seconds (parser: native\dcsqvcull\tools\contract_report.py). Starts 10 s after the first 3D frame
// (as [Diag]); nothing in PerceptionOnly. Passive: nothing DCS draws or does changes.
namespace fctw {

struct State {
  bool on = false;
  ULONGLONG winStart = 0;
  ULONGLONG lastHeader = 0;
  bool readerWas = false;
};
State g_s;

int64_t NowQpc() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}

// The header fields the worker owns (written only while the render side is off or no reader is alive).
void FillHeader(dcsvr_frame_contract::Header& h, uint32_t flags) {
  namespace dfc = dcsvr_frame_contract;
  h.magic = dfc::block_magic;
  h.version = dfc::block_version;
  h.structSize = sizeof(dfc::Header);
  h.revision = dfc::contract_revision;
  h.ownerPid = GetCurrentProcessId();
  h.qpcFrequency = fct::g_qpcFreq;
  h.frameCount = dfc::frame_count;
  h.flags = flags;
}

bool OpenBlock() {
  namespace dfc = dcsvr_frame_contract;
  if (fct::g_view.load()) return true;
  const std::wstring name = perc_sfx::Name(dfc::block_name);
  HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, dfc::block_size, name.c_str());
  if (!m) return false;
  void* v = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, dfc::block_size);
  if (!v) {
    CloseHandle(m);
    return false;
  }
  fct::g_map_ = m;
  fct::g_view.store(static_cast<dfc::Header*>(v), std::memory_order_release);
  return true;
}

// Takes the view out of reach of the render thread's Publish, waits for the calls in flight (fct::g_pubIn, audit
// 2026-12-08 M1), then unmaps. last: the header written last, not active (readers let go); g_hdr is read only here,
// once no Publish can touch it. A Publish that does not finish within 2 s: the view stays mapped for the session.
void CloseBlock(bool last = false) {
  dcsvr_frame_contract::Header* v = fct::g_view.exchange(nullptr, std::memory_order_seq_cst);
  if (v) {
    for (int i = 0; i < 2000 && fct::g_pubIn.load(std::memory_order_seq_cst) != 0; ++i) Sleep(1);
    if (fct::g_pubIn.load(std::memory_order_seq_cst) != 0) {
      Log("frame contract: a block write did not finish in 2 s; the block stays mapped for the session");
      fct::g_map_ = nullptr;  // (the view keeps the mapping)
      return;
    }
    if (last) {
      static dcsvr_frame_contract::Header h;  // large: off the worker's stack
      h = fct::g_hdr;
      FillHeader(h, 0);
      h.heartbeatQpc = NowQpc();
      dcsvr_frame_contract::seqlock_write(v, h);
    }
    UnmapViewOfFile(v);
  }
  if (fct::g_map_) CloseHandle(fct::g_map_), fct::g_map_ = nullptr;
}

uint32_t Flags(bool reader) {
  namespace hf = dcsvr_frame_contract::header_flags;
  uint32_t f = hf::active | hf::reader_heartbeat;
  if (!reader) f |= hf::idle;
  if (fixdepth::cmask::ctime::g_hooked.load(std::memory_order_relaxed)) f |= hf::content_time;
  if (fixdepth::cmask::g_xrHooked.load(std::memory_order_relaxed)) f |= hf::xr_end;
  if (fct::g_map.learnt) f |= hf::depth_identity;
  if (fct::g_raw.source != rawmt::Source::none) f |= hf::raw_model_time;
  return f;
}

// The window from the render thread (waits at most ~100 ms; frames end ~every 10-30 ms).
bool TakeWindow(fct::Window& out) {
  fct::g_swapDone.store(false, std::memory_order_relaxed);
  fct::g_swapReq.store(true, std::memory_order_release);
  for (int i = 0; i < 10 && !fct::g_swapDone.load(std::memory_order_acquire); ++i) Sleep(10);
  fct::g_swapReq.store(false, std::memory_order_relaxed);
  if (!fct::g_swapDone.load(std::memory_order_acquire)) return false;
  memcpy(&out, &fct::g_taken, sizeof(out));
  fct::g_swapDone.store(false, std::memory_order_relaxed);
  return true;
}

void Start() {
  State& s = g_s;
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  fct::g_qpcFreq = f.QuadPart;
  if (HMODULE world = GetModuleHandleW(L"World.dll"))
    fct::g_modelTime = reinterpret_cast<const double*>(GetProcAddress(world, fixdepth::cmask::ctime::kModelTimeExport));
  // Revision 2: DCS's raw model time, before the render side runs (the worker is the writer of g_raw).
  fct::g_raw = rawmt::Resolved{};
  if (g_cfg.contractRawModelTime != 0) {
    const char* why = "";
    fct::g_raw = rawmt::Resolve(GetModuleHandleW(L"Visualizer.dll"), GetModuleHandleW(L"World.dll"), &why);
    if (fct::g_raw.source != rawmt::Source::none)
      Log("frame contract: raw model time from %s", why);
    else
      Log("frame contract: raw model time not available (%s); Frame::rawModelTime stays 0", why);
  }
  if (!diagw::g_s.hooked) diagw::Hook(true);
  if (!diagw::g_s.hooked) {
    Log("frame contract: pass_timing hook unavailable; not started");
    return;
  }
  diagw::g_s.contract = true;
  if (!OpenBlock()) Log("frame contract: shared block %s could not be made; in-process only", "Local\\DcsVrFrameContract_v1");
  fct::g_rt = fct::Rt{};
  fct::g_rt.missionSeen[1] = fct::g_missionCount[1].load(), fct::g_rt.missionSeen[2] = fct::g_missionCount[2].load();
  fct::g_rt.missionSeen[3] = fct::g_missionCount[3].load();
  fct::g_rt.cutsSeen[0] = scenecut::g_cutsByReason[scenecut::kGap].load();
  fct::g_rt.cutsSeen[1] = scenecut::g_cutsByReason[scenecut::kJump].load() + scenecut::g_cutsByReason[scenecut::kTurn].load();
  memset(&fct::g_win, 0, sizeof(fct::g_win));
  fct::g_check = {};
  fct::g_hdr = dcsvr_frame_contract::Header{};
  FillHeader(fct::g_hdr, Flags(false));  // the fixed fields, before the render side (the block's one writer) runs
  fct::g_hdrFlags.store(fct::g_hdr.flags);
  fct::g_shmLive.store(false);
  fct::AddEvent(dcsvr_frame_contract::event_kind::started, 1, NowQpc());  // before the render side runs: no race
  fcttap::g_collect.store(&fct::OnCollect, std::memory_order_release);
  fcttap::g_depth.store(&fct::OnDepth, std::memory_order_release);
  fcttap::g_xrEnd.store(&fct::OnXrEnd, std::memory_order_release);
  fcttap::g_wantLocate.store(true, std::memory_order_release);
  fct::g_on.store(true, std::memory_order_release);
  dpass::g_users.fetch_or(dpass::kUserContract);
  s.on = true;
  s.winStart = GetTickCount64();
  Log("frame contract: started (block %s, content time %s, display time %s, depth identity %s)",
      fct::g_view.load() ? "open" : "none",
      fixdepth::cmask::ctime::g_hooked.load() ? "DCS xrLocateViews" : "first pass (no xrLocateViews hook: Framegen off)",
      fixdepth::cmask::g_xrHooked.load() ? "DCS xrEndFrame" : "none",
      g_cfg.fixationDepth ? "Depth boost capture" : "none (Depth boost off)");
}

void Stop(const char* why) {
  State& s = g_s;
  if (!s.on) return;
  dpass::g_users.fetch_and(~dpass::kUserContract);
  fct::g_on.store(false, std::memory_order_release);
  fct::g_luaWant.store(false, std::memory_order_relaxed);
  fcttap::g_collect.store(nullptr, std::memory_order_release);
  fcttap::g_depth.store(nullptr, std::memory_order_release);
  fcttap::g_xrEnd.store(nullptr, std::memory_order_release);
  fcttap::g_wantLocate.store(false, std::memory_order_release);
  Sleep(20);  // a callback in flight finishes (the block itself: CloseBlock waits for the writes in flight)
  fct::g_shmLive.store(false);
  CloseBlock(true);  // not active: readers let go
  diagw::g_s.contract = false;
  s.on = false;
  Log("frame contract: stopped (%s); frames %llu, unknown passes %llu, unknown views %llu, depth mismatches %llu",
      why, static_cast<unsigned long long>(fct::g_check.frames),
      static_cast<unsigned long long>(fct::g_check.unknownPasses),
      static_cast<unsigned long long>(fct::g_check.unknownViews),
      static_cast<unsigned long long>(fct::g_check.depthIdMismatch));
}

}  // namespace fctw

// Worker, once a second. The render thread is the block's one writer while the contract runs (frames while a
// reader is alive, else the header once a second: fct::Publish); the worker writes it only before Start's render side
// and after Stop's.
void TickContract(bool po) {
  using namespace fctw;
  State& s = g_s;
  const diagw::State& d = diagw::g_s;
  const bool ready = !po && d.firstFrameTick && GetTickCount64() - d.firstFrameTick >= diagw::kStartDelayMs;
  const bool want = ready && g_cfg.contractEnable != 0;
  if (want && !s.on) Start();
  if (!want && s.on) Stop("Enable=0");
  fct::g_luaWant.store(s.on && g_cfg.contractLuaCrossCheck != 0, std::memory_order_relaxed);
  if (!s.on) return;
  // Reader heartbeat: frames go to the block only while a reader is alive (the render thread writes them).
  if (dcsvr_frame_contract::Header* v = fct::g_view.load()) {
    const bool reader = dcsvr_frame_contract::reader_alive(v, NowQpc(), fct::g_qpcFreq);
    fct::g_hdrFlags.store(Flags(reader), std::memory_order_relaxed);
    fct::g_shmLive.store(reader, std::memory_order_release);
    if (reader && !s.readerWas) Log("frame contract: a reader attached");
    if (!reader && s.readerWas) Log("frame contract: the reader left (no heartbeat for 2 s)");
    s.readerWas = reader;
  }
  const ULONGLONG now = GetTickCount64();
  if (now - s.winStart >= static_cast<ULONGLONG>(g_cfg.contractLogSec) * 1000) {
    static fct::Window w;  // 16 KiB: off the worker's stack
    if (TakeWindow(w)) {
      const double sec = (now - s.winStart) / 1000.0;
      Log("%s", fct::FormatLine(w, sec, fct::g_scene.load(), s.readerWas, g_tscHz).c_str());
    } else {
      Log("frame contract: sec=%.1f frames=0 (no frame ended)", (now - s.winStart) / 1000.0);
    }
    s.winStart = now;
  }
}

// Payload stop (exports.inc, before ShutdownDiag).
void ShutdownContract() { fctw::Stop("payload stop"); }
