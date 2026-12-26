// The in-flight keys: one rule for every native part that reads them (the engine module with its 3D audio, pupil shift,
// Quad Views, OFXR, Cheeky), so a press that works for one works for all. Each has this same text
// (scripts/contracts.json). A key is saved as "virtual-key:modifiers", the modifiers Ctrl 1, Alt 2, Shift 4, either side.
#pragma once

// As windows.h declares them, without it: its macros (near, far) are names in some of the files that include this one.
struct HWND__;
extern "C" {
__declspec(dllimport) short __stdcall GetAsyncKeyState(int);
__declspec(dllimport) HWND__* __stdcall GetForegroundWindow(void);
__declspec(dllimport) unsigned long __stdcall GetWindowThreadProcessId(HWND__*, unsigned long*);
__declspec(dllimport) unsigned long __stdcall GetCurrentProcessId(void);
}

namespace dcsvr_keys {

inline constexpr int kCtrl = 1, kAlt = 2, kShift = 4;

inline bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

struct Modifiers {
  int held = 0;
  bool altGr = false;
};

// The modifiers held; down(vk) says whether a key is. Windows sends AltGr as Right Alt with a Left Ctrl of its own, so it
// counts as Alt: AltGr+Shift+F11 is Alt+Shift+F11, and AltGr+F11 is not Ctrl+Alt+F11 (GitHub #32). A Left Ctrl pressed by
// hand with Right Alt reads the same: the two cannot be told apart.
template <class Down>
Modifiers ReadModifiers(Down down) {
  constexpr int shift = 0x10, ctrl = 0x11, alt = 0x12, leftCtrl = 0xA2, rightCtrl = 0xA3, leftAlt = 0xA4, rightAlt = 0xA5;
  const bool altGr = down(rightAlt) && down(leftCtrl) && !down(rightCtrl) && !down(leftAlt);
  return {(down(ctrl) && !altGr ? kCtrl : 0) | (down(alt) ? kAlt : 0) | (down(shift) ? kShift : 0), altGr};
}

// Exactly the saved modifiers are held. With AltGr a key saved with Ctrl and Alt is held too: a page can record AltGr so.
inline bool Match(const Modifiers& now, int saved) {
  return now.held == saved || (now.altGr && (now.held | kCtrl) == saved);
}

inline bool DcsInFront() {
  unsigned long process = 0;
  HWND__* const window = GetForegroundWindow();
  return window && GetWindowThreadProcessId(window, &process) && process == GetCurrentProcessId();
}

// The press can be meant for DCS. Shift with Ctrl or Alt, as every default key, works whatever window is in front: the
// pilot in the headset does not see which one is, and other programs hardly use such keys. A simpler key (F5, Home,
// Ctrl+C, AltGr+E) or a joystick button (saved modifiers 0) works only while DCS is in front: elsewhere it is typing.
template <class InFront>
bool ForDcs(int saved, InFront inFront) {
  return saved > kShift || inFront();
}

}  // namespace dcsvr_keys
