// DCS 2.9.33.31054: a rebuild of 2.9.32 with new PE timestamps. No lever decides by a PE stamp any more (update-robust
// S1 NGModel, S2 Visualizer, S3 GraphicsCore): a stamp alone, 2.9.32's or 2.9.33's, gives nothing, and the installed
// modules resolve by their own code. Synthetic headers (no DCS needed), plus the installed NGModel / GraphicsCore /
// Visualizer when DCS is installed.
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
  // The collection descriptor code is found by content now (gb_batch.h IsGraphicsCore2932, test/robust_s3_test.h):
  // 2.9.32's or 2.9.33's stamp on a header without the code is not 2.9.32's code, nor is any other stamp.
  gc.Header(0x6ae7209bu, 0x12a000u);
  const bool v2932 = !gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6b127b49u, 0x12a000u);
  const bool v2933 = !gbpass::IsGraphicsCore2932(gc.p);
  gc.Header(0x6acb805cu, 0x12a000u);
  const bool v2931 = !gbpass::IsGraphicsCore2932(gc.p);
  Check(v2932 && v2933 && v2931,
        "dcs 2.9.33: a GraphicsCore header with 2.9.32's, 2.9.33's or 2.9.31's stamp but without the code is not "
        "2.9.32's collection layout (decided by content)");
  // The installed GraphicsCore.dll (loader-mapped): its own code gives the collection layout, whatever its stamp.
  if (HMODULE real = dcsinstall::Found() ? dcsinstall::LoadBinary(L"GraphicsCore.dll") : nullptr) {
    const auto* rb = reinterpret_cast<const uint8_t*>(real);
    const bool installed = gbpass::IsGraphicsCore2932(rb);
    printf("     installed GraphicsCore.dll 0x%08x: collection layout %s\n",
           sigscan::NtHeaders(rb)->FileHeader.TimeDateStamp, installed ? "found by content" : "refused");
    FreeLibrary(real);
    Check(installed, "dcs 2.9.33: the installed GraphicsCore.dll (loader-mapped) takes the collection layout from its code");
  } else {
    QvSkip("dcs 2.9.33: installed GraphicsCore layout: no DCS install\n");
  }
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
  // Update-robust S2: the per-stamp tables of the other Visualizer levers are gone too (GPU pass timing xrEndFrame,
  // pass flush xrBeginFrame, the view profile's pacer object, the low-power pacer's site): 2.9.33's stamp (or the one
  // load of the pacer static at its 2.9.33 place) on an image without the code they rest on gives nothing.
  // test/robust_s2_test.h resolves them on copies of the installed Visualizer.dll (restamped, moved, changed).
  static const uint8_t kLoad[7] = {0x48, 0x8B, 0x0D, 0x72, 0x95, 0x16, 0x00};  // 0x185f96 + 0x169572 = 0x2ef508
  memcpy(vis.p + 0x185f8f, kLoad, sizeof(kLoad));
  std::string why;
  const bool stampAlone = vprof::PacerObjRva(vis.p) == 0 && !gpt::XrEndSlot(vis.p, &why).slot.ok() &&
                          !pflush::XrBeginSlot(vis.p, &why).slot.ok() && !pacer::SiteGrant(vis.p, &why).ok();
  bool pacerInstalled = true;
  if (HMODULE real = dcsinstall::Found() ? dcsinstall::LoadBinary(L"Visualizer.dll") : nullptr) {
    pacerInstalled = vprof::PacerObjRva(reinterpret_cast<const uint8_t*>(real)) ==
                     rstest::Place{resolve::gen::kVisualizer, 0x2ef508};
    FreeLibrary(real);
  }
  Check(stampAlone && pacerInstalled,
        "dcs 2.9.33: Visualizer 0x6b127d20's stamp and the pacer static's load alone give no xrEndFrame / xrBeginFrame "
        "slot, pacer pointer or pacer site; the installed Visualizer.dll's pacer pointer (2.9.33: 0x2ef508) is found by content");
}

void Run() {
  NgModel();
  GraphicsCore();
  Visualizer();
}

}  // namespace d2933test
