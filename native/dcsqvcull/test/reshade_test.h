// The recorders' way under the real ReShade (d3d_proxy.h): QV_RESHADE_DLL=<its ReShade64.dll, named d3d11.dll> runs it by
// hand; the DLL is no part of the repository. "DCS" draws through the device and context ReShade hands out, the pool
// records on the d3d11 device under them, its lists run on that device's immediate context: the same depth bit for bit,
// and DCS's state, read through the wrapper, is as before. After deferred_rec_test.h.
#pragma once

namespace reshadetest {

using namespace drtest;

void Run(const char* path) {
  HMODULE m = LoadLibraryA(path);
  auto create = m ? reinterpret_cast<decltype(&D3D11CreateDevice)>(GetProcAddress(m, "D3D11CreateDevice")) : nullptr;
  Scene s;
  ID3D11DeviceContext* realImm = nullptr;
  const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  if (!create || !gpulock::Take() ||
      FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, want, 2, D3D11_SDK_VERSION, &s.dev, nullptr, &s.imm))) {
    Check(false, "ReShade: its DLL creates a device");
    return;
  }
  constexpr int kDraws = 6000;
  const d3dproxy::Verdict v = d3dproxy::Classify(s.dev);
  Check(v.kind == d3dproxy::kProxy && v.reshade && d3dproxy::Classify(s.imm).kind == d3dproxy::kProxy,
        "ReShade: the device and its context are ReShade's wrappers");
  if (!Create(s, kDraws)) return Check(false, "ReShade: test device objects");
  ID3D11Device* real = nullptr;
  s.vs->GetDevice(&real);  // as DCS's shaders name it
  const char* why = d3dproxy::BehindReShadeWhy(s.dev, real);
  Check(!why && d3dproxy::Classify(real).kind == d3dproxy::kD3d11, "ReShade: the d3d11 device under it is found by DCS's shader");
  if (why) return void(printf("     %s\n", why));
  real->GetImmediateContext(&realImm);

  std::vector<uint32_t> ref[4];
  for (int k = 0; k < 4; ++k) {
    SetPass(s, s.imm, k, k);
    Clear(s, k);
    RecordRange(s, s.imm, nullptr, false, k * kDraws / 4, (k + 1) * kDraws / 4);
  }
  for (int k = 0; k < 4; ++k) ref[k] = Read(s, k);
  Check(Written(ref[0]) > 0 && Written(ref[3]) > 0, "ReShade: the reference drawn through the wrapper draws something");

  Pool pool;
  PoolConfig pc;
  pc.name = "ReShade test";
  if (!pool.Start(real, pc)) return Check(false, "ReShade: pool start");
  Check(d3dproxy::Classify(pool.At(0).dc).kind == d3dproxy::kD3d11 &&
            *reinterpret_cast<void***>(pool.At(0).dc) != *reinterpret_cast<void***>(s.imm),
        "ReShade: the workers' contexts are d3d11's own and share no table with DCS's wrapped context");
  int executed = 0;
  bool restored = true, recorded = true;
  size_t bad = 0;
  constexpr int kFrames = 50;
  for (int f = 0; f < kFrames; ++f) {
    PassState ps[4] = {};
    JobArgs args[4];
    for (int k = 0; k < 4; ++k) {
      SetPass(s, s.imm, k, k);
      Capture(realImm, &ps[k]);  // as the recorders read it: under the wrapper, what DCS set through it
      args[k] = {&s, k * kDraws / 4, (k + 1) * kDraws / 4, true};
      recorded = pool.Submit(k, &RecordJob, &args[k], &ps[k]) && recorded;
    }
    recorded = pool.Wait(kLongWaitMs) && recorded;
    for (int k = 0; k < 4; ++k) Clear(s, k);
    PassState before{}, after{};
    Capture(s.imm, &before);
    executed += pool.ExecuteAll(realImm, TRUE);
    Capture(s.imm, &after);
    restored = Equal(before, after) && restored;
    Release(before), Release(after);
    for (int k = 0; k < 4; ++k) bad += Diff(Read(s, k), ref[k]);
    for (auto& p : ps) Release(p);
  }
  Check(recorded && executed == 4 * kFrames && bad == 0, "ReShade: 50 frames of 4 recorded cascades match DCS's own draws bit for bit");
  if (bad) printf("     %zu texels differ\n", bad);
  Check(restored, "ReShade: DCS's state, read through the wrapper, is unchanged after every list");
  Check(pool.Stop(), "ReShade: pool stops");
  s.imm->ClearState();
  Rel(realImm);
  Destroy(s);
  Rel(real);
  Rel(s.imm);
  Rel(s.dev);
}

}  // namespace reshadetest
