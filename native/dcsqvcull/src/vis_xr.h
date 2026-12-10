// DCS's OpenXR dispatch table through the content-gated resolver (update-robust plan, wave 0 reference port).
//
// Before: frame_start.h's kVisBuilds picked a column of RVAs by Visualizer.dll's PE stamp (plus the getter's lea byte
// for byte) and each caller checked its trampoline's 11 bytes at that column's RVA; DCS 2.9.33's restamp refused them
// all although no byte had changed. Now (resolve/manifest_gen.h, Visualizer deps):
//   - the instance getter (Visualizer's OpenXR instance lookup) is found by its head pattern, unique, and verified by
//     its .pdata extent and masked hash; the static-instance getter is its E8 target, verified the same way;
//   - the instance static is the RIP target of that getter's lea, in writable data, its init guard at +8 agreeing in
//     every other use;
//   - each dispatch index a lever hooks is reached through its own trampoline (lea; call getter; mov rN, [rax+DISP];
//     mov rax, [rN+index*8]), found by pattern, unique, its call checked to reach the verified getter;
//   - DISP, the instance's dispatch-table field, is read from those trampolines and from every other trampoline of
//     the getter (39 on 2.9.33): they must all agree. It is learnt, not assumed (0x48 on every build so far).
// The table itself is heap memory reached through the verified static: the slot a lever hooks is a Grant derived
// from the static's (ledger.h), so only resolve::ledger::HookSlot can write it.
// Included from main/features.inc before frame_start.h.
#pragma once

#include <mutex>
#include <string>

#include "resolve/payload.h"

namespace visxr {

namespace rg = resolve::gen;

// The four levers that hook the table, and the highest dispatch index any of them reads.
enum Lever : uint16_t {
  kCockpitMask = rg::kLeverCockpitMaskXr,     // xrEndFrame (35)
  kContentTime = rg::kLeverContentTimeXr,     // xrLocateViews (36)
  kFrameStart = rg::kLeverFrameStartXr,       // xrWaitFrame, xrBeginFrame, xrAcquire/WaitSwapchainImage
  kFrameTimeline = rg::kLeverFrameTimelineXr  // xrWait/Begin/EndFrame, xrLocateViews, xrLocateSpace, xrCreateReferenceSpace
};
constexpr int kTableSlots = 64;  // XrGeneratedDispatchTable entries the grant covers (the levers use 15..36)

inline bool g_logged[rg::kLeverCount] = {};

inline void** ReadPtrGuarded(const void* p) {
  __try {
    return *static_cast<void** const*>(p);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

// The OpenXR dispatch table for `lever` (a grant over its first kTableSlots entries), or an empty grant and *why:
//   *permanent = true  the lever is refused on this Visualizer.dll (a dependency not verified);
//   *permanent = false no instance yet (no VR session): ask again later.
inline resolve::Grant Dispatch(const uint8_t* vis, uint16_t lever, std::string* why, bool* permanent) {
  *permanent = true;
  if (!vis) {
    *why = "Visualizer.dll not loaded";
    *permanent = false;
    return resolve::Grant();
  }
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  resolve::Engine& e = resolve::payload::Get();
  e.ResolveModule(rg::kVisualizer, vis);
  const resolve::Engine::Decision d = e.Lever(lever);
  if (!d.ready) {
    *why = d.line;
    if (!g_logged[lever] && resolve::g_log) resolve::g_log(d.line.c_str());
    g_logged[lever] = true;
    return resolve::Grant();
  }
  const resolve::Grant st = e.GrantFor(rg::VIS_instanceStatic, 0, 8);
  uint8_t* inst = reinterpret_cast<uint8_t*>(ReadPtrGuarded(st.data()));
  const int64_t off = e.Dep(rg::VIS_dispatchField).value;
  void** disp = inst && off >= 0 && off < 0x1000 ? ReadPtrGuarded(inst + off) : nullptr;
  if (!disp) {
    *why = "OpenXR dispatch table not found (no VR session yet)";
    *permanent = false;
    return resolve::Grant();
  }
  return st.Derive(disp, kTableSlots * sizeof(void*));
}

// Entry `index` of the table (a grant of one pointer).
inline resolve::Grant Slot(const resolve::Grant& table, int index) {
  return index >= 0 && index < kTableSlots ? table.Sub(static_cast<size_t>(index) * sizeof(void*), sizeof(void*))
                                           : resolve::Grant();
}

// The analysed RVA of the instance static on this Visualizer.dll (0: not resolved), for log lines.
inline uint32_t InstanceStaticRva() {
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  const resolve::Outcome& o = resolve::payload::Get().Dep(rg::VIS_instanceStatic);
  return o.state == resolve::State::Verified ? o.rva : 0;
}

}  // namespace visxr
