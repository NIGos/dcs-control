// View fixes (view_fix.h): the view tracker, the lamps' value through the upload hook. QV_VFIX_ONLY=1 runs only these tests.
#pragma once

namespace vfixtest {
using namespace vfix;

struct FakePass {
  void* vt;
  uint64_t len;
  char name[32];
};
char g_vtTag;
FakePass Named(const char* n) {
  FakePass p{&g_vtTag, strlen(n), {}};
  memcpy(p.name, n, p.len);
  return p;
}
// Frames as DCS runs them, given to the tracker as early_shaders.h does: height map, then per view G-buffer, `pass` with what happens inside
// it (f(view)), CopyToHMDPass; a mirror pass behind the last view.
template <class F>
void Frames(int count, int views, const char* pass, F f) {
  FakePass height = Named("HeightMapPass"), gb = Named("GBufferPass"), mine = Named(pass), hmd = Named("CopyToHMDPass"), mirror = Named("MirrorPass");
  for (int n = 0; n < count; ++n) {
    OnTop(&height, true), OnTop(&height, false);
    for (int v = 0; v < views; ++v) {
      OnTop(&gb, true), OnTop(&gb, false);
      OnTop(&mine, true), f(n, v), OnTop(&mine, false);
      OnTop(&hmd, true), OnTop(&hmd, false);
    }
    OnTop(&mirror, true), OnTop(&mirror, false);
  }
}
void Reset(uint32_t keys) {
  g_track = {}, g_lamps = {};
  for (auto& c : c_lamp) c = 0;
  c_lampWait = 0, g_lampNo.n = 0, g_lampNo.why = nullptr;
  g_keys = keys;
}

// --- lamps: DCS's block as sent in 2.9.34 (the parts that are read), and the light of its two lamp vertex shaders
using Block = std::array<uint8_t, kTerrainBytes>;
void Put(Block& b, size_t off, float f) { memcpy(b.data() + off, &f, 4); }
Block Terrain(float p00, float p11, float w, float h) {
  Block b;
  for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>(i * 37 + 11);
  for (size_t o = kProj; o < kProj + 64; o += 4) Put(b, o, 0);
  Put(b, kProj, p00), Put(b, kProj + 20, p11), Put(b, kProj + 8, 0.195f), Put(b, kProj + 40, -7e-8f), Put(b, kProj + 44, 0.02f), Put(b, kProj + 56, 1);
  Put(b, kOrtho, 0), Put(b, kSize, w), Put(b, kSize + 4, h);
  const float rows[8] = {1, 1, 8, 9, 1, 2, 60, 0.002f};
  for (int i = 0; i < 8; ++i) Put(b, kLampScale + 4 * i, rows[i]);
  return b;
}
// Light of a lamp of `size` metres at `d` metres: its brightness times its solid angle (pixels over pixels per radian, squared).
double Light(const void* block, double size, double d) {
  const double p00 = F32(block, kProj), px1 = p00 * F32(block, kSize) / 2;
  double px = size * px1 / d, bright = 1 + d / (F32(block, kLampDouble) * p00);
  if (const double least = F32(block, kLampMinPx); px < least) bright /= (least / px) * (least / px), px = least;
  return bright * px * px / (px1 * px1);
}
std::vector<Block> g_sent;
bool __fastcall Sent(void*, const void* data, int32_t size) {
  Block b{};
  memcpy(b.data(), data, (std::min)(static_cast<size_t>(size), b.size()));
  g_sent.push_back(b);
  return true;
}

void LampTests() {
  const Block per[2] = {Terrain(0.7807f, 0.7906f, 624, 616), Terrain(0.8007f, 0.7906f, 624, 616)};
  const Block foc[2] = {Terrain(2.6025f, 2.6355f, 1132, 1120), Terrain(2.4025f, 2.6355f, 1132, 1120)};
  const auto of = [&](int v) -> const Block& { return v < 2 ? per[v] : foc[v - 2]; };
  alignas(16) uint8_t cb[0x60] = {};
  const auto up0 = eiguard::g_cbUpdate;
  const DWORD tid0 = ptiming::g_topTid.exchange(GetCurrentThreadId());
  eiguard::g_cbUpdate = &Sent, eiguard::g_upload = &LampUpload;
  const auto send = [&](const Block& b, int32_t size = kTerrainBytes) { eiguard::CbUpdate(cb, b.data(), size); };
  const auto run = [&](int frames, int views, const char* pass = "TransparentDecalPass") {
    g_sent.clear();
    Frames(frames, views, pass, [&](int, int v) { send(of(v)); });
  };
  Reset(kLamps);
  run(4, 4);
  // frame 0: the view count is not known; frame 1: no focus yet; from frame 2 on the periphery is changed
  bool stock = true, focus = true, only = true;
  for (size_t i = 0; i < g_sent.size(); ++i) {
    const int v = static_cast<int>(i % 4);
    if (i < 8) stock = stock && (v >= 2 || g_sent[i] == of(v));
    if (v >= 2) focus = focus && g_sent[i] == of(v);
    if (i >= 8 && v < 2) {
      Block b = g_sent[i];
      only = only && b != of(v);
      memcpy(b.data() + kLampDouble, of(v).data() + kLampDouble, 4);
      only = only && b == of(v);
    }
  }
  Check(g_sent.size() == 16 && stock && focus && only, "view fixes: lamps: the focus's block goes out byte for byte, the periphery's with one value changed, from the third frame on");
  double worst = 0, was = 0;
  if (g_sent.size() == 16)
    for (int e = 0; e < 2; ++e)
      for (const double d : {20.0, 200.0, 1000.0, 5000.0, 20000.0, 60000.0})
        for (const double size : {0.05, 0.5, 5.0}) {
          const double f = Light(foc[e].data(), size, d);
          worst = (std::max)(worst, fabs(Light(g_sent[12 + e].data(), size, d) / f - 1)), was = (std::max)(was, Light(per[e].data(), size, d) / f);
          if (e == 0 && size == 0.5) printf("  view fixes: lamp at %5.0f m: light periphery / focus %.3f before, %.6f after\n", d, Light(per[e].data(), size, d) / f, Light(g_sent[12].data(), size, d) / f);
        }
  Check(worst < 1e-5 && was > 3.2, "view fixes: lamps: equal light in the periphery and the focus from 20 m to 60 km (it was up to 3.3 times)");
  Check(c_lamp[0] == 2 && c_lamp[1] == 2 && c_lamp[2] == 3 && c_lamp[3] == 3 && c_lampWait == 2, "view fixes: lamps: the counts say what was done per view");
  const auto same = [&] {
    for (size_t i = 0; i < g_sent.size(); ++i)
      if (g_sent[i] != of(static_cast<int>(i % 4))) return false;
    return !g_sent.empty();
  };
  Reset(kLamps), run(5, 2);
  bool two = g_sent.size() == 10;
  for (size_t i = 0; i < g_sent.size(); ++i) two = two && g_sent[i] == of(static_cast<int>(i % 2));
  Check(two && !g_lampNo.n, "view fixes: lamps: two views a frame (plain stereo) stay as DCS has them");
  Reset(0), run(4, 4);
  Check(same(), "view fixes: lamps: key off: nothing changes");
  Reset(kLamps), run(4, 4, "GBufferLightingPass");
  Check(same(), "view fixes: lamps: uploads of the block in other passes are left alone");
  // refusals: each a block that is not the known one; every upload goes out as it came
  struct Bad {
    const char* what;
    size_t off;
    float v;
  };
  bool refused = true;
  for (const Bad& bad : {Bad{"no projection", kProj + 56, 0}, Bad{"orthographic", kOrtho, 1}, Bad{"another value there", kLampDouble, 0.002f}, Bad{"NaN", kLampDouble, NAN}, Bad{"size", kSize, 0},
                         Bad{"minimum size", kLampMinPx, 9}}) {
    Reset(kLamps), g_sent.clear();
    bool out = true;
    Frames(4, 4, "TransparentDecalPass", [&](int, int v) {
      Block b = of(v);
      Put(b, bad.off, bad.v);
      send(b), out = out && g_sent.back() == b;
    });
    if (!out || !g_lampNo.n || c_lamp[0] || c_lamp[2]) refused = false, printf("  not refused: %s\n", bad.what);
  }
  Check(refused, "view fixes: lamps: a block that is not the known one is refused and goes out as it came");
  {  // DCS's block moved by one value or one row either way, or of another size
    bool ok = true;
    for (const int by : {-16, -4, 4, 16}) {
      float p;
      Block b = per[0];
      memcpy(b.data() + kLampScale - 32, per[0].data() + kLampScale - 32 - by, 128);
      ok = ok && LampBlock(b.data(), &p);
    }
    Reset(kLamps), g_sent.clear();
    Frames(4, 4, "TransparentDecalPass", [&](int, int v) { send(of(v), kTerrainBytes - 16); });
    Check(ok && !c_lamp[0] && !c_lamp[2], "view fixes: lamps: a layout moved by a value or a row, or another size, is not touched");
  }
  {  // the focus stops coming: the kept zoom is not used for long
    Reset(kLamps), run(4, 4);
    const uint64_t n = c_lamp[0];
    Frames(6, 4, "TransparentDecalPass", [&](int, int v) { if (v < 2) send(of(v)); });
    Check(c_lamp[0] == n + 2, "view fixes: lamps: a focus older than two frames is not used");
  }
  eiguard::g_upload = nullptr, eiguard::g_cbUpdate = up0, ptiming::g_topTid = tid0;
  Reset(0);
}

void TrackTests() {
  Reset(kLamps);
  std::string s;
  const auto note = [&](int, int) { s += static_cast<char>(g_track.View() < 0 ? '-' : '0' + g_track.View()); };
  Frames(3, 4, "X", note), Frames(2, 2, "X", note), Frames(2, 4, "X", note), Frames(2, 5, "X", note);
  Check(s == "----01230123" "01--" "----0123" "0123-" "-----", "view fixes: the view is told only after a frame of four views");
  printf("  view fixes: views %s\n", s.c_str());
  Reset(0);
}

void Run() {
  TrackTests();
  LampTests();
}
}  // namespace vfixtest
