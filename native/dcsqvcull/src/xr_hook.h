// This payload's hooks on entries of DCS's OpenXR dispatch table (cockpit_mask.h, frame_start.h, frame_timeline.h): is an
// entry still ours, and taking a hook out. The loader registry keeps one true original per entry (SlotOriginal), so an
// entry another hook has taken since is no longer ours: it is reported lost, and left alone at the uninstall.
namespace xrhook {

inline bool Holds(void** slot, void* hook) { return slot && hook && *slot == hook; }

// slot may be null (nothing was hooked there).
inline void Unhook(void** slot, void* hook, void* orig) {
  if (slot && *slot == hook) UnhookSlot(slot, orig);
}

}  // namespace xrhook
