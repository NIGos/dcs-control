// The DLSS repair's lifecycle and DLSS 5 (review 2026-12-01, src\dlss_repair.h / dlss_views.h):
//   B1  the worker's idle release (IdleDecide, IdleTick): idle slots and a pending release freed also while DLSS does
//       not evaluate, never with an evaluation in flight or the evaluation lock held;
//   A2  DLSS 5 in the output (Dlss5Output from Cheeky's status block) and the colour transfer on WARP, through
//       drep::After itself: the "DLSS 5 output" is the current frame through a known tone curve (per channel
//       1.6 * c^0.75, brighter than the input); repaired pixels must land on the toned value, and the light clamp must
//       not darken what the curve brightened; without the status block nothing changes (the plain blend, bit for bit).
// Uses the shader bench's rig (dlss_shader_bench_test.h). QV_DLSS_BENCH_ONLY=1 / QV_DLSS_PARTS_ONLY=1 run it too.
#pragma once

namespace dlsslifetest {

namespace drep = dlssv::life::drep;
using namespace dlssbench;

// ---- B1 ------------------------------------------------------------------------------------------------------------
void IdleDecision() {
  const int64_t f = 10000000;
  const int64_t now = 100 * f;
  auto is = [](const drep::IdleWork& w, bool rel, bool slots) { return w.release == rel && w.freeSlots == slots; };
  Check(is(drep::IdleDecide(now, now - 3 * f, f, 0, true, true), true, true),
        "DLSS B1: no evaluation for 3 s, none in flight -> the pending release and the idle slots are freed by the worker");
  Check(is(drep::IdleDecide(now, now - f, f, 0, true, true), false, false),
        "DLSS B1: an evaluation 1 s ago -> the worker leaves it to the render thread");
  Check(is(drep::IdleDecide(now, now - 10 * f, f, 1, true, true), false, false),
        "DLSS B1: an evaluation in flight -> nothing freed");
  Check(is(drep::IdleDecide(now, now - 10 * f, f, 0, false, true), false, true) &&
            is(drep::IdleDecide(now, now - 10 * f, f, 0, true, false), true, false),
        "DLSS B1: only what is there (a release without slots, slots without a release)");
  Check(is(drep::IdleDecide(now, 0, f, 0, true, false), true, false), "DLSS B1: never evaluated -> a pending release is still taken");
}

// IdleTick on a slot that holds a texture: freed when idle, kept with an evaluation in flight or the lock held.
void IdleTickFrees() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) {
    QvSkip("DLSS B1 idle tick: no WARP device\n");
    return;
  }
  const int64_t last0 = drep::g_lastEvalQpc.load();
  const bool pend0 = drep::g_releasePending.load();
  drep::ViewState& v = drep::g_v[7];
  const drep::ViewState saved = v;
  static int handle;
  auto arm = [&] {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = d.Height = 8, d.MipLevels = d.ArraySize = 1, d.Format = DXGI_FORMAT_R16_UINT, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (!v.age[0]) dev->CreateTexture2D(&d, nullptr, &v.age[0]);
    v.handle = &handle;
    LARGE_INTEGER q, fr;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&fr);
    v.lastUse = q.QuadPart - 5 * fr.QuadPart;
    drep::g_lastEvalQpc = q.QuadPart - 5 * fr.QuadPart;  // DLSS stopped 5 s ago (the main menu)
  };
  v = drep::ViewState{};
  std::atomic<int> inFlight{1};
  arm();
  drep::IdleTick(inFlight);
  Check(v.handle == &handle && v.age[0], "DLSS B1: IdleTick keeps the slot while an evaluation is in flight");
  inFlight = 0;
  AcquireSRWLockExclusive(&drep::g_evalLock);  // an evaluation holds the lock (between Before and NGX, say)
  drep::IdleTick(inFlight);
  ReleaseSRWLockExclusive(&drep::g_evalLock);
  Check(v.handle == &handle && v.age[0], "DLSS B1: IdleTick never waits for or runs beside an evaluation holding the lock");
  const uint64_t freed0 = drep::g_idleFreed.load();
  drep::IdleTick(inFlight);
  Check(!v.handle && !v.age[0] && drep::g_idleFreed.load() == freed0 + 1,
        "DLSS B1: no evaluation for 5 s -> IdleTick frees the idle slot's textures (the main menu)");
  if (v.age[0]) v.age[0]->Release();
  v = saved;
  drep::g_lastEvalQpc = last0, drep::g_releasePending = pend0;
  c->Release(), dev->Release();
}

// ---- A2: the signal ------------------------------------------------------------------------------------------------
void Dlss5Signal() {
  using drep::Dlss5Output;
  constexpr uint32_t kEv = 180;  // DLSS-NR evaluations per second (two views at 90 Hz)
  Check(Dlss5Output(true, 1u | 8u, kEv, 100, false, 0) && Dlss5Output(true, 1u | 8u, kEv, 100, false, 1),
        "DLSS 5 signal: NR on, attached, evaluating, fresh, no quad focus -> every view");
  Check(!Dlss5Output(false, 1u | 8u, kEv, 0, true, 2), "DLSS 5 signal: no status block -> never (the plain repair)");
  Check(!Dlss5Output(true, 8u, kEv, 0, true, 2) && !Dlss5Output(true, 1u, kEv, 0, true, 2),
        "DLSS 5 signal: NR off (the DLSS 5 key) or Cheeky not attached -> the plain repair");
  Check(!Dlss5Output(true, 1u | 8u, kEv, 2500, true, 2), "DLSS 5 signal: a block not published for 2.5 s -> the plain repair");
  // B3 (review 2026-12-01 PM): NR on but not evaluating (failing, no NGX feature yet) -> the plain repair, every class.
  Check(!Dlss5Output(true, 1u | 8u, 0, 0, false, 0) && !Dlss5Output(true, 1u | 8u, 0, 0, true, 2) &&
            !Dlss5Output(true, 1u | 2u | 8u, 0, 0, true, 2),
        "DLSS 5 signal B3: NR on with 0 evaluations per second -> the plain repair");
  // B3: quad focus -> a stand-in or a known focus view only; never a periphery view nor a view of no known class.
  Check(Dlss5Output(true, 1u | 2u | 8u, kEv, 0, true, 1) && Dlss5Output(true, 1u | 2u | 8u, kEv, 0, true, 0) &&
            Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 2) && !Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 1) &&
            !Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 0),
        "DLSS 5 signal B3: quad focus -> a stand-in or a focus view; never a periphery or an unknown view");
  drep::CheekyStatusHead h{drep::kCheekyStatusMagic, 1u, 128u, 2u, GetTickCount64(), GetCurrentProcessId(), 1u | 8u, 0u, kEv};
  uint32_t fl = 0, ev = 0;
  uint64_t age = 99;
  drep::g_testCheeky = &h;
  const bool ok = drep::ReadCheekyStatus(&fl, &ev, &age);
  h.version = 2;
  const bool badVersion = drep::ReadCheekyStatus(&fl, &ev, &age);
  drep::g_testCheeky = nullptr;
  Check(ok && fl == 9u && ev == kEv && age < 1000 && !badVersion,
        "DLSS 5 signal: the status block's flags, NR evaluations per second (offset 36) and age read; another version refused");
  // B2: the state logged per view class: quad focus alternating periphery (plain) and focus (toned) every frame logs
  // the focus once (the first plain state is not news), and a later change of either class once more.
  int logged[3] = {-1, -1, -1}, lines = 0;
  for (int f = 0; f < 100; ++f) {
    lines += drep::Dlss5LogChange(logged, drep::Dlss5LogClass(false, 1), 0);
    lines += drep::Dlss5LogChange(logged, drep::Dlss5LogClass(true, 0), 2);  // the focus as Cheeky's stand-in
    lines += drep::Dlss5LogChange(logged, drep::Dlss5LogClass(false, 2), 2);
  }
  const int steady = lines;
  for (int f = 0; f < 50; ++f) lines += drep::Dlss5LogChange(logged, drep::Dlss5LogClass(false, 2), 0);  // the DLSS 5 key off
  Check(steady == 1 && lines == 2,
        "DLSS 5 B2: per-class state: quad focus flips every frame log once, a real change once more (no per-frame lines)");
}

// ---- A2: the colour transfer on WARP ---------------------------------------------------------------------------------
float ToneCurve(float c) { return 1.6f * std::pow(std::max(c, 0.f), 0.75f); }
// The world: a smooth colour gradient (a different slope per channel), sampled where the texel samples (jittered).
void World(float x, float y, float* rgb) {
  rgb[0] = 0.15f + 0.5f * x / kW, rgb[1] = 0.2f + 0.4f * y / kH, rgb[2] = 0.3f + 0.2f * (x + y) / (kW + kH);
}
constexpr float kBoxC = 0.05f;
constexpr float kTrail = 24.f;  // the repair window behind the box: 6 frames at 4 px
// DLSS's trail at frame k: what the box uncovered since the first frame with history (frame 1), at most the window.
float TrailLen(int k) { return std::min(static_cast<float>(std::max(k, 0)) * 4.f, kTrail); }
// A frame: the world, a box [x0, x0 + 16) x [20.25, 44.25) moving by v, sampled with the frame's jitter.
Frame Scene2(int idx, float x0, float v) {
  Frame fr;
  fr.jx = Halton(idx + 1, 2) - 0.5f, fr.jy = Halton(idx + 1, 3) - 0.5f;
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      const int k = y * kW + x;
      const float sx = x + 0.5f + fr.jx, sy = y + 0.5f + fr.jy;
      if (Covers(x0, 20.25f, x0 + 16.f, 44.25f, x, y, fr.jx, fr.jy)) {
        fr.col[k * 4] = fr.col[k * 4 + 1] = fr.col[k * 4 + 2] = kBoxC;
        fr.z[k] = kObjZ, fr.mv[k * 2] = -v, fr.mv[k * 2 + 1] = 0.f;
      } else {
        World(sx, sy, &fr.col[k * 4]);
        fr.z[k] = kBgZ, fr.mv[k * 2] = fr.mv[k * 2 + 1] = 0.f;
      }
      fr.col[k * 4 + 3] = 1.f;
    }
  return fr;
}
// "DLSS 5's output" of a frame: the world through the curve at each output pixel's position; the box toned; behind the
// box (where it stood within the repair window, 6 frames: DLSS's history) its trail.
std::vector<float> Dlss5Out(float x0, float trail) {
  std::vector<float> o(kOW * kOH * 4);
  for (int y = 0; y < kOH; ++y)
    for (int x = 0; x < kOW; ++x) {
      const float px = (x + 0.5f) * kW / kOW, py = (y + 0.5f) * kH / kOH;
      float* c = &o[(static_cast<size_t>(y) * kOW + x) * 4];
      const bool inY = py >= 20.25f && py < 44.25f;
      if (inY && px >= x0 && px < x0 + 16.f) {
        c[0] = c[1] = c[2] = ToneCurve(kBoxC);
      } else if (inY && px >= x0 - trail && px < x0) {
        c[0] = c[1] = c[2] = ToneCurve(kBoxC);
      } else {
        World(px, py, c);
        for (int k = 0; k < 3; ++k) c[k] = ToneCurve(c[k]);
      }
      c[3] = 1.f;
    }
  return o;
}
// One evaluation with the given output image; returns the output after drep::After.
std::vector<float> Eval(Feature& ft, const Frame& fr, const std::vector<float>& out) {
  g_rig.c->UpdateSubresource(ft.color, 0, nullptr, fr.col.data(), kW * 16, 0);
  g_rig.c->UpdateSubresource(ft.depth, 0, nullptr, fr.z.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(ft.mv, 0, nullptr, fr.mv.data(), kW * 8, 0);
  g_rig.c->UpdateSubresource(ft.out, 0, nullptr, out.data(), kOW * 16, 0);
  ft.p.f["Jitter.Offset.X"] = fr.jx, ft.p.f["Jitter.Offset.Y"] = fr.jy;
  drep::After(g_rig.c, ft.h, &ft.p);
  return ReadTex<float>(ft.out, kOW, kOH, 4);
}

struct ToneStats {
  int repaired = 0, darkened = 0, applied = 0;
  double maxErr = 0, sumErr = 0, maxChange = 0;
  uint64_t toned = 0;
};
// The moving box over N frames on a fresh feature, the Cheeky block given (or none). ref: the plain run's changed
// pixels and their blend weights (filled by the plain run, read by the toned run).
struct PixW {
  int frame, i;
  float w;
};
ToneStats RunBox(const drep::CheekyStatusHead* cheeky, std::vector<PixW>* weights, bool fill, std::vector<std::vector<float>>* outs) {
  static int handleA, handleB;
  Feature ft;
  ToneStats s;
  if (!ft.Make(fill ? &handleA : &handleB)) return s;
  drep::g_testCheeky = cheeky;
  const uint64_t toned0 = drep::g_toned.load(), applied0 = drep::g_applied.load();
  constexpr int N = 8;
  constexpr float v = 4.f;
  for (int k = 0; k < N; ++k) {
    const float x0 = 6.3f + v * k;
    const Frame fr = Scene2(k, x0, v);
    const std::vector<float> in = Dlss5Out(x0, TrailLen(k));
    const std::vector<float> res = Eval(ft, fr, in);
    if (outs) outs->push_back(res);
    if (getenv("QV_DLSS_TONE_DUMP") && cheeky && (cheeky->flags & 1u) && k == 7)
      if (drep::ViewState* vs = ft.Slot(); vs && vs->tone) {
        D3D11_BUFFER_DESC bd{};
        vs->tone->GetDesc(&bd);
        bd.Usage = D3D11_USAGE_STAGING, bd.BindFlags = 0, bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ, bd.MiscFlags = 0;
        ID3D11Buffer* sb = nullptr;
        if (SUCCEEDED(g_rig.dev->CreateBuffer(&bd, nullptr, &sb))) {
          g_rig.c->CopyResource(sb, vs->tone);
          D3D11_MAPPED_SUBRESOURCE mp{};
          if (SUCCEEDED(g_rig.c->Map(sb, 0, D3D11_MAP_READ, 0, &mp))) {
            const float* t = static_cast<const float*>(mp.pData);
            for (int ti : {65, 66, 67, 77, 78, 79, 89, 90, 91}) {
              const float* q = t + ti * 13;
              const double n = q[0];
              printf("    tile %d n %.0f", ti, n);
              for (int c = 0; c < 3 && n > 0; ++c) {
                const double mx = q[1 + c] / n, my = q[4 + c] / n, vx = q[7 + c] / n - mx * mx, cxy = q[10 + c] / n - mx * my;
                printf("  ch%d mx %.3f my %.3f vx %.5f slope %.3f", c, mx, my, vx, vx > 1e-9 ? cxy / vx : 0.0);
              }
              printf("\n");
            }
            g_rig.c->Unmap(sb, 0);
          }
          sb->Release();
        }
      }
    if (res.empty()) continue;
    for (int y = 0; y < kOH; ++y)
      for (int x = 0; x < kOW; ++x) {
        const int i = y * kOW + x;
        const float* a = &in[i * 4];
        const float* b = &res[i * 4];
        float d = 0.f;
        for (int c = 0; c < 3; ++c) d = std::max(d, std::fabs(b[c] - a[c]));
        if (d == 0.f) continue;
        // The world here, in DLSS 5's tones (what a repaired pixel should show).
        const float px = (x + 0.5f) * kW / kOW, py = (y + 0.5f) * kH / kOH;
        float wv[3];
        World(px, py, wv);
        const bool inTrail = py >= 20.25f && py < 44.25f && px >= x0 - TrailLen(k) && px < x0;
        if (!inTrail) {  // outside the trail the output is DLSS 5's own: any change is the clamp (or a stray repair)
          float rel = 0.f;
          for (int c = 0; c < 3; ++c) rel = std::max(rel, std::fabs(b[c] - a[c]) / std::max(a[c], 1e-4f));
          s.maxChange = std::max(s.maxChange, static_cast<double>(rel));
          s.darkened += (b[0] + b[1] + b[2]) < 0.98f * (a[0] + a[1] + a[2]);
          if (getenv("QV_DLSS_TONE_DUMP") && rel > 0.01f && cheeky && (cheeky->flags & 1u))
            printf("    frame %d outside the trail px %d,%d: %.3f %.3f %.3f -> %.3f %.3f %.3f\n", k, x, y, a[0], a[1], a[2], b[0], b[1], b[2]);
          continue;
        }
        if (fill) {
          // The blend weight from the plain run: res = lerp(trail, raw world, w) (the channel that moved most).
          int c = 0;
          for (int k2 = 1; k2 < 3; ++k2)
            if (std::fabs(wv[k2] - a[k2]) > std::fabs(wv[c] - a[c])) c = k2;
          const float w = std::clamp((b[c] - a[c]) / (wv[c] - a[c]), 0.f, 1.f);
          weights->push_back({k, i, w});
          float err = 0.f;
          for (int c2 = 0; c2 < 3; ++c2) {
            const float want = a[c2] + (ToneCurve(wv[c2]) - a[c2]) * w;
            err = std::max(err, std::fabs(b[c2] - want) / want);
          }
          ++s.repaired, s.maxErr = std::max(s.maxErr, static_cast<double>(err)), s.sumErr += err;
        }
      }
  }
  s.toned = drep::g_toned.load() - toned0;
  s.applied = static_cast<int>(drep::g_applied.load() - applied0);
  drep::g_testCheeky = nullptr;
  drep::ReleaseAll();
  ft.Free();
  return s;
}

void ToneWarp() {
  printf("-- DLSS 5 colour transfer (dlss_repair.h kToneShader + DREP_TONE blend on WARP) --\n");
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_rig.dev, nullptr, &g_rig.c))) {
    QvSkip("DLSS 5 transfer: no WARP device\n");
    return;
  }
  if (!drep::Compile()) {
    Check(false, "DLSS 5 transfer: the repair shaders compile");
  } else {
    Check(!drep::g_toneBlob.empty() && !drep::g_toneInBlob.empty() && !drep::g_blendToneBlob.empty() && !drep::g_blendToneInBlob.empty(),
          "DLSS 5 transfer: the tone pass and the toned blend compile (both read paths)");
    SavedGlobals saved;
    RepairDefaults();
    {
      drep::Tuning t = drep::g_tuning.Load();
      t.flatFrames = 0;  // the short window only (the weight then comes from the age alone)
      drep::g_tuning.Store(t);
    }
    WarmUp();
  for (const bool copy : {false, true}) {
    drep::g_testForceCopy = copy;  // DLSS's output read in place (WARP can), then through the copy
    const std::string m = copy ? " [over a copy]" : " [in place]";
    drep::CheekyStatusHead on{drep::kCheekyStatusMagic, 1u, 128u, 2u, GetTickCount64(), GetCurrentProcessId(), 1u | 8u, 0u, 180u};
    drep::CheekyStatusHead keyOff = on;
    keyOff.flags = 8u;  // Cheeky attached, DLSS 5 key off
    // 1. The plain run (no DLSS 5 signal) over DLSS 5's image: its blend weights, and the bug the transfer fixes.
    std::vector<PixW> weights;
    std::vector<std::vector<float>> plainOut, offOut;
    const ToneStats plain = RunBox(nullptr, &weights, true, &plainOut);
    // 2. The same frames with Cheeky's block saying DLSS 5 is on.
    std::vector<std::vector<float>> tonedOut;
    const ToneStats toned = RunBox(&on, nullptr, false, &tonedOut);
    // 3. Cheeky attached with the DLSS 5 key off: the plain repair, bit for bit.
    const ToneStats keyOffRun = RunBox(&keyOff, nullptr, false, &offOut);
    double maxErr = 0, sumErr = 0, plainErr = 0, farMax = 0;  // farMax: 2 render px or more behind the box
    int n = 0;
    for (const PixW& pw : weights) {
      if (pw.frame >= static_cast<int>(tonedOut.size()) || tonedOut[pw.frame].empty()) continue;
      const float x0 = 6.3f + 4.f * pw.frame;
      const std::vector<float> in = Dlss5Out(x0, TrailLen(pw.frame));
      const int x = pw.i % kOW, y = pw.i / kOW;
      float wv[3];
      World((x + 0.5f) * kW / kOW, (y + 0.5f) * kH / kOH, wv);
      float err = 0.f, perr = 0.f;
      for (int c = 0; c < 3; ++c) {
        const float a = in[pw.i * 4 + c], want = a + (ToneCurve(wv[c]) - a) * pw.w;
        err = std::max(err, std::fabs(tonedOut[pw.frame][pw.i * 4 + c] - want) / want);
        perr = std::max(perr, std::fabs(plainOut[pw.frame][pw.i * 4 + c] - want) / want);
      }
      maxErr = std::max(maxErr, static_cast<double>(err)), sumErr += err, plainErr += perr, ++n;
      if ((x + 0.5f) * kW / kOW < x0 - 2.f) farMax = std::max(farMax, static_cast<double>(err));
      if (getenv("QV_DLSS_TONE_DUMP") && err > 0.04f)
        printf("    frame %d px %d,%d w %.2f toned %.3f %.3f %.3f want(world %.3f %.3f %.3f)\n", pw.frame, x, y, pw.w,
               tonedOut[pw.frame][pw.i * 4], tonedOut[pw.frame][pw.i * 4 + 1], tonedOut[pw.frame][pw.i * 4 + 2], ToneCurve(wv[0]),
               ToneCurve(wv[1]), ToneCurve(wv[2]));
    }
    const std::string g = copy ? "tone.copy" : "tone.inplace";
    for (const auto& o : plainOut) dlssgold::AddV(g + ".plain", o);
    for (const auto& o : tonedOut) dlssgold::AddV(g + ".toned", o);
    for (const auto& o : offOut) dlssgold::AddV(g + ".keyoff", o);
    dlssgold::Print("tone.");
    const bool same = plainOut == offOut;
    printf("  DLSS 5 transfer%s: %d repaired pixels (plain run, %d blends); toned run: %d blends, %llu toned, error vs the toned "
           "world max %.2f %% (%.2f %% 2 px or more behind the box) mean %.2f %%; plain run's error there %.1f %% mean; outside the trail: plain darkened %d pixels "
           "(max change %.1f %%), toned darkened %d (max change %.2f %%); DLSS 5 key off identical to no Cheeky: %d\n",
           m.c_str(), plain.repaired, plain.applied, toned.applied, static_cast<unsigned long long>(toned.toned), 100 * maxErr, 100 * farMax,
           n ? 100 * sumErr / n : 0.0, n ? 100 * plainErr / n : 0.0, plain.darkened, 100 * plain.maxChange, toned.darkened,
           100 * toned.maxChange, same);
    Check(plain.repaired > 50 && n == plain.repaired, ("DLSS 5 transfer: the moving box's trail is repaired (plain run)" + m).c_str());
    Check(n && plainErr / n > 0.10, ("DLSS 5 transfer: without the transfer the repaired pixels miss DLSS 5's tones (the A2 bug, > 10 %)" + m).c_str());
    Check(toned.toned > 0 && toned.applied == plain.applied && plain.toned == 0,
          ("DLSS 5 transfer: Cheeky's block with NR on -> every blend toned; none without it" + m).c_str());
    // The blend weight is read back from the plain run (one channel), so a few per cent is the reference's own noise.
    // Within 2 render px of the box the world sample is extrapolated from the world texels only (the box's are left out),
    // so it differs from the analytic world the reference uses: a looser bound there.
    Check(n && farMax < 0.06 && maxErr < 0.08 && sumErr / n < 0.015,
          ("DLSS 5 transfer: repaired pixels land within 6 % of the current frame in DLSS 5's tones (8 % at the box's edge, mean "
           "1.5 %)" + m).c_str());
    Check(plain.darkened > 0, ("DLSS 5 transfer: without the transfer the light clamp darkens what DLSS 5 brightened (the A2 bug)" + m).c_str());
    Check(toned.darkened == 0 && toned.maxChange < 0.01,
          ("DLSS 5 transfer: with it the light clamp leaves DLSS 5's brighter output alone (no pixel outside the trail changed by 1 %)" + m).c_str());
    Check(same && keyOffRun.toned == 0, ("DLSS 5 transfer: Cheeky attached with the DLSS 5 key off -> the plain repair, bit for bit" + m).c_str());
    Check(!drep::g_dead.load(), ("DLSS 5 transfer: the repair did not stop itself" + m).c_str());
  }
  drep::g_testForceCopy = false;
  }
  Rel(g_rig.c), Rel(g_rig.dev);
}

void Run() {
  printf("-- DLSS lifecycle: idle release (B1), DLSS 5 signal and colour transfer (A2) --\n");
  IdleDecision();
  IdleTickFrees();
  Dlss5Signal();
  ToneWarp();
}

}  // namespace dlsslifetest
