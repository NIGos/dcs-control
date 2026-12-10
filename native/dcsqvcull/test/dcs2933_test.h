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

// A synthetic NGModel for the code-match fallback: 2.9.32's code ranges copied from the installed NGModel, the
// vtables of kVt2932 (class name by RTTI, the slot's target) and the ParseMT2 export, under an unknown stamp.
// moveVt: the vtables at 2.9.31's places (2.9.32's targets); badName / badSlot: that row's class or target wrong;
// flip: one code byte changed there.
int SyntheticBuild(const uint8_t* rb, bool moveVt, int badName, int badSlot, uint32_t flip = 0) {
  FakeImage ng(0x7b000);
  if (!ng.p) return -1;
  ng.Header(0x6b200000u, 0x7b000u);
  for (const ngb::Code& c : ngb::kCode2932) memcpy(ng.p + c.begin32, rb + c.begin32, c.end32 - c.begin32);
  ng.p[ngb::kTriAdd2932] = rb[ngb::kTriAdd2932];
  if (flip) ng.p[flip] ^= 0x01;  // one code byte changed
  uint32_t next = 0x70000;  // RTTI and export records (past every vtable and code range above)
  auto put = [&](const void* data, size_t n) {
    const uint32_t at = next;
    memcpy(ng.p + at, data, n);
    next = (next + static_cast<uint32_t>(n) + 15) & ~15u;
    return at;
  };
  constexpr int kRows = static_cast<int>(sizeof(ngb::kVt2932) / sizeof(ngb::kVt2932[0]));
  for (int i = 0; i < kRows; ++i) {
    const ngb::Vt& v = ngb::kVt2932[i];
    const uint32_t vt = moveVt ? ngb::kVt2931[i].vt : v.vt;
    char td[16 + 64] = {};
    // badName: that row's vtable (ModelMaterialMT has two rows: one class name for both)
    const bool bad = badName >= 0 && ngb::kVt2932[badName].vt == v.vt;
    snprintf(td + 16, 64, "%s", bad ? ".?AVSomethingElse@model@@" : v.rtti);
    const uint32_t tdRva = put(td, sizeof(td));
    const uint32_t col[6] = {1, 0, 0, tdRva, 0, 0};
    const uint32_t colRva = put(col, sizeof(col));
    auto** slots = reinterpret_cast<void**>(ng.p + vt);
    slots[-1] = ng.p + colRva;
    const uint32_t target = (v.target ? v.target : 0x3e360u) + (i == badSlot ? 0x10u : 0u);
    slots[v.slot] = ng.p + target;
  }
  // The ParseMT2 export (NGModelLodsMT vt[31], target 0 in the table): one name, one function.
  const uint32_t fn = 0x3e360u, nameRva = put(ngb::kParseMT2, sizeof(ngb::kParseMT2));
  const uint32_t fnRva = put(&fn, 4), namesRva = put(&nameRva, 4);
  const uint16_t ord = 0;
  const uint32_t ordRva = put(&ord, 2);
  IMAGE_EXPORT_DIRECTORY ed{};
  ed.NumberOfFunctions = ed.NumberOfNames = 1;
  ed.AddressOfFunctions = fnRva;
  ed.AddressOfNames = namesRva;
  ed.AddressOfNameOrdinals = ordRva;
  const uint32_t edRva = put(&ed, sizeof(ed));
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(ng.p + 0x80);
  nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
  nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {edRva, static_cast<DWORD>(sizeof(ed))};
  return ngb::BuildOf(ng.p);
}

// The code-match fallback needs 2.9.32's whole code AND its vtables (review of the 2.9.33 fix): drawShadow's bytes
// with the vtables moved, one class named otherwise or one slot elsewhere is 'unknown'.
void NgModelLayout(const uint8_t* rb) {
  constexpr int kRows = static_cast<int>(sizeof(ngb::kVt2932) / sizeof(ngb::kVt2932[0]));
  const bool whole = SyntheticBuild(rb, false, -1, -1) == ngb::k2932;
  const bool moved = SyntheticBuild(rb, true, -1, -1) == ngb::kUnknown;
  bool names = true, slots = true, code = true;
  for (int i = 0; i < kRows; ++i) {
    names = names && SyntheticBuild(rb, false, i, -1) == ngb::kUnknown;
    slots = slots && SyntheticBuild(rb, false, -1, i) == ngb::kUnknown;
  }
  // One byte in each range but drawShadow (submit, SceneRenderable vt[1], 0x15e40, draw), and the counter add.
  for (const ngb::Code& c : ngb::kCode2932)
    if (c.begin32 != 0x177e0) code = code && SyntheticBuild(rb, false, -1, -1, c.begin32 + 2) == ngb::kUnknown;
  code = code && SyntheticBuild(rb, false, -1, -1, ngb::kTriAdd2932) == ngb::kUnknown;
  if (!(whole && moved && names && slots && code))
    printf("     synthetic: whole %d moved %d names %d slots %d code %d\n", whole, moved, names, slots, code);
  Check(whole && moved && names && slots && code,
        "dcs 2.9.33: an unknown-stamp NGModel takes 2.9.32's layout only with 2.9.32's code and every moved vtable "
        "(class by RTTI, slot targets); drawShadow's bytes with the vtables moved, one class or one slot target "
        "changed, or one byte of any other 2.9.32 code range, is 'unknown'");
  // 2.9.32's whole code without its vtables: 'unknown' too.
  FakeImage ng(0x7b000);
  if (!ng.p) return;
  ng.Header(0x6b200000u, 0x7b000u);
  for (const ngb::Code& c : ngb::kCode2932) memcpy(ng.p + c.begin32, rb + c.begin32, c.end32 - c.begin32);
  ng.p[ngb::kTriAdd2932] = rb[ngb::kTriAdd2932];
  Check(ngb::BuildOf(ng.p) == ngb::kUnknown, "dcs 2.9.33: 2.9.32's code without its vtables is 'unknown'");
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
  // A private copy of the installed NGModel.dll under another name: its own module, relocated, with no hook of an
  // earlier test in its vtables (those tests install into the NGModel.dll they loaded, and without the loader
  // SlotOriginal cannot see through them).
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
    QvSkip("dcs 2.9.33: NGModel drawShadow code match: no installed NGModel.dll with 2.9.32's drawShadow\n");
    return;
  }
  const uint32_t realStamp = sigscan::NtHeaders(rb)->FileHeader.TimeDateStamp;
  ng.Header(0x6b200000u, 0x7b000u);
  memcpy(ng.p + 0x177e0, rb + 0x177e0, 0x17922 - 0x177e0);
  const bool drawShadowAlone = ngb::BuildOf(ng.p) == ngb::kUnknown;  // the rest of the code and the vtables missing
  const bool installed = ngb::BuildOf(rb) == ngb::k2932;
  const char* why = nullptr;
  const bool installedLayout = ngb::LayoutIs(rb, ngb::k2932, &why) && !ngb::LayoutIs(rb, ngb::k2931);
  if (!drawShadowAlone || !installed || !installedLayout)
    printf("     drawShadow alone unknown %d, installed known %d, installed layout %d (2.9.32 check failed at: %s)\n",
           drawShadowAlone, installed, installedLayout, why ? why : "-");
  printf("     installed NGModel.dll 0x%08x: %s\n", realStamp, ngb::Name(ngb::BuildOf(rb)));
  Check(drawShadowAlone && installed && installedLayout,
        "dcs 2.9.33: an NGModel with an unknown stamp and only 2.9.32's drawShadow bytes is 'unknown'; the installed "
        "NGModel.dll is a known build and has 2.9.32's whole code and vtable layout (not 2.9.31's)");
  NgModelLayout(rb);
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
