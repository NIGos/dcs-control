// What DCS Control's frame generation (OFXR, the layer below this one) does with the frame.
#pragma once
#include <windows.h>

namespace dcsvr {

// Native: frame generation is paused by its key or in the app. Nobody joins the two layers of foveated frame generation
// then, and not every runtime shows them as one picture (Virtual Desktop: the periphery black, GitHub #113).
// False without the layer, or with one that has no such mode. The module is held only while it is asked.
inline bool FrameGenerationPaused() {
    HMODULE layer = nullptr;
    if (!GetModuleHandleExW(0, L"XR_APILAYER_XRFrameBridge_diagnostic.dll", &layer)) return false;
    const auto mode = reinterpret_cast<int (*)()>(GetProcAddress(layer, "OFXR_FgModeV1"));
    const bool paused = mode && (mode() & 1);
    FreeLibrary(layer);
    return paused;
}

} // namespace dcsvr
