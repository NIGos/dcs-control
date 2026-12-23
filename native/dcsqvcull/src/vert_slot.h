// One owner for MetaMaterial_VertInstancer2 vt[8]: the item call of DCS's third class of terrain items (up to two instanced draws an item, not indexed,
// their arguments in InstanceManager2's second argument buffer). terrain_slots.h has the slots of the other two classes. Found by RTTI name and masked
// hash (resolve/manifest_gen.h kLeverVertItems); render-stage code, outside the zone check. Nothing is installed while nobody asks.
//   tap    [Diag] VertItems (vert_items.h), measure only: wrapped around the call
//   skip   the part that may leave the call out; it stands inside the tap, right before DCS's function
// Worker: Set, Clear, Held. Included once from main.cpp (main/features.inc) after terrain_items.h, inside its anonymous namespace.
#pragma once

namespace vslot {

using tslots::MatFn;
using Part = void (*)(MatFn next, void* mat, void* item, void* ctx, void* r);

struct Slots {
  slotres::Slot item;              // vt[8]
  const void* vtMgr = nullptr;     // InstanceManager2's vtable
  const void *loaded = nullptr, *args = nullptr;  // ... its verified vt[31] and vt[36]
};
MatFn g_orig = nullptr;
slotres::Slot g_slot;  // set while installed
std::atomic<Part> g_tap{nullptr}, g_skip{nullptr};
std::atomic<int> g_inHook{0};

void __fastcall Through(void* mat, void* item, void* ctx, void* r) {
  if (const Part p = g_skip.load(std::memory_order_acquire)) return p(g_orig, mat, item, ctx, r);
  g_orig(mat, item, ctx, r);
}
void __fastcall Hook(void* mat, void* item, void* ctx, void* r) {
  g_inHook.fetch_add(1);  // before the parts are read: Drain waits for this
  if (const Part p = g_tap.load()) p(&Through, mat, item, ctx, r);
  else Through(mat, item, ctx, r);
  g_inHook.fetch_sub(1);
}

// The slot and what stands beside it in engine `e` for image etg. nullptr, else why not.
const char* ResolveIn(resolve::Engine& e, const uint8_t* etg, Slots* out, std::string* keep) {
  namespace rg = resolve::gen;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, rg::kLeverVertItems, bases, keep)) return why;
  out->item = slotres::At(e, etg, rg::ETG_vertInstancerRender);
  if (!out->item.ok()) return "the slot has no write grant";
  out->vtMgr = etg + e.Dep(rg::ETG_periphLodVtbl).rva;
  out->loaded = etg + e.Dep(rg::ETG_im2VertLoaded).rva, out->args = etg + e.Dep(rg::ETG_im2VertArgs).rva;
  return nullptr;
}
bool Installed() { return g_slot.slot != nullptr; }
bool Held() { return tslots::Holds(g_slot.slot, reinterpret_cast<void*>(&Hook)); }
bool Drain(int waitMs) {  // false: a call is still in after waitMs
  for (int i = 0; g_inHook.load(); ++i) {
    if (i >= waitMs) return false;
    Sleep(1);
  }
  return true;
}
void Unhook() {  // the slot is written only while it reads as this hook (terrain_slots.h Unhook)
  if (Held()) UnhookSlot(g_slot.slot, g_slot.fn);
  g_slot = slotres::Slot{};
}
std::string Install(Slots* out) {
  if (qvexit::g_exiting.load()) return "DCS is closing";
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!etg) return "edterrainGraphics41.dll not loaded";
  const tslots::Pin pin(etg);
  if (!pin.m[0]) return "the terrain module is being unloaded";
  std::string keep;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    if (const char* why = ResolveIn(resolve::payload::Get(), etg, out, &keep)) return why;
  }
  if (Installed() && Held()) return "";
  g_slot = slotres::Slot{};
  if (!tslots::Holds(out->item.slot, out->item.fn)) return "the slot does not hold DCS's verified function";
  if (reinterpret_cast<void*>(g_orig) != out->item.fn) g_orig = reinterpret_cast<MatFn>(out->item.fn);  // a late call may still read it
  void* was = nullptr;
  if (!slotres::Hook(out->item, reinterpret_cast<void*>(&Hook), &was)) return "the slot could not be written";
  g_slot = out->item;
  if (was != out->item.fn) return Unhook(), "the slot changed meanwhile";
  return "";
}
// A part in; "" or why not. The parts are set once their own state is ready.
std::string Set(std::atomic<Part>& at, Part p, Slots* out) {
  const std::string why = Install(out);
  if (why.empty()) at = p;
  return why;
}
// A part out, and the hook with the last one. True: no call of it is running any more.
bool Clear(std::atomic<Part>& at, int waitMs = 500) {
  at = nullptr;
  if (!g_tap.load() && !g_skip.load() && Installed()) Unhook();
  if (!Drain(waitMs)) return false;
  Sleep(20);  // a thread between the slot read and the count
  return Drain(waitMs);
}

}  // namespace vslot
