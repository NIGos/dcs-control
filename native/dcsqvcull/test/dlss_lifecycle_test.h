// The DLSS repair's lifecycle and DLSS 5 (src\dlss_repair.h, dlss_repair_tick.h):
//   - the worker's idle release (IdleDecide, IdleTick): idle slots and a pending release freed also while DLSS does
//       not evaluate, never with an evaluation in flight or the evaluation lock held;
//   - DLSS 5 in the output (Dlss5Output from Cheeky's status block) and the colour transfer on WARP, through
//       drep::After itself: the "DLSS 5 output" is the current frame through a known tone curve (per channel
//       1.6 * c^0.75, brighter than the input); repaired pixels must land on the toned value, and the light clamp must
//       not darken what the curve brightened; without the status block nothing changes (the plain blend, bit for bit).
// Uses the shared WARP rig (dlss_rig.h) and the shader bench's features (dlss_shader_bench_test.h). QV_DLSS_BENCH_ONLY=1 / QV_DLSS_PARTS_ONLY=1 run it too.
#pragma once

namespace dlsslifetest {

namespace drep = dlssv::life::drep;
using namespace dlssbench;

// ---- the idle release ------------------------------------------------------------------------------------------------------------
void IdleDecision() {
  const int64_t f = 10000000;
  const int64_t now = 100 * f;
  auto is = [](const drep::IdleWork& w, bool rel, bool slots) { return w.release == rel && w.freeSlots == slots; };
  Check(is(drep::IdleDecide(now, now - 3 * f, f, 0, true, true), true, true),
        "DLSS idle release: no evaluation for 3 s, none in flight -> the pending release and the idle slots are freed by the worker");
  Check(is(drep::IdleDecide(now, now - f, f, 0, true, true), false, false),
        "DLSS idle release: an evaluation 1 s ago -> the worker leaves it to the render thread");
  Check(is(drep::IdleDecide(now, now - 10 * f, f, 1, true, true), false, false),
        "DLSS idle release: an evaluation in flight -> nothing freed");
  Check(is(drep::IdleDecide(now, now - 10 * f, f, 0, false, true), false, true) &&
            is(drep::IdleDecide(now, now - 10 * f, f, 0, true, false), true, false),
        "DLSS idle release: only what is there (a release without slots, slots without a release)");
  Check(is(drep::IdleDecide(now, 0, f, 0, true, false), true, false), "DLSS idle release: never evaluated -> a pending release is still taken");
}

// IdleTick on a slot that holds a texture: freed when idle, kept with an evaluation in flight or the lock held.
void IdleTickFrees() {
  if (!OpenWarp()) {
    QvSkip("DLSS idle release tick: no WARP device\n");
    return;
  }
  ID3D11Device* dev = g_rig.dev;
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
  Check(v.handle == &handle && v.age[0], "DLSS idle release: IdleTick keeps the slot while an evaluation is in flight");
  inFlight = 0;
  AcquireSRWLockExclusive(&drep::g_evalLock);  // an evaluation holds the lock (between Before and NGX, say)
  drep::IdleTick(inFlight);
  ReleaseSRWLockExclusive(&drep::g_evalLock);
  Check(v.handle == &handle && v.age[0], "DLSS idle release: IdleTick never waits for or runs beside an evaluation holding the lock");
  const uint64_t freed0 = drep::g_idleFreed.load();
  drep::IdleTick(inFlight);
  Check(!v.handle && !v.age[0] && drep::g_idleFreed.load() == freed0 + 1,
        "DLSS idle release: no evaluation for 5 s -> IdleTick frees the idle slot's textures (the main menu)");
  if (v.age[0]) v.age[0]->Release();
  v = saved;
  drep::g_lastEvalQpc = last0, drep::g_releasePending = pend0;
  CloseWarp();
}

// ---- DLSS 5: the signal ------------------------------------------------------------------------------------------------
void Dlss5Signal() {
  using drep::Dlss5Output;
  constexpr uint32_t kEv = 180;  // DLSS-NR evaluations per second (two views at 90 Hz)
  // (No block, NR on / off, a stale block, 0 evaluations and quad focus's periphery / focus views run through
  // EvaluateFeature in dlss_validate_test.h's lifecycle; here what it does not reach.)
  Check(!Dlss5Output(true, 1u, kEv, 0, true, 2), "DLSS 5 signal: Cheeky not attached -> the plain repair");
  // NR on but not evaluating (failing, no NGX feature yet) -> the plain repair, every class.
  Check(!Dlss5Output(true, 1u | 8u, 0, 0, false, 0) && !Dlss5Output(true, 1u | 8u, 0, 0, true, 2) &&
            !Dlss5Output(true, 1u | 2u | 8u, 0, 0, true, 2),
        "DLSS 5 signal: NR on with 0 evaluations per second -> the plain repair");
  // quad focus -> a known focus view, or a stand-in of no known class; never a periphery view (Cheeky keeps its stand-in
  // handle for those too) nor another view of no known class.
  Check(!Dlss5Output(true, 1u | 2u | 8u, kEv, 0, true, 1) && Dlss5Output(true, 1u | 2u | 8u, kEv, 0, true, 0) &&
            Dlss5Output(true, 1u | 2u | 8u, kEv, 0, true, 2) && Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 2) &&
            !Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 1) && !Dlss5Output(true, 1u | 2u | 8u, kEv, 0, false, 0),
        "DLSS 5 signal: quad focus -> a focus view or a stand-in of no known class; never a periphery or another unknown view");
  Check(drep::Dlss5LogClass(true, 1) == 1 && drep::Dlss5LogClass(true, 0) == 2 && drep::Dlss5LogClass(true, 2) == 2 &&
            drep::Dlss5LogClass(false, 1) == 1 && drep::Dlss5LogClass(false, 0) == 0,
        "DLSS 5 log: a periphery stand-in is logged as periphery, one of no known class as focus");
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
  // the state logged per view class: quad focus alternating periphery (plain) and focus (toned) every frame logs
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
        "DLSS 5: per-class state: quad focus flips every frame log once, a real change once more (no per-frame lines)");
  // The low-light gate (final audit B1): a Cheeky stand-in of a periphery view is periphery, so the scene level can be the
  // periphery's; only a stand-in of unknown class counts as focus.
  Check(!drep::GateFocusView(true, 1) && drep::GateFocusView(true, 2) && drep::GateFocusView(true, 0) &&
            !drep::GateFocusView(false, 1) && drep::GateFocusView(false, 2) && !drep::GateFocusView(false, 0),
        "low-light gate: focus views by class, a periphery stand-in is periphery");
  {
    const int64_t fq = 10'000'000, now = 100 * fq;
    drep::gate::Reading r[2]{};
    r[0].meanLog2 = -2.0; r[0].n = 100; r[0].qpc = now; r[0].focus = drep::GateFocusView(true, 1);  // periphery stand-in, bright
    r[1].meanLog2 = -6.0; r[1].n = 300; r[1].qpc = now; r[1].focus = drep::GateFocusView(true, 2);  // focus stand-in, dark
    double level = 0, all = 0;
    Check(drep::gate::SceneLevel(r, 2, now, fq, &level, &all) && std::abs(level - 0.25) < 1e-9 && all < 0.1,
          "low-light gate: with Cheeky stand-ins the scene level is the periphery's, not the mean of all views");
  }
}

// ---- DLSS 5: the colour transfer on WARP ---------------------------------------------------------------------------------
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
      const float px = RenderPos(x, kW, kOW), py = RenderPos(y, kH, kOH);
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
  ft.p.f["Jitter.Offset.X"] = -fr.jx, ft.p.f["Jitter.Offset.Y"] = -fr.jy;  // DCS / DLSS: the image shift = minus the sample offset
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
        const float px = RenderPos(x, kW, kOW), py = RenderPos(y, kH, kOH);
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
  if (!OpenWarp()) {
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
      t.Set(::dkeys::kEdgeRepairFlatFrames, 0);  // the short window only (the weight then comes from the age alone)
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
      World(RenderPos(x, kW, kOW), RenderPos(y, kH, kOH), wv);
      float err = 0.f, perr = 0.f;
      for (int c = 0; c < 3; ++c) {
        const float a = in[pw.i * 4 + c], want = a + (ToneCurve(wv[c]) - a) * pw.w;
        err = std::max(err, std::fabs(tonedOut[pw.frame][pw.i * 4 + c] - want) / want);
        perr = std::max(perr, std::fabs(plainOut[pw.frame][pw.i * 4 + c] - want) / want);
      }
      maxErr = std::max(maxErr, static_cast<double>(err)), sumErr += err, plainErr += perr, ++n;
      if (RenderPos(x, kW, kOW) < x0 - 2.f) farMax = std::max(farMax, static_cast<double>(err));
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
    Check(n && plainErr / n > 0.10, ("DLSS 5 transfer: without the transfer the repaired pixels miss DLSS 5's tones (> 10 %: what the transfer fixes)" + m).c_str());
    Check(toned.toned > 0 && toned.applied == plain.applied && plain.toned == 0,
          ("DLSS 5 transfer: Cheeky's block with NR on -> every blend toned; none without it" + m).c_str());
    // The blend weight is read back from the plain run (one channel), so a few per cent is the reference's own noise.
    // Within 2 render px of the box the world sample is extrapolated from the world texels only (the box's are left out),
    // so it differs from the analytic world the reference uses: a looser bound there.
    Check(n && farMax < 0.06 && maxErr < 0.08 && sumErr / n < 0.015,
          ("DLSS 5 transfer: repaired pixels land within 6 % of the current frame in DLSS 5's tones (8 % at the box's edge, mean "
           "1.5 %)" + m).c_str());
    Check(plain.darkened > 0, ("DLSS 5 transfer: without the transfer the light clamp darkens what DLSS 5 brightened (what the transfer fixes)" + m).c_str());
    Check(toned.darkened == 0 && toned.maxChange < 0.01,
          ("DLSS 5 transfer: with it the light clamp leaves DLSS 5's brighter output alone (no pixel outside the trail changed by 1 %)" + m).c_str());
    Check(same && keyOffRun.toned == 0, ("DLSS 5 transfer: Cheeky attached with the DLSS 5 key off -> the plain repair, bit for bit" + m).c_str());
    Check(!drep::g_dead.load(), ("DLSS 5 transfer: the repair did not stop itself" + m).c_str());
  }
  drep::g_testForceCopy = false;
  }
  CloseWarp();
}

// ---- the low-light gate ([DLSS] EdgeRepairLowLight, fix/day-gate) ------------------------------------------------------
void LowLightGateStep() {
  namespace G = drep::gate;
  const double on = 0.01;
  G::State s;
  s = G::Step(s, 0.1, on, 0.0);
  Check(s.w == 0.0 && !s.open, "low light gate: the first reading by day closes it at once (no fade at a mission start)");
  G::State n;
  n = G::Step(n, 0.002, on, 0.0);
  Check(n.w == 1.0 && n.open, "low light gate: the first reading at dusk opens it at once");
  G::State b1 = G::Step(G::State{}, 0.012, on, 0.0), b2 = G::Step(G::State{}, 0.018, on, 0.0);
  Check(b1.open && b1.w == 1.0 && !b2.open && b2.w == 0.0, "low light gate: a first reading inside the band takes its nearer side");
  // hysteresis: inside the band the state stays, whichever it is
  G::State h = G::Step(n, 0.015, on, 0.1);
  G::State h2 = G::Step(s, 0.015, on, 0.1);
  Check(h.open && h.w == 1.0 && !h2.open && h2.w == 0.0, "low light gate: between the thresholds (0.01..0.02) the state is kept (no flicker at the edge)");
  // fade: 2 s from full to stock, monotonic, then exactly 0
  G::State f = n;
  int steps = 0;
  double last = 1.0;
  bool mono = true;
  while (f.w > 0.0 && steps < 1000) {
    f = G::Step(f, 0.05, on, 0.1);
    mono = mono && f.w <= last;
    last = f.w;
    ++steps;
  }
  Check(mono && f.w == 0.0 && steps == 20, "low light gate: closing fades the weight 1 -> 0 over 2 s (20 steps of 0.1 s), ending at exactly 0");
  // Apply: weight 1 changes nothing bit for bit; weight 0.5 halves the strength and weakens the light clamp
  float st = 1.f, lr = 2.f;
  G::Apply(1.0, &st, &lr);
  float st2 = 1.f, lr2 = 2.f, lr0 = 0.f;
  G::Apply(0.5, &st2, &lr2);
  G::Apply(0.5, &st2, &lr0);
  Check(st == 1.f && lr == 2.f && st2 == 0.25f && lr2 == 4.f && lr0 == 0.f,
        "low light gate: weight 1 leaves strength and clamp as they are; below 1 the strength scales and the clamp ratio grows (off stays off)");
  double m = 0.0;
  Check(G::MeterMean(64u * 10u * 4u, 4u, &m) && std::fabs(m - (10.0 + DREP_METER_LO)) < 1e-9 && !G::MeterMean(5u, 0u, &m),
        "low light gate: the meter's fixed-point sum reads back as the mean log2 luminance");
  G::Reading rd[3] = {{-6.0, 100, 1000}, {-8.0, 300, 1000}, {0.0, 1000, 1}};  // the third is stale
  double level = 0.0;
  Check(G::SceneLevel(rd, 3, 1000, 100, &level) && std::fabs(level - std::exp2(-7.5)) < 1e-12,
        "low light gate: the scene level is the views' log means weighted by their samples, stale readings left out");
  // REVIEW_R4 #6: with quad views only the periphery counts (the focus follows the gaze); focus alone: every view
  G::Reading q[4] = {{-6.0, 100, 1000, false}, {-8.0, 100, 1000, false}, {-2.0, 900, 1000, true}, {-2.0, 900, 1000, true}};
  double all = 0.0;
  Check(G::SceneLevel(q, 4, 1000, 100, &level, &all) && std::fabs(level - std::exp2(-7.0)) < 1e-12 &&
            std::fabs(all - std::exp2((-6.0 * 100 - 8.0 * 100 - 2.0 * 1800) / 2000.0)) < 1e-12,
        "low light gate: with quad views the level is the periphery's (the focus views' bright sky does not move it); 'all' keeps every view");
  G::Reading fo[2] = {{-6.0, 100, 1000, true}, {-8.0, 300, 1000, true}};
  Check(G::SceneLevel(fo, 2, 1000, 100, &level) && std::fabs(level - std::exp2(-7.5)) < 1e-12,
        "low light gate: without a periphery reading every view counts");
  // REVIEW_R4 #2: a readback that never lands opens the gate after kBlindReads failed reads; one reading closes the case
  // (QPC at 1 MHz; a reading at 1 s, then reads failing from 40 s on, past kBlindHoldSec.)
  const int64_t hz = 1000000, late = 40 * hz;
  G::Ctl c;
  for (uint32_t i = 0; i + 1 < G::kBlindReads; ++i) G::Read(c, i % 2 ? -1 : 0, 0, hz);  // 'not due yet' neither counts nor resets
  bool notYet = !c.blind;
  for (uint32_t i = 0; i < G::kBlindReads; ++i) G::Read(c, -1, 0, hz);
  const bool blindNow = c.blind;
  G::Read(c, 1, hz, hz);
  Check(notYet && blindNow && !c.blind && c.miss == 0,
        "low light gate: kBlindReads failed meter reads in a row make it blind; a reading ends it");
  G::Ctl b;  // a closed gate by day, then the meter goes blind for good: it fades open as without the meter
  G::Read(b, 1, hz, hz);
  G::Weight(b, true, true, 0.1, on, 0.0);
  const bool closed0 = b.s.w == 0.0;
  for (uint32_t i = 0; i < G::kBlindReads; ++i) G::Read(b, -1, late, hz);
  int bs = 0;
  while (b.s.w < 1.0 && bs < 1000) G::Weight(b, true, false, 0.0, on, 0.125), ++bs;
  G::Ctl u;  // never a reading at all (every read failed from the start): counted as closed (-1), then full once blind
  const double u0 = G::Weight(u, true, false, 0.0, on, 0.125);
  for (uint32_t i = 0; i < G::kBlindReads; ++i) G::Read(u, -1, 0, hz);
  double u1 = -2.0;
  for (int i = 0; i < 25; ++i) u1 = G::Weight(u, true, false, 0.0, on, 0.125);
  Check(closed0 && bs == 16 && b.s.w == 1.0, "low light gate: a blind meter fades a closed gate open over 2 s");
  Check(u0 < 0.0 && u1 == 1.0,
        "low light gate: blind from the start (never a level): counted closed until blind, then fades open to full weight");
  // REVIEW_R5 #1: by day on a PC whose readback lands only now and then (quad views at 72 fps: 288 reads a second, one
  // reading every 1.5 s). Before the fix the gate went blind between readings and the repair ran at 0.2-0.4 weight
  // by day; now it keeps the last state (closed) while the last reading is recent.
  {
    G::Ctl d;
    G::Reading dr[1];
    const int64_t step = hz / 288, every = hz * 3 / 2;
    double wMax = -1.0;
    bool everBlind = false, closedAtStart = false;
    int64_t lastRead = -every;
    for (int64_t t = hz; t < 120 * hz; t += step) {
      int r = -1;
      if (t - lastRead >= every) r = 1, lastRead = t, dr[0] = G::Reading{std::log2(0.1), 1000, t, false};
      G::Read(d, r, t, hz);
      double level = 0.0;
      const bool have = G::SceneLevel(dr, 1, t, hz, &level);
      const double w = G::Weight(d, true, have, level, on, static_cast<double>(step) / hz);
      if (t == hz) closedAtStart = w == 0.0;
      wMax = (std::max)(wMax, w);
      everBlind = everBlind || d.blind;
    }
    Check(closedAtStart && wMax == 0.0 && !everBlind,
          "low light gate: by day with sparse meter readings (one every 1.5 s) the gate stays closed, never blind, weight 0 throughout");
    // The same PC at dusk: the gate stays open between readings (the last state kept, not re-decided).
    G::Ctl n2;
    G::Read(n2, 1, hz, hz);
    G::Weight(n2, true, true, 0.002, on, 0.0);
    for (uint32_t i = 0; i < 2 * G::kBlindReads; ++i) G::Read(n2, -1, hz + i * step, hz);
    const double nw = G::Weight(n2, true, false, 0.0, on, 0.125);
    Check(!n2.blind && nw == 1.0, "low light gate: at dusk a run of failed reads keeps the gate open (last state)");
    // Then no reading at all for kBlindHoldSec: blind, and the closed gate fades open.
    G::Ctl e;
    G::Read(e, 1, hz, hz);
    G::Weight(e, true, true, 0.1, on, 0.0);
    for (uint32_t i = 0; i < G::kBlindReads; ++i) G::Read(e, -1, hz + 20 * hz, hz);
    const bool heldAt20 = !e.blind && G::Weight(e, true, false, 0.0, on, 0.125) == 0.0;
    G::Read(e, -1, hz + 31 * hz, hz);
    const double ew = G::Weight(e, true, false, 0.0, on, 0.125);
    Check(heldAt20 && e.blind && ew > 0.0 && ew < 1.0,
          "low light gate: held 20 s after the last reading, blind past kBlindHoldSec (30 s): the closed gate starts to fade open");
    // A fade under way when the readings stop goes on to its end (no weight frozen mid-way).
    G::Ctl g;
    G::Read(g, 1, hz, hz);
    G::Weight(g, true, true, 0.002, on, 0.0);       // open
    G::Weight(g, true, true, 0.1, on, 0.5);         // day: closing, w 0.75
    int fs = 0;
    while (g.s.w > 0.0 && fs < 100) G::Weight(g, true, false, 0.0, on, 0.125), ++fs;
    Check(fs == 12 && g.s.w == 0.0 && !g.s.open, "low light gate: a fade under way finishes without new readings");
  }
  // REVIEW_R4 #3: Always with no reading at all is full weight, never the last Low light only weight
  G::Ctl a;
  const double a0 = G::Weight(a, false, false, 0.0, on, 0.0);
  Check(a0 == 1.0, "low light gate: Always without a reading is full weight");
  // REVIEW_R4 #9: live switches fade over 2 s both ways, with or without a reading
  G::Ctl l;
  G::Weight(l, true, true, 0.1, on, 0.0);  // Low light only, day: closed at once
  int up = 0;
  double lastW = l.s.w;
  bool monoUp = true;
  while (l.s.w < 1.0 && up < 1000) {
    const double w = G::Weight(l, false, false, 0.0, on, 0.125);  // Always, the readback not landing
    monoUp = monoUp && w > lastW;
    lastW = w, ++up;
  }
  int down = 0;
  while (l.s.w > 0.0 && down < 1000) G::Weight(l, true, true, 0.1, on, 0.125), ++down;  // back to Low light only by day
  Check(monoUp && up == 16 && down == 16 && l.s.w == 0.0,
        "low light gate: Low light only -> Always fades in over 2 s (even with no reading), Always -> Low light only by day fades out over 2 s");
  G::Ctl a2;
  G::Weight(a2, false, false, 0.0, on, 0.0);  // Always from the mission start
  const double first = G::Weight(a2, true, true, 0.1, on, 0.125);
  Check(first > 0.9 && first < 1.0, "low light gate: Always from the start, then Low light only by day: a fade, not a step");
}
// On WARP through drep::After: the moving box over a bright world (day) and a dark one (x 0.01, dusk); the gate on.
// Day: DLSS's output is never touched (bit for bit); dusk: the repair runs.
void LowLightGateWarp() {
  if (!OpenWarp()) {
    QvSkip("low light gate: no WARP device\n");
    return;
  }
  if (!drep::Compile() || drep::g_meterBlob.empty()) {
    Check(false, "low light gate: the scene meter compiles");
    CloseWarp();
    return;
  }
  SavedGlobals saved;
  RepairDefaults();
  auto run = [](float scale, bool gateOn, int* changed, int* frames) {
    drep::Tuning t = drep::g_tuning.Load();
    t.Set(::dkeys::kEdgeRepairFlatFrames, 0);
    t.Set(::dkeys::kEdgeRepairLowLight, gateOn ? 1 : 0);
    drep::g_tuning.Store(t);
    drep::g_missionGen.fetch_add(1);  // a new mission: the gate starts unknown
    static int handle;
    Feature ft;
    *changed = 0, *frames = 0;
    if (!ft.Make(&handle)) return;
    for (int k = 0; k < 10; ++k) {
      const float x0 = 6.3f + 4.f * k;
      Frame fr = Scene2(k, x0, 4.f);
      for (size_t i = 0; i < fr.col.size(); ++i)
        if (i % 4 != 3) fr.col[i] *= scale;
      std::vector<float> in = Dlss5Out(x0, TrailLen(k));
      for (size_t i = 0; i < in.size(); ++i)
        if (i % 4 != 3) in[i] *= scale;
      const std::vector<float> res = Eval(ft, fr, in);
      if (res.empty()) continue;
      ++*frames;
      int d = 0;
      for (size_t i = 0; i < in.size(); ++i) d += res[i] != in[i];
      *changed += d;
    }
    drep::ReleaseAll();
    ft.Free();
  };
  WarmUp();
  int dayOn = 0, dayOff = 0, duskOn = 0, nf = 0;
  const uint64_t stock0 = drep::g_gateStock.load();
  run(1.f, true, &dayOn, &nf);
  const uint64_t stockDay = drep::g_gateStock.load() - stock0;
  const float dayLevel = drep::g_gateLevel.load();
  run(1.f, false, &dayOff, &nf);
  run(0.01f, true, &duskOn, &nf);
  const float duskLevel = drep::g_gateLevel.load();
  printf("  low light gate on WARP: day level %.4f, %d values changed with the gate (%llu evaluations left stock), %d without; "
         "dusk level %.5f, %d values changed with the gate\n",
         dayLevel, dayOn, static_cast<unsigned long long>(stockDay), dayOff, duskLevel, duskOn);
  Check(nf == 10 && dayLevel > 0.02f && duskLevel < 0.01f, "low light gate: the meter reads the bright world above 0.02 and the dark one below 0.01");
  Check(dayOn == 0 && stockDay == 10 && dayOff > 0,
        "low light gate: by day DLSS's output is left exactly as DLSS made it (every evaluation, the first ones included); without the gate the repair changes it");
  Check(duskOn > 0, "low light gate: at dusk the repair runs with the gate on");
  Check(!drep::g_dead.load(), "low light gate: the repair did not stop itself");
  CloseWarp();
}

// f7 VRAM ([DLSS] EdgeRepairParkAfter): with the low-light gate on, day / dusk / day / dusk on WARP, the repair's own
// textures freed after 3 closed evaluations and made again when the gate opens, against 0 (kept, the old behaviour):
// every output image byte-identical. A fixed clock (50 ms an evaluation) so both runs see the same gate weights.
inline int64_t g_parkNow = 0;
inline int64_t ParkClock() { return g_parkNow; }
void ParkWarp() {
  if (!OpenWarp()) {
    QvSkip("edge repair park: no WARP device\n");
    return;
  }
  if (!drep::Compile() || drep::g_meterBlob.empty()) {
    Check(false, "edge repair park: the scene meter compiles");
    CloseWarp();
    return;
  }
  SavedGlobals saved;
  RepairDefaults();
  WarmUp();
  LARGE_INTEGER f, t0;
  QueryPerformanceFrequency(&f);
  struct Arm {
    std::vector<std::vector<float>> out;
    uint64_t parks = 0, unparks = 0, failed = 0;
    int changedDusk = 0;
    bool freedWhileDay = false, madeAtDusk = false;
  };
  // Day 8, dusk 60, day 60, dusk 60 evaluations (the gate's 2 s fades are 40 evaluations).
  const int phases[4] = {8, 60, 60, 60};
  auto run = [&](int parkAfter, Arm& a) {
    drep::Tuning t = drep::g_tuning.Load();
    t.Set(::dkeys::kEdgeRepairFlatFrames, 0);
    t.Set(::dkeys::kEdgeRepairLowLight, 1);
    t.Set(::dkeys::kEdgeRepairParkAfter, parkAfter);
    drep::g_tuning.Store(t);
    drep::g_missionGen.fetch_add(1);
    QueryPerformanceCounter(&t0);
    g_parkNow = t0.QuadPart - 15 * f.QuadPart;  // ends before the real clock: FreeIdleSlots keeps a static last check
    drep::g_testQpc = &ParkClock;
    const uint64_t p0 = drep::g_parks.load(), u0 = drep::g_unparks.load(), f0 = drep::g_unparkFailed.load();
    static int handle;
    Feature ft;
    if (!ft.Make(&handle)) {
      drep::g_testQpc = nullptr;
      return;
    }
    int k = 0;
    for (int ph = 0; ph < 4; ++ph)
      for (int i = 0; i < phases[ph]; ++i, ++k) {
        const float scale = (ph & 1) ? 0.01f : 1.f;
        const float x0 = 6.3f + 4.f * (k % 10);
        Frame fr = Scene2(k % 10, x0, 4.f);
        for (size_t j = 0; j < fr.col.size(); ++j)
          if (j % 4 != 3) fr.col[j] *= scale;
        std::vector<float> in = Dlss5Out(x0, TrailLen(k % 10));
        for (size_t j = 0; j < in.size(); ++j)
          if (j % 4 != 3) in[j] *= scale;
        g_parkNow += f.QuadPart / 20;
        std::vector<float> res = Eval(ft, fr, in);
        if (ph & 1)
          for (size_t j = 0; j < in.size() && j < res.size(); ++j) a.changedDusk += res[j] != in[j];
        const drep::ViewState* vs = ft.Slot();
        if (ph == 0 && i == phases[0] - 1) a.freedWhileDay = vs && vs->parked && !vs->age[0] && !vs->dz[0] && !vs->list[0];
        if (ph == 1 && i == phases[1] - 1) a.madeAtDusk = vs && !vs->parked && vs->age[0] && vs->dz[0] && vs->list[0];
        a.out.push_back(std::move(res));
      }
    a.parks = drep::g_parks.load() - p0, a.unparks = drep::g_unparks.load() - u0, a.failed = drep::g_unparkFailed.load() - f0;
    drep::g_testQpc = nullptr;
    drep::ReleaseAll();
    ft.Free();
  };
  Arm keep, park;
  run(0, keep);
  run(3, park);
  int diff = 0;
  for (size_t i = 0; i < keep.out.size() && i < park.out.size(); ++i)
    for (size_t j = 0; j < keep.out[i].size() && j < park.out[i].size(); ++j)
      diff += memcmp(&keep.out[i][j], &park.out[i][j], sizeof(float)) != 0;
  printf("  edge repair park on WARP: %zu evaluations, %d values differ; parked %llu times, unparked %llu (failed %llu); "
         "values the repair changed at dusk %d (kept) / %d (parked)\n",
         park.out.size(), diff, static_cast<unsigned long long>(park.parks), static_cast<unsigned long long>(park.unparks),
         static_cast<unsigned long long>(park.failed), keep.changedDusk, park.changedDusk);
  Check(keep.parks == 0 && keep.unparks == 0 && !keep.freedWhileDay,
        "edge repair park: EdgeRepairParkAfter=0 keeps the textures (the old behaviour)");
  Check(park.parks == 2 && park.unparks == 2 && park.failed == 0 && park.freedWhileDay && park.madeAtDusk,
        "edge repair park: freed after 3 closed-gate evaluations by day, made again when the gate opens at dusk (twice)");
  Check(keep.out.size() == 188 && park.out.size() == 188 && diff == 0 && keep.changedDusk > 0,
        "edge repair park: every output byte-identical to keeping the textures (day stock, dusk repaired, again after a second park)");
  Check(!drep::g_dead.load(), "edge repair park: the repair did not stop itself");
  CloseWarp();
}

void Run() {
  printf("-- DLSS lifecycle: idle release, DLSS 5 signal and colour transfer --\n");
  IdleDecision();
  IdleTickFrees();
  Dlss5Signal();
  ToneWarp();
  LowLightGateStep();
  LowLightGateWarp();
  ParkWarp();
}

}  // namespace dlsslifetest
