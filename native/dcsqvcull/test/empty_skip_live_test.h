// [RtMeasure] EmptySkip glue (src/empty_skip_live.h): off = DCS's answer, the hook's decision on a fake
// InstanceManager2, the bucket map's learning rule, chain arming, the verify latches, and the build check on DCS's own
// edterrainGraphics41.dll (SKIP without a DCS install).
#pragma once

namespace eskiplivetest {
using namespace eoracle;

// A fake InstanceManager2: +0xe0 -> the (v, sub) table, 16-byte entries, +0xc = args offset.
struct FakeIm {
  alignas(16) uint8_t obj[0x400] = {};
  std::vector<uint8_t> tab;
  FakeIm(int nv) : tab(static_cast<size_t>(nv) * 3 * 16, 0) {
    const uint8_t* p = tab.data();
    memcpy(obj + 0xe0, &p, sizeof p);
    for (int v = 0; v < nv; ++v)
      for (int s = 0; s < 3; ++s) {
        const int32_t off = (v * 3 + s) * 32;
        memcpy(&tab[(static_cast<size_t>(v) * 3 + s) * 16 + 0xc], &off, 4);
      }
  }
  void* im() { return obj; }
};
bool g_fakeAnswer = true;
bool __fastcall FakeHas(void*, int, int) { return g_fakeAnswer; }

// One proof for cascade 0 over a one-block scene: bucket 10 possible (an instance at lodZero), bucket 20 impossible
// (its LOD band starts at 10 km).
inline std::shared_ptr<const eskip::Proof> Proof(const Cam& cam, uint64_t gen, std::vector<Obj>& obj, std::vector<Lod>& lod) {
  obj.assign(2, Obj{});
  lod.assign(2, Lod{});
  for (int t = 0; t < 2; ++t) {
    obj[t].lodsMaxFar = 20000, obj[t].bs[3] = 1, obj[t].maxY = 1, obj[t].lodCount = 1, obj[t].lodStart = t, obj[t].lightIndex = -1;
    lod[t].d[0] = t ? 10000.f : 0.f, lod[t].d[3] = t ? 20000.f : 5000.f, lod[t].iFragment = t ? 20 : 10, lod[t].mask = 0xff,
    lod[t].last = 1;
  }
  Tables T;
  T.obj = obj.data(), T.nObj = 2, T.lod = lod.data(), T.nLod = 2;
  eskip::BlockIn b;
  b.id = 5, b.sig = 1, b.blk.count = 2;
  b.blk.pos[0] = cam.lodZero[0], b.blk.pos[1] = cam.lodZero[1], b.blk.pos[2] = cam.lodZero[2];
  for (int t = 0; t < 2; ++t) {
    Rec r;
    r.type = t, r.sMin = r.sMax = r.zMax = 1, r.anyNo8 = true, r.optOr = 1;
    b.recs.push_back(r);
  }
  return eskip::MakeProof(T, gen, cam, eskiplive::kRegion, {5}, {b}, 1);
}
inline void CamBytes(const Cam& c, std::vector<uint8_t>& b10, std::vector<uint8_t>& b11) {
  b10.assign(kCb10Bytes, 0), b11.assign(kCb11Bytes, 0);
  memcpy(&b10[144], c.lodZero, 12), memcpy(&b10[704], c.sun, 12), memcpy(&b10[792], &c.rtLights, 4);
  memcpy(&b11[448], c.planes, 96), memcpy(&b11[560], c.origin, 12), memcpy(&b11[704], &c.ortho, 4);
  memcpy(&b11[708], &c.orthoDist, 4), memcpy(&b11[992], &c.factor, 4);
}

inline void Run() {
  printf("-- empty skip glue ([RtMeasure] EmptySkip) --\n");
  using namespace eskiplive;
  ResetForTests();
  Cam cam{};
  cam.lodZero[0] = 100, cam.lodZero[1] = 2, cam.lodZero[2] = 100, cam.sun[1] = 1, cam.ortho = 2, cam.factor = 2;
  for (int i = 0; i < 6; ++i) cam.planes[i][3] = 1e6f;  // everything inside
  {
    std::vector<uint8_t> b10, b11;
    CamBytes(cam, b10, b11);
    Cam back;
    Check(CamFrom(b10.data(), b10.size(), b11.data(), b11.size(), back) && !memcmp(&back, &cam, sizeof cam),
          "empty skip glue: the test camera round-trips through DCS's constant layouts");
  }
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  auto p = Proof(cam, 7, obj, lod);
  Check(p->res.Possible(10) && !p->res.Possible(20), "empty skip glue: fixture proof (bucket 10 possible, 20 proven empty)");

  FakeIm fim(4);
  void* im = fim.im();
  Check(ArgsOffOf(im, 2, 1) == (2 * 3 + 1) * 32, "empty skip glue: args offset read as DCS's slot 33 reads it");
  g_orig = &FakeHas, g_rtThread = GetCurrentThreadId();
  // off: DCS's answer, nothing learnt or counted
  g_hookLive = false;
  Check(H_Has(im, 0, 0) && c_asked.load() == 0, "empty skip glue: off = DCS's answer");
  g_fakeAnswer = false;
  g_hookLive = true;
  Check(!H_Has(im, 0, 0), "empty skip glue: DCS's 'no' stays 'no'");
  g_fakeAnswer = true;

  // learning: (im, offset of v=1 sub=0) -> 20, (im, v=1 sub=1) -> 10
  const int32_t a20 = ArgsOffOf(im, 1, 0), a10 = ArgsOffOf(im, 1, 1);
  uint32_t b = 0;
  Learn(im, a20, 20, a20), Learn(im, a20, 20, a20);
  Check(!BucketOf(im, a20, b), "empty skip glue: a key is not used before kLearnMin agreeing captures");
  Learn(im, a20, 20, a20);
  Check(BucketOf(im, a20, b) && b == 20, "empty skip glue: three agreeing captures: the key's bucket");
  for (int i = 0; i < 3; ++i) Learn(im, a10, 10, a10);
  const int32_t aBad = ArgsOffOf(im, 2, 0);
  for (int i = 0; i < 3; ++i) Learn(im, aBad, 20, aBad);
  Learn(im, aBad, 21, aBad);
  Check(!BucketOf(im, aBad, b) && c_learnConflicts.load() == 1, "empty skip glue: a disagreeing capture: the key is never used");
  const int32_t aOff = ArgsOffOf(im, 3, 0);
  for (int i = 0; i < 3; ++i) Learn(im, aOff, 30, aOff);
  Learn(im, aOff, 30, aOff + 32);
  Check(!BucketOf(im, aOff, b) && c_learnConflicts.load() == 2, "empty skip glue: the same bucket at another D3D offset: the key is never used");
  Check(c_offEq.load() == 13 && c_offOther.load() == 1, "empty skip glue: the offset relation is counted (x1 / other)");

  // arming
  g_on = true;
  g_gate.SetOn(true);
  std::vector<uint8_t> b10, b11;
  CamBytes(cam, b10, b11);
  const uint32_t list[1] = {5};
  g_pass = 0;  // the G-buffer
  Check(ArmChain(list, 1, true, b10, b11) == eskip::kNoProof && g_armedCascade < 0, "empty skip glue: not a cascade c0-c2: not armed");
  g_pass = 4;  // c3
  Check(ArmChain(list, 1, true, b10, b11) == eskip::kNoProof, "empty skip glue: cascade c3: not armed");
  g_pass = 1;  // c0
  Check(ArmChain(list, 1, true, b10, b11) == eskip::kNoProof, "empty skip glue: c0 without a proof: not armed");
  g_dataGen = 7;
  g_gate.Publish(0, p);
  Check(ArmChain(list, 1, false, b10, b11) != eskip::kArmed && !g_chainList, "empty skip glue: a list not uploaded since the last chain: not armed");
  g_dataGen = 8;
  Check(ArmChain(list, 1, true, b10, b11) == eskip::kTables, "empty skip glue: data changed since the proof: not armed");
  g_dataGen = 7;
  Check(ArmChain(list, 1, true, b10, b11) == eskip::kArmed && g_armedCascade == 0 && g_chainList, "empty skip glue: c0 armed");

  // the hook's decision
  Check(!H_Has(im, 1, 0) && c_skipped.load() == 1, "empty skip glue: a proven-empty bucket: 'no'");
  Check(H_Has(im, 1, 1) && g_lastValid && g_lastAoff == a10, "empty skip glue: a possible bucket: 'yes', noted for the draw");
  Check(H_Has(im, 3, 2) && c_unknownKey.load() >= 1, "empty skip glue: an unlearnt key: DCS's answer");
  Check(H_Has(im, 2, 0), "empty skip glue: a conflicting key: DCS's answer");
  g_pass = 2;  // c1's pass while c0's chain is armed (never in DCS's order, kept safe)
  Check(H_Has(im, 1, 0), "empty skip glue: another pass than the armed chain's: DCS's answer");
  g_pass = 1;
  DWORD other = g_rtThread;
  g_rtThread = other + 1;
  Check(H_Has(im, 1, 0), "empty skip glue: another thread: DCS's answer");
  g_rtThread = other;
  SkipP l = g_chainList;
  Check(l->Get().size() == 1 && l->Get()[0] == 20, "empty skip glue: the chain's skip list holds the skipped bucket");
  OnAux();
  Check(H_Has(im, 1, 0) && !g_chainList, "empty skip glue: an aux producer in the chain disarms it");

  // verify
  auto none = [](uint32_t) { return 0u; };
  auto some = [](uint32_t bk) { return bk == 20 ? 4u : 0u; };
  VerifyChain(l, none, true, false);
  Check(!g_gate.Latched() && g_gate.Verified() == 1, "empty skip glue: verify, no records in a skipped bucket: stays on");
  VerifyChain(l, some, true, false);
  Check(g_gate.Latched() && g_gate.LatchBucket() == 20, "empty skip glue: verify, records in a skipped bucket: latched off");
  ArmChain(list, 1, true, b10, b11);
  Check(H_Has(im, 1, 0) && !g_chainList, "empty skip glue: latched: never armed again");
  ResetForTests();
  g_on = true, g_gate.SetOn(true);
  VerifyChain(l, none, false, false);
  Check(g_gate.Latched(), "empty skip glue: verify, CPU inputs differ from the GPU's: latched off");
  ResetForTests();
  g_on = true, g_gate.SetOn(true);
  VerifyChain(l, none, true, true);
  Check(g_gate.Latched(), "empty skip glue: verify, an aux producer in an armed chain: latched off");
  ResetForTests();

  // DCS's build: the vtable slots and the bytes the hook relies on
  const std::wstring bin = dcsinstall::Bin();
  const std::wstring dll = bin + L"edterrainGraphics41.dll";
  HMODULE h = bin.empty() ? nullptr : LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
  if (!h) {
    QvSkip("empty skip glue: edterrainGraphics41.dll not found (no DCS install)\n");
    return;
  }
  const uint8_t* base = reinterpret_cast<const uint8_t*>(reinterpret_cast<uintptr_t>(h) & ~uintptr_t(3));
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  (void)nt;
  // S7c: the vtable by RTTI, both slots' leaves by their exact bytes, the layout by CodeMatches (a private engine).
  resolve::Engine e(resolve::gen::kManifest);
  slotres::Slot has;
  const char* why = ResolveIn(e, base, &has);
  char m[200];
  snprintf(m, sizeof m, "empty skip glue: this DCS build's InstanceManager2 is found by content (slot 30 +0x%x, slot 33 "
           "+0x%x)%s%s", e.Dep(resolve::gen::ETG_im2HasInstances).rva, e.Dep(resolve::gen::ETG_im2ArgsEntry).rva,
           why ? ": " : "", why ? why : "");
  Check(!why && has.ok(), m);
  const uint8_t* hasCode = base + e.Dep(resolve::gen::ETG_im2HasInstances).rva;
  const uint8_t* argsCode = base + e.Dep(resolve::gen::ETG_im2ArgsEntry).rva;
  Check(CodeMatches(hasCode, argsCode) && !CodeMatches(argsCode, hasCode), "empty skip glue: swapped slots are refused");
  FreeLibrary(h);
}

}  // namespace eskiplivetest
