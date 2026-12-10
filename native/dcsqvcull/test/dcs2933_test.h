// DCS 2.9.33.31054: a rebuild of 2.9.32 with new PE timestamps. The modules whose levers recognise 2.9.32 by its
// timestamp take 2.9.32's layout for 2.9.33's stamps (GraphicsCore 0x6b127b49, Visualizer 0x6b127d20); NGModel is
// recognised by its code alone (update-robust S1); a build with another stamp and other bytes is still refused.
// Synthetic images (no DCS needed), plus the installed NGModel's drawShadow bytes when DCS is installed.
#pragma once

namespace d2933test {

struct FakeImage {
  uint8_t* p = nullptr;
  size_t size = 0;
  explicit FakeImage(size_t n) : size(n) {
    p = static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  }
  ~FakeImage() {
    if (p) VirtualFree(p, 0, MEM_RELEASE);
  }
  FakeImage(const FakeImage&) = delete;
  FakeImage& operator=(const FakeImage&) = delete;
  // A PE header with this stamp and SizeOfImage (the rest of the image as it is).
  void Header(uint32_t stamp, uint32_t sizeOfImage) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(p);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(p + 0x80);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt->FileHeader.TimeDateStamp = stamp;
    nt->OptionalHeader.SizeOfImage = sizeOfImage;
  }
};

template <typename T, size_t N>
int IndexOf(const T (&stamps)[N], uint32_t stamp) {
  for (size_t i = 0; i < N; ++i)
    if (stamps[i] == stamp) return static_cast<int>(i);
  return -1;
}

// NGModel is found by content now (ng_build.h, update-robust S1; the mutation suite is test/robust_s1_test.h): a PE
// stamp alone, 2.9.33's included, decides nothing; the installed NGModel.dll takes 2.9.32's layout by its own code.
void NgModel() {
  NgBuildPin pin;  // BuildOf only reads; Use is not called here
  FakeImage ng(0x7b000);
  if (!ng.p) {
    Check(false, "dcs 2.9.33: fake NGModel image allocated");
    return;
  }
  ng.Header(ngb::kStamp2933, ngb::kSize2933);
  const bool stamp2933 = ngb::BuildOf(ng.p) == ngb::kUnknown;
  ng.Header(ngb::kStamp2932, ngb::kSize2932);
  const bool stamp2932 = ngb::BuildOf(ng.p) == ngb::kUnknown;
  Check(stamp2933 && stamp2932 && std::string(ngb::Name(ngb::k2932)) == "2.9.32/2.9.33",
        "dcs 2.9.33: NGModel's PE stamp decides nothing: 2.9.32's or 2.9.33's stamp without the code is 'unknown'");
  // A private copy of the installed NGModel.dll under another name: its own module, relocated, with no hook of an
  // earlier test in its vtables.
  HMODULE real = nullptr;
  wchar_t tmp[MAX_PATH] = {};
  std::wstring copy;
  if (dcsinstall::Found() && GetTempPathW(MAX_PATH, tmp)) {
    copy = std::wstring(tmp) + L"dcsqv_2933_ngmodel_" + std::to_wstring(GetCurrentProcessId()) + L".dll";
    if (CopyFileW((dcsinstall::Bin() + L"NGModel.dll").c_str(), copy.c_str(), FALSE))
      real = LoadLibraryExW(copy.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
  }
  struct Unload {
    HMODULE m;
    std::wstring path;
    ~Unload() {
      if (m) FreeLibrary(m);
      if (!path.empty()) DeleteFileW(path.c_str());
    }
  } unload{real, copy};
  const auto* rb = reinterpret_cast<const uint8_t*>(real);
  if (!rb || !ngb::RawIs(rb, 0x177e0, 0x17922, 0xb2b3d868d0193ae9ull)) {
    QvSkip("dcs 2.9.33: installed NGModel layout: no installed NGModel.dll with 2.9.32's drawShadow\n");
    return;
  }
  const uint32_t realStamp = sigscan::NtHeaders(rb)->FileHeader.TimeDateStamp;
  printf("     installed NGModel.dll 0x%08x: %s\n", realStamp, ngb::Name(ngb::BuildOf(rb)));
  Check(ngb::BuildOf(rb) == ngb::k2932,
        "dcs 2.9.33: the installed NGModel.dll (loader-mapped copy) takes 2.9.32's layout from its own drawShadow");
}

void GraphicsCore() {
  FakeImage gc(0x1000);
  if (!gc.p) {
    Check(false, "dcs 2.9.33: fake GraphicsCore header allocated");
    return;
  }
  gc.Header(0x6ae7209bu, 0x12a000u);
  const bool v2932 = gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6b127b49u, 0x12a000u);
  const bool v2933 = gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6b127b4au, 0x12a000u);
  const bool other = !gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6b127b49u, 0x12b000u);
  const bool otherSize = !gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6acb805cu, 0x12a000u);  // the analysed 2.9.31 GraphicsCore: its own layout
  const bool v2931 = !gbpass::IsGraphicsCore2932(gc.p);
  Check(v2932 && v2933 && other && otherSize && v2931,
        "dcs 2.9.33: GraphicsCore 0x6b127b49 (size 0x12a000) takes 2.9.32's parseShadowMap / collection layout; "
        "another stamp or size does not");
}

void Visualizer() {
  FakeImage vis(0x200000);
  if (!vis.p) {
    Check(false, "dcs 2.9.33: fake Visualizer image allocated");
    return;
  }
  // The OpenXR dispatch table is found by content now (vis_xr.h, test/resolve_test.h): 2.9.33's stamp on an image
  // without the code is refused, as is any other stamp.
  vis.Header(0x6b127d20u, 0x340000u);
  resolve::Engine e(resolve::gen::kManifest);
  e.ResolveModule(resolve::gen::kVisualizer, vis.p, false);
  const bool noCode = !e.Lever(resolve::gen::kLeverFrameStartXr).ready;
  Check(noCode, "dcs 2.9.33: Visualizer 0x6b127d20's stamp without the code it rests on is no analysed build");
  // The per-stamp tables of the Visualizer hooks: 2.9.33 gets 2.9.32's entry; an unknown stamp none.
  const int bf = IndexOf(pflush::kXrBeginStamps, 0x6b127d20u), bf32 = IndexOf(pflush::kXrBeginStamps, 0x6afec037u);
  const int ef = IndexOf(gpt::kXrEndStamps, 0x6b127d20u), ef32 = IndexOf(gpt::kXrEndStamps, 0x6afec037u);
  int pc = -1, pc32 = -1;
  for (int i = 0; i < static_cast<int>(sizeof(vprof::kPacerBuilds) / sizeof(vprof::kPacerBuilds[0])); ++i) {
    if (vprof::kPacerBuilds[i].stamp == 0x6b127d20u) pc = i;
    if (vprof::kPacerBuilds[i].stamp == 0x6afec037u) pc32 = i;
  }
  const bool tables = bf >= 0 && bf32 >= 0 && pflush::kXrBeginRvas[bf] == pflush::kXrBeginRvas[bf32] && ef >= 0 &&
                      ef32 >= 0 && gpt::kXrEndRvas[ef] == gpt::kXrEndRvas[ef32] && pc >= 0 && pc32 >= 0 &&
                      vprof::kPacerBuilds[pc].objRva == vprof::kPacerBuilds[pc32].objRva &&
                      IndexOf(pflush::kXrBeginStamps, 0x6b127d21u) < 0 && IndexOf(gpt::kXrEndStamps, 0x6b127d21u) < 0;
  Check(tables,
        "dcs 2.9.33: xrBeginFrame (pass flush), xrEndFrame (GPU pass timing) and the pacer object (view profile) take "
        "2.9.32's RVAs for Visualizer 0x6b127d20; an unknown stamp has no entry");
  // The pacer pointer on 2.9.33: its stamp AND `mov rcx, [rip+disp]` at 0x185f8f loading 0x2ef508.
  static const uint8_t kLoad[7] = {0x48, 0x8B, 0x0D, 0x72, 0x95, 0x16, 0x00};  // 0x185f96 + 0x169572 = 0x2ef508
  vis.Header(0x6b127d20u, 0x340000u);
  memset(vis.p + 0x185f8f, 0, sizeof(kLoad));
  const bool pacerNoLoad = vprof::PacerObjRva(vis.p) == 0;
  memcpy(vis.p + 0x185f8f, kLoad, sizeof(kLoad));
  const bool pacerLoad = vprof::PacerObjRva(vis.p) == 0x2ef508;
  vis.p[0x185f8f + 3] ^= 0x08;  // another static
  const bool pacerOtherStatic = vprof::PacerObjRva(vis.p) == 0;
  vis.p[0x185f8f + 3] ^= 0x08;
  vis.p[0x185f8f + 2] = 0x15;  // rdx, not rcx
  const bool pacerOtherReg = vprof::PacerObjRva(vis.p) == 0;
  vis.Header(0x6b127d21u, 0x340000u);
  const bool pacerOtherStamp = vprof::PacerObjRva(vis.p) == 0;
  bool pacerInstalled = true;
  if (HMODULE real = dcsinstall::Found() ? dcsinstall::LoadBinary(L"Visualizer.dll") : nullptr) {
    const auto* rb = reinterpret_cast<const uint8_t*>(real);
    if (sigscan::NtHeaders(rb)->FileHeader.TimeDateStamp == 0x6b127d20u) pacerInstalled = vprof::PacerObjRva(rb) == 0x2ef508;
    FreeLibrary(real);
  }
  Check(pacerNoLoad && pacerLoad && pacerOtherStatic && pacerOtherReg && pacerOtherStamp && pacerInstalled,
        "dcs 2.9.33: the view profile's pacer pointer on Visualizer 0x6b127d20 only when 0x185f8f loads [0x2ef508] "
        "(the installed 2.9.33 Visualizer.dll does); no load, another static or register, or another stamp: none");
}

void Run() {
  NgModel();
  GraphicsCore();
  Visualizer();
}

}  // namespace d2933test
