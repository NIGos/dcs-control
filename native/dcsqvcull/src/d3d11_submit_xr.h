// r10 (2026-12-10): the d3d11 submission thread's OpenXR section wrapper and this payload's own OpenXR dispatch hooks,
// one chain whatever the install order.
//
// [D3D] SubmitThread wraps Visualizer's OpenXR dispatch entries (13, 24..31, 33..35) in sections (d3d11_submit_wire.h
// InstallXr, at DCS's first draw on the render thread). This payload hooks some of the same entries itself: the cockpit
// mask export (35 xrEndFrame), the frame start timer (33, 34, 27, 28), the frame timeline (33..36). Before r10 those
// hooks went through the loader registry (HookSlot), which knows nothing of the wrapper (it writes the table directly):
// a hook installed after the wrapper sat in front of it and the wrapper's check killed the submission thread (flight
// 20261210-0810 cum_ramp, smoke 20261209-0932: "an OpenXR dispatch entry is no longer the section wrapper"); a hook
// installed before it ended up behind it and the hook's own check saw its slot as lost.
//
// Now every one of those hooks installs with HookXr: where the wrapper owns the entry the hook is chained behind it (the
// wrapper's next becomes the hook, the hook's original the wrapper's old next), otherwise it hooks the entry as before.
// Both orders give the same chain: wrapper -> our hook(s) -> runtime. Reaches() is the hooks' "still mine" test (the
// entry holds the hook, or the wrapper owning it calls the hook next); UnhookXr takes a hook out of either place.
// XrStillOurs (d3d11_submit_wire.h) still kills when an entry no longer holds the wrapper; with every hook of ours chained
// behind it that is another module (the kill line names it).
// The order is logged: each hook chained behind the wrapper ("OpenXR install order: ... chained behind the section
// wrapper"), and the wrapper's install says which of its entries already held our hooks (kept behind it).
// The wrapper's state lives here (included before frame_start.h) so the hooks above can see it; the rest of the
// submission thread's wiring stays in d3d11_submit_wire.h.
namespace d3dsubw {

constexpr int kXrIdx[] = {13, 24, 25, 26, 27, 28, 29, 30, 31, 33, 34, 35};
constexpr int kXrN = sizeof(kXrIdx) / sizeof(kXrIdx[0]);
constexpr int kXrSlots = 64;
void** volatile g_xrDisp = nullptr;            // the table the wrapper owns entries of (null: not installed)
std::atomic<void*> g_xrNext[kXrSlots] = {};    // what each wrapper calls next
void* g_xrMine[kXrSlots] = {};                 // the wrapper of each wrapped entry
SRWLOCK g_xrLock = SRWLOCK_INIT;               // wrapper install / uninstall against the hooks' install / uninstall

// This payload's own hooks on dispatch entries (HookXr): the install-order log and TrueNext.
struct OwnHook {
  void** slot;
  void* hook;
  void* orig;
  const char* who;
};
constexpr int kOwnMax = 32;
OwnHook g_own[kOwnMax] = {};
int g_ownN = 0;
char g_orderLine[600] = {};                    // the wrapper's install-order line (render thread), logged by the worker
std::atomic<bool> g_orderPending{false};

struct XrLockGuard {
  XrLockGuard() { AcquireSRWLockExclusive(&g_xrLock); }
  ~XrLockGuard() { ReleaseSRWLockExclusive(&g_xrLock); }
};

inline const char* XrEntryName(int i) {
  switch (i) {
    case 13: return "xrDestroySession";
    case 27: return "xrAcquireSwapchainImage";
    case 28: return "xrWaitSwapchainImage";
    case 29: return "xrReleaseSwapchainImage";
    case 33: return "xrWaitFrame";
    case 34: return "xrBeginFrame";
    case 35: return "xrEndFrame";
    case 36: return "xrLocateViews";
    default: return "";
  }
}

// The loader registry's rule behind the wrapper: one true original per entry. A next that is one of our own hooks on this
// entry is followed to what that hook calls (a second hook replaces the first behind the wrapper, as HookSlot does in
// the slot: the first sees itself displaced through Reaches and re-arms, e.g. FrameTimeline behind the cockpit mask).
inline void* TrueNext(void** slot, void* next);

// The wrapped entry index of slot (the wrapper in it now), or -1.
inline int WrappedIndex(void** slot) {
  void** const d = g_xrDisp;
  if (!d || slot < d || slot >= d + kXrSlots) return -1;
  const int i = static_cast<int>(slot - d);
  return g_xrMine[i] && *slot == g_xrMine[i] ? i : -1;
}
// The entry reaches fn first among ours: it holds fn, or the wrapper owning it calls fn next.
inline bool Reaches(void** slot, void* fn) {
  if (!slot || !fn) return false;
  if (*slot == fn) return true;
  const int i = WrappedIndex(slot);
  return i >= 0 && g_xrNext[i].load(std::memory_order_acquire) == fn;
}
// What a hook installed now would call: the wrapper's next where the wrapper owns the entry, else the loader's original.
inline void* OriginalFor(void** slot) {
  XrLockGuard l;
  const int i = WrappedIndex(slot);
  return i >= 0 ? TrueNext(slot, g_xrNext[i].load(std::memory_order_acquire)) : SlotOriginal(slot);
}
// hook behind the wrapper if it owns slot: *origOut = the wrapper's next (the hook calls it), the wrapper calls hook.
inline bool ChainBehind(void** slot, void* hook, void** origOut) {
  const int i = WrappedIndex(slot);
  if (i < 0) return false;
  if (origOut) *origOut = TrueNext(slot, g_xrNext[i].load(std::memory_order_acquire));
  g_xrNext[i].store(hook, std::memory_order_release);
  return true;
}
// hook out from behind the wrapper: its next becomes orig again. False when the wrapper does not call hook next.
inline bool Unchain(void** slot, void* hook, void* orig) {
  const int i = WrappedIndex(slot);
  if (i < 0) return false;
  void* want = hook;
  return g_xrNext[i].compare_exchange_strong(want, orig, std::memory_order_acq_rel);
}

inline bool WriteSlotRaw(void** slot, void* value) {
  DWORD old;
  if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
  InterlockedExchangePointer(slot, value);
  VirtualProtect(slot, sizeof(void*), old, &old);
  return true;
}

inline void NoteOwn(void** slot, void* hook, void* orig, const char* who) {
  for (int k = 0; k < g_ownN; ++k)
    if (g_own[k].slot == slot && g_own[k].hook == hook) {
      g_own[k].orig = orig;
      g_own[k].who = who;
      return;
    }
  if (g_ownN < kOwnMax) g_own[g_ownN++] = OwnHook{slot, hook, orig, who};
}
inline void ForgetOwn(void** slot, void* hook) {
  for (int k = 0; k < g_ownN; ++k)
    if (g_own[k].slot == slot && g_own[k].hook == hook) {
      g_own[k] = g_own[--g_ownN];
      return;
    }
}
inline const OwnHook* FindOwn(void** slot, void* hook) {
  for (int k = 0; k < g_ownN; ++k)
    if (g_own[k].slot == slot && g_own[k].hook == hook) return &g_own[k];
  return nullptr;
}
inline void* TrueNext(void** slot, void* next) {
  for (int n = 0; n < kOwnMax; ++n) {
    const OwnHook* o = FindOwn(slot, next);
    if (!o) break;
    next = o->orig;
  }
  return next;
}

// Hooks a dispatch entry: behind the wrapper when it owns the entry (*viaWrap = true), else in the slot through the
// loader registry. orig: what the hook calls (from OriginalFor, checked by the caller); with the wrapper in place it
// is taken again here, under the lock (the wrapper may have arrived since).
// write: the slot write when the wrapper does not own the entry (null: the loader registry's HookSlot).
inline bool HookXr(void** slot, void* hook, void** orig, bool* viaWrap, const char* who,
                   bool (*write)(void**, void*, void**) = nullptr) {
  bool chained = false;
  {
    XrLockGuard l;
    void* o = nullptr;
    if (ChainBehind(slot, hook, &o)) {
      *orig = o;
      chained = true;
    } else if (!(write ? write(slot, hook, nullptr) : HookSlot(slot, hook, nullptr))) {
      return false;
    }
    if (viaWrap) *viaWrap = chained;
    NoteOwn(slot, hook, *orig, who);
  }
  if (chained) {
    const int i = static_cast<int>(slot - g_xrDisp);
    Log("d3d submit: OpenXR install order: %s hook on dispatch entry %d %s chained behind the section wrapper (the "
        "wrapper was installed first): wrapper -> %s -> next",
        who, i, XrEntryName(i), who);
  }
  return true;
}
// r11 (update-robust merge): HookXr through the slot's grant (resolve/ledger.h). Refused, nothing written, when the grant
// does not cover the slot or the ledger finds it outside every registered grant; otherwise chained behind the wrapper,
// or the slot written through the ledger's write path (resolve::ledger::g_hookSlot: the loader's HookSlot, a test's
// recorder), as resolve::ledger::HookSlot does.
inline bool HookXrGranted(const resolve::Grant& slotGrant, void* hook, void** orig, bool* viaWrap, const char* who) {
  void** slot = reinterpret_cast<void**>(slotGrant.data());
  if (!slotGrant.Covers(slot, sizeof(void*)) || !resolve::ledger::Check(slot, sizeof(void*)) ||
      !resolve::ledger::g_hookSlot)
    return false;
  return HookXr(slot, hook, orig, viaWrap, who, resolve::ledger::g_hookSlot);
}
// Takes a hook out: from the slot (the loader's restore, or a raw write when it was chained and the wrapper has since
// written it back), or from behind the wrapper. Anything else in front of it: left alone (as before r10).
inline void UnhookXr(void** slot, void* hook, void* orig, bool viaWrap) {
  if (!slot) return;
  XrLockGuard l;
  ForgetOwn(slot, hook);
  if (*slot == hook) {
    if (viaWrap) WriteSlotRaw(slot, orig);
    else UnhookSlot(slot, orig);
    return;
  }
  Unchain(slot, hook, orig);
}

}  // namespace d3dsubw
