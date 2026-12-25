// The in-pass hooks on uploads and draws, and what puts them back when d3d11 changes its table
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// The G-buffer's frame buffer is bound only inside the pass. Measured
// 2026-10-11 (F-4E, DLSS, pass trace): between passes DCS keeps a default
// 816x804 frame buffer bound whose depth is never written (all zero after
// the G-buffer); each view has its own depth target, bound by DepthPass and
// the GBufferPasses (pushFrameBuffer) and replaced by the default one at
// each pass end (popFrameBuffer); the first GBufferPass of a view binds the
// default one first. So while a GBufferPass runs, DCS's immediate context's
// OMSetRenderTargets* entries are redirected
// (the table lives in the context object and d3d11 may rewrite it,
// then the pass is missed and counted) and the DSVs DCS binds are listed;
// the G-buffer's DSV is the last one that differs from the DSV bound before
// the pass (DCS's default frame buffer); see PickPassDsv.
using OmFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                      ID3D11DepthStencilView*);
using OmUavFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                         ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*,
                                         const UINT*);
using VpFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*);
bool g_lastArmOk = false;  // our entries were still in the table at the pass end
OmFn g_omOrig = nullptr;
OmUavFn g_omUavOrig = nullptr;
VpFn g_vpOrig = nullptr;
// Our own binds past our hooks (never recorded as DCS's): through these.
void STDMETHODCALLTYPE OmPast(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d);
void STDMETHODCALLTYPE VpPast(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v);
int g_omSlot = -1, g_omUavSlot = -1, g_vpSlot = -1;
// Far depth export: DCS's cPerView uploads inside the pass (far_depth.h 3).
using UsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT,
                                      UINT);
using Us1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*,
                                       UINT, UINT, UINT);
UsFn g_usOrig = nullptr;
Us1Fn g_us1Orig = nullptr;
bool g_ckRawUpload = false;  // cockpit ipd's helmet switch uploads (render thread): forwarded past every hook
int g_usSlot = -1, g_us1Slot = -1;
bool g_usArmed = false;    // the upload entries are ours in this arm
bool g_lastUsOk = false;   // ... and were still ours at the pass end (diagnostic)
void** g_armTable = nullptr;
// Cockpit ipd's forward-pass arm (ArmUsOnly, below): g_usOnlyArm when it owns
// the arm (upload entries, OM / viewport for the re-arm only); g_fwdNested
// when it runs inside another feature's in-pass arm (far depth HDR / overlay /
// trace, the verify trace) and shares its upload entries (g_fwdAddedUs: it
// added them to an arm that had none; they go again at the forward pass end).
bool g_usOnlyArm = false;
bool g_usOnlyOm = false;  // the forward-pass arm also holds the OM / viewport entries
bool g_fwdNested = false, g_fwdAddedUs = false;
bool g_ovlAddedDraws = false;  // the draw entries were added to another feature's arm for a nested overlay pass
// R32 r3: the arm held is cockpit ipd's (its own forward / overlay arm, its share of another feature's arm, its
// lighting arm). Only such an arm takes R32's Unmap toggle point and the "normal, not ours" repair: with
// CockpitTrueIpd=0 far depth's arms behave exactly as before R32 (Flush / Map / GetData, toggles repaired only
// when the table shows them).
bool g_ckLightArm = false;
inline bool CkArm() { return g_usOnlyArm || g_fwdNested || g_ckLightArm; }
// #61: a hook cycle on DCS's context. Two modules each re-arming over the other's entry (taking it as d3d11's) forward
// to each other until the stack runs out (R47's crash: DCS gone without a usable report). Every upload and draw hook
// of this module counts its nesting on the thread; a legitimate nesting is at most a few levels (an own upload inside
// an upload hook, a three-views fill draw inside a mask replay's OM bind), a cycle grows without bound. At
// kCycleDepth the call is not forwarded (the cycle never reaches d3d11 anyway), the module latches its fault and its
// arms take no further hooks. Below that depth nothing changes: exact in normal operation.
constexpr int kCycleDepth = 16;
thread_local int t_hookDepth = 0;
std::atomic<uint64_t> g_cycleBreaks{0};
std::atomic<bool> g_cycleLatched{false};  // a cycle was broken: no further upload / draw hooks this session
void CycleLatch() {
  g_cycleBreaks.fetch_add(1, std::memory_order_relaxed);
  g_cycleLatched.store(true, std::memory_order_relaxed);
  g_fault.store(true, std::memory_order_relaxed);
}
struct CycleGuard {
  bool broken;
  CycleGuard() : broken(++t_hookDepth > kCycleDepth) {
    if (broken) CycleLatch();
  }
  ~CycleGuard() { --t_hookDepth; }
  CycleGuard(const CycleGuard&) = delete;
  CycleGuard& operator=(const CycleGuard&) = delete;
};
// #62: every slot these arms put over another program's entry (d3ds::Under). Before, a cycle on OM / viewport / Map / Flush / GetData / Unmap ran the
// stack out, and one on an upload or a draw, broken above, went on for as long as the other program's hook held ours: none of DCS's
// uploads or draws reached d3d11 any more.
enum UnderSlot { kUnOm = 0, kUnOmUav, kUnVp, kUnUs, kUnUs1, kUnTp, kUnDraw = kUnTp + 4, kUnCount = kUnDraw + fdexport::kDkCount };
d3ds::Under g_under[kUnCount];
thread_local uint8_t t_below[kUnCount] = {};
std::atomic<uint64_t> g_cameBack{0};  // calls that came back and went to d3d11's entry
void* CameBack(ID3D11DeviceContext* c, int k, int slot) {
  if (c != g_s.ctx || slot < 0) return nullptr;
  void* const own = g_under[k].CameBack(c, slot, t_below[k]);
  if (own) g_cameBack.fetch_add(1, std::memory_order_relaxed);
  return own;
}
// At the top of a hook: a call that came back goes to d3d11's entry, and as long as nobody knows that one back to ORIG as it is, without the hook's
// own work (done already for this call); where it is nowhere to be had the call ends here (as #61), with RET.
#define FD_CAME_BACK(K, SLOT, FN, ORIG, C, RET, ...)                                                                \
  if (g_under[K].foreign && t_below[K]) {                                                                          \
    if (void* const own = CameBack(C, K, SLOT)) return reinterpret_cast<FN>(own)(__VA_ARGS__);                      \
    if (t_below[K] >= d3ds::Under::kDeep) {                                                                        \
      CycleLatch();                                                                                                \
      return RET;                                                                                                  \
    }                                                                                                              \
    const d3ds::Below below(g_under[K], t_below[K]);                                                               \
    return reinterpret_cast<FN>(ORIG)(__VA_ARGS__);                                                                \
  }
void STDMETHODCALLTYPE UsHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                              const void* src, UINT rp, UINT dp);
void STDMETHODCALLTYPE Us1Hook(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                               const void* src, UINT rp, UINT dp, UINT flags);
// d3d11 switches the update/copy entries of the immediate context's table to
// another variant: Flush and ExecuteCommandList toggle the draw/copy/clear
// slots, and the first copy after a Flush rewrites its own slot from inside
// d3d11 (split_filter.h, gpu_pass_timing.h, offline on this PC). That drops
// our upload hooks for the rest of the pass: "arm missed" (live 2026-10-13,
// about 2.7 % of the focus views). Like gpu_pass_timing.h, the current entry
// is taken as the original and the hook put back, after each forwarded
// upload and at each OM / viewport call of the pass (render thread).
// Table writes of the in-pass arms (hundreds per frame since the overlay passes arm their draw and toggle-point
// entries): d3ds::WriteTablePointer asks VirtualQuery for every write (a system call each, ~1 ms per frame
// live 2026-10-13); the context table lives in the context object's writable memory, so the region found
// writable is remembered and written directly. Only a MEM_PRIVATE region (the context's heap; REVIEW_R7 #3, as
// d3ds::WriteTablePointer): an image page (a proxy's vtable made writable for a moment) goes through
// d3ds::WriteTablePointer every time, which has the fault handling this direct write lacks.
uintptr_t g_rwBase = 0, g_rwEnd = 0;
void FdWriteSlot(void** slot, void* value) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(slot);
  if (a >= g_rwBase && a + sizeof(void*) <= g_rwEnd) {
    // [D3D] HookLean kHlLocks: the render thread's writes as plain stores. Only it calls through the table; what an uninstall waits for is the hook's
    // own in-flight count, whose exit comes after the store. Another thread (the uninstall itself) keeps the exchange.
    if (HookLean(kHlLocks) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) WritePointerRelease(slot, value);
    else InterlockedExchangePointer(slot, value);
    return;
  }
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(slot, &mbi, sizeof(mbi)) && mbi.Type == MEM_PRIVATE &&
      (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(mbi.Protect & PAGE_GUARD)) {
    g_rwBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    g_rwEnd = g_rwBase + mbi.RegionSize;
    InterlockedExchangePointer(slot, value);
    return;
  }
  d3ds::WriteTablePointer(slot, value);  // not plainly writable: the protect / write / restore path
}
// Uninstall (config thread) stops every hook body and re-arm before it disarms: g_fault's stop bit set, then
// g_hookBusy drained, so no render-thread re-arm can write a hook back into the table after the disarm restored
// d3d11's entry, and a call that read our entry from the table but comes in late only forwards.
// g_hookBusy: busy_lanes.h (two locked adds per call, or with [D3D] PayloadLean this thread's lane). The stop bit is the
// stop flag of its ordering argument: written (seq_cst) before the first Count() of the drain, read by every hook
// after it counted itself in (HookMine, the draw bodies).
qvbusy::InFlight g_hookBusy;
struct HookBusy {
  qvbusy::Scope in;
  HookBusy() : in(g_hookBusy, PayloadLean(kPlBusy)) {}
};
// After HookBusy: the call is on DCS's context and no uninstall has begun. Read once per call: a hook that began its
// work before the stop also ends it (the uninstall waits for it, or keeps everything).
inline bool HookMine(const void* c) { return !g_fault.Stopped() && c == static_cast<void*>(g_s.ctx); }
// The uninstall's wait: hooks entered from here on only forward and nothing re-arms, then up to `ms` milliseconds for
// the hooks running now. True: none is inside.
bool StopRearmsAndWait(int ms) {
  g_fault.SetStop(true);
  for (int i = 0; i < ms; ++i) {
    if (g_hookBusy.Count() == 0) return true;
    Sleep(1);
  }
  return g_hookBusy.Count() == 0;
}
// d3d11's own entries of the upload slots in the table's normal state (after
// any call through them), learned after each upload of ours; a slot holding
// something else (neither our hook nor these) is in the after-Flush state.
void* g_usNormal = nullptr;
void* g_us1Normal = nullptr;
bool g_rearmAfterUpload = false;  // UsRearm runs right after our own forwarded upload (a switch there is benign)
// Diagnostics: the last of our hooks DCS's render thread went through (0 none, 1 upload, 2 upload1, 3 draw, 4 OM,
// 5 viewport, 10 + k toggle point k), and per kind how often a toggle was found right after the next one.
int g_lastCall = 0;
std::atomic<uint64_t> g_togglePrev[32] = {};
void UsRearm() {
  void** vt = g_armTable;
  if (g_fault.Stopped()) return;
  if (!g_usArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt) return;
  void* cur = vt[g_usSlot];
  // Found switched at a re-arm point that is not our own upload (OM / viewport / draw / toggle point) inside an
  // overlay pass: uploads since the switch may have gone past the hook (counted per view).
  // (Right after a draw of ours the repair comes before any upload: not counted.)
  if (cur != reinterpret_cast<void*>(&UsHook) && !g_rearmAfterUpload && g_lastCall != 3 && ckipd::t_cls == ckipd::kClsOvl)
    ckipd::NoteOvlMidLoss();
  if (cur != reinterpret_cast<void*>(&UsHook)) {
    g_under[kUnUs].Take(cur);
    g_usOrig = reinterpret_cast<UsFn>(cur);
    FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(&UsHook));
    fdexport::g_usRearms++;
  }
  cur = vt[g_us1Slot];
  if (cur != reinterpret_cast<void*>(&Us1Hook)) {
    g_under[kUnUs1].Take(cur);
    g_us1Orig = reinterpret_cast<Us1Fn>(cur);
    FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(&Us1Hook));
    fdexport::g_usRearms++;
  }
}
// After each forwarded upload of the pass both the upload and the draw
// entries are put back (InPassRearm, below): the binder's cPerView upload is
// the last call before an effect's draw, so a draw-slot toggle before it (a
// Flush / ExecuteCommandList, or one inside that very upload) no longer lets
// the draw past the draw hooks (cockpit ipd's lighting split, live
// 2026-10-13: ~0.3 % of the patched views lit from the boosted eye).
void InPassRearm();
// Cockpit ipd's upload path: DCS's immediate context on the render thread
// only (its per-pass state is the render thread's); another thread's upload
// on the same context is forwarded untouched (counted).
inline const void* CkUpload(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  if (!ckipd::g_on.load(std::memory_order_relaxed)) return src;
  // R128: a dormant frame's upload on the render thread outside any class of ours with no restore entry open:
  // OnUploadSeh would forward DCS's pointer (OnUploadImpl) and find nothing to merge (NoteForwarded). Not timed:
  // nothing of ours runs for it.
  const bool render = GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed);
  if (render && ckipd::Dormant() && ckipd::t_cls == ckipd::kClsNone && ckipd::g_restN == 0) return src;
  ckipd::CostScope cost(ckipd::kCostUpload);
  if (!render) {
    ckipd::g_st.usOtherThread++;
    return src;
  }
  return ckipd::OnUploadSeh(r, sub, box, src, us1);
}
void STDMETHODCALLTYPE UsHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                              const void* src, UINT rp, UINT dp) {
  FD_CAME_BACK(kUnUs, g_usSlot, UsFn, g_usOrig, c, , c, r, sub, box, src, rp, dp)
  CycleGuard cyc;
  if (cyc.broken) return;  // #61: a hook cycle, not forwarded
  HookBusy busy;
  const bool ours = HookMine(c) && !g_ckRawUpload;
  if (ours) fdexport::NoteUpload(r, sub, box, src);  // DCS's original bytes, as before
  if (ours)
    if (auto o = ptiming::g_uploadObserver.load(std::memory_order_relaxed)) o(c, r, sub, box, src);  // R139
  // Cockpit ipd: a patched private copy for a cockpit pass's cPerView; else DCS's pointer.
  const void* fwd = ours ? CkUpload(r, sub, box, src, false) : src;
  {
    const d3ds::Below below(g_under[kUnUs], t_below[kUnUs]);
    g_usOrig(c, r, sub, box, fwd, rp, dp);
  }
  if (ours) {
    g_rearmAfterUpload = true;
    InPassRearm();
    g_rearmAfterUpload = false;
    g_lastCall = 1;
    g_usNormal = reinterpret_cast<void*>(g_usOrig);  // a call went through it: the table is in its normal state
    g_us1Normal = reinterpret_cast<void*>(g_us1Orig);
  }
}
void STDMETHODCALLTYPE Us1Hook(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                               const void* src, UINT rp, UINT dp, UINT flags) {
  FD_CAME_BACK(kUnUs1, g_us1Slot, Us1Fn, g_us1Orig, c, , c, r, sub, box, src, rp, dp, flags)
  CycleGuard cyc;
  if (cyc.broken) return;  // #61
  HookBusy busy;
  // NO_OVERWRITE / DISCARD keep the bytes' meaning: the source is the new content of the box.
  const bool ours = HookMine(static_cast<ID3D11DeviceContext*>(c)) && !g_ckRawUpload;
  if (ours) fdexport::NoteUpload(r, sub, box, src);
  if (ours)  // R139
    if (auto o = ptiming::g_uploadObserver.load(std::memory_order_relaxed)) o(static_cast<ID3D11DeviceContext*>(c), r, sub, box, src);
  const void* fwd = ours ? CkUpload(r, sub, box, src, true) : src;
  {
    const d3ds::Below below(g_under[kUnUs1], t_below[kUnUs1]);
    g_us1Orig(c, r, sub, box, fwd, rp, dp, flags);
  }
  if (ours) {
    g_rearmAfterUpload = true;
    InPassRearm();
    g_rearmAfterUpload = false;
    g_usNormal = reinterpret_cast<void*>(g_usOrig);
    g_us1Normal = reinterpret_cast<void*>(g_us1Orig);
  }
}
// Cockpit ipd's helmet camera switch (cockpit_ipd.h): an upload into the pass's own cPerView buffer that neither
// the restore entries, far depth's matrices nor the patch may take for DCS's (whichever entry is in the table).
void ckipd::RawUpload(ID3D11Resource* r, const D3D11_BOX* box, const void* src, bool us1) {
  State& s = g_s;
  if (!s.ctx) return;
  g_ckRawUpload = true;
  if (us1 && s.ctx1)
    s.ctx1->UpdateSubresource1(r, 0, box, src, 0, 0, 0);
  else
    s.ctx->UpdateSubresource(r, 0, box, src, 0, 0);
  g_ckRawUpload = false;
}
// Other modules that re-arm their own hooks in the same context table and
// take whatever entry they find as d3d11's: gpu_pass_timing.h (copy / update /
// clear / dispatch slots, incl. UpdateSubresource) and the D3D
// meter (d3dstate.h: draws, OM). Two such re-arms on one slot adopt each
// other's hook as the original: an endless call cycle (stack overflow). While
// one of them holds the table, the upload and draw hooks stay out.
// A hook cycle broken by CycleGuard (#61) also keeps the upload and draw hooks out for the rest of the session.
bool ForeignTableHooks() {
  return gpt::g_opsHooked.load(std::memory_order_relaxed) || d3ds::g_vtblCount.load(std::memory_order_relaxed) > 0 ||
         g_cycleLatched.load(std::memory_order_relaxed);
}
// #61 (GitHub NIGos/dcs-control#61): DCS's context behind a D3D wrapper (ReShade, any proxy: d3d_proxy.h). Only the
// DLSS masks' draw arm stays out of the wrapper's table ([D3D] ProxyGuard=1; MaskHooksRefused): they were never tested
// there and are the suspect of #61. The other in-pass features (cockpit ipd, the colour pass's tone-map draw, far
// depth's uploads) keep hooking the wrapper's table as before (VR users run them under ReShade, e.g. #50).
// g_ctxWrapped: fixation depth's context (EnsureDevice) classified as a wrapper.
std::atomic<bool> g_ctxWrapped{false};
inline bool WrappedTableForMasks() {
  return g_ctxWrapped.load(std::memory_order_relaxed) && d3dproxy::GuardOn();
}
// EnsureDevice: DCS's immediate context (the one every arm patches). Logged once per session (d3d_proxy.h Report).
void NoteContextTable(ID3D11DeviceContext* c) {
  const d3dproxy::Verdict v = d3dproxy::Classify(c);
  g_ctxWrapped = v.kind == d3dproxy::kProxy;
  d3dproxy::Report(v, c, "context", "fixation depth",
                   d3dproxy::GuardOn() ? "the DLSS masks are not drawn in it ([D3D] ProxyGuard=1); the other "
                                         "fixation depth hooks follow the wrapper's table"
                                       : "fixation depth hooks the wrapper's table ([D3D] ProxyGuard=0)");
}

// Far depth 5b: the draw entries, redirected while a focus view's
// OverlayLDRPass is watched for its scene composite (or the overlay trace
// window is open); re-armed like the upload entries. Each hook forwards
// exactly DCS's call; the copy (when due) follows the forwarded draw.
using DrawFnT = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIdxFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using DrawIdxInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawAutoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using DrawIndFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
void* volatile g_dOrig[fdexport::kDkCount] = {};
// Update-robust F3: the colour pass's identity draws call DCS's Draw past our hook (never through it).
void STDMETHODCALLTYPE DrawPast(ID3D11DeviceContext* c, UINT n, UINT sv) {
  const d3ds::Below below(g_under[kUnDraw + fdexport::kDkDraw], t_below[kUnDraw + fdexport::kDkDraw]);
  reinterpret_cast<DrawFnT>(g_dOrig[fdexport::kDkDraw])(c, n, sv);
}
static const bool g_cpDrawOrigWired =
    (cpass::g_drawOrig = []() { return g_dOrig[fdexport::kDkDraw] ? reinterpret_cast<cpass::DrawFn>(&DrawPast) : nullptr; }, true);
int g_dSlot[fdexport::kDkCount] = {-1, -1, -1, -1, -1, -1, -1};
bool g_drawArmed = false;  // the draw entries are ours in this arm
void* DrawHookOf(int k);
int DrawPreSeh(int kind, UINT count, UINT inst);  // below; 1: copy after the draw
void DrawPostSeh(int act);
void DrawRearm() {
  void** vt = g_armTable;
  if (g_fault.Stopped()) return;
  if (!g_drawArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt) return;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    void* cur = vt[g_dSlot[k]];
    if (cur == DrawHookOf(k)) continue;
    g_under[kUnDraw + k].Take(cur);
    g_dOrig[k] = cur;
    FdWriteSlot(&vt[g_dSlot[k]], DrawHookOf(k));
    fdexport::g_drawRearms++;
  }
}
void OvlDrawSeh(ID3D11DeviceContext* c);  // below (cockpit ipd: an overlay pass's draw, probe)
extern bool g_mkReplay;  // [DLSS] EdgeRepairLightMask (below)
// RtLeanOff 8192 (E2, MASK_REPLAY.md): the blend state, factor and sample mask MaskDraw read for the draw in flight,
// with its reference, when that draw is to be replayed; MaskReplayBegin takes them instead of reading them again.
// Lives from MaskDraw to the end of the draw hook (FD_DRAW_BODY drops what Begin did not take).
struct MaskCarry {
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
};
MaskCarry g_mkCarry;
inline void MaskCarryDrop() {
  if (g_mkCarry.bs) g_mkCarry.bs->Release();
  g_mkCarry = MaskCarry{};
}
extern bool g_mkDepthNext;
extern bool g_mkArmOwn;
bool MaskReplayBeginSeh();
void MaskReplayEndSeh();
bool MaskReplayFxDepthSwitchSeh();
int64_t MaskCostStart();                  // [DLSS] Instrument: the replay's CPU time (0: not timed)
void MaskCostAdd(int64_t t0, bool replay);
// An alpha effect's depth replay (g_mkDepthNext) goes into the mask the first replay bound (same RTV, DCS's DSV, no
// UAV): only its blend and pixel shader change, then one MaskReplayEnd puts DCS's state back for both (R1; no draw of
// DCS's in between, so the restore in the middle left nothing). [DLSS] ReplayLegacy=1: the old restore + save between.
#define FD_DRAW_BODY(KIND, FN, COUNT, INST, ...)                      \
  FD_CAME_BACK(kUnDraw + KIND, g_dSlot[KIND], FN, g_dOrig[KIND], c, , __VA_ARGS__) \
  const auto forward = [&] {                                           \
    const d3ds::Below below(g_under[kUnDraw + KIND], t_below[kUnDraw + KIND]); \
    reinterpret_cast<FN>(g_dOrig[KIND])(__VA_ARGS__);                  \
  };                                                                   \
  CycleGuard cyc;                                                      \
  if (cyc.broken) return; /* #61: a hook cycle, not forwarded */      \
  HookBusy busy;                                                       \
  ckipd::CostScopeIf cost(ckipd::kCostDraw, ckipd::g_on.load(std::memory_order_relaxed)); \
  const uint8_t off = g_fault.Bits(); /* one load: the stop and the fault */ \
  const bool mine = !(off & FaultWord::kStop) && c == g_s.ctx;         \
  const bool ours = mine && !off;                                      \
  if (mine) ckipd::LightDrawSeen();                                    \
  if (mine && ckipd::t_cls == ckipd::kClsOvl) OvlDrawSeh(c);           \
  const int act = ours ? DrawPreSeh(KIND, COUNT, INST) : 0;            \
  forward();                                                           \
  if (ours && g_mkReplay) {                                            \
    const int64_t lmT0 = MaskCostStart();                             \
    if (MaskReplayBeginSeh()) {                                       \
      forward();                                                       \
      if (!::dmask::g_replayLegacy.load(std::memory_order_relaxed)) { \
        if (g_mkDepthNext && MaskReplayFxDepthSwitchSeh()) forward();  \
        MaskReplayEndSeh();                                           \
      } else {                                                         \
        MaskReplayEndSeh();                                           \
        if (g_mkDepthNext && MaskReplayBeginSeh()) {                  \
          forward();                                                   \
          MaskReplayEndSeh();                                         \
        }                                                              \
      }                                                                \
    }                                                                  \
    MaskCostAdd(lmT0, true);                                          \
  }                                                                    \
  g_mkReplay = false;                                                  \
  g_mkDepthNext = false;                                               \
  if (mine && g_mkCarry.bs) MaskCarryDrop(); /* E2, DCS's ctx */       \
  if (ours) DrawPostSeh(act);
bool SplitDrawSeh(ID3D11DeviceContext* c, UINT n, UINT sv);  // below (cockpit ipd phase 2)
void STDMETHODCALLTYPE DhDraw(ID3D11DeviceContext* c, UINT n, UINT sv) {
  if (ckipd::t_cls == ckipd::kClsLight && c == g_s.ctx) {
    FD_CAME_BACK(kUnDraw + fdexport::kDkDraw, g_dSlot[fdexport::kDkDraw], DrawFnT, g_dOrig[fdexport::kDkDraw], c, , c, n, sv)
    CycleGuard cyc;
    if (cyc.broken) return;  // #61
    HookBusy busy;
    if (g_fault.Stopped()) return DrawPast(c, n, sv);
    ckipd::LightDrawSeen();
    if (SplitDrawSeh(c, n, sv)) {
      DrawRearm();
      return;
    }
    // Forwarded once as DCS's (seen above: not counted again by the body).
    const bool ours = !g_fault.load(std::memory_order_relaxed);
    const int act = ours ? DrawPreSeh(fdexport::kDkDraw, n, 1) : 0;
    DrawPast(c, n, sv);
    g_mkReplay = false;  // not replayed on this path
    if (g_mkCarry.bs) MaskCarryDrop();
    if (ours) DrawPostSeh(act);
    return;
  }
  FD_DRAW_BODY(fdexport::kDkDraw, DrawFnT, n, 1, c, n, sv)
}
void STDMETHODCALLTYPE DhDrawIndexed(ID3D11DeviceContext* c, UINT n, UINT si, INT bv) {
  FD_DRAW_BODY(fdexport::kDkIndexed, DrawIdxFn, n, 1, c, n, si, bv)
}
void STDMETHODCALLTYPE DhDrawInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT sv, UINT si) {
  FD_DRAW_BODY(fdexport::kDkInstanced, DrawInstFn, n, inst, c, n, inst, sv, si)
}
void STDMETHODCALLTYPE DhDrawIndexedInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT si, INT bv, UINT sin) {
  FD_DRAW_BODY(fdexport::kDkIndexedInstanced, DrawIdxInstFn, n, inst, c, n, inst, si, bv, sin)
}
void STDMETHODCALLTYPE DhDrawAuto(ID3D11DeviceContext* c) { FD_DRAW_BODY(fdexport::kDkAuto, DrawAutoFn, 0, 0, c) }
void STDMETHODCALLTYPE DhDrawIndexedInstancedIndirect(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) {
  FD_DRAW_BODY(fdexport::kDkIndexedIndirect, DrawIndFn, 0, 0, c, b, o)
}
void STDMETHODCALLTYPE DhDrawInstancedIndirect(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) {
  FD_DRAW_BODY(fdexport::kDkInstancedIndirect, DrawIndFn, 0, 0, c, b, o)
}
#undef FD_DRAW_BODY
void* DrawHookOf(int k) {
  static void* const hooks[fdexport::kDkCount] = {
      reinterpret_cast<void*>(&DhDraw),          reinterpret_cast<void*>(&DhDrawIndexed),
      reinterpret_cast<void*>(&DhDrawInstanced), reinterpret_cast<void*>(&DhDrawIndexedInstanced),
      reinterpret_cast<void*>(&DhDrawAuto),      reinterpret_cast<void*>(&DhDrawIndexedInstancedIndirect),
      reinterpret_cast<void*>(&DhDrawInstancedIndirect)};
  return hooks[k];
}
// Into the current arm (g_armTable); not with another module's hooks in the
// table, and not into the forward cockpit pass's own arm (it wants no draws).
void ArmDraws() {
  void** vt = g_armTable;
  if (g_drawArmed || !vt || g_usOnlyArm || g_fault.Stopped()) return;
  if (ForeignTableHooks()) {
    fdexport::g_drawSkipForeign++;
    return;
  }
  if (g_dSlot[0] < 0)
    for (int k = 0; k < fdexport::kDkCount; ++k) g_dSlot[k] = DcsQv_ContextSlot(fdexport::kDrawNames[k]);
  for (int k = 0; k < fdexport::kDkCount; ++k)
    if (g_dSlot[k] < 0 || vt[g_dSlot[k]] == DrawHookOf(k)) return;  // unknown slot / a stale arm
  for (int k = 0; k < fdexport::kDkCount; ++k) g_under[kUnDraw + k].Take(vt[g_dSlot[k]]), g_dOrig[k] = vt[g_dSlot[k]];
  for (int k = 0; k < fdexport::kDkCount; ++k) FdWriteSlot(&vt[g_dSlot[k]], DrawHookOf(k));
  g_drawArmed = true;
  fdexport::g_drawArms++;
}
void DisarmDraws() {
  void** vt = g_armTable;
  if (!g_drawArmed || !vt) return;
  g_drawArmed = false;
  bool lost = false;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    if (vt[g_dSlot[k]] == DrawHookOf(k))
      FdWriteSlot(&vt[g_dSlot[k]], g_dOrig[k]);
    else
      lost = true;  // d3d11 switched it after our last re-arm: its entry stays
    g_dOrig[k] = g_under[kUnDraw + k].Rest(g_dOrig[k]);
  }
  if (lost) fdexport::g_drawLost++;
}
void InPassRearm() {
  UsRearm();
  DrawRearm();
}

// d3d11 toggles 24 draw / copy / update / clear entries of the immediate
// context's table whenever it flushes on a call that is not one of them
// (offline, WARP and this PC's hardware driver, 2026-10-13: Flush,
// ExecuteCommandList, GetData, a Map that has to wait; the toggle writes
// "after flush" variants into the 24 slots, the first call through any of
// them writes the normal ones back; command-buffer-full submissions inside a
// draw or upload toggle nothing). Between the toggle and our next re-arm
// point every upload and draw goes past our hooks: the first one after it
// always (it is d3d11's "after flush" entry itself), the rest until an OM /
// viewport call (overlay passes: about 80 effect uploads per pass and almost
// no OM calls). Flush, Map and GetData are not among the 24: they are hooked
// with the OM / viewport entries of every in-pass arm (toggle points), and
// ExecuteCommandList is reported by the split filter's hook (or our recorders
// after their own). After one of them, when the upload entry shows the toggle:
// the table is put back to its normal state right away by one private 16-byte
// upload through d3d11's current entry (the "after flush" variant restores
// the normal 24), then our entries are re-armed on it. An arm taken on a
// table still in the after-flush state (a toggle between passes: DLSS, the
// runtime) is normalized the same way first.
using FlushFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                         D3D11_MAPPED_SUBRESOURCE*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT);
// Toggle points: Flush, Map, GetData (seen toggling offline and live) in every in-pass arm. In the overlay
// passes also the state calls DCS's effects make between two draws (live 2026-10-13, probed one by one: the
// table was found toggled right after IASetVertexBuffers, PSSetShaderResources, IASetIndexBuffer,
// VSSetShaderResources, GSSetShader, i.e. d3d11 submits inside them; with only the draws and Flush / Map /
// GetData re-arming, ~3 % of the frames still drew symbols at the boosted eye; with those five, view 0's
// overlay pass still lost the arm mid-pass in ~6 % of its frames: every state call an effect makes is hooked
// now, none of them a toggled entry) and the
// draws themselves (CockpitIpdOverlayBegin). Only in the overlay arms: the G-buffer arms make thousands of
// such calls per frame.
enum TogglePoint {
  // Basic (every in-pass arm): Flush, Map, GetData, Unmap (R32: the cpu path's observer reads a mapped
  // constant buffer at its Unmap).
  kTpFlush = 0, kTpMap, kTpGetData, kTpUnmap, kTpBasic,
  kTpPSSetSRV = kTpBasic, kTpVSSetSRV, kTpIASetVB, kTpIASetIB, kTpGSSetShader, kTpBegin, kTpEnd, kTpVSSetCB,
  kTpPSSetCB, kTpPSSetShader, kTpVSSetShader, kTpPSSetSamplers, kTpVSSetSamplers, kTpIASetLayout, kTpIASetTopo,
  kTpGSSetSRV, kTpOMSetBlend, kTpOMSetDepth, kTpRSSetState,
  // R32 4.5: the remaining state calls of an effect between two draws, none of them among d3d11's 22 toggled
  // entries (probed on this PC's driver and on WARP, 2026-10-13: every draw / dispatch / copy / update / clear /
  // resolve / GenerateMips entry toggles, so CopySubresourceRegion and the clears cannot be toggle points: they are
  // toggled entries themselves, and the first call through one writes d3d11's normal entries back, which the next
  // toggle point now repairs).
  kTpVSSetCB1, kTpPSSetCB1, kTpGSSetCB1, kTpRSSetScissor, kTpGSSetCB, kTpGSSetSamplers, kTpCount
};
const char* const kTpNames[kTpCount] = {"Flush",               "Map",                "GetData",
                                        "Unmap",                "PSSetShaderResources", "VSSetShaderResources", "IASetVertexBuffers",
                                        "IASetIndexBuffer",     "GSSetShader",          "Begin",
                                        "End",                  "VSSetConstantBuffers", "PSSetConstantBuffers",
                                        "PSSetShader",          "VSSetShader",          "PSSetSamplers",
                                        "VSSetSamplers",        "IASetInputLayout",     "IASetPrimitiveTopology",
                                        "GSSetShaderResources", "OMSetBlendState",      "OMSetDepthStencilState",
                                        "RSSetState",           "VSSetConstantBuffers1", "PSSetConstantBuffers1",
                                        "GSSetConstantBuffers1", "RSSetScissorRects",   "GSSetConstantBuffers",
                                        "GSSetSamplers"};
void* g_tpOrig[kTpCount] = {};
static_assert(kUnDraw - kUnTp == kTpBasic, "the basic points go over another program's hook, the others over d3d11's entry only");
int g_tpSlot[kTpCount] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
                          -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static_assert(kTpCount == 29, "g_tpSlot's initializer");
bool g_tpExtended = false;  // the next ArmOmEntries also takes the overlay passes' state-call toggle points
bool g_tpCk = false;        // the next ArmOmEntries is cockpit ipd's: R32's Unmap toggle point too (R32 r3)
bool g_tpAddedUnmap = false;  // the Unmap point added to another feature's arm for a nested cockpit pass
bool g_tpArmed[kTpCount] = {};
std::atomic<uint64_t> g_tpHits[kTpCount] = {};  // the table found toggled right after this call
// R32 4.5: the arm found "normal, not ours" right after this call (d3d11 had toggled the table and the first call
// through a toggled entry wrote its normal entries over our hooks; UsToggled cannot see that state), repaired there.
std::atomic<uint64_t> g_tpNormalRepair[kTpCount] = {};
void* TogglePointHook(int k);  // below
ID3D11Buffer* g_tinyCb = nullptr;   // our 16-byte constant buffer for the normalizing upload
ID3D11Device* g_tinyDev = nullptr;  // its device (identity)
// The table holds d3d11's "after flush" upload entry (neither ours nor the learned normal one).
bool UsToggled(void** vt) {
  void* cur = vt[g_usSlot];
  return g_usNormal && cur != reinterpret_cast<void*>(&UsHook) && cur != g_usNormal;
}
// R32 4.5 (the hole UsToggled leaves): d3d11's toggle writes its "after flush" entries into its 22 toggled slots,
// and the first call through any of them writes the NORMAL entries back into all of them. After that one call the
// table looks normal (UsToggled false) while our upload / draw hooks are gone for the rest of the pass (probe
// r32 tog.cpp, this PC's driver and WARP). True when an entry our current arm holds is not ours any more.
bool ArmNotOurs(void** vt) {
  if (!vt || vt != g_armTable) return false;
  if (g_usArmed && (vt[g_usSlot] != reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] != reinterpret_cast<void*>(&Us1Hook)))
    return true;
  if (g_drawArmed)
    for (int k = 0; k < fdexport::kDkCount; ++k)
      if (g_dSlot[k] >= 0 && vt[g_dSlot[k]] != DrawHookOf(k)) return true;
  return false;
}
extern int g_cpView;  // R47 (colour pass, below): a ToneMappingPass armed, its tone-map draw still to come
extern int g_szView;  // [Color] StarSize (below): the view of the open star pass, -1 none
// A toggle point found the arm "normal, not ours": put back right there (counted per call, so the live run names
// the call d3d11 submits in).
void RepairNormal(int point) {
  if (point >= 0 && point < kTpCount) g_tpNormalRepair[point]++;
  ckipd::g_st.tpNormalRepair++;
  InPassRearm();
}
// One private upload through d3d11's current UpdateSubresource entry (render thread, DCS's context).
void NormalizeTable(void** vt) {
  State& s = g_s;
  if (!s.ctx || !vt || g_usSlot < 0) return;
  {
    ID3D11Device* dev = nullptr;
    s.ctx->GetDevice(&dev);
    if (dev != g_tinyDev && g_tinyCb) {  // another device (a new DCS device, tests): its own buffer
      g_tinyCb->Release();
      g_tinyCb = nullptr;
    }
    if (!g_tinyCb && dev) {
      D3D11_BUFFER_DESC d{};
      d.ByteWidth = 16;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      dev->CreateBuffer(&d, nullptr, &g_tinyCb);
    }
    g_tinyDev = g_tinyCb ? dev : nullptr;  // identity only
    if (dev) dev->Release();
    if (!g_tinyCb) return;
  }
  static const float kZero[4] = {};
  void* cur = vt[g_usSlot];
  UsFn fn = cur == reinterpret_cast<void*>(&UsHook) ? g_usOrig : reinterpret_cast<UsFn>(cur);
  if (!fn) return;
  fn(s.ctx, g_tinyCb, 0, nullptr, kZero, 0, 0);
  ckipd::g_st.tblNormalized++;
  // A slot that did not change on a call is d3d11's normal entry (another table set: learned anew).
  if (vt[g_usSlot] == cur && cur != reinterpret_cast<void*>(&UsHook)) {
    g_usNormal = cur;
    g_us1Normal = vt[g_us1Slot];
  }
}
// r2-nodlss5: d3d11 can leave the WHOLE table in a "first call" state. After a SwapDeviceContextState round trip (the
// state save / restore a middleware such as NGX's D3D11 DLSS makes around its work; DCS evaluates its own DLSS on the
// route without the Cheeky layer) each of the context's entries holds a variant whose first call, a getter included,
// writes d3d11's normal entries into all of them (offline probe 2026-11-23, this PC's driver and WARP, unprotected and
// multithread protected: an upload puts back only the 22 toggled draw / copy / update entries, and a draw hook armed
// after it was gone at the pass's first state call; the colour pass's "draw bypassed the hook" on that route). One
// getter through d3d11's current entry re-validates every entry and changes no state. Called before an arm writes
// any entry (ArmOm; early_shaders.h Normalize); counted when it changed the table.
std::atomic<uint64_t> g_tblRevalidated{0};
void RevalidateTable(ID3D11DeviceContext* c) {
  if (!c) return;
  void** vt = *reinterpret_cast<void***>(c);
  static const int ps = DcsQv_ContextSlot("PSSetShaderResources");  // not among the 22 toggled entries
  void* const before = ps >= 0 ? vt[ps] : nullptr;
  D3D11_PRIMITIVE_TOPOLOGY t;
  c->IAGetPrimitiveTopology(&t);
  if (ps >= 0 && vt[ps] != before) g_tblRevalidated.fetch_add(1, std::memory_order_relaxed);
}
// After a toggle point on DCS's context while an arm of ours is held (render
// thread). sure: the call always toggles (Flush, ExecuteCommandList); else
// only a table that shows the toggle is repaired (Map / GetData usually do not).
void AfterToggle(bool sure, int point = -1) {
  void** vt = g_armTable;
  if (!vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt || g_fault.Stopped()) return;
  const bool toggled = UsToggled(vt);
  if (toggled && point >= 0 && point < kTpCount) g_tpHits[point]++;
  if (toggled) g_togglePrev[g_lastCall < 32 ? g_lastCall : 31]++;
  if (point >= 0) g_lastCall = 10 + point;
  if (!toggled && !(sure && !g_usNormal)) {
    // (Reported twice for one ExecuteCommandList when the split filter's hook and a recorder both report it: the
    // second finds our hook back in the slot and does nothing more.)
    if (sure)
      InPassRearm();
    else if ((CkArm() || g_szView >= 0 || (g_cpView >= 0 && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2))) &&
             ArmNotOurs(vt))  // R47: the colour pass's tone-map arm too; [Color] StarSize
      RepairNormal(point);  // R32 4.5: a toggled entry was called since the toggle: normal entries over our hooks
    return;
  }
  ckipd::g_st.tblToggles++;
  if (ckipd::t_cls == ckipd::kClsOvl) ckipd::g_st.ovlToggles++;
  if (g_usArmed || g_drawArmed) NormalizeTable(vt);
  InPassRearm();
}
// R94 text only. An unobserved table switch can otherwise hide every upload
// through the end of the replay. Only maintain the current pass's own arm.
unsigned HelmetTraceArm(bool repair) {
  symtr::TraceCost cost;
  void** vt = g_armTable;
  if (ckipd::t_cls != ckipd::kClsOvl || !g_usArmed || !g_drawArmed || !vt || !g_s.ctx ||
      *reinterpret_cast<void***>(g_s.ctx) != vt || g_fault.Stopped()) return 0;
  if (!ArmNotOurs(vt)) return 1;
  if (!repair || ForeignTableHooks()) return 0;
  AfterToggle(false, -1);
  return ArmNotOurs(vt) ? 0 : 2;
}
void AfterToggleSeh(bool sure, int point = -1) {
  __try {
    AfterToggle(sure, point);
  } __except (FaultNote(GetExceptionInformation(), kFaultToggle)) {
    g_fault = true;
  }
}
inline bool OnRenderCtx(ID3D11DeviceContext* c) {
  if (!HookMine(c)) return false;
  if (GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) return true;
  ckipd::g_st.tpOtherThread++;  // a toggle point on DCS's context from another thread (not repaired here)
  return false;
}
void STDMETHODCALLTYPE FlushHook(ID3D11DeviceContext* c) {
  FD_CAME_BACK(kUnTp + kTpFlush, g_tpSlot[kTpFlush], FlushFn, g_tpOrig[kTpFlush], c, , c)
  HookBusy busy;
  {
    const d3ds::Below below(g_under[kUnTp + kTpFlush], t_below[kUnTp + kTpFlush]);
    reinterpret_cast<FlushFn>(g_tpOrig[kTpFlush])(c);
  }
  if (OnRenderCtx(c)) AfterToggleSeh(true, kTpFlush);
}
void TpAfter(ID3D11DeviceContext* c, int k);  // below
HRESULT STDMETHODCALLTYPE MapHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                                  D3D11_MAPPED_SUBRESOURCE* m) {
  FD_CAME_BACK(kUnTp + kTpMap, g_tpSlot[kTpMap], MapFn, g_tpOrig[kTpMap], c, E_FAIL, c, r, sub, type, flags, m)
  HookBusy busy;
  const HRESULT hr = [&] {
    const d3ds::Below below(g_under[kUnTp + kTpMap], t_below[kUnTp + kTpMap]);
    return reinterpret_cast<MapFn>(g_tpOrig[kTpMap])(c, r, sub, type, flags, m);
  }();
  if (OnRenderCtx(c)) {
    if (ckipd::t_cls == ckipd::kClsOvl && SUCCEEDED(hr)) ckipd::OvlNoteMap(r, sub, type, m);  // diagnostic; cpu observer
    AfterToggleSeh(false, kTpMap);
  }
  return hr;
}
// Unmap: a toggle point like the state calls; a constant buffer an open overlay pass mapped for writing is
// observed first (the cpu path's learner: DCS's bytes as written).
void STDMETHODCALLTYPE UnmapHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub) {
  FD_CAME_BACK(kUnTp + kTpUnmap, g_tpSlot[kTpUnmap], void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT), g_tpOrig[kTpUnmap], c, , c, r, sub)
  HookBusy busy;
  // Only the render thread's own Unmap (R32 r3: another thread's Unmap of DCS's context, with an overlay pass
  // open on the render thread, must not consume or observe that pass's mapping).
  if (ckipd::t_cls == ckipd::kClsOvl && HookMine(c) &&
      GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed))
    ckipd::OvlNoteUnmap(r, sub);
  {
    const d3ds::Below below(g_under[kUnTp + kTpUnmap], t_below[kUnTp + kTpUnmap]);
    reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT)>(g_tpOrig[kTpUnmap])(c, r, sub);
  }
  if (HookMine(c)) TpAfter(c, kTpUnmap);
}
HRESULT STDMETHODCALLTYPE GetDataHook(ID3D11DeviceContext* c, ID3D11Asynchronous* a, void* d, UINT n, UINT flags) {
  FD_CAME_BACK(kUnTp + kTpGetData, g_tpSlot[kTpGetData], GetDataFn, g_tpOrig[kTpGetData], c, E_FAIL, c, a, d, n, flags)
  HookBusy busy;
  const HRESULT hr = [&] {
    const d3ds::Below below(g_under[kUnTp + kTpGetData], t_below[kUnTp + kTpGetData]);
    return reinterpret_cast<GetDataFn>(g_tpOrig[kTpGetData])(c, a, d, n, flags);
  }();
  if (HookMine(c)) g_lastCall = 10 + kTpGetData;
  if (OnRenderCtx(c)) AfterToggleSeh(false, kTpGetData);
  return hr;
}
// After a state-call toggle point on DCS's context (R32 4.5): a table that shows the toggle is normalized and
// re-armed (AfterToggle); one whose arm is "normal, not ours" (a toggled entry was called since the toggle, which
// wrote d3d11's normal entries over our hooks: UsToggled cannot see it) is re-armed too (RepairNormal). Before
// 2026-10-13 only the first case was repaired, so after one draw or upload the rest of the pass went past us.
void TpAfter(ID3D11DeviceContext* c, int k) {
  void** vt = *reinterpret_cast<void***>(c);
  const bool tog = UsToggled(vt);
  const bool cpRep = g_cpView >= 0 && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2);  // R47
  if ((tog || ((CkArm() || cpRep || g_szView >= 0) && ArmNotOurs(vt))) && OnRenderCtx(c)) {
    if (tog) {
      AfterToggleSeh(false, k);
    } else {
      __try {
        RepairNormal(k);
      } __except (FaultNote(GetExceptionInformation(), kFaultRepair)) {
        g_fault = true;
      }
    }
  }
  g_lastCall = 10 + k;
}
#define FD_TP_HOOK(NAME, K, PARAMS, ARGS)                                              \
  void STDMETHODCALLTYPE NAME PARAMS {                                                \
    HookBusy busy;                                                                    \
    using Fn = void(STDMETHODCALLTYPE*) PARAMS;                                       \
    reinterpret_cast<Fn>(g_tpOrig[K]) ARGS;                                           \
    if (HookMine(c)) TpAfter(c, K);                                                   \
  }
FD_TP_HOOK(TpPSSetSRV, kTpPSSetSRV, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v),
           (c, s0, n, v))
FD_TP_HOOK(TpVSSetSRV, kTpVSSetSRV, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v),
           (c, s0, n, v))
FD_TP_HOOK(TpIASetVB, kTpIASetVB,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* st, const UINT* of),
           (c, s0, n, b, st, of))
FD_TP_HOOK(TpIASetIB, kTpIASetIB, (ID3D11DeviceContext * c, ID3D11Buffer * b, DXGI_FORMAT f, UINT o), (c, b, f, o))
FD_TP_HOOK(TpBegin, kTpBegin, (ID3D11DeviceContext * c, ID3D11Asynchronous * a), (c, a))
FD_TP_HOOK(TpEnd, kTpEnd, (ID3D11DeviceContext * c, ID3D11Asynchronous * a), (c, a))
FD_TP_HOOK(TpVSSetCB, kTpVSSetCB, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b), (c, s0, n, b))
FD_TP_HOOK(TpPSSetCB, kTpPSSetCB, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b), (c, s0, n, b))
FD_TP_HOOK(TpPSSetShader, kTpPSSetShader,
           (ID3D11DeviceContext * c, ID3D11PixelShader * sh, ID3D11ClassInstance* const* ci, UINT n), (c, sh, ci, n))
FD_TP_HOOK(TpVSSetShader, kTpVSSetShader,
           (ID3D11DeviceContext * c, ID3D11VertexShader * sh, ID3D11ClassInstance* const* ci, UINT n), (c, sh, ci, n))
FD_TP_HOOK(TpPSSetSamplers, kTpPSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
FD_TP_HOOK(TpVSSetSamplers, kTpVSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
FD_TP_HOOK(TpIASetLayout, kTpIASetLayout, (ID3D11DeviceContext * c, ID3D11InputLayout * l), (c, l))
FD_TP_HOOK(TpIASetTopo, kTpIASetTopo, (ID3D11DeviceContext * c, D3D11_PRIMITIVE_TOPOLOGY t), (c, t))
FD_TP_HOOK(TpOMSetBlend, kTpOMSetBlend, (ID3D11DeviceContext * c, ID3D11BlendState * b, const FLOAT f[4], UINT m),
           (c, b, f, m))
FD_TP_HOOK(TpOMSetDepth, kTpOMSetDepth, (ID3D11DeviceContext * c, ID3D11DepthStencilState * d, UINT r), (c, d, r))
FD_TP_HOOK(TpRSSetState, kTpRSSetState, (ID3D11DeviceContext * c, ID3D11RasterizerState * r), (c, r))
FD_TP_HOOK(TpVSSetCB1, kTpVSSetCB1,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m),
           (c, s0, n, b, f, m))
FD_TP_HOOK(TpPSSetCB1, kTpPSSetCB1,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m),
           (c, s0, n, b, f, m))
FD_TP_HOOK(TpRSSetScissor, kTpRSSetScissor, (ID3D11DeviceContext * c, UINT n, const D3D11_RECT* r), (c, n, r))
FD_TP_HOOK(TpGSSetSamplers, kTpGSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
#undef FD_TP_HOOK
// The geometry stage's setters: toggle points as the others, and in an open star pass ([Color] StarSize, star_size.h) where DCS's star
// shader is replaced and our two slots are kept.
inline bool StarHere(ID3D11DeviceContext* c) {
  return g_szView >= 0 && !starsz::g_busy && HookMine(c) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed);
}
inline void StarSlots(ID3D11DeviceContext* c, UINT s0, UINT n, UINT slot) {
  if (starsz::g_held.on && s0 <= slot && slot - s0 < n && StarHere(c)) starsz::Guarded([&] { starsz::KeepSlots(c); });
}
void STDMETHODCALLTYPE TpGSSetShader(ID3D11DeviceContext* c, ID3D11GeometryShader* g, ID3D11ClassInstance* const* ci, UINT n) {
  HookBusy busy;
  bool done = false;
  if (StarHere(c)) starsz::Guarded([&] { done = starsz::SetGs(c, g, ci, n, g_szView, g_s.frame); });
  if (!done) reinterpret_cast<decltype(&TpGSSetShader)>(g_tpOrig[kTpGSSetShader])(c, g, ci, n);
  if (HookMine(c)) TpAfter(c, kTpGSSetShader);
}
void STDMETHODCALLTYPE TpGSSetSRV(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetSRV)>(g_tpOrig[kTpGSSetSRV])(c, s0, n, v);
  StarSlots(c, s0, n, starsz::kSrvSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetSRV);
}
void STDMETHODCALLTYPE TpGSSetCB(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11Buffer* const* b) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetCB)>(g_tpOrig[kTpGSSetCB])(c, s0, n, b);
  StarSlots(c, s0, n, starsz::kCbSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetCB);
}
void STDMETHODCALLTYPE TpGSSetCB1(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetCB1)>(g_tpOrig[kTpGSSetCB1])(c, s0, n, b, f, m);
  StarSlots(c, s0, n, starsz::kCbSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetCB1);
}
void* TogglePointHook(int k) {
  static void* const hooks[kTpCount] = {
      reinterpret_cast<void*>(&FlushHook),  reinterpret_cast<void*>(&MapHook),     reinterpret_cast<void*>(&GetDataHook),
      reinterpret_cast<void*>(&UnmapHook),  reinterpret_cast<void*>(&TpPSSetSRV), reinterpret_cast<void*>(&TpVSSetSRV),  reinterpret_cast<void*>(&TpIASetVB),
      reinterpret_cast<void*>(&TpIASetIB),  reinterpret_cast<void*>(&TpGSSetShader), reinterpret_cast<void*>(&TpBegin),
      reinterpret_cast<void*>(&TpEnd),      reinterpret_cast<void*>(&TpVSSetCB),   reinterpret_cast<void*>(&TpPSSetCB),
      reinterpret_cast<void*>(&TpPSSetShader), reinterpret_cast<void*>(&TpVSSetShader),
      reinterpret_cast<void*>(&TpPSSetSamplers), reinterpret_cast<void*>(&TpVSSetSamplers),
      reinterpret_cast<void*>(&TpIASetLayout), reinterpret_cast<void*>(&TpIASetTopo),
      reinterpret_cast<void*>(&TpGSSetSRV), reinterpret_cast<void*>(&TpOMSetBlend),
      reinterpret_cast<void*>(&TpOMSetDepth), reinterpret_cast<void*>(&TpRSSetState),
      reinterpret_cast<void*>(&TpVSSetCB1), reinterpret_cast<void*>(&TpPSSetCB1), reinterpret_cast<void*>(&TpGSSetCB1),
      reinterpret_cast<void*>(&TpRSSetScissor), reinterpret_cast<void*>(&TpGSSetCB),
      reinterpret_cast<void*>(&TpGSSetSamplers)};
  return hooks[k];
}
// The split filter's ExecuteCommandList hook (or a recorder after its own) on DCS's immediate context.
void AfterEclEntry(void* ctx) {
  HookBusy busy;  // before the stop is read (OnRenderCtx)
  if (!OnRenderCtx(static_cast<ID3D11DeviceContext*>(ctx))) return;
  AfterToggleSeh(true, -1);
}
