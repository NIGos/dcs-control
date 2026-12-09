// DCS 2.9.33.31054: a rebuild of 2.9.32 with new PE timestamps. The modules whose levers recognise 2.9.32 by its
// timestamp take 2.9.32's layout for 2.9.33's stamps (NGModel 0x6b127c95, GraphicsCore 0x6b127b49, Visualizer
// 0x6b127d20), NGModel also by drawShadow's bytes; a build with another stamp and other bytes is still refused.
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

void NgModel() {
  NgBuildPin pin;  // BuildOf only reads; Use is not called here
  FakeImage ng(0x7b000);
  if (!ng.p) {
    Check(false, "dcs 2.9.33: fake NGModel image allocated");
    return;
  }
  ng.Header(ngb::kStamp2933, ngb::kSize2933);
  const bool stamp2933 = ngb::BuildOf(ng.p) == ngb::k2932;
  ng.Header(ngb::kStamp2932, ngb::kSize2932);
  const bool stamp2932 = ngb::BuildOf(ng.p) == ngb::k2932;
  ng.Header(0x6b200000u, 0x7b000u);  // a later build: another stamp, no known drawShadow bytes
  const bool otherUnknown = ngb::BuildOf(ng.p) == ngb::kUnknown;
  ng.Header(ngb::kStamp2933, 0x7c000u);  // 2.9.33's stamp, another size
  const bool otherSize = ngb::BuildOf(ng.p) == ngb::kUnknown;
  Check(stamp2933 && stamp2932 && otherUnknown && otherSize && std::string(ngb::Name(ngb::k2932)) == "2.9.32/2.9.33",
        "dcs 2.9.33: NGModel 0x6b127c95 (size 0x7b000) takes 2.9.32's layout; another stamp without 2.9.32's or "
        "2.9.31's drawShadow bytes, or 2.9.33's stamp with another size, is 'unknown'");
  // The code-match fallback: 2.9.32's drawShadow bytes (from the installed NGModel when it has them) at 2.9.32's place.
  HMODULE real = dcsinstall::Found() ? dcsinstall::LoadBinary(L"NGModel.dll") : nullptr;
  const auto* rb = reinterpret_cast<const uint8_t*>(real);
  if (!rb || !ngb::RawIs(rb, 0x177e0, 0x17922, 0xb2b3d868d0193ae9ull)) {
    QvSkip("dcs 2.9.33: NGModel drawShadow code match: no installed NGModel.dll with 2.9.32's drawShadow\n");
    return;
  }
  const uint32_t realStamp = sigscan::NtHeaders(rb)->FileHeader.TimeDateStamp;
  ng.Header(0x6b200000u, 0x7b000u);
  memcpy(ng.p + 0x177e0, rb + 0x177e0, 0x17922 - 0x177e0);
  const bool byBytes = ngb::BuildOf(ng.p) == ngb::k2932;
  ng.p[0x17800] ^= 0x01;
  const bool byteChanged = ngb::BuildOf(ng.p) == ngb::kUnknown;
  ng.p[0x17800] ^= 0x01;
  const bool installed = ngb::BuildOf(rb) == ngb::k2932;
  printf("     installed NGModel.dll 0x%08x: %s\n", realStamp, ngb::Name(ngb::BuildOf(rb)));
  Check(byBytes && byteChanged && installed,
        "dcs 2.9.33: an NGModel with an unknown stamp and 2.9.32's drawShadow bytes takes 2.9.32's layout; one byte "
        "changed and it is 'unknown'; the installed NGModel.dll is a known build");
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
  const fstart::VisBuild& b32 = fstart::kVisBuilds[2];
  vis.Header(0x6b127d20u, 0x340000u);
  const bool noLea = fstart::VisBuildOf(vis.p) == -1;  // 2.9.33's stamp alone is not enough
  memcpy(vis.p + b32.instLeaRva, b32.instLea, sizeof(b32.instLea));
  const bool v2933 = fstart::VisBuildOf(vis.p) == 2;
  vis.Header(0x6afec037u, 0x340000u);
  const bool v2932 = fstart::VisBuildOf(vis.p) == 2;
  vis.Header(0x6b127d21u, 0x340000u);  // an unknown stamp with the same lea
  const bool other = fstart::VisBuildOf(vis.p) == -1;
  Check(noLea && v2933 && v2932 && other,
        "dcs 2.9.33: Visualizer 0x6b127d20 with 2.9.32's getter lea is 2.9.32's column; without the lea, or another "
        "stamp with it, no analysed build");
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
}

void Run() {
  NgModel();
  GraphicsCore();
  Visualizer();
}

}  // namespace d2933test
