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
// the periphery's lampsDoubleBrightnessDistance is multiplied by (focus gProj00 / periphery gProj00 of the same eye) ^ 0.6: a far lamp keeps
// about 1.6 times the focus's scene light. Not 1: DCS's tone curve goes with about the square of the light in the dark, so the same scene
// light spread over the periphery's larger pixels shows much darker. Flown 2026-12-24 over a town at night (round 20261224-0621), light on the
// screen 2 to 20 degrees under the horizon, periphery / focus: 2.79 as DCS has it, 0.55 with the same scene light (power 1). Between those two
// pictures the screen's light is equal at 1.6; the curve on the focus's picture gives 1.3 to 1.5. One scene, one exposure. DCS uploads its terrain constants (b11, 2176 bytes) anew in each view's TransparentDecalPass, before the lamps: the value
// is changed in a copy on its way through the guard's hook on that upload (empty_item_guard.h). No draw, no GPU cost. Of 15,960 DCS shaders
// read, 2,809 have the block and only the two lamp shaders use these two values (2.9.34). The focus's zoom is the frame before's.
//
// [Views] FarGroundShade. DCS's ambient occlusion (deferred\SSAO.fx) lifts its start point off the surface by 0.001 of its distance, a fixed angle,
// and compares it with the depth of whole pixels. A pixel of the focus is 0.0007 of the distance, one of the periphery 0.004: there the lift is too
// small and flat far ground shadows itself. With the key on the periphery's lift is at least 1.25 pixels (the larger side), so the ground is as
// clear as in the focus. early_shaders.h does it: DCS's shader is known by its output there, and the periphery's draws get our build of the same
// source with that one line changed (and the exact water skip); the focus's draws keep DCS's own object.
//
// [Views] SunGlare. DCS's SunGlarePass measures how much of the sun is free (enlight\sun.fx csCameraOcclusion: 30 looks at the view's depth round the
// sun, into a buffer of one float) and draws the glare with it. Looks outside the view count as covered, so with the sun outside the focus the
// glare is there in the periphery and gone in the focus: an edge along the focus's border. With the key on the focus draws its glare with the
// value of the same eye's periphery, which DCS draws first: the periphery's value is copied when its glare is drawn, and put into the buffer
// before the focus's. Nothing else reads the buffer, and each view writes it anew. The periphery is untouched. A value older than two frames is
// not used, and the installed sun.fx must have the three lines this rests on. It is done where DCS binds the buffer to the pixel shader (it was
// written by then: D3D11 unbinds a buffer that is bound for writing), a call d3d11 leaves alone, and at the draw when that was not seen: a draw can
// go past the draw hook (star_size.h). Both focus views get their value or neither: decided at the left one, and a few frames in which only one of
// them was reached put both back to DCS's own (starsz::EvenNet).
//
// Render thread but for Tick / Shutdown (worker).
#pragma once

namespace vfix {

enum Key : uint32_t { kLamps = 1u, kShade = 2u, kGlare = 4u };
std::atomic<uint32_t> g_keys{0};  // as applied

inline void Count(std::atomic<uint64_t>& c) { c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }  // one writer: the render thread

// --- which view ------------------------------------------------------------
struct ViewTrack {
  mkit::FrameTrack frame;
  int ord = 0, last = 0;  // views ended in this frame; in the one before
  bool OnTop(int kind, bool begin) {  // true: a new frame
    const bool fresh = frame.OnTop(kind, begin);
    if (fresh) last = ord, ord = 0;
    if (kind == plod::kHmd && !begin) ++ord;
    return fresh;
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
constexpr float kLampPower = 0.6f;  // of the zooms' ratio (above)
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
  const float times = powf(ratio, kLampPower);
  const float far2 = F32(data, kLampDouble) * times;
  memcpy(g_lamps.block + kLampDouble, &far2, 4);
  g_lampRatio[v].store(times, std::memory_order_relaxed);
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

// --- the sun's glare (early_shaders.h arms the pass's draws) -----------------
constexpr const char* kSunLines[3] = {"writeCameraOcclusion[0] = acc/COUNT * SampleShadowClouds(gCameraPos).x;", "acc += 1 - (depth > 0);", "res.a *= cameraOcclusion[0];"};
struct Glare {
  bool inPass = false, done = false;
  ID3D11Buffer* kept[2] = {};  // the periphery's value per eye
  uint64_t at[2] = {};         // ... and the frame it is of
  uint64_t pair = ~0ull;       // the frame whose left focus got its value: the right one gets it too
  uint8_t passes = 0, seen = 0;  // this frame's glare passes, and those in which the value was reached (bit per view)
};
Glare g_glare;
starsz::EvenNet g_glareNet;
std::atomic<int> g_sunText{0};  // worker: 1 the installed sun.fx is the known one, -1 not, 0 not looked at
std::atomic<uint64_t> c_glare[4]{};  // per view: values kept (periphery), values put in (focus)
std::atomic<uint64_t> c_glareWait{0}, c_glareNone{0};
Refusal g_glareNo;
inline bool GlareAsked() { return (g_keys.load(std::memory_order_relaxed) & kGlare) != 0; }
inline bool SunText(const std::string& s) {
  for (const char* l : kSunLines) {
    const size_t p = s.find(l);
    if (p == std::string::npos || s.find(l, p + 1) != std::string::npos) return false;
  }
  return true;
}
// The one buffer of one float (structured) among the pixel shader's first eight. AddRef'd; null: none or two.
ID3D11Buffer* SunValue(ID3D11DeviceContext* c) {
  ID3D11ShaderResourceView* srv[8] = {};
  c->PSGetShaderResources(0, 8, srv);
  ID3D11Buffer* found = nullptr;
  bool two = false;
  for (ID3D11ShaderResourceView* s : srv) {
    if (!s) continue;
    ID3D11Resource* r = nullptr;
    s->GetResource(&r), s->Release();
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
      ID3D11Buffer* b = static_cast<ID3D11Buffer*>(r);
      D3D11_BUFFER_DESC d;
      b->GetDesc(&d);
      if (d.ByteWidth == 4 && d.StructureByteStride == 4 && d.Usage == D3D11_USAGE_DEFAULT && (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS)) {
        two = two || (found && found != b);
        if (!found) found = b, b->AddRef();
      }
    }
    r->Release();
  }
  if (two) found->Release(), found = nullptr;
  return found;
}
// A frame begins: did the last one reach both focus views?
void GlareJudge() {
  if ((g_glare.passes & 12) == 12) g_glareNet.Frame((g_glare.seen & 4) * 2 != (g_glare.seen & 8));
  g_glare.passes = g_glare.seen = 0;
}
inline bool GlareOpen() { return g_glare.pair == g_track.frame.serial; }  // the key off between the two eyes: the right one still gets it
// The value b of view v is written and bound.
void GlareValue(ID3D11DeviceContext* c, ID3D11Device* dev, ID3D11Buffer* b, int v) {
  if (g_glare.done) {  // bound once more: the same again, not counted
    if (v < 2 && g_glare.kept[v]) c->CopyResource(g_glare.kept[v], b);
    if (v >= 2 && GlareOpen()) c->CopyResource(b, g_glare.kept[v & 1]);
    return;
  }
  g_glare.done = true, g_glare.seen |= 1u << v;
  const int eye = v & 1;
  const uint64_t now = g_track.frame.serial;
  if (v < 2) {
    if (!g_glare.kept[eye]) {
      const D3D11_BUFFER_DESC d{4, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
      if (FAILED(dev->CreateBuffer(&d, nullptr, &g_glare.kept[eye]))) g_glare.kept[eye] = nullptr, g_glareNo("our buffer could not be made");
    }
    if (g_glare.kept[eye]) c->CopyResource(g_glare.kept[eye], b), g_glare.at[eye] = now, Count(c_glare[v]);
  } else {
    const auto fresh = [&](int e) { return g_glare.kept[e] && g_glare.at[e] && now - g_glare.at[e] <= 2; };
    if (v == 2 && fresh(0) && fresh(1) && !g_glareNet.hold.load(std::memory_order_relaxed)) g_glare.pair = now;
    if (GlareOpen()) c->CopyResource(b, g_glare.kept[eye]), Count(c_glare[v]);
    else if (!g_glareNet.hold.load(std::memory_order_relaxed)) Count(c_glareWait);
  }
}
// Before a draw of a view's SunGlarePass.
void GlareDraw(ID3D11DeviceContext* c, ID3D11Device* dev) {
  const int v = g_track.View();
  if (v < 0 || g_glare.done) return;
  ID3D11Buffer* b = SunValue(c);
  if (b) GlareValue(c, dev, b, v), b->Release();
}
// After DCS bound n pixel shader views in that pass: is the value one of them?
void GlareBound(ID3D11DeviceContext* c, ID3D11Device* dev, UINT n, ID3D11ShaderResourceView* const* views) {
  const int v = g_track.View();
  ID3D11Buffer* b = v < 0 || !views ? nullptr : SunValue(c);
  if (!b) return;
  bool here = false;
  for (UINT i = 0; i < n && !here; ++i) {
    if (!views[i]) continue;
    ID3D11Resource* r = nullptr;
    views[i]->GetResource(&r);
    here = r == b;
    r->Release();
  }
  if (here) GlareValue(c, dev, b, v);
  b->Release();
}

// --- wiring ----------------------------------------------------------------
// A top-level pass's begin and end (early_shaders.h's boundary, before its own work).
void OnTop(void* pass, bool begin) {
  if (g_track.OnTop(plod::KindRaw(pass), begin)) GlareJudge();
  g_lamps.inPass = begin && (g_keys.load(std::memory_order_relaxed) & kLamps) && g_track.View() >= 0 && fixdepth::PassIs(pass, "TransparentDecalPass");
  if (g_glare.inPass && !g_glare.done) Count(c_glareNone);  // its end: no draw with the value was seen
  g_glare.inPass = begin && (GlareAsked() || GlareOpen()) && g_sunText.load(std::memory_order_relaxed) == 1 && g_track.View() >= 0 && fixdepth::PassIs(pass, "SunGlarePass");
  g_glare.done = false;
  if (g_glare.inPass) g_glare.passes |= 1u << g_track.View();
}
inline bool Wanted() { return g_keys.load(std::memory_order_relaxed) != 0; }

// Worker, every second, before eshd::Tick (which puts the boundary callback in). keys: what the ini asks for (worker.inc TickViewFixes).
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
  if (on != said) {
    const auto is = [&](Key k) { return (on & k) ? "on" : "off"; };
    // "not yet": asked for, and left as DCS has it for the reason logged above ("lamps off" is the pilot's switch: the app reads it so).
    Log("view fixes: lamps %s, far ground's shade %s, sun glare %s", (keys & kLamps) && !(on & kLamps) ? "not yet" : is(kLamps), is(kShade), is(kGlare)), said = on;
  }
  if (!on) return;
  static ULONGLONG last = 0;
  const ULONGLONG now = GetTickCount64();
  if (on & kLamps) g_lampNo.Log1("the lamps");
  if (on & kShade) g_shadeNo.Log1("the far ground's shade");
  if (on & kGlare) g_glareNo.Log1("the sun's glare");
  if (now - last < 60000) return;
  last = now;
  const auto n = [](const std::atomic<uint64_t>& c) { return static_cast<unsigned long long>(c.load(std::memory_order_relaxed)); };
  if (on & kLamps)
    Log("view fixes: lamps: blocks changed periphery L %llu R %llu (x%.3f, x%.3f), focus read and left L %llu R %llu; stock: no focus yet %llu, refused %llu", n(c_lamp[0]),
        n(c_lamp[1]), g_lampRatio[0].load(), g_lampRatio[1].load(), n(c_lamp[2]), n(c_lamp[3]), n(c_lampWait), n(g_lampNo.n));
  if (on & kShade) Log("view fixes: far ground's shade: draws changed periphery L %llu R %llu, focus left to DCS L %llu R %llu", n(c_shade[0]), n(c_shade[1]), n(c_shade[2]), n(c_shade[3]));
  if (on & kGlare)
    Log("view fixes: sun glare: values kept periphery L %llu R %llu, given to the focus L %llu R %llu; stock: no value yet %llu, no such draw %llu; both eyes: frames that differed %llu, fell back to DCS's glare %llu times%s", n(c_glare[0]), n(c_glare[1]), n(c_glare[2]),
        n(c_glare[3]), n(c_glareWait), n(c_glareNone), n(g_glareNet.uneven), n(g_glareNet.holds), g_glareNet.hold.load() ? " (now)" : "");
}
// The boundary callback is out (eshd::Shutdown).
void Shutdown() {
  g_keys = 0;
  eiguard::ForUpload(nullptr);
  for (ID3D11Buffer*& b : g_glare.kept)
    if (b) b->Release(), b = nullptr;
  g_glare.pair = ~0ull, g_glareNet.Reset();
}

}  // namespace vfix
