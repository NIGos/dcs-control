// View fixes: what DCS draws differently in the periphery and the focus of Quad Views because a shader measures in pixels or in the
// picture's own size. One key each, default 0, live. This file: which view is being drawn, and the lamps.
//
// The views. DCS draws four HMD views a frame (0 periphery left, 1 periphery right, 2 focus left, 3 focus right), each ending with a
// CopyToHMDPass; a frame starts at its height map or first shadow cascade (mkit::FrameTrack). View() says which one is being drawn only
// when the frame before had exactly four: plain stereo, the first frame and anything unknown are -1, and everything here is stock.
//
// [Views] LampLight. DCS's lamp vertex shaders (omni and spot) make a lamp brighter by f = 1 + distance / (lampsDoubleBrightnessDistance *
// gProj00). gProj00 is the zoom of the view, so a far lamp is up to focus/periphery gProj00 (about 3.3) times brighter in the periphery.
// The lamp's smallest size (lampsMinPixelSize) changes no light: the shader takes the growth out of the brightness again. With the key on
// the periphery's lampsDoubleBrightnessDistance is multiplied by focus gProj00 / periphery gProj00 of the same eye, so f is the focus's at
// every distance. DCS uploads its terrain constants (b11, 2176 bytes) anew in each view's TransparentDecalPass, before the lamps: the value
// is changed in a copy on its way through the guard's hook on that upload (empty_item_guard.h). No draw, no GPU cost. Of 15,960 DCS shaders
// read, 2,809 have the block and only the two lamp shaders use these two values (2.9.34). The focus's zoom is the frame before's.
//
// [Views] FarGroundShade. DCS's ambient occlusion (deferred\SSAO.fx) lifts its start point off the surface by 0.001 of its distance, a fixed angle,
// and compares it with the depth of whole pixels. A pixel of the focus is 0.0007 of the distance, one of the periphery 0.004: there the lift is too
// small and flat far ground shadows itself. With the key on the periphery's lift is at least 1.25 pixels (the larger side), so the ground is as
// clear as in the focus. early_shaders.h does it: DCS's shader is known by its output there, and the periphery's draws get our build of the same
// source with that one line changed (and the exact water skip); the focus's draws keep DCS's own object.
//
// Render thread but for Tick / Shutdown (worker).
#pragma once

namespace vfix {

enum Key : uint32_t { kLamps = 1u, kShade = 2u };
std::atomic<uint32_t> g_keys{0};  // as applied

inline void Count(std::atomic<uint64_t>& c) { c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }  // one writer: the render thread

// --- which view ------------------------------------------------------------
struct ViewTrack {
  mkit::FrameTrack frame;
  int ord = 0, last = 0;  // views ended in this frame; in the one before
  void OnTop(int kind, bool begin) {
    if (frame.OnTop(kind, begin)) last = ord, ord = 0;
    if (kind == plod::kHmd && !begin) ++ord;
  }
  int View() const { return last == 4 && ord < 4 ? ord : -1; }
};
ViewTrack g_track;

// Why a fix stayed stock: each reason is logged once a session (worker).
struct Refusal {
  std::atomic<const char*> why{nullptr};
  std::atomic<uint64_t> n{0};
  const char* said = nullptr;  // worker
  void operator()(const char* w) { why.store(w, std::memory_order_relaxed), Count(n); }
  void Log1(const char* what) {
    const char* w = why.load(std::memory_order_relaxed);
    if (w && w != said) Log("view fixes: %s left as DCS has it: %s", what, w), said = w;
  }
};

// --- the lamps -------------------------------------------------------------
constexpr int32_t kTerrainBytes = 2176;
constexpr size_t kProj = 256, kOrtho = 704, kSize = 712, kLampScale = 928, kLampMinPx = 936, kLampDouble = 952;
inline float F32(const void* p, size_t off) {
  float f;
  memcpy(&f, static_cast<const uint8_t*>(p) + off, 4);
  return f;
}
// The block is the one read in 2.9.34, of a perspective view: null and its gProj00, or why not. The ranges hold DCS's values (8 and 60) and
// a tuned one, and no neighbour of theirs (1, 9, 2, 0.002): a block moved by one value or one row is refused.
inline const char* LampBlock(const void* data, float* p00) {
  const auto in = [](float x, float a, float b) { return x >= a && x <= b; };  // false for NaN
  const float px = F32(data, kProj), py = F32(data, kProj + 20);
  uint32_t ortho;
  memcpy(&ortho, static_cast<const uint8_t*>(data) + kOrtho, 4);
  if (F32(data, kProj + 4) != 0 || F32(data, kProj + 12) != 0 || F32(data, kProj + 16) != 0 || F32(data, kProj + 28) != 0 || F32(data, kProj + 56) != 1 ||
      F32(data, kProj + 60) != 0 || !in(px, 0.05f, 100) || !in(py, 0.05f, 100) || ortho != 0)
    return "the terrain constants hold no perspective view where this build knows it";
  if (!in(F32(data, kSize), 16, 16384) || !in(F32(data, kSize + 4), 16, 16384)) return "the terrain constants hold no picture size where this build knows it";
  if (!in(F32(data, kLampScale), 0.01f, 8) || !in(F32(data, kLampScale + 4), 0.01f, 8) || !in(F32(data, kLampMinPx), 2.5f, 8.5f) || !in(F32(data, kLampDouble), 10, 1000))
    return "the lamp values of the terrain constants are not the known ones";
  *p00 = px;
  return nullptr;
}
struct Lamps {
  bool inPass = false;           // a view's TransparentDecalPass
  float focus[2] = {};           // the focus's gProj00 per eye
  uint64_t at[2] = {};           // ... and the frame it is of
  alignas(16) uint8_t block[kTerrainBytes];
};
Lamps g_lamps;
std::atomic<uint64_t> c_lamp[4]{};  // per view: blocks changed (periphery), blocks read and left (focus)
std::atomic<uint64_t> c_lampWait{0};
std::atomic<float> g_lampRatio[2]{};
Refusal g_lampNo;

// What DCS's upload of a constant buffer sends (eiguard::g_rewrite, any thread): `data` itself, or our copy with the one value changed.
const void* LampUpload(const void* data, int32_t size) {
  if (size != kTerrainBytes || !data || !g_lamps.inPass || !(g_keys.load(std::memory_order_relaxed) & kLamps)) return data;
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return data;
  const int v = g_track.View();
  if (v < 0) return data;
  float p;
  if (const char* no = LampBlock(data, &p)) return g_lampNo(no), data;
  const uint64_t now = g_track.frame.serial;
  if (v >= 2) {
    g_lamps.focus[v - 2] = p, g_lamps.at[v - 2] = now;
    return Count(c_lamp[v]), data;
  }
  if (!g_lamps.at[v] || now - g_lamps.at[v] > 2) return Count(c_lampWait), data;  // no focus of the last frames
  const float ratio = g_lamps.focus[v] / p;
  if (!(ratio >= 1 && ratio <= 20)) return g_lampNo("the focus is not a closer view than the periphery"), data;
  memcpy(g_lamps.block, data, kTerrainBytes);
  const float far2 = F32(data, kLampDouble) * ratio;
  memcpy(g_lamps.block + kLampDouble, &far2, 4);
  g_lampRatio[v].store(ratio, std::memory_order_relaxed);
  Count(c_lamp[v]);
  return g_lamps.block;
}

// --- the far ground's shade (early_shaders.h swaps) --------------------------
std::atomic<uint64_t> c_shade[4]{};  // per view: draws with the larger lift (periphery), draws left to DCS (focus)
Refusal g_shadeNo;
inline bool ShadeOn() { return (g_keys.load(std::memory_order_relaxed) & kShade) != 0; }
// At an identified ambient occlusion draw: does it get our build?
inline bool ShadeHere(bool have) {
  const int v = ShadeOn() ? g_track.View() : -1;
  if (v < 0 || (v < 2 && !have)) return false;
  Count(c_shade[v]);
  return v < 2;
}

// --- wiring ----------------------------------------------------------------
// A top-level pass's begin and end (early_shaders.h's boundary, before its own work).
void OnTop(void* pass, bool begin) {
  g_track.OnTop(plod::KindRaw(pass), begin);
  g_lamps.inPass = begin && (g_keys.load(std::memory_order_relaxed) & kLamps) && g_track.View() >= 0 && fixdepth::PassIs(pass, "TransparentDecalPass");
}
inline bool Wanted() { return g_keys.load(std::memory_order_relaxed) != 0; }

// Worker, every second, before eshd::Tick (which puts the boundary callback in). keys: what the ini asks for, 0 with the kill switch.
void Tick(uint32_t keys) {
  static uint32_t said = 0;
  static bool lampsIn = false;
  static const char* lampsNo = nullptr;
  uint32_t on = keys;
  if ((keys & kLamps) && !lampsIn) {
    const std::string why = eiguard::ForUpload(&LampUpload);
    lampsIn = why.empty();
    if (!lampsIn) {
      if (!lampsNo) Log("view fixes: lamps left as DCS has them for now: %s", why.c_str()), lampsNo = "";
      on &= ~kLamps;  // tried again every second
    }
  }
  g_keys = on;
  if (!(keys & kLamps) && lampsIn) eiguard::ForUpload(nullptr), lampsIn = false;
  if (on != said) Log("view fixes: lamps %s, far ground's shade %s", (on & kLamps) ? "on" : "off", (on & kShade) ? "on" : "off"), said = on;
  if (!on) return;
  static ULONGLONG last = 0;
  const ULONGLONG now = GetTickCount64();
  if (on & kLamps) g_lampNo.Log1("the lamps");
  if (on & kShade) g_shadeNo.Log1("the far ground's shade");
  if (now - last < 60000) return;
  last = now;
  const auto n = [](const std::atomic<uint64_t>& c) { return static_cast<unsigned long long>(c.load(std::memory_order_relaxed)); };
  if (on & kLamps)
    Log("view fixes: lamps: blocks changed periphery L %llu R %llu (x%.3f, x%.3f), focus read and left L %llu R %llu; stock: no focus yet %llu, refused %llu", n(c_lamp[0]),
        n(c_lamp[1]), g_lampRatio[0].load(), g_lampRatio[1].load(), n(c_lamp[2]), n(c_lamp[3]), n(c_lampWait), n(g_lampNo.n));
  if (on & kShade) Log("view fixes: far ground's shade: draws changed periphery L %llu R %llu, focus left to DCS L %llu R %llu", n(c_shade[0]), n(c_shade[1]), n(c_shade[2]), n(c_shade[3]));
}
// The boundary callback is out (eshd::Shutdown).
void Shutdown() {
  g_keys = 0;
  eiguard::ForUpload(nullptr);
}

}  // namespace vfix
