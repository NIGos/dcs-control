// Offline tests for pass_kind.h: pass kinds from the inline pass name (and the fault guard), and the boundary callback
// the chain census rides on (its probe runs on the render thread alone; Shutdown takes out our callback and no other).
#pragma once

namespace plodtest {

struct FakePass {
  void* vt = nullptr;
  uint64_t len = 0;
  char name[40] = {};
};
FakePass MakePass(const char* n) {
  FakePass p;
  p.len = strlen(n);
  strcpy_s(p.name, n);
  return p;
}

int g_probed = 0, g_probedDepth = 0;
void Probe(void*, bool begin, int depth) {
  g_probed += begin ? 1 : 100;
  g_probedDepth = depth;
}
void Other(void*, bool, int) {}

void Run() {
  printf("-- pass_kind.h --\n");
  // Pass kinds.
  {
    FakePass a = MakePass("LightsBuffersPass"), b = MakePass("HeightMapPass"), c = MakePass("CascadeShadowPass3"),
             d = MakePass("CopyToHMDPass"), e = MakePass("GBufferPass"), f = MakePass("GBufferPassX"),
             g = MakePass("CascadeShadowPass");
    Check(plod::KindRaw(&a) == plod::kLights, "plod: LightsBuffersPass kind");
    Check(plod::KindRaw(&b) == plod::kHeight, "plod: HeightMapPass kind");
    Check(plod::KindRaw(&c) == plod::kCascade, "plod: CascadeShadowPass3 kind");
    Check(plod::KindRaw(&d) == plod::kHmd, "plod: CopyToHMDPass kind");
    Check(plod::KindRaw(&e) == plod::kGBuffer, "plod: GBufferPass kind");
    Check(plod::KindRaw(&f) == plod::kOther && plod::KindRaw(&g) == plod::kOther, "plod: near names are other");
    Check(plod::KindRaw(reinterpret_cast<void*>(0x10)) == plod::kOther, "plod: unreadable pass object is other");
  }
  // The boundary callback, with the device references set aside (Shutdown releases them).
  {
    ID3D11Device* const dev = plod::g_dev;
    ID3D11DeviceContext* const ctx = plod::g_ctx;
    plod::g_dev = nullptr;
    plod::g_ctx = nullptr;
    const DWORD tid = ptiming::g_topTid.load();
    const plod::BFn probe = plod::g_probe.load();
    const ptiming::BoundaryFn view = ptiming::g_viewBoundary.load();
    const bool installed = plod::g_installedCb.load();
    FakePass p = MakePass("GBufferPass");
    g_probed = 0;
    ptiming::g_topTid = GetCurrentThreadId();
    plod::g_probe = nullptr;
    plod::OnBoundary(&p, true, 0);
    plod::g_probe = &Probe;
    plod::OnBoundary(&p, true, 2);
    plod::OnBoundary(&p, false, 2);
    const bool onRt = g_probed == 101 && g_probedDepth == 2;
    ptiming::g_topTid = GetCurrentThreadId() + 1;
    plod::OnBoundary(&p, true, 1);
    Check(onRt && g_probed == 101, "pass kind: the boundary callback hands each start and end to the probe, on the render thread alone");
    plod::g_installedCb = true;
    ptiming::g_viewBoundary = &plod::OnBoundary;
    plod::Shutdown();
    const bool out = ptiming::g_viewBoundary.load() == nullptr;
    ptiming::g_viewBoundary = &Other;
    plod::Shutdown();
    Check(out && ptiming::g_viewBoundary.load() == &Other && !plod::g_ctx && !plod::g_dev,
          "pass kind: Shutdown takes our callback out of the pass hook and leaves another one alone");
    plod::g_installedCb = installed;
    ptiming::g_viewBoundary = view;
    plod::g_probe = probe;
    ptiming::g_topTid = tid;
    plod::g_dev = dev;
    plod::g_ctx = ctx;
  }
}

}  // namespace plodtest
