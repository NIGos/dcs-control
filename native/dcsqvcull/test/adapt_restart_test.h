// The colour pass's eye adaptation after a mission restart or a second mission (color_pass/shaders.inc kAdaptHlsl): it
// uses DCS's own luminance until that has settled. The adaptation shader itself on WARP, frame by frame with a given
// frame time (no clock): DCS's luminance and the two meters go in, what the tone map uses comes out.
#pragma once

namespace adaptrestart {

using cmtest::Rig;

struct Trace {
  std::vector<float> dcs, shown, target;  // per frame: DCS's value; the one the tone map uses; our full target
  std::vector<uint32_t> valid;
  int FirstValid() const {
    for (size_t i = 0; i < valid.size(); ++i)
      if (valid[i] == 1) return static_cast<int>(i);
    return -1;
  }
};
inline bool Usable(float v) { return v > 1e-6f && v < 1e6f; }

// A mission's first frames, 1 / fps apart: DCS's luminance is dcs(seconds). The first one is the reset. The state of
// every frame is copied into `log` and read once at the end: a wait per frame takes minutes on a loaded PC.
struct Sim {
  Rig& r;
  ID3D11Buffer* log = nullptr;
  double fps = 45;
  bool quad = true;
  float peri = 0.056f, focus = 0.18f;  // the meters (focus 0: view 2 does not run)
  cgrade::ModeParams p = cgrade::EnhancedDefaults();

  void Frame(float dcs, float reset, Trace* t) {
    cgrade::ColorCb cb = cgrade::BuildCb(p, false, 0, 1, 1.0 / fps, reset != 0, quad);
    cb.reset = reset;
    ID3D11DeviceContext* c = r.ctx;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(r.obj.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, &cb, sizeof(cb));
    c->Unmap(r.obj.cb, 0);
    cmtest::SetLum(r, dcs, dcs);
    Word(cpass::kStPeri, peri);  // the periphery's meter runs right before, the focus view's at the frame's end
    ID3D11ShaderResourceView* s[2] = {nullptr, r.lumSrv};
    c->CSSetShaderResources(0, 2, s);
    c->CSSetUnorderedAccessViews(0, 1, &r.obj.stateUav, nullptr);
    c->CSSetConstantBuffers(0, 1, &r.obj.cb);
    c->CSSetShader(r.obj.adapt, nullptr, 0);
    c->Dispatch(1, 1, 1);
    if (quad && focus > 0) Word(cpass::kStFocus, focus);
    if (!t) return;
    const D3D11_BOX box{0, 0, 0, kWords * 4, 1, 1};
    c->CopySubresourceRegion(log, 0, static_cast<UINT>(t->dcs.size()) * kWords * 4, 0, 0, r.obj.state, 0, &box);
    t->dcs.push_back(dcs);
  }
  static constexpr UINT kWords = 4, kFrames = 2048;  // the state's words of a frame (up to kStTarget), frames in the log
  // What the frames of `t` left in the log.
  void Read(Trace& t) {
    const size_t n = t.dcs.size();
    t.valid.assign(n, 0), t.shown = t.target = t.dcs;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (n > kFrames || FAILED(r.ctx->Map(log, 0, D3D11_MAP_READ, 0, &m))) return;  // (never valid: the checks fail)
    for (size_t i = 0; i < n; ++i) {
      const float* st = static_cast<const float*>(m.pData) + i * kWords;
      t.valid[i] = reinterpret_cast<const uint32_t*>(st)[cpass::kStValid / 4];
      if (t.valid[i] == 1) t.shown[i] = st[cpass::kStAdapted / 4];  // as the tone map's shader
      t.target[i] = st[cpass::kStTarget / 4];
    }
    r.ctx->Unmap(log, 0);
  }
  void Word(UINT at, float v) {
    const D3D11_BOX box{at, 0, 0, at + 4, 1, 1};
    r.ctx->UpdateSubresource(r.obj.state, 0, &box, &v, 0, 0);
  }
  // The mission before: settled on another value.
  void Before(float dcs = 0.3f) {
    Frame(dcs, 1, nullptr);
    for (int i = 0; i < 20; ++i) Frame(dcs, 0, nullptr);
  }
  template <class F>
  Trace Run(double seconds, F dcs, float reset = 1) {
    Trace t;
    for (int i = 0; i <= static_cast<int>(seconds * fps); ++i) Frame(dcs(i / fps), i == 0 ? reset : 0.0f, &t);
    Read(t);
    return t;
  }
  double Factor() const { return quad && focus > 0 ? std::pow(focus / peri, p.meterFocus) : 1.0; }
};

// DCS's own adaptation: a first-order filter of the scene's luminance.
inline float Dcs(double from, double to, double perSec, double t) {
  return static_cast<float>(to + (from - to) * std::exp(-perSec * t));
}
// The first frame from which DCS's value stays within 10 % of `to`.
inline int Settled(const Trace& t, double to) {
  int i = static_cast<int>(t.dcs.size());
  while (i > 0 && Usable(t.dcs[i - 1]) && std::fabs(std::log(t.dcs[i - 1] / to)) < std::log(1.1)) --i;
  return i;
}
// Until DCS's value is taken the picture is DCS's own; from then on no jump (the shown value moves by less than 5 % a
// frame more than DCS's) and never more than `slack` from the range between DCS's value and our full target.
inline bool Follows(const Trace& t, double slack) {
  const int v = t.FirstValid();
  if (v < 0) return false;
  for (int i = v; i < static_cast<int>(t.dcs.size()); ++i) {
    const double s = std::log(t.shown[i]), d = std::log(t.dcs[i]), g = std::log(t.target[i]);
    if (s < std::min(d, g) - slack || s > std::max(d, g) + slack) return false;
    if (i > 0 && Usable(t.dcs[i - 1]) &&
        std::fabs(s - std::log(t.shown[i - 1]) - (d - std::log(t.dcs[i - 1]))) > 0.05)
      return false;
  }
  return true;
}

// Starts logged on test flights whose picture stayed too dark, and the pair (DCS's value, ours) their log holds some
// seconds later. DCS's value fell from over 1e6, where the adaptation takes nothing, at `perSec`; `at`: the logged pair's
// time after the first usable value. Both are fitted to that pair: a curve like the flight's, not the flight's own.
struct Flight {
  const char* name;
  bool quad;
  double perSec, at, to;
  float peri, focus, dcs, ours;
};
const Flight kFlights[] = {
    {"2026-12-22 15:04", true, 2.790, 67 / 45.0, 0.1835, 0.06064f, 0.24377f, 15758.49f, 325912.06f},
    {"2026-12-11 06:42 W0", true, 3.980, 117 / 45.0, 0.1821, 0.05635f, 0.18097f, 32.1918f, 6024.03f},
    {"2026-12-11 06:42 W1", true, 4.010, 201 / 45.0, 0.1817, 0.05623f, 0.18114f, 0.19871f, 12.5262f},
    {"2026-12-26 08:28", false, 4.480, 238 / 45.0, 0.0253, 0.00587f, 0.0f, 0.02535f, 0.32419f},
};
// The rule before: the first usable value taken at once, then our own time constants.
inline std::vector<float> RuleBefore(const Trace& t, const Sim& s) {
  std::vector<float> out;
  double o = 0;
  for (float d : t.dcs) {
    if (Usable(d)) {
      const double g = d * s.Factor(), tau = g > o ? s.p.adaptBright : s.p.adaptDark;
      o = o > 0 ? o * std::pow(g / o, 1 - std::exp(-1 / (s.fps * tau))) : g;
    }
    out.push_back(o > 0 ? static_cast<float>(o) : d);
  }
  return out;
}
// Seconds from the frame DCS's value has settled until `shown` stays within half an EV of what it ends at.
inline double Late(const Trace& t, const std::vector<float>& shown, double to, double fps) {
  int i = static_cast<int>(shown.size());
  while (i > 0 && std::fabs(std::log2(shown[i - 1] / shown.back())) < 0.5) --i;
  return std::max(0, i - Settled(t, to)) / fps;
}

inline void Run() {
  Rig r;
  Sim s{r};
  D3D11_BUFFER_DESC ld{};
  ld.ByteWidth = Sim::kFrames * Sim::kWords * 4, ld.Usage = D3D11_USAGE_STAGING, ld.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (!cmtest::MakeRig(r) || FAILED(r.dev->CreateBuffer(&ld, nullptr, &s.log))) {
    Check(false, "adaptation restart: WARP rig");
    r.Release();
    return;
  }
  const float inf = std::numeric_limits<float>::infinity();
  // Unusable for a second, then 1e5 falling to 0.03 within 6 s, then steady; with the focus view's meter and without it
  // (that wait ends after 8 frames and must not end this one), and the same seconds at any frame rate.
  for (const auto& [focus, fps] : {std::pair{true, 45.0}, std::pair{false, 45.0}, std::pair{true, 30.0}, std::pair{true, 120.0}}) {
    Sim f = s;
    f.fps = fps, f.peri = 0.009f, f.focus = focus ? 0.018f : 0.0f;
    f.Before();
    const Trace t = f.Run(12, [&](double x) { return x < 1 ? inf : Dcs(1e5, 0.03, 3.4, x - 1); });
    const int ds = Settled(t, 0.03), v = t.FirstValid();
    printf("     (falls from 1e5, focus view %d, %.0f fps: DCS's value settled at %.2f s, ours taken at %.2f s)\n", focus, fps, ds / fps,
           v / fps);
    bool near10 = true;
    for (int i = ds; i < ds + 5; ++i) near10 &= std::fabs(std::log(t.shown[i] / t.dcs[i])) < std::log(1.1);
    Check(near10 && std::fabs(v - ds) / fps < 0.15 && Follows(t, 0.1),
          "adaptation restart: a huge first value: DCS's own until it has settled, then ours from there, no jump");
  }
  {  // Too low, right within a second.
    s.Before();
    const Trace t = s.Run(4, [](double x) { return Dcs(0.0254, 0.18, 4, x); });
    const int v = t.FirstValid();
    bool own = v > 0;
    for (int i = 0; i < v; ++i) own &= t.shown[i] == t.dcs[i];
    Check(own && v / s.fps < 1.2 && std::fabs(std::log(t.dcs[v] / 0.18)) < 0.1 && Follows(t, 0.1),
          "adaptation restart: too low a first value: ours only once DCS's has risen");
  }
  {  // Far too low for a second, then right at once: that second counts as waited too, so ours goes on without a step.
    s.Before();
    const Trace t = s.Run(3, [](double x) { return x < 1 ? 0.00349f : 0.18f; });
    Check(t.FirstValid() == 48 && Follows(t, 0.1), "adaptation restart: far too low, then right at once: ours from there, no jump");
  }
  {  // A normal start, on the very value of the mission before: that one does not count as a frame.
    s.Before(0.18f);
    const Trace t = s.Run(2, [](double) { return 0.18f; });
    const int v = t.FirstValid();
    Check(v == 3 && std::fabs(std::log(t.shown[v] / (0.18 * s.Factor()))) < 1e-3,
          "adaptation restart: a normal start: our full target from the fourth frame on");
  }
  {  // Frozen: huge, or far too low and then huge (a value that stands still has not settled when it is this far off).
    s.Before();
    const Trace a = s.Run(22, [](double x) { return x < 16 ? 2e5f : Dcs(2e5, 0.18, 4, x - 16); });
    s.Before();
    const Trace b = s.Run(9, [](double x) { return x < 1 ? 0.001f : Dcs(4e5, 0.18, 4, x - 1); });
    Check(a.FirstValid() > 16 * 45 + 100 && Follows(a, 0.1) && b.FirstValid() > 45 + 100 && Follows(b, 0.1),
          "adaptation restart: a value that stands still far from the scene's meter is not taken, however long");
    Sim n = s;  // night: DCS's value stands far above the meter for good
    n.peri = 5e-5f, n.focus = 2e-5f;
    n.Before();
    const Trace c = n.Run(1, [](double) { return 0.0076f; });
    Check(c.FirstValid() == 3, "adaptation restart: a night start does not wait");
  }
  {  // Never still: taken after 15 s all the same.
    s.Before();
    int k = 0;
    const Trace t = s.Run(17, [&](double) { return ++k % 2 ? 0.17f : 0.19f; });
    Check(std::fabs(t.FirstValid() / s.fps - 15) < 0.2, "adaptation restart: at most 15 s of DCS's own value");
  }
  {  // A mode switch or new parameters (reset 2): at once as ever; during the wait: the wait goes on.
    Trace t;
    s.Before(0.18f);
    s.Frame(0.19f, 2, &t);
    s.Frame(0.21f, 0, &t);
    s.Read(t);
    Check(t.valid[1] == 1 && std::fabs(std::log(t.shown[1] / (0.21 * s.Factor()))) < 1e-3,
          "adaptation restart: a mode switch in flight does not wait");
    Trace w;
    s.Before();
    for (int i = 0; i < 9 * 45; ++i) s.Frame(Dcs(1e5, 0.18, 4, i / 45.0), i == 0 ? 1.0f : i == 60 ? 2.0f : 0.0f, &w);
    s.Read(w);
    Check(w.FirstValid() > 100 && Follows(w, 0.1), "adaptation restart: new parameters during the wait do not end it");
  }
  // The F10 map opened after a gap, as logged: 0.00349 for seconds, a huge value, then the map's own. The meters are two
  // the logs hold with that 0.00349: the nearest to it (it is 0.51 of the first) and the ones of its longest stand.
  struct Map {
    float peri, focus;
    double stand, to;
  };
  for (const Map& m : {Map{0.00689f, 0.00618f, 11.6, 0.0187}, Map{0.0263f, 0.0197f, 17, 0.0379}}) {
    Sim q = s;
    q.peri = m.peri, q.focus = m.focus;
    const auto dcs = [&](double x) {
      return x < m.stand ? 0.00349f : x < m.stand + 0.5 ? inf : Dcs(1e6 * (1 - 1e-6), m.to, 3.55, x - m.stand - 0.5);
    };
    q.Before();
    const Trace t = q.Run(m.stand + 9, dcs, 3);
    printf("     (0.00349 for %.1f s at the meter %.5f: ours taken at %.2f s, DCS's settled at %.2f s)\n", m.stand, m.peri,
           t.FirstValid() / q.fps, Settled(t, m.to) / q.fps);
    Check(Follows(t, 0.1) && Late(t, t.shown, m.to, q.fps) < 0.3,
          "adaptation restart: the F10 map's low value is not taken, however long it stands");
    // Taken as ours before the gap already (the map opened without one): after the gap it is no scene that goes on.
    q.Before();
    for (int i = 0; i < 90; ++i) q.Frame(0.00349f, 0, nullptr);
    const Trace g = q.Run(m.stand + 9, dcs, 3);
    Check(Follows(g, 0.1) && Late(g, g.shown, m.to, q.fps) < 0.3,
          "adaptation restart: nor when it was there before the gap");
  }
  {  // A gap in flight (reset 3), DCS's value as before: at once, as ever. Another value: when it has settled.
    s.Before(0.18f);
    const Trace same = s.Run(1, [](double) { return 0.19f; }, 3);
    s.Before(0.18f);
    const Trace other = s.Run(1, [](double) { return 0.3f; }, 3);
    Check(same.valid[1] == 1 && std::fabs(std::log(same.shown[1] / (0.19 * s.Factor()))) < 1e-3 && other.FirstValid() == 3,
          "adaptation restart: a stall in flight does not wait, unless DCS's value has changed");
    Trace w;  // a gap while the wait is still on
    s.Before();
    for (int i = 0; i < 9 * 45; ++i) s.Frame(Dcs(1e5, 0.18, 4, i / 45.0), i == 0 ? 1.0f : i == 60 || i == 100 ? 3.0f : 0.0f, &w);
    s.Read(w);
    Check(w.FirstValid() > 100 && Follows(w, 0.1), "adaptation restart: a gap during the wait does not end it");
  }
  {  // Fix with eye adaptation (no MeterFocus): the same guard, on the same periphery meter.
    Sim q = s;
    q.p = cgrade::FixDefaults();
    q.p.adaptBright = 0.4, q.p.adaptDark = 1.5;
    q.Before();
    const Trace t = q.Run(10, [&](double x) { return x < 0.3 ? 0.00068f : x < 0.8 ? inf : Dcs(1e6 * (1 - 1e-6), 0.18, 3.55, x - 0.8); });
    Check(Follows(t, 0.1) && Late(t, t.shown, 0.18, q.fps) < 0.3, "adaptation restart: Fix with eye adaptation waits as well");
  }
  for (const Flight& f : kFlights) {
    Sim q = s;
    q.quad = f.quad, q.peri = f.peri, q.focus = f.focus;
    q.Before();
    // A second over 1e6 first, as the logs show ("valid 0" at the reset).
    const Trace t = q.Run(14, [&](double x) { return x < 1 ? inf : Dcs(1e6 * (1 - 1e-6), f.to, f.perSec, x - 1); });
    const std::vector<float> before = RuleBefore(t, q);
    const size_t at = static_cast<size_t>(std::lround((1 + f.at) * q.fps));
    printf("     (%s: DCS's %.5g (logged %.5g); ours before %.5g (logged %.5g), now %.5g; half an EV off after DCS's has settled: %.2f s "
           "before, %.2f s now)\n",
           f.name, t.dcs[at], f.dcs, before[at], f.ours, t.shown[at], Late(t, before, f.to, q.fps), Late(t, t.shown, f.to, q.fps));
    Check(std::fabs(std::log(t.dcs[at] / f.dcs)) < 0.02 && std::fabs(std::log(before[at] / f.ours)) < 0.03,
          "adaptation restart: the replay gives the flight's logged pair with the rule of then");
    Check(std::fabs(std::log(t.shown[at] / t.dcs[at])) < std::log(1.1) && Follows(t, 0.1) &&
              Late(t, before, f.to, q.fps) > 1 && Late(t, t.shown, f.to, q.fps) < 0.5,
          "adaptation restart: the same start now shows DCS's value, and no fade after it has settled");
  }
  ID3D11UnorderedAccessView* none = nullptr;
  r.ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
  r.ctx->CSSetShader(nullptr, nullptr, 0);
  s.log->Release();
  r.Release();
}

}  // namespace adaptrestart
