// Runtime probe, edge mode, capture side (EDGE.md): does the compositor take a picture that is wider than the display AND
// handed over turned? Part of probe_run.cpp, which includes it before main and lends it the session, the frame loop and
// the mirrors. Exit codes as there; 6 = the session was never in front, so the headset's display sleeps.
#pragma once
#include "edge_pattern.h"
#include "edge_times.h"
#include "gpu_time.h"
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")

static std::string g_compositor = "pi_server.exe";
static int g_edgeWait = 60; // seconds at most until the headset shows our picture

// One picture for both eyes: its images, its swapchains and what it shows.
struct EdgePicture { const char* name = ""; int w = 0, h = 0; Fov fov[2]; Chain chain[2]; Source source[2]; };
static bool MakePicture(EdgePicture& p, const char* name, int w, int h, const Fov fov[2], bool flat = false) {
  p.name = name; p.w = w; p.h = h;
  for (int e = 0; e < 2; ++e) {
    p.fov[e] = fov[e];
    // A picture much coarser than the mirror is averaged from 4 x 4 points, a fine one takes one point a pixel.
    int n = w < 1024 ? 4 : 1; Image im(w, h); const Fov& f = p.fov[e];
    SceneRows(h, [&](int y) { uint8_t* o = im.at(0, y);
      for (int x = 0; x < w; ++x) { int sum = 0;
        for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i)
          sum += flat ? kGrey : EdgeCode(g_eyeFov[e], f.l + (x + (i + 0.5) / n) / w * (f.r - f.l), f.u - (y + (j + 0.5) / n) / h * (f.u - f.d));
        o[x * 4] = o[x * 4 + 1] = o[x * 4 + 2] = uint8_t(sum / (n * n)); o[x * 4 + 3] = 255; } });
    SetSource(p.source[e], im);
    if (!MakeChain(p.chain[e], w, h, 1, g_fmt)) return false;
  }
  return true;
}
// What the frame loop submits from now on: one picture, or `above` lying on `below`, both opaque and turned to the left.
static void ShowPicture(EdgePicture& below, EdgePicture* above, double yaw) {
  g_scene.layers = above ? 2 : 1; g_scene.flagsB = 0; g_scene.pitchA = g_scene.pitchB = 0;
  g_scene.yawA = g_scene.yawB = float(yaw);
  for (int e = 0; e < 2; ++e) {
    chA[e] = below.chain[e]; srcA[e] = below.source[e]; g_scene.fovA[e] = below.fov[e];
    if (above) { chB[e] = above->chain[e]; srcB[e] = above->source[e]; g_scene.fovB[e] = above->fov[e]; }
  }
}

// A steady piece of work for the card, a few milliseconds a refresh, like a game's: without it the card sleeps between the
// compositor's jobs, its clocks wander, and the same job takes one time now and another time later.
static ID3D11ComputeShader* g_loadShader = nullptr; static ID3D11Buffer* g_loadCount = nullptr; static ID3D11UnorderedAccessView* g_loadOut = nullptr;
static void DispatchLoad() {
  ctx->CSSetShader(g_loadShader, nullptr, 0); ctx->CSSetConstantBuffers(0, 1, &g_loadCount); ctx->CSSetUnorderedAccessViews(0, 1, &g_loadOut, nullptr);
  ctx->Dispatch(64, 64, 1); ctx->Flush();
}
static void SetLoad(UINT rounds) { UINT data[4] = {rounds, 0, 0, 0}; ctx->UpdateSubresource(g_loadCount, 0, nullptr, data, 0, 0); }
static double TimeLoad() { // milliseconds for ten of them, waited for
  D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0}; ID3D11Query* q = nullptr; if (FAILED(dev->CreateQuery(&qd, &q))) return 0;
  LARGE_INTEGER a, b, hz; QueryPerformanceFrequency(&hz); QueryPerformanceCounter(&a);
  for (int i = 0; i < 10; ++i) DispatchLoad();
  ctx->End(q); BOOL done = FALSE; while (ctx->GetData(q, &done, sizeof(done), 0) == S_FALSE) SwitchToThread();
  QueryPerformanceCounter(&b); q->Release(); return 1e3 * double(b.QuadPart - a.QuadPart) / double(hz.QuadPart);
}
static bool StartLoad(double wantMs) {
  static const char kSource[] = "cbuffer C : register(b0) { uint rounds; }; RWBuffer<uint> o : register(u0);"
    "[numthreads(16, 16, 1)] void main(uint3 id : SV_DispatchThreadID) { float v = id.x * 0.37 + id.y; [loop] for (uint i = 0; i < rounds; ++i) v = sin(v) * 1.7 + 0.3; if (v > 9) o[id.x & 63] = asuint(v); }";
  ID3DBlob* code = nullptr; D3D11_BUFFER_DESC cb{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}, ob{256, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS};
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_BUFFER}; ud.Buffer.NumElements = 64; ID3D11Buffer* out = nullptr;
  bool ok = SUCCEEDED(D3DCompile(kSource, sizeof(kSource) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, nullptr)) &&
            SUCCEEDED(dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_loadShader)) &&
            SUCCEEDED(dev->CreateBuffer(&cb, nullptr, &g_loadCount)) && SUCCEEDED(dev->CreateBuffer(&ob, nullptr, &out)) &&
            SUCCEEDED(dev->CreateUnorderedAccessView(out, &ud, &g_loadOut));
  if (code) code->Release(); if (out) out->Release(); if (!ok) return false;
  // The card wakes slowly and others use it too: half a second of work first, then the best of three each time.
  UINT rounds = 64; double ms = 0; SetLoad(4096); for (ULONGLONG until = GetTickCount64() + 500; GetTickCount64() < until;) TimeLoad();
  for (int i = 0; i < 12; ++i) {
    SetLoad(rounds); ms = TimeLoad(); for (int k = 0; k < 2; ++k) ms = std::min(ms, TimeLoad()); ms /= 10; if (ms > wantMs * 0.7) break;
    rounds = ms * 8 > wantMs ? UINT(rounds * wantMs / ms) + 1 : rounds * 8; // in steps: a short one times nothing but the start
  }
  L("load: %u rounds, %.2f ms a frame", rounds, ms); g_afterFrame = DispatchLoad; return true;
}

// The compositor shows panels of its own for a while after a session starts. Its picture counts once the middle of both
// eyes is our grey, twice in a row. Returns the exit code: 0, 3 (dark and not tracked) or 4.
static int WaitForOurPicture() {
  int good = 0, brightest = 0; ULONGLONG until = GetTickCount64() + g_edgeWait * 1000ull, told = 0; Image m;
  while (GetTickCount64() < until) {
    if (!Frames(20)) return 2;
    if (!GrabMirrorOnce("screen_mirror_handle", m)) continue;
    double share = 1;
    for (int e = 0; e < 2; ++e) { int W = m.w / 2, ours = 0, all = 0;
      for (int y = m.h / 5; y < m.h * 4 / 5; y += 3) for (int x = e * W + W / 5; x < e * W + W * 4 / 5; x += 3) {
        const uint8_t* p = m.at(x, y); ++all; ours += abs(p[0] - kGrey) <= 5 && abs(p[1] - kGrey) <= 5 && abs(p[2] - kGrey) <= 5; brightest = std::max(brightest, int(p[1])); }
      share = std::min(share, double(ours) / std::max(1, all)); }
    good = share > 0.86 ? good + 1 : 0;
    if (good == 2) return 0;
    if (GetTickCount64() - told > 3000) { told = GetTickCount64(); L("the mirror does not show our picture yet: %.0f %% of the middle is our grey", share * 100); }
  }
  if (m.w) SavePng(Wide(g_out + "\\not_our_picture.png"), m);
  return brightest < 20 && !Tracked() ? 3 : 4;
}
static bool EdgeCapture(EdgePicture& below, EdgePicture* above, double yaw, bool screen) {
  ShowPicture(below, above, yaw);
  Case c; c["kind"] = "edge-wide"; c["picture"] = above ? "layers" : below.name; c["yaw"] = F(yaw);
  return Capture(c, screen);
}

// The compositor's time a refresh for one picture, in short blocks: today's, wider by the rim, today's on the soft one, and
// back again, so that a drift of the card meets all three alike. Eight rounds, or up to twice as many until the rim's
// difference is known to a third of what the verdict turns on.
static void EdgeTiming(EdgePicture& today, EdgePicture& rim, EdgePicture& soft, bool quick) {
  GpuTime gpu; GpuClocks clocks; bool open = gpu.Open(g_compositor);
  if (!open) L("no graphics counter for %s: no times", g_compositor.c_str());
  struct Way { const char* tag; EdgePicture* below; EdgePicture* above; } ways[3] = {{"today", &today, nullptr}, {"rim", &rim, nullptr}, {"layers", &soft, &today}};
  std::map<int, TimeBlock> known[3]; int rounds = quick ? 2 : 8, half = quick ? 5 : 55;
  auto more = [&](int round) { if (round < rounds) return true; TimeDifference d = DifferenceOf(known[0], known[1]); return round < rounds * 2 && (d.rounds < rounds || d.doubt > 0.05 / 3); };
  for (int round = 0; open && more(round); ++round) for (int i = 0; i < 3; ++i) {
    int k = round % 2 ? 2 - i : i; const Way& way = ways[k]; ShowPicture(*way.below, way.above, 0); if (!Frames(quick ? 5 : 15)) return;
    GpuTime::Sample a, b; int f0 = g_frames, e0 = g_endFailures; double mhz = clocks.Core(); bool ok = gpu.Read(a) && Frames(half);
    mhz += clocks.Core(); ok = ok && Frames(half); mhz = (mhz + clocks.Core()) / 3; unsigned memory = clocks.Memory(); ok = gpu.Read(b) && ok;
    if (!ok) { L("timing %s round %d: no reading", way.tag, round); continue; }
    double seconds = b.at - a.at, all = 0; Case c; char name[64]; snprintf(name, sizeof(name), "timing_%s_%d", way.tag, round);
    for (auto& e : b.ms) { double ms = (e.second - a.ms[e.first]) / seconds * g_period; all += ms; if (ms > 0.0005) c["ms_" + e.first] = F(ms); }
    known[k][round] = {all, mhz};
    c["kind"] = "edge-timing"; c["id"] = name; c["picture"] = way.tag; c["round"] = std::to_string(round); c["ms"] = F(all); c["seconds"] = F(seconds);
    c["width"] = std::to_string(way.above ? way.above->w : way.below->w); c["core_mhz"] = F(mhz); c["memory_mhz"] = std::to_string(memory);
    c["frames"] = std::to_string(g_frames - f0); c["refreshes"] = F(seconds / g_period); c["end_failures"] = std::to_string(g_endFailures - e0);
    SaveCase(g_out + "\\" + name + ".txt", c); L("%s: %.4f ms a refresh, %d frames in %.2f s, core %.0f MHz", name, all, g_frames - f0, seconds, mhz);
  }
}

// What the runtime says about the display's field of view: a mesh or a fixed view would rule the rim out.
static void EdgeRuntimeFacts(Case& info, XrSystemId sys, bool maskExtension) {
  XrViewConfigurationProperties vp{XR_TYPE_VIEW_CONFIGURATION_PROPERTIES};
  XrResult r = fn<PFN_xrGetViewConfigurationProperties>("xrGetViewConfigurationProperties")(g_inst, sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, &vp);
  info["fov_mutable"] = XR_FAILED(r) ? "error " + std::to_string(r) : (vp.fovMutable ? "1" : "0");
  XrViewConfigurationView v[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}; uint32_t n = 0;
  fn<PFN_xrEnumerateViewConfigurationViews>("xrEnumerateViewConfigurationViews")(g_inst, sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, v);
  info["max_image"] = std::to_string(v[0].maxImageRectWidth) + "x" + std::to_string(v[0].maxImageRectHeight);
  XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES}; fn<PFN_xrGetSystemProperties>("xrGetSystemProperties")(g_inst, sys, &sp);
  info["max_swapchain"] = std::to_string(sp.graphicsProperties.maxSwapchainImageWidth) + "x" + std::to_string(sp.graphicsProperties.maxSwapchainImageHeight);
  auto mask = maskExtension ? fn<PFN_xrGetVisibilityMaskKHR>("xrGetVisibilityMaskKHR") : nullptr;
  if (!mask) { info["mesh"] = "not offered"; return; }
  std::string text; for (uint32_t e = 0; e < 2; ++e) { XrVisibilityMaskKHR m{XR_TYPE_VISIBILITY_MASK_KHR};
    r = mask(ses, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, e, XR_VISIBILITY_MASK_TYPE_HIDDEN_TRIANGLE_MESH_KHR, &m);
    text += (e ? ", " : "") + (XR_FAILED(r) ? "error " + std::to_string(r) : std::to_string(m.indexCountOutput / 3) + " triangles"); }
  info["mesh"] = text;
}

// A small black picture until the session runs in front, the head is tracked and the display's field of view is known.
static int EdgeSetup() {
  static EdgePicture black; Fov any[2] = {{-1, 1, 1, -1}, {-1, 1, 1, -1}};
  for (int e = 0; e < 2; ++e) { black.fov[e] = any[e]; SetSource(black.source[e], Solid(256, 256, 0, 0, 0)); if (!MakeChain(black.chain[e], 256, 256, 1, g_fmt)) return 2; }
  ShowPicture(black, nullptr, 0);
  for (ULONGLONG until = GetTickCount64() + g_edgeWait * 500ull; GetTickCount64() < until && !(g_haveFov && Tracked() && g_state == XR_SESSION_STATE_FOCUSED);) if (!Frames(10)) return 2;
  L("tracked %d state %d", Tracked(), g_state);
  if (g_quit || !g_running || !g_haveFov) return 2;
  return g_state == XR_SESSION_STATE_FOCUSED ? 0 : 6; // an untracked head is no reason to stop yet: see WaitForOurPicture
}
static int EdgeRun(Case& info, XrSystemId sys, int width, int height, bool maskExtension, bool quick) {
  EdgeRuntimeFacts(info, sys, maskExtension);
  static EdgePicture today, wide, rim, soft, flat; Widened w[2], r[2]; Fov wideFov[2], rimFov[2], softFov[2];
  for (int e = 0; e < 2; ++e) { w[e] = WidenSides(g_eyeFov[e], width, kEdgeWide); wideFov[e] = w[e].fov; r[e] = WidenSides(g_eyeFov[e], width, kEdgeRim); rimFov[e] = r[e].fov; softFov[e] = WidenAll(g_eyeFov[e], kEdgeSoft); }
  if (w[0].width != w[1].width || r[0].width != r[1].width) { L("the eyes' pictures differ in width: not a mirrored pair, not supported"); return 2; }
  info["today"] = std::to_string(width) + "x" + std::to_string(height); info["wide"] = std::to_string(w[0].width) + "x" + std::to_string(height); info["rim"] = std::to_string(r[0].width) + "x" + std::to_string(height);
  L("pictures: today %d x %d, wide %d (+%d left, +%d right), rim %d", width, height, w[0].width, w[0].left, w[0].right, r[0].width);
  if (!MakePicture(today, "today", width, height, g_eyeFov) || !MakePicture(wide, "wide", w[0].width, height, wideFov) ||
      !MakePicture(rim, "rim", r[0].width, height, rimFov) || !MakePicture(soft, "soft", 512, 512, softFov) || !MakePicture(flat, "flat", 64, 64, softFov, true)) return 2;

  g_mirrorStable = 0.02; // the picture is full of edges, and a head on its stand still moves by thousandths of a degree
  ShowPicture(wide, nullptr, 0);
  if (!SetMirror("enable_screen_mirror", 1) || !SetMirror("enable_undistorted_mirror", 1)) return 4;
  int code = WaitForOurPicture(); if (code) return code;
  bool ok = EdgeCapture(flat, nullptr, 0, true); // how bright each place of the panel is
  for (double yaw : {0., 3., -3., 5., -5., 7., -7.}) ok = ok && EdgeCapture(wide, nullptr, yaw, true);
  for (double yaw : {0., 5., -5.}) ok = ok && EdgeCapture(today, nullptr, yaw, true) && EdgeCapture(soft, &today, yaw, true);
  ok = ok && EdgeCapture(wide, nullptr, 5, false); // before the turn: says where a picture was cut, should one be missing
  if (!ok) return g_quit ? 2 : 4;
  SetMirror("enable_screen_mirror", 0); SetMirror("enable_undistorted_mirror", 0);
  if (!quick && !StartLoad(4)) L("no load for the card: the times may wander with its clocks");
  if (!quick) Frames(120); // the card's clocks climb for a second
  EdgeTiming(today, rim, soft, quick); g_afterFrame = nullptr;
  return g_quit ? 2 : 0;
}
