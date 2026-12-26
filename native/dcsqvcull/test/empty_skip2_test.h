// [RtMeasure] EmptySkip2 (src/empty_skip2.h, src/empty_skip_watch.h, the v2 parts of src/empty_skip_live.h and
// src/empty_live.h): one check group per REVIEW-3 §4 weakness.
//   - vf6 never answered "no": the caller gate on a synthetic image (.pdata ranges, a chained entry, the call before
//     the return address) and on DCS's own edterrainGraphics41.dll (SKIP without a DCS install); Answer2 / H_Has.
//   - a wrong bucket: locations learnt from read-backs of the record itself, offset rule, conflicts, Judge.
//   - fake signatures / stale cache stamped fresh: BlockSig, BlockSeq, V2Sig, the gate with real signatures.
//   - Map / Copy / UAV invalidation: every buffer write entry point through the watch on WARP, writable inputs refused,
//     d3d11's table toggle (repaired, or a gap; never silent).
//   - b10 / b11 freshness: shadows with byte coverage per watch epoch (pure, and through the watch on WARP).
//   - a read-back mismatch disarms: WARP args records read back (count 0 passes; count > 0 and another bucket latch).
//   - R33: never armed while the cascade cache refreshes a slice; a latch makes it redraw.
//   - the live table of 2026-12-08 (RunLiveTable): the split filter's hooks over ExecuteCommandList / Swap first, d3d11
//     toggles at and between checks, command lists (DCS's, this payload's, a recorder's), an unknown hook named; and an
//     upload under a predicate (W1's water blocks) never taken into a shadow.
#pragma once

namespace eskip2test {
using namespace eoracle;

// ---- a synthetic PE image: four functions in .pdata, one with a chained part --------------------------------------
//   vf8   [0x1000, 0x1100)  + chained part [0x1200, 0x1240)
//   vf6   [0x1100, 0x1180)
//   other [0x1180, 0x1200)
struct Image {
  std::vector<uint8_t> b;
  const uint8_t* base() const { return b.data(); }
  const void* at(uint32_t rva) const { return b.data() + rva; }
};
inline void PutCall(std::vector<uint8_t>& b, uint32_t at, uint8_t modrm, uint32_t disp) {
  b[at] = 0xff, b[at + 1] = modrm;
  memcpy(&b[at + 2], &disp, 4);
}
inline Image MakeImage() {
  Image im;
  std::vector<uint8_t>& b = im.b;
  b.assign(0x3000, 0xcc);
  memset(b.data(), 0, 0x400);
  memset(b.data() + 0x2000, 0, 0x1000);
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(b.data());
  dos->e_magic = IMAGE_DOS_SIGNATURE, dos->e_lfanew = 0x80;
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(b.data() + 0x80);
  nt->Signature = IMAGE_NT_SIGNATURE;
  nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
  nt->OptionalHeader.SizeOfImage = 0x3000;
  nt->OptionalHeader.NumberOfRvaAndSizes = 16;
  const IMAGE_RUNTIME_FUNCTION_ENTRY rf[4] = {
      {0x1000, 0x1100, {0x2400}}, {0x1100, 0x1180, {0x2400}}, {0x1180, 0x1200, {0x2400}}, {0x1200, 0x1240, {0x2410}}};
  memcpy(&b[0x2000], rf, sizeof rf);
  nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress = 0x2000;
  nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size = sizeof rf;
  b[0x2400] = 0x01;  // version 1, no flags, no codes: a primary entry
  b[0x2410] = 0x01 | (0x4 << 3);  // UNW_FLAG_CHAININFO, no codes: the parent entry follows at +4
  const IMAGE_RUNTIME_FUNCTION_ENTRY parent{0x1000, 0x1100, {0x2400}};
  memcpy(&b[0x2414], &parent, sizeof parent);
  PutCall(b, 0x1010, 0x90, 0xf0);  // vf8: call [rax+0xf0]            ret 0x1016
  PutCall(b, 0x1020, 0x90, 0xf8);  // vf8: call [rax+0xf8] (slot 31)  ret 0x1026
  b[0x1030] = 0xff, b[0x1031] = 0x94, b[0x1032] = 0x24;  // vf8: call [rsp+0xf0] (SIB form)  ret 0x1037
  memcpy(&b[0x1033], "\xf0\x00\x00\x00", 4);
  PutCall(b, 0x10fa, 0x91, 0xf0);  // vf8: call [rcx+0xf0] as its last instruction: ret 0x1100 = vf6's first byte
  PutCall(b, 0x1110, 0x93, 0xf0);  // vf6: call [rbx+0xf0]            ret 0x1116
  PutCall(b, 0x1190, 0x90, 0xf0);  // other                            ret 0x1196
  PutCall(b, 0x1210, 0x97, 0xf0);  // vf8's chained part: call [rdi+0xf0]  ret 0x1216
  return im;
}

// A fake InstanceManager2 for v2: +0xe0 -> the (v, sub) table (entry +0xc = record index x 8, so the D3D offset of
// (v, sub) is (v x 3 + sub) x 32), +0x370 = its args handle.
struct FakeIm2 {
  alignas(16) uint8_t obj[0x400] = {};
  std::vector<uint8_t> tab;
  explicit FakeIm2(int nv, uint64_t handle) : tab(static_cast<size_t>(nv) * 3 * 16, 0) {
    const uint8_t* p = tab.data();
    memcpy(obj + 0xe0, &p, sizeof p);
    memcpy(obj + 0x370, &handle, 8);
    for (int v = 0; v < nv; ++v)
      for (int s = 0; s < 3; ++s) {
        const int32_t e = (v * 3 + s) * 8;
        memcpy(&tab[(static_cast<size_t>(v) * 3 + s) * 16 + 0xc], &e, 4);
      }
  }
  void* im() { return obj; }
};

bool g_dcsAnswer = true;
bool __fastcall FakeHas2(void*, int, int) { return g_dcsAnswer; }

// The proof fixture of empty_skip_live_test.h (block 5: bucket 10 possible, 20 proven empty) with a chosen block id
// and signature.
inline std::shared_ptr<const eskip::Proof> ProofOf(const Cam& cam, uint64_t gen, uint32_t id, uint64_t sig,
                                                    std::vector<Obj>& obj, std::vector<Lod>& lod) {
  obj.assign(2, Obj{});
  lod.assign(2, Lod{});
  for (int t = 0; t < 2; ++t) {
    obj[t].lodsMaxFar = 20000, obj[t].bs[3] = 1, obj[t].maxY = 1, obj[t].lodCount = 1, obj[t].lodStart = t, obj[t].lightIndex = -1;
    lod[t].d[0] = t ? 10000.f : 0.f, lod[t].d[3] = t ? 20000.f : 5000.f, lod[t].iFragment = t ? 20 : 10, lod[t].mask = 0xff,
    lod[t].last = 1;
  }
  Tables T;
  T.obj = obj.data(), T.nObj = 2, T.lod = lod.data(), T.nLod = 2;
  eskip::BlockIn bi;
  bi.id = id, bi.sig = sig, bi.blk.count = 2;
  bi.blk.pos[0] = cam.lodZero[0], bi.blk.pos[1] = cam.lodZero[1], bi.blk.pos[2] = cam.lodZero[2];
  for (int t = 0; t < 2; ++t) {
    Rec r;
    r.type = t, r.sMin = r.sMax = r.zMax = 1, r.anyNo8 = true, r.optOr = 1;
    bi.recs.push_back(r);
  }
  return eskip::MakeProof(T, gen, cam, eskiplive::kRegion, {id}, {bi}, 1);
}
inline Cam TestCam() {
  Cam cam{};
  cam.lodZero[0] = 100, cam.lodZero[1] = 2, cam.lodZero[2] = 100, cam.sun[1] = 1, cam.ortho = 2, cam.factor = 2;
  for (int i = 0; i < 6; ++i) cam.planes[i][3] = 1e6f;
  return cam;
}

// ---- pure parts ---------------------------------------------------------------------------------------------------
inline void RunCaller() {
  const Image im = MakeImage();
  const uint8_t* B = im.base();
  uint32_t b = 0, e = 0;
  Check(eskip2::PrimaryOf(B, 0x1050, b, e) && b == 0x1000 && e == 0x1100, "empty skip2 caller: .pdata range of a primary entry");
  Check(eskip2::PrimaryOf(B, 0x1220, b, e) && b == 0x1000 && e == 0x1100,
        "empty skip2 caller: a chained entry is followed to its primary function");
  Check(!eskip2::PrimaryOf(B, 0x0900, b, e), "empty skip2 caller: an address outside every function: none");
  eskip2::Caller c;
  Check(!c.Set(B, B + 0x1200, B + 0x1100), "empty skip2 caller: vt[8] given as a chained part (not a function start): refused");
  Check(!c.Set(B, B + 0x1000, B + 0x1150), "empty skip2 caller: vt[6] not at its function's start: refused");
  Check(c.Set(B, B + 0x1000, B + 0x1100) && c.Vf8Begin() == 0x1000 && c.Vf8End() == 0x1100 && c.Vf6Begin() == 0x1100,
        "empty skip2 caller: vt[8] and vt[6] ranges from the image's .pdata");
  Check(c.Classify(B + 0x1016) == eskip2::kVf8, "empty skip2 caller: a call [reg+0xf0] in vt[8]: vt[8]");
  Check(c.Classify(B + 0x1216) == eskip2::kVf8, "empty skip2 caller: a call in vt[8]'s chained part: vt[8]");
  Check(c.Classify(B + 0x1100) == eskip2::kVf8, "empty skip2 caller: vt[8]'s last call (return address = vt[6]'s start): vt[8]");
  Check(c.Classify(B + 0x1116) == eskip2::kVf6, "empty skip2 caller: a call in vt[6]: vt[6]");
  Check(c.Classify(B + 0x1196) == eskip2::kOther, "empty skip2 caller: a call in another function: other");
  Check(c.Classify(B + 0x1026) == eskip2::kOther, "empty skip2 caller: a call of another slot in vt[8]: other");
  Check(c.Classify(B + 0x1037) == eskip2::kOther, "empty skip2 caller: a SIB-form call ending in vt[8] (not `call [reg+0xf0]`): other");
  Check(c.Classify(B + 0x1050) == eskip2::kOther, "empty skip2 caller: a return address with no call before it: other");
  Check(c.Classify(&c) == eskip2::kOther && c.Classify(nullptr) == eskip2::kOther,
        "empty skip2 caller: an address outside the image: other");
  for (int i = 0; i < 20; ++i) (void)c.Classify(B + (i & 1 ? 0x1016 : 0x1116));
  Check(c.Classify(B + 0x1016) == eskip2::kVf8 && c.Classify(B + 0x1116) == eskip2::kVf6,
        "empty skip2 caller: the return-address cache keeps each answer");
}

inline void RunPure() {
  // ---- a wrong bucket: locations and the args buffer, learnt exactly -----------------------------------------------
  {
    eskip2::LocMap m;
    const void* A = reinterpret_cast<const void*>(0x1000);
    uint32_t bk = 0;
    m.Learn(A, 64, 20);
    Check(m.Bucket(A, 64, bk) && bk == 20, "empty skip2 bucket: a read-back record teaches its location's bucket");
    m.Learn(A, 64, 21);
    Check(!m.Bucket(A, 64, bk) && m.Conflicts() == 1, "empty skip2 bucket: a location read back with another bucket: never used");
    m.Learn(A, 96, eskip2::kMaxBucket + 1);
    Check(!m.Bucket(A, 96, bk), "empty skip2 bucket: a word 7 beyond the 24-bit type field: never used");
    m.Learn(A, 128, 7);
    m.MarkBad(A, 128);
    Check(!m.Bucket(A, 128, bk) && m.Known(A, 128), "empty skip2 bucket: a location a read-back contradicted: never used, never seeded again");
    m.ForgetBuf(A);
    Check(m.Size() == 0, "empty skip2 bucket: a released args buffer's locations are forgotten");
  }
  {
    static int refs = 0;
    eskip2::ArgsOf a;
    a.addRef = [](void*) { ++refs; };
    a.release = [](void*) { --refs; };
    int dummy[4];
    void* B1 = &dummy[0];
    void* B2 = &dummy[1];
    const void* im = &dummy[2];
    const void* im2 = &dummy[3];
    Check(a.Learn(im, 1, B1, 4 * 40, 40) == eskip2::ArgsOf::kNew && a.BufOf(im, 1) == B1 && refs == 1,
          "empty skip2 args: the drawn sub's buffer, D3D offset = 4 x entry: learnt, one reference");
    Check(a.Learn(im, 1, B1, 4 * 48, 48) == eskip2::ArgsOf::kSame && refs == 1, "empty skip2 args: the same buffer again");
    Check(a.BufOf(im, 2) == nullptr, "empty skip2 args: another args handle of the manager: unknown");
    Check(a.Learn(im, 1, B2, 4 * 40, 40) == eskip2::ArgsOf::kConflict && !a.BufOf(im, 1) && refs == 0,
          "empty skip2 args: the manager drawn from another buffer: never used again, reference dropped");
    Check(a.Learn(im, 1, B1, 4 * 40, 40) == eskip2::ArgsOf::kBad, "empty skip2 args: a dropped manager stays dropped");
    Check(a.Learn(im2, 1, B1, 40, 40) == eskip2::ArgsOf::kOffMismatch && !a.BufOf(im2, 1) && a.OffMismatch() == 1,
          "empty skip2 args: a draw offset other than 4 x the entry (an unrelated draw): never used");
    a.Learn(&dummy[0], 9, B2, 8, 2);
    a.Forget();
    Check(refs == 0 && a.Size() == 0, "empty skip2 args: Forget releases every buffer");
  }
  {
    eskip2::LocMap m;
    const void* A = reinterpret_cast<const void*>(0x1000);
    uint32_t rec[8] = {36, 0, 0, 0, 0, 0, 0, 20};
    eskip2::Want seed;
    seed.buf = A, seed.off = 32, seed.kind = eskip2::kSeed;
    Check(eskip2::Judge(seed, rec, m) == eskip2::kLearnt, "empty skip2 judge: a seed teaches");
    eskip2::Want sk;
    sk.buf = A, sk.off = 32, sk.bucket = 20, sk.kind = eskip2::kSkip;
    Check(eskip2::Judge(sk, rec, m) == eskip2::kOk, "empty skip2 judge: count 0, the bucket used: verified");
    rec[1] = 1;
    Check(eskip2::Judge(sk, rec, m) == eskip2::kCount, "empty skip2 judge: a skipped draw with an instance: a false empty");
    rec[1] = 0, rec[7] = 21;
    uint32_t bk;
    Check(eskip2::Judge(sk, rec, m) == eskip2::kWrongBucket && !m.Bucket(A, 32, bk),
          "empty skip2 judge: the record holds another bucket: wrong, the location is never used again");
  }
  {  // read-back plan: touching records of one buffer are one copy; every record keeps its own staging offset
    const void* A = reinterpret_cast<const void*>(0x1000);
    const void* Bf = reinterpret_cast<const void*>(0x2000);
    std::vector<eskip2::Want> w(4);
    w[0].buf = A, w[0].off = 32, w[1].buf = Bf, w[1].off = 0, w[2].buf = A, w[2].off = 0, w[3].buf = A, w[3].off = 96;
    std::vector<eskip2::CopyOp> ops;
    const uint32_t used = eskip2::Plan(w, 256, ops);
    bool ok = ops.size() == 3 && used == 64 + 32 + 32;
    ok = ok && ops[0].buf == A && ops[0].src == 0 && ops[0].bytes == 64 && ops[0].dst == 256;
    ok = ok && ops[1].buf == A && ops[1].src == 96 && ops[1].bytes == 32 && ops[1].dst == 320;
    ok = ok && ops[2].buf == Bf && ops[2].src == 0 && ops[2].dst == 352;
    for (const eskip2::Want& x : w)
      ok = ok && x.dst == (x.buf == Bf ? 352u : x.off == 96 ? 320u : 256u + x.off);
    Check(ok, "empty skip2 read-back: copies per run of touching records, each record's staging offset");
  }

  // ---- b10 / b11 freshness: byte coverage within the watch's epoch ---------------------------------------------
  {
    eskip2::Shadow s;
    const void* K = reinterpret_cast<const void*>(0x3000);
    s.Reset(K, 128);
    uint8_t d[128];
    for (int i = 0; i < 128; ++i) d[i] = static_cast<uint8_t>(i);
    s.Write(0, 64, d, 5, 1);
    Check(!s.Valid(5, 128) && s.Valid(5, 64), "empty skip2 shadow: half written: only that half is known");
    s.Write(64, 128, d + 64, 5, 2);
    Check(s.Valid(5, 128) && !memcmp(s.bytes.data(), d, 128), "empty skip2 shadow: written whole: known, DCS's bytes");
    Check(!s.Valid(6, 128), "empty skip2 shadow: a watch gap (new epoch): nothing known from before it");
    s.Write(3, 9, d, 6, 3);
    Check(!s.Valid(6, 128) && !s.Covers(64), "empty skip2 shadow: a write after a gap restarts coverage");
    s.Write(0, 128, d, 6, 4);
    s.Unknown();
    Check(!s.Valid(6, 1), "empty skip2 shadow: a GPU copy / discard into it: nothing known");
    s.Write(0, 1000, d, 6, 5);  // clipped to the buffer
    Check(s.Valid(6, 128) && !s.Covers(129), "empty skip2 shadow: a write past the end is clipped; never more than the buffer");
  }

  // ---- fake signatures / stale cache stamped fresh ------------------------------------------------------------------
  {
    Block e{};
    e.count = 2;
    uint32_t w[16] = {};
    const uint64_t s0 = eskip2::BlockSig(&e, w, 16);
    w[9] = 1;
    const uint64_t s1 = eskip2::BlockSig(&e, w, 16);
    e.pos[0] = 1.f;
    const uint64_t s2 = eskip2::BlockSig(&e, w, 16);
    Check(s0 && s1 && s2 && s0 != s1 && s1 != s2, "empty skip2 signature: an instance word or the t8 entry changes it; never 0");
    eskip2::BlockSeq q(3 * 4096);
    const uint32_t at = q.Now();
    Check(q.Fresh(0, at) && q.Fresh(1, at) && q.Fresh(2, at) && !q.Fresh(3, at), "empty skip2 blocks: fetched, no write since: fresh");
    q.Write(4096 + 32, 4096 + 64);
    Check(q.Fresh(0, at) && !q.Fresh(1, at) && q.Fresh(2, at), "empty skip2 blocks: a write into block 1: only block 1 stale");
    const uint32_t at2 = q.Now();
    Check(q.Fresh(1, at2), "empty skip2 blocks: fetched again after the write: fresh");
    q.Write(8000, 8200);
    Check(!q.Fresh(1, at2) && !q.Fresh(2, at2) && q.Fresh(0, at2), "empty skip2 blocks: a write across two blocks: both stale");
    q.Write(5 * 4096, 5 * 4096 + 4);
    Check(!q.Fresh(0, at2), "empty skip2 blocks: a write past the known size: every block stale");
    const uint32_t at3 = q.Now();
    q.WriteAll();
    Check(!q.Fresh(0, at3), "empty skip2 blocks: a write of unknown range: every block stale");
  }
  {  // V2Sig: the signature Arm compares, from the cache and the t8 mirror
    eolive::BlockCache bc;
    bc.seq = std::make_shared<eskip2::BlockSeq>(4 * 4096);
    eolive::Mir m8;
    std::vector<Block> t8(4, Block{});
    t8[1].count = 2, t8[1].pos[0] = 7;
    t8[2].count = 0, t8[2].pos[0] = 9;
    m8.bytes.assign(reinterpret_cast<const uint8_t*>(t8.data()), reinterpret_cast<const uint8_t*>(t8.data()) + t8.size() * sizeof(Block));
    std::vector<uint32_t> words(16, 3);
    Check(eolive::V2Sig(&bc, &m8, 1) == 0, "empty skip2 signature: a block never fetched: unknown (no fake 1)");
    bc.ent[1] = t8[1], bc.blocks[1] = words, bc.sig[1] = eskip2::BlockSig(&t8[1], words.data(), words.size());
    bc.issued[1] = bc.seq->Now();
    Check(eolive::V2Sig(&bc, &m8, 1) == bc.sig[1], "empty skip2 signature: fetched for this entry, no write since: its signature");
    bc.seq->Write(4096, 4100);
    Check(eolive::V2Sig(&bc, &m8, 1) == 0, "empty skip2 stale cache: a t7 write after the fetch: unknown, not stamped fresh");
    bc.issued[1] = bc.seq->Now();
    Check(eolive::V2Sig(&bc, &m8, 1) == bc.sig[1], "empty skip2 stale cache: fetched again: fresh");
    t8[1].count = 3;
    memcpy(m8.bytes.data() + sizeof(Block), &t8[1], sizeof(Block));
    Check(eolive::V2Sig(&bc, &m8, 1) == 0, "empty skip2 stale cache: the t8 entry changed since the fetch: unknown");
    Check(eolive::V2Sig(&bc, &m8, 2) == eskip2::BlockSig(&t8[2], nullptr, 0) && eolive::V2Sig(nullptr, &m8, 2) != 0,
          "empty skip2 signature: a block without instances is its t8 entry alone");
    Check(eolive::V2Sig(&bc, &m8, 9) == 0, "empty skip2 signature: a block outside t8: unknown");
    // the gate with real signatures: armed while equal, kBlockChanged after a write, unknown = never armed
    const Cam cam = TestCam();
    std::vector<Obj> obj;
    std::vector<Lod> lod;
    t8[1].count = 2;
    memcpy(m8.bytes.data() + sizeof(Block), &t8[1], sizeof(Block));
    const uint64_t sig = eolive::V2Sig(&bc, &m8, 1);
    auto p = ProofOf(cam, 11, 1, sig, obj, lod);
    eskip::Gate g;
    g.SetOn(true);
    g.Publish(0, p);
    const uint32_t list[1] = {1};
    auto now = [&](uint32_t id) { return eolive::V2Sig(&bc, &m8, id); };
    Check(g.Arm(0, cam, list, 1, 11, now) == eskip::kArmed, "empty skip2 gate: real signature equal to the proof's: armed");
    bc.seq->Write(4096 + 64, 4096 + 96);
    Check(g.Arm(0, cam, list, 1, 11, now) == eskip::kBlockChanged, "empty skip2 gate: the block written after the proof: not armed");
    bc.issued[1] = bc.seq->Now();
    bc.blocks[1][0] = 99, bc.sig[1] = eskip2::BlockSig(&t8[1], bc.blocks[1].data(), bc.blocks[1].size());
    Check(g.Arm(0, cam, list, 1, 11, now) == eskip::kBlockChanged, "empty skip2 gate: refetched with other words: not armed");
    Check(g.Arm(0, cam, list, 1, 11, [](uint32_t) { return uint64_t(1); }) == eskip::kBlockChanged,
          "empty skip2 gate: v1's constant 1 never matches a real signature");
  }
}

// ---- the decision: vf6 and every other caller get DCS's answer ----------------------------------------------------
inline void RunAnswer() {
  using namespace eskiplive;
  ResetForTests();
  const Image img = MakeImage();
  const uint8_t* B = img.base();
  Check(g_caller.Set(B, B + 0x1000, B + 0x1100), "empty skip2 answer: caller gate on the synthetic image");
  const void* retVf8 = B + 0x1016;
  const void* retVf6 = B + 0x1116;
  const void* retOther = B + 0x1196;
  FakeIm2 fim(2, 0x1234);
  void* im = fim.im();
  int dummy = 0;
  void* buf = &dummy;  // a key only here (no read-back in this part)
  g_argsOf.addRef = nullptr, g_argsOf.release = nullptr;
  Check(g_argsOf.Learn(im, 0x1234, buf, 0, ArgsOffOf(im, 0, 0)) == eskip2::ArgsOf::kNew, "empty skip2 answer: fixture manager");
  g_loc.Learn(buf, 0, 20);   // (0, 0): bucket 20 (proven empty)
  g_loc.Learn(buf, 32, 10);  // (0, 1): bucket 10 (possible)
  g_argsOf.Learn(im, 0x1234, buf, 32, ArgsOffOf(im, 0, 1));
  g_on = true, g_v2 = true, g_gate.SetOn(true), g_rtThread = GetCurrentThreadId(), g_pass = 1;
  const Cam cam = TestCam();
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
  const uint32_t list[1] = {5};
  Check(g_gate.Arm(0, cam, list, 1, 7, [](uint32_t) { return uint64_t(1); }) == eskip::kArmed, "empty skip2 answer: c0 armed (fixture)");
  g_armedCascade = 0, g_chainList = std::make_shared<SkipList>(), g_chainList->cascade = 0;
  g_rbFill = 0, g_rb[0].state = 1, g_rb[0].used = 0;  // room in this frame's read-back (no copy in this part)
  g_itemDepth = 1;                                    // inside a vt[8] call: the copy waits for its return
  Check(!Answer2(true, im, 0, 0, retVf8) && c2_skipped.load() == 1 && g_itemWant.size() == 1 &&
            g_itemWant[0].bucket == 20 && g_itemWant[0].off == 0,
        "empty skip2 answer: vt[8], proven-empty bucket of its own record: 'no', the record queued for read-back");
  Check(Answer2(true, im, 0, 0, retVf6) && c2_vf6.load() == 1 && g_itemWant.size() == 1,
        "empty skip2 answer: the same sub asked by vt[6] (the whole-item gate): DCS's 'yes', never 'no'");
  Check(Answer2(true, im, 0, 0, retOther) && c2_otherCaller.load() == 1, "empty skip2 answer: any other caller: DCS's 'yes'");
  g_orig = &FakeHas2, g_hookLive = true;
  Check(H_Has(im, 0, 0), "empty skip2 answer: through the hook from a caller outside vt[8] (this test): DCS's 'yes'");
  Check(!Answer2(false, im, 0, 0, retVf8), "empty skip2 answer: DCS's 'no' stays 'no'");
  Check(Answer2(true, im, 0, 1, retVf8) && g_v2Yes.valid && g_v2Yes.aoff == ArgsOffOf(im, 0, 1),
        "empty skip2 answer: a possible bucket: 'yes', noted for its draw");
  Check(Answer2(true, im, 0, 2, retVf8) && c2_noBucket.load() == 1, "empty skip2 answer: a location never read back: DCS's 'yes'");
  FakeIm2 other(1, 0x99);
  Check(Answer2(true, other.im(), 0, 0, retVf8) && c2_noBuf.load() == 1, "empty skip2 answer: a manager never seen drawing: DCS's 'yes'");
  cascache::g_cur.di = 0, cascache::g_cur.plan.mode = cascache::kRefresh;
  Check(Answer2(true, im, 0, 0, retVf8) && c2_r33.load() == 1,
        "empty skip2 R33: the cascade cache refreshing a slice it keeps: DCS's 'yes'");
  Check(ArmChainV2(list, 1, eskip::kArmed, std::vector<uint8_t>(), std::vector<uint8_t>(), nullptr,
                   [](uint32_t) { return uint64_t(1); }) == eskip::kR33 && !g_chainList,
        "empty skip2 R33: a chain is never armed while the cascade cache refreshes");
  cascache::g_cur.di = -1, cascache::g_cur.plan.mode = cascache::kNone;
  g_armedCascade = 0, g_chainList = std::make_shared<SkipList>(), g_chainList->cascade = 0;
  g_rbFill = -1;
  Check(Answer2(true, im, 0, 0, retVf8) && c2_noRoom.load() == 1, "empty skip2 answer: no read-back room: DCS's 'yes' (no unverified skip)");
  g_rbFill = 0;
  {
    // The same cascade's pass begins again (the next frame) and its Parse is not seen by the dispatch hook: the chain
    // armed in the previous frame answers nothing (its proof and camera were that frame's).
    const uint64_t sk0 = c2_skipped.load();
    const size_t want0 = g_itemWant.size();
    OnPassBegin(1);
    Check(Answer2(true, im, 0, 0, retVf8) && c2_skipped.load() == sk0 && g_itemWant.size() == want0 &&
              g_armedCascade == -1 && !g_chainList && g_pass.load() == 1,
          "empty skip2 answer: a top-level pass begin disarms the chain: the next frame's pass of the same cascade "
          "without a Parse of its own gets DCS's 'yes'");
    g_armedCascade = 0, g_chainList = std::make_shared<SkipList>(), g_chainList->cascade = 0;
  }
  g_pass = 2;
  Check(Answer2(true, im, 0, 0, retVf8), "empty skip2 answer: another cascade's pass than the armed chain's: DCS's 'yes'");
  g_pass = 1;
  g_gate.Latch(0, 0, "test");
  Check(Answer2(true, im, 0, 0, retVf8), "empty skip2 answer: latched: DCS's 'yes'");
  g_itemWant.clear(), g_itemDepth = 0, g_rbFill = -1, g_rb[0].state = 0;
  g_caller.Clear();
  ResetForTests();
}

// Audit 2026-12-08 M6: the "other" callers' return addresses, the top 4 logged once (EmptySkip2's log window).
inline void RunOtherCallers() {
  using namespace eskiplive;
  ResetForTests();
  const Image img = MakeImage();
  const uint8_t* B = img.base();
  g_caller.Set(B, B + 0x1000, B + 0x1100);
  FakeIm2 fim(2, 0x1234);
  const int offs[5] = {0x1196, 0x11a0, 0x11b0, 0x11c0, 0x11d0};
  const int counts[5] = {50, 40, 30, 20, 10};
  for (int k = 0; k < 5; ++k)
    for (int i = 0; i < counts[k]; ++i) (void)Answer2(true, fim.im(), 0, 0, B + offs[k]);
  const uint64_t others = c2_otherCaller.load();
  auto line = [] {
    StartReportCapture();
    eskiplive::Tick(true, true, true);  // a log window (EmptySkip2 asked; nothing installs here: no DCS module)
    return StopReportCapture();
  };
  std::string first;
  for (int w = 0; w < 3 && first.find("other callers") == std::string::npos; ++w) first += line();
  const std::string again = line() + line() + line();
  std::string want;
  for (int k = 0; k < 4; ++k) {
    char e[96];
    snprintf(e, sizeof e, "%s%p (no module) x%d", k ? ", " : "", static_cast<const void*>(B + offs[k]), counts[k]);
    want += e;
  }
  char fifth[48];
  snprintf(fifth, sizeof fifth, "%p", static_cast<const void*>(B + offs[4]));
  const size_t at = first.find("other callers");
  const std::string got = at == std::string::npos ? std::string() : first.substr(at, first.find('\n', at) - at);
  printf("  other callers: %llu counted; line: %s\n", (unsigned long long)others, got.empty() ? "(none)" : got.c_str());
  Check(others == 150 && got.find(want) != std::string::npos && got.find(fifth) == std::string::npos,
        "empty skip2 other callers: the top 4 return addresses, most frequent first, in one line");
  Check(again.find("other callers") == std::string::npos, "empty skip2 other callers: the line is written once");
  eskiplive::Tick(false, false, false);
  g_v2UninstallReq = false;
  g_caller.Clear();
  ResetForTests();
}

// ---- DCS's own build: vt[8] / vt[6] resolved by RTTI and .pdata, their slot-30 call sites --------------------------
inline void RunDcsImage() {
  const std::wstring bin = dcsinstall::Bin();
  const std::wstring dll = bin + L"edterrainGraphics41.dll";
  HMODULE h = bin.empty() ? nullptr : LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
  if (!h) {
    QvSkip("empty skip2 caller: edterrainGraphics41.dll not found (no DCS install)\n");
    return;
  }
  const uint8_t* base = reinterpret_cast<const uint8_t*>(reinterpret_cast<uintptr_t>(h) & ~uintptr_t(3));
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
  const uint64_t pref = nt->OptionalHeader.ImageBase;
  void** iv = sigscan::FindVtable(base, ".?AVMetaMaterial_Instancer2@edtg41@@");
  Check(iv != nullptr, "empty skip2 caller: MetaMaterial_Instancer2's vtable by its RTTI name in DCS's build");
  if (iv) {
    uint64_t v8, v6;
    memcpy(&v8, &iv[8], 8), memcpy(&v6, &iv[6], 8);
    const uint8_t* f8 = base + (v8 - pref);
    const uint8_t* f6 = base + (v6 - pref);
    eskip2::Caller c;
    const bool set = c.Set(base, f8, f6);
    char m[240];
    snprintf(m, sizeof m, "empty skip2 caller: DCS's vt[8] +0x%x..+0x%x and vt[6] +0x%x..+0x%x have .pdata ranges of their own",
             c.Vf8Begin(), c.Vf8End(), c.Vf6Begin(), c.Vf6End());
    Check(set, m);
    // every `call [reg+0xf0]` inside each range classifies as that function; vt[8] has at least one (its subs loop),
    // vt[6] at least one (the whole-item gate)
    int n8 = 0, n6 = 0, bad = 0;
    auto scan = [&](uint32_t b, uint32_t e, int want, int& n) {
      for (uint32_t r = b; r + 6 <= e; ++r)
        if (eskip2::CallsSlot30(base + r + 6)) {
          ++n;
          if (c.Classify(base + r + 6) != want) ++bad;
        }
    };
    if (set) scan(c.Vf8Begin(), c.Vf8End(), eskip2::kVf8, n8), scan(c.Vf6Begin(), c.Vf6End(), eskip2::kVf6, n6);
    snprintf(m, sizeof m, "empty skip2 caller: DCS's vt[8] slot-30 call sites classify as vt[8] (vt[8] %d, vt[6] direct %d, wrong %d)",
             n8, n6, bad);
    Check(set && n8 >= 1 && bad == 0, m);
    // DCS's vt[6] loads slot 30 into a register and calls the register (no `call [reg+0xf0]`): its return addresses
    // must never read as vt[8]. Every address in its range is tried, so no form of call there can get a 'no'.
    int v6as8 = 0, v6regcalls = 0;
    if (set)
      for (uint32_t r = c.Vf6Begin(); r < c.Vf6End(); ++r) {
        if (c.Classify(base + r) == eskip2::kVf8) ++v6as8;
        const uint8_t* q = base + r;
        if (r + 3 <= c.Vf6End() && q[0] == 0x41 && q[1] == 0xff && (q[2] & 0xf8) == 0xd0) ++v6regcalls;
      }
    snprintf(m, sizeof m, "empty skip2 caller: no return address inside DCS's vt[6] reads as vt[8] (%d register calls, %d as vt[8])",
             v6regcalls, v6as8);
    Check(set && v6as8 == 0 && v6regcalls >= 1, m);
  }
  FreeLibrary(h);
}

// ---- WARP: the write watch, the glue's invalidation, the read-back --------------------------------------------------
struct WRec {
  int idx, role, kind;
  UINT x0, x1;
  bool data;
  uint8_t first;
};
std::vector<WRec> g_recs;
void OnW(int i, int r, int k, UINT a, UINT b, const void* d) {
  g_recs.push_back(WRec{i, r, k, a, b, d != nullptr, d ? *static_cast<const uint8_t*>(d) : uint8_t(0)});
}
int g_gaps = 0;
std::vector<std::string> g_gapWhy;  // every gap's reason, in order (a failed count names what it found)
void OnG(const char* why) {
  ++g_gaps;
  g_gapWhy.push_back(why ? why : "");
}
// The gaps since index `from` whose reason starts with `prefix`.
inline int GapsSince(size_t from, const char* prefix) {
  int n = 0;
  for (size_t i = from; i < g_gapWhy.size(); ++i) n += g_gapWhy[i].rfind(prefix, 0) == 0 ? 1 : 0;
  return n;
}
inline void PrintGapsSince(size_t from) {
  for (size_t i = from; i < g_gapWhy.size(); ++i) printf("     gap %zu: %s\n", i + 1, g_gapWhy[i].c_str());
}
inline bool Last(int idx, int kind, UINT x0, UINT x1) {
  if (g_recs.empty()) return false;
  const WRec& r = g_recs.back();
  return r.idx == idx && r.kind == kind && r.x0 == x0 && r.x1 == x1;
}

struct Warp {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11DeviceContext1* c1 = nullptr;
  bool Make() {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)))
      return false;
    c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
    return true;
  }
  ID3D11Buffer* Buf(UINT bytes, D3D11_USAGE u, UINT bind, UINT cpu, UINT misc = 0, UINT stride = 0) {
    D3D11_BUFFER_DESC bd{bytes, u, bind, cpu, misc, stride};
    std::vector<uint8_t> z(bytes, 0);
    D3D11_SUBRESOURCE_DATA sd{z.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    d->CreateBuffer(&bd, u == D3D11_USAGE_STAGING ? nullptr : &sd, &b);
    return b;
  }
  ID3D11Buffer* Srv(UINT bytes, UINT stride) {
    return Buf(bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride);
  }
  ID3D11ShaderResourceView* View(ID3D11Buffer* b) {
    ID3D11ShaderResourceView* v = nullptr;
    d->CreateShaderResourceView(b, nullptr, &v);
    return v;
  }
  void Release() {
    if (c1) c1->Release();
    if (c) c->ClearState(), c->Flush(), c->Release();
    if (d) d->Release();
    c1 = nullptr, c = nullptr, d = nullptr;
  }
};
template <class T>
inline void SafeRel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

inline void RunWarp() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 watch: no WARP device\n");
    return;
  }
  using namespace eswatch;
  ID3D11DeviceContext* c = W.c;
  // start from d3d11's normal entries (an upload through a toggled entry puts them back)
  ID3D11Buffer* norm = W.Buf(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0);
  const uint32_t z4[4] = {};
  c->UpdateSubresource(norm, 0, nullptr, z4, 0, 0);
  ResetCountersForTests();
  g_onWrite = &OnW, g_onGap = &OnG;
  g_recs.clear(), g_gaps = 0, g_gapWhy.clear();
  const bool in = eswatch::Install(c);
  Check(in && g_live.load() && Covered() && g_gaps == 1, "empty skip2 watch: installed over d3d11's own entries, covered (one 'installed' gap)");
  if (!in) {
    eswatch::Uninstall();
    g_onWrite = nullptr, g_onGap = nullptr;
    SafeRel(norm);
    W.Release();
    return;
  }
  // inputs
  ID3D11Buffer* tab = W.Srv(256, 4);
  ID3D11Buffer* tabSrc = W.Srv(256, 4);
  ID3D11Buffer* tabDyn = W.Buf(64, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE,
                               D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
  ID3D11Buffer* t7 = W.Srv(3 * 4096, 32);
  ID3D11Buffer* src7 = W.Srv(3 * 4096, 32);
  ID3D11Buffer* list = W.Srv(64, 4);
  ID3D11Buffer* cb10 = W.Buf(800, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE);
  ID3D11Buffer* cb11 = W.Buf(1008, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0);
  ID3D11Buffer* cbSrc = W.Buf(1008, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0);
  ID3D11Buffer* uavBuf = W.Buf(64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0,
                               D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
  ID3D11Buffer* other = W.Srv(64, 4);
  ID3D11UnorderedAccessView* app = nullptr;
  {
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.FirstElement = 0, ud.Buffer.NumElements = 16, ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
    W.d->CreateUnorderedAccessView(uavBuf, &ud, &app);
  }
  ID3D11ShaderResourceView* tabView = W.View(tab);
  Watch(0, tab, kTable), Watch(1, tabDyn, kTable), Watch(4, t7, kInst), Watch(5, list, kList), Watch(6, cb10, kCb10),
      Watch(7, cb11, kCb11);
  Check(!AnyWritable(), "empty skip2 watch: inputs without UAV / SO / RT binds: not writable");

  // ---- Map / Copy / Update / Discard: every entry point reports the buffer and the range --------------------------
  uint8_t data[1024];
  for (int i = 0; i < 1024; ++i) data[i] = static_cast<uint8_t>(i * 7 + 1);
  D3D11_BOX bx{8, 0, 0, 16, 1, 1};
  c->UpdateSubresource(list, 0, &bx, data, 0, 0);
  Check(Last(5, kUpdate, 8, 16) && g_recs.back().data && g_recs.back().first == data[0],
        "empty skip2 watch: UpdateSubresource (box): the list's bytes [8, 16) with their content");
  if (W.c1) {
    D3D11_BOX b1{0, 0, 0, 8, 1, 1};
    W.c1->UpdateSubresource1(list, 0, &b1, data, 0, 0, 0);
    Check(Last(5, kUpdate, 0, 8), "empty skip2 watch: UpdateSubresource1");
  } else QvSkip("empty skip2 watch: no ID3D11DeviceContext1 on WARP (UpdateSubresource1 / Copy1 / Discard*)\n");
  c->CopyResource(tab, tabSrc);
  Check(Last(0, kCopy, 0, 256), "empty skip2 watch: CopyResource into a table: the whole table, content unknown");
  D3D11_BOX b64{0, 0, 0, 64, 1, 1};
  c->CopySubresourceRegion(t7, 0, 4096, 0, 0, src7, 0, &b64);
  Check(Last(4, kCopy, 4096, 4160), "empty skip2 watch: CopySubresourceRegion into the instances: [4096, 4160)");
  if (W.c1) {
    D3D11_BOX b32{0, 0, 0, 32, 1, 1};
    W.c1->CopySubresourceRegion1(t7, 0, 8192, 0, 0, src7, 0, &b32, 0);
    Check(Last(4, kCopy, 8192, 8224), "empty skip2 watch: CopySubresourceRegion1");
  }
  if (app) {
    c->CopyStructureCount(t7, 12, app);
    Check(Last(4, kCopy, 12, 16), "empty skip2 watch: CopyStructureCount (a GPU counter into the instances): [12, 16)");
  }
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(c->Map(tabDyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) c->Unmap(tabDyn, 0);
  Check(Last(1, kMapWrite, 0, 64), "empty skip2 watch: Map(WRITE_DISCARD) of a table: the whole table written");
  if (SUCCEEDED(c->Map(cb10, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
    memcpy(m.pData, data, 800);
    c->Unmap(cb10, 0);
  }
  Check(Last(6, kMapped, 0, 800) && g_recs.back().data && g_recs.back().first == data[0],
        "empty skip2 watch: Map(WRITE_DISCARD) of b10: its content taken at Unmap");
  if (W.c1) {
    W.c1->DiscardResource(tab);
    Check(Last(0, kDiscard, 0, 256), "empty skip2 watch: DiscardResource");
    W.c1->DiscardView(tabView);
    Check(Last(0, kDiscard, 0, 256), "empty skip2 watch: DiscardView (the view's buffer)");
    W.c1->DiscardView1(tabView, nullptr, 0);
    Check(Last(0, kDiscard, 0, 256), "empty skip2 watch: DiscardView1");
  }
  const size_t nRec = g_recs.size();
  c->UpdateSubresource(other, 0, nullptr, data, 0, 0);
  c->CopyResource(other, list);
  Check(g_recs.size() == nRec, "empty skip2 watch: writes into buffers not watched: not reported");
  Check(Covered() && g_gaps == 1, "empty skip2 watch: still covered, no gap after the writes");

  // ---- d3d11's table toggle: repaired inside the toggle point, or a gap; never silent -----------------------------
  {
    const uint64_t rep0 = c_repairs.load();
    c->Flush();
    ID3D11DeviceContext* dc = nullptr;
    W.d->CreateDeferredContext(0, &dc);
    ID3D11CommandList* cl = nullptr;
    if (dc && SUCCEEDED(dc->FinishCommandList(FALSE, &cl)) && cl) {
      const defrec::OwnedWritesEcl owned;  // a recorder's list (writes only tagged buffers)
      c->ExecuteCommandList(cl, TRUE), cl->Release();
    }
    printf("  empty skip2 watch: Flush + own ExecuteCommandList: repairs %llu\n", (unsigned long long)(c_repairs.load() - rep0));
    Check(Covered() && g_gaps == 1 && c_repairs.load() > rep0,
          "empty skip2 watch: a real d3d11 toggle inside Flush / a recorder's ExecuteCommandList: put back at once, no gap");
    c->UpdateSubresource(list, 0, &bx, data, 0, 0);
    Check(Last(5, kUpdate, 8, 16), "empty skip2 watch: after the repair the next write is seen");
    // A known start for the list's gap: d3d11 may flush inside a call the watch does not wrap (timing: e.g. an upload
    // into a buffer WARP still reads), and the watch rightly counts that as a gap at its next toggle point. Before
    // 2026-12-08 such a gap landed in the list's ExecuteCommandList below and broke both absolute counts (1 run in 4,
    // epoch 10 instead of 9 at the live-table test). A check here takes it (repaired) and names it.
    if (!eswatch::Check(c)) printf("  empty skip2 watch: an entry was lost before DCS's list (%s): counted there\n",
                                   eswatch::WhyUncovered().c_str());
    const int g0 = g_gaps;
    const size_t w0 = g_gapWhy.size();
    const uint64_t ep = Epoch();
    g_eclAllForeign = true;
    if (dc && SUCCEEDED(dc->FinishCommandList(FALSE, &cl)) && cl) c->ExecuteCommandList(cl, TRUE), cl->Release();
    g_eclAllForeign = false;
    const bool dcsGap = g_gaps == g0 + 1 && GapsSince(w0, "a command list of DCS's ran") == 1;
    if (!dcsGap) PrintGapsSince(w0);
    Check(dcsGap && Epoch() > ep && Covered(), "empty skip2 watch: a command list of DCS's: a gap (new epoch), covered again");
    SafeRel(dc);
    // an entry lost outside any toggle point (simulated: d3d11's own entry written back into the slot)
    const int g1 = g_gaps;
    const size_t w1 = g_gapWhy.size();
    d3ds::WriteTablePointer(&eswatch::g_vt[eswatch::g_slot[wCopyRegion]], eswatch::g_orig[wCopyRegion]);
    c->CopySubresourceRegion(t7, 0, 0, 0, 0, src7, 0, &b64);
    const bool unseen = g_recs.back().kind != kCopy || g_recs.back().x0 != 0 || g_recs.back().idx != 4;
    const bool chk = eswatch::Check(c);
    const bool lostGap = g_gaps == g1 + 1 && GapsSince(w1, "an entry was lost between two checks") == 1;
    if (!lostGap) PrintGapsSince(w1);
    Check(unseen && !chk && lostGap && Covered(),
          "empty skip2 watch: an entry lost between two checks: the check says so (a gap, no arm), the entry put back");
  }

  // ---- writable inputs are refused (UAV writes come through draws / dispatches) --------------------------------------
  Watch(2, uavBuf, kTable);
  Check(AnyWritable(), "empty skip2 watch: an input with a UAV bind: writable");
  {
    using namespace eskiplive;
    ResetForTests();
    g_on = true, g_v2 = true, g_gate.SetOn(true), g_pass = 1, g_v2Ctx = c;
    eskiplive::FrameStepV2(c, true);  // read-back slot
    const Cam cam = TestCam();
    std::vector<uint8_t> b10, b11;
    eskiplivetest::CamBytes(cam, b10, b11);
    std::vector<Obj> obj;
    std::vector<Lod> lod;
    g_dataGen = 7;
    g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
    const uint32_t l5[1] = {5};
    auto one = [](uint32_t) { return uint64_t(1); };
    Check(ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kWritable && !g_chainList,
          "empty skip2 arm: a GPU-writable input: not armed");
    Watch(2, nullptr, kTable);
    Check(ArmChainV2(l5, 1, eskip::kStale, b10, b11, nullptr, one) == eskip::kStale,
          "empty skip2 arm: list / b10 / b11 not whole and current: not armed");
    d3ds::WriteTablePointer(&eswatch::g_vt[eswatch::g_slot[eswatch::wMap]], eswatch::g_orig[eswatch::wMap]);
    Check(ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kCover,
          "empty skip2 arm: the watch lost an entry since the last check: not armed");
    Check(ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kArmed && g_chainList,
          "empty skip2 arm: covered again, inputs current, proof's generation: armed");
    ResetForTests();
  }

  // ---- the glue: shadows (b10 / b11 freshness), mirrors, instance blocks ----------------------------------------------
  g_onWrite = &eolive::V2OnWrite, g_onGap = &eolive::V2OnGap;
  {
    using namespace eolive;
    ID3D11Buffer* t8 = W.Srv(4 * 20, 20);
    ID3D11ShaderResourceView* sr[10] = {};
    sr[3] = W.View(tab), sr[4] = W.View(tabSrc), sr[7] = W.View(t7), sr[8] = W.View(t8);
    ID3D11Buffer* cbs[2] = {cb10, cb11};
    eswatch::UnwatchAll();  // every input watched anew below
    BcP keepBc = g_bc;
    MirP keepSub = fastp::g_subMir;  // another test's sub-object mirror (its device may be gone): not watched here
    fastp::g_subMir = nullptr;
    g_bc = std::make_shared<BlockCache>();
    g_bc->buf = t7, t7->AddRef(), g_bc->bytes = 3 * 4096, g_bc->seq = std::make_shared<eskip2::BlockSeq>(3 * 4096);
    MirP mt = std::make_shared<Mir>();
    mt->buf = tab, tab->AddRef(), mt->ready = true, mt->vseq = mt->wseq.load();
    g_mirs.push_back(mt);
    BcP bc;
    const uint64_t g0 = eskiplive::g_dataGen.load();
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kStale && bc == g_bc && eskiplive::g_dataGen.load() > g0 && !mt->Fresh(),
          "empty skip2 glue: inputs watched anew: nothing known yet (shadows reset, mirror stale, generation bumped)");
    mt->vseq = mt->wseq.load();  // as if a copy issued after the watch began had been read
    c->UpdateSubresource(list, 0, nullptr, data, 0, 0);
    if (SUCCEEDED(c->Map(cb10, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, data, 800), c->Unmap(cb10, 0);
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kStale, "empty skip2 b11: b11 never written since the watch began: not current");
    c->UpdateSubresource(cb11, 0, nullptr, data + 16, 0, 0);
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kArmed && !memcmp(fastp::g_v2Cb11.bytes.data(), data + 16, 1008) &&
              !memcmp(fastp::g_v2Cb10.bytes.data(), data, 800) && !memcmp(fastp::g_v2List.bytes.data(), data, 64),
          "empty skip2 b10 / b11: every write seen: the shadows are DCS's bytes, current");
    c->CopyResource(cb11, cbSrc);
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kStale, "empty skip2 b11: a GPU copy into b11: not current until rewritten");
    c->UpdateSubresource(cb11, 0, nullptr, data + 16, 0, 0);
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kArmed, "empty skip2 b11: rewritten whole: current again");
    eswatch::Gap("test");
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kStale && !mt->Fresh() && !g_bc->seq->Fresh(0, g_bc->seq->Now() - 1),
          "empty skip2 b10 / b11: a watch gap: shadows, mirrors and instance blocks all unknown");
    c->UpdateSubresource(list, 0, nullptr, data, 0, 0), c->UpdateSubresource(cb11, 0, nullptr, data + 16, 0, 0);
    if (SUCCEEDED(c->Map(cb10, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, data, 800), c->Unmap(cb10, 0);
    Check(V2Inputs(sr, list, cbs, 16, bc) == eskip::kArmed, "empty skip2 b10 / b11: all rewritten after the gap: current");
    // W1's predicated water block (w1_water.h BeginUnpred: SetPredication around DCS's uploads): the GPU may drop an
    // UpdateSubresource made under a predicate, so the shadow must not take its bytes
    {
      ID3D11Predicate* pr = nullptr;
      D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
      W.d->CreatePredicate(&qd, &pr);
      if (pr) {
        c->Begin(pr), c->End(pr);
        const uint64_t pc0 = c_predicated.load();
        uint8_t other[1008];
        for (int i = 0; i < 1008; ++i) other[i] = static_cast<uint8_t>(i * 13 + 5);
        c->SetPredication(pr, FALSE);
        c->UpdateSubresource(cb11, 0, nullptr, other, 0, 0);
        c->SetPredication(nullptr, FALSE);
        Check(c_predicated.load() == pc0 + 1 && V2Inputs(sr, list, cbs, 16, bc) == eskip::kStale,
              "empty skip2 b11: an UpdateSubresource under a predicate (W1's water block): its bytes not taken, b11 unknown");
        // then W1's unpredicated replay or DCS's next uploads, at the glue's check. On WARP d3d11 also switches its
        // table inside calls the watch does not wrap here (the query's End, an upload): such a gap makes every shadow
        // unknown again, and the next round of uploads settles them (at most a few rounds).
        int again = eskip::kStale;
        for (int round = 0; round < 4 && again != eskip::kArmed; ++round) {
          eswatch::Check(c);
          c->UpdateSubresource(list, 0, nullptr, data, 0, 0);
          if (SUCCEEDED(c->Map(cb10, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, data, 800), c->Unmap(cb10, 0);
          c->UpdateSubresource(cb11, 0, nullptr, data + 16, 0, 0);
          again = V2Inputs(sr, list, cbs, 16, bc);
        }
        Check(again == eskip::kArmed && !memcmp(fastp::g_v2Cb11.bytes.data(), data + 16, 1008),
              "empty skip2 b11: written again without a predicate: known, current");
        pr->Release();
      } else QvSkip("empty skip2 b11: no occlusion predicate on WARP\n");
    }
    // a table write: its mirror is stale, the generation moves (every proof made before is void)
    mt->vseq = mt->wseq.load();
    const uint64_t g1 = eskiplive::g_dataGen.load();
    c->UpdateSubresource(tab, 0, nullptr, data, 0, 0);
    Check(!mt->Fresh() && eskiplive::g_dataGen.load() > g1, "empty skip2 tables: a write into a mirrored table: mirror stale, generation bumped");
    // the instance buffer: per block
    const uint32_t at = g_bc->seq->Now();
    D3D11_BOX bb{4096 + 32, 0, 0, 4096 + 64, 1, 1};
    c->UpdateSubresource(t7, 0, &bb, data, 0, 0);
    Check(g_bc->seq->Fresh(0, at) && !g_bc->seq->Fresh(1, at) && g_bc->seq->Fresh(2, at),
          "empty skip2 instances: UpdateSubresource into block 1: block 1 stale, the others fresh");
    const uint32_t at2 = g_bc->seq->Now();
    c->CopySubresourceRegion(t7, 0, 2 * 4096, 0, 0, src7, 0, &b64);
    Check(g_bc->seq->Fresh(1, at2) && !g_bc->seq->Fresh(2, at2), "empty skip2 instances: a GPU copy into block 2: block 2 stale");
    const uint32_t at3 = g_bc->seq->Now();
    if (app) c->CopyStructureCount(t7, 12, app);
    Check(!app || !g_bc->seq->Fresh(0, at3), "empty skip2 instances: a GPU counter copied into block 0: block 0 stale");
    sr[7]->Release(), sr[7] = W.View(src7);
    V2Inputs(sr, list, cbs, 16, bc);  // another instance buffer for one chain
    const uint32_t at4 = g_bc->seq->Now();
    sr[7]->Release(), sr[7] = W.View(t7);
    V2Inputs(sr, list, cbs, 16, bc);  // back: its writes meanwhile were not seen
    Check(!g_bc->seq->Fresh(1, at4), "empty skip2 instances: watched again after another buffer: every block stale");
    // clean up the glue's state
    UnwatchAll();
    for (auto it = g_mirs.begin(); it != g_mirs.end();)
      if (*it == mt) it = g_mirs.erase(it);
      else ++it;
    Rel(mt->buf), mt->buf = nullptr;
    Rel(g_bc->buf), g_bc->buf = nullptr;
    g_bc = keepBc;
    fastp::g_subMir = keepSub;
    fastp::g_v2List = eskip2::Shadow{}, fastp::g_v2Cb10 = eskip2::Shadow{}, fastp::g_v2Cb11 = eskip2::Shadow{};
    for (auto*& v : sr) SafeRel(v);
    SafeRel(t8);
  }
  g_onWrite = &OnW, g_onGap = &OnG;

  // ---- the read-back: every skipped record copied after vt[8] returns and judged frames later -------------------------
  {
    using namespace eskiplive;
    const Image img = MakeImage();
    const uint8_t* B = img.base();
    const void* retVf8 = B + 0x1016;
    const void* retVf6 = B + 0x1116;
    ID3D11Buffer* args = W.Buf(1024, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    auto setRec = [&](int i, uint32_t count, uint32_t bucket) {
      const uint32_t r[8] = {36, count, 0, 0, 0, 0, 0, bucket};
      D3D11_BOX b{static_cast<UINT>(i * 32), 0, 0, static_cast<UINT>(i * 32 + 32), 1, 1};
      c->UpdateSubresource(args, 0, &b, r, 0, 0);
    };
    FakeIm2 fim(1, 0x5678);
    void* im = fim.im();
    const Cam cam = TestCam();
    std::vector<uint8_t> b10, b11;
    eskiplivetest::CamBytes(cam, b10, b11);
    std::vector<Obj> obj;
    std::vector<Lod> lod;
    const uint32_t l5[1] = {5};
    auto one = [](uint32_t) { return uint64_t(1); };
    auto pump = [&](std::atomic<uint64_t>& ctr, uint64_t want) {
      for (int i = 0; i < 200 && ctr.load() < want; ++i) {
        gpttest::WaitGpuIdle(W.d, c);
        FrameStepV2(c, true);
      }
      return ctr.load() >= want;
    };
    // a fresh session: learn (0,0) -> 20, (0,1) -> 20, (0,2) -> 10 from read-backs of the records themselves
    auto session = [&]() {
      ResetForTests();
      g_on = true, g_v2 = true, g_gate.SetOn(true), g_pass = 1, g_v2Ctx = c, g_rtThread = GetCurrentThreadId();
      g_caller.Set(B, B + 0x1000, B + 0x1100);
      g_argsOf.addRef = [](void* b) { static_cast<IUnknown*>(b)->AddRef(); };
      g_argsOf.release = [](void* b) {
        g_loc.ForgetBuf(b);
        static_cast<IUnknown*>(b)->Release();
      };
      setRec(0, 0, 20), setRec(1, 5, 20), setRec(2, 0, 10);
      FrameStepV2(c, true);
      for (int s = 0; s < 3; ++s) {
        Answer2(true, im, 0, s, retVf8);  // not armed: DCS's 'yes', noted
        OnDrawV2(c, args, static_cast<UINT>(s * 32), 1);
      }
      FrameStepV2(c, true);  // this frame's copies go out
      const bool ok = pump(c2_learnt, 3);
      uint32_t b0 = 0, b1 = 0, b2 = 0;
      return ok && g_loc.Bucket(args, 0, b0) && b0 == 20 && g_loc.Bucket(args, 32, b1) && b1 == 20 &&
             g_loc.Bucket(args, 64, b2) && b2 == 10 && c2_seeds.load() == 3 && g_argsOf.BufOf(im, 0x5678) == args;
    };
    auto arm = [&]() {
      g_dataGen = 7;
      g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
      return ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kArmed;
    };
    Check(session(), "empty skip2 read-back: each location's bucket learnt from a read-back of its own record (WARP)");
    {  // an unrelated draw after a 'yes' (offset not 4 x entry): never learnt
      FakeIm2 im2(1, 0x9);
      Answer2(true, im2.im(), 0, 1, retVf8);
      OnDrawV2(c, args, 96, 1);
      Check(!g_argsOf.BufOf(im2.im(), 0x9) && c2_offMismatch.load() == 1, "empty skip2 read-back: a draw at another offset: not the sub's buffer");
    }
    Check(arm(), "empty skip2 read-back: chain armed (WARP)");
    BeforeItem();
    const bool no = !Answer2(true, im, 0, 0, retVf8);
    const bool vf6Yes = Answer2(true, im, 0, 0, retVf6);
    AfterItem();
    Check(no && vf6Yes, "empty skip2 read-back: vt[8] skips the empty record; vt[6] asking the same sub: 'yes'");
    Check(pump(c2_judged, 1) && !g_gate.Latched() && g_gate.Verified() >= 1,
          "empty skip2 read-back: the skipped record read back: count 0, its bucket: verified, stays on");
    const uint32_t mg = cascache::g_missionGen.load();
    // a wrong bucket: the record's word 7 changed since its location was learnt
    setRec(0, 0, 21);
    BeforeItem();
    Answer2(true, im, 0, 0, retVf8);
    AfterItem();
    Check(pump(c2_judged, 2) && g_gate.Latched() && strstr(g_gate.LatchWhy(), "another bucket") && g_latchInfo.word7 == 21,
          "empty skip2 read-back: the skipped record holds another bucket: latched off at once");
    Check(cascache::g_missionGen.load() > mg, "empty skip2 R33: a latch makes the cascade cache redraw its slices");
    Check(Answer2(true, im, 0, 0, retVf8) && ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kLatched,
          "empty skip2 read-back: latched: DCS's answers, never armed again");
    // a skipped draw that had instances
    Check(session() && arm(), "empty skip2 read-back: new session, armed");
    setRec(0, 3, 20);  // (0,0) now has 3 instances; the proof says bucket 20 is empty: the read-back must catch it
    BeforeItem();
    Answer2(true, im, 0, 0, retVf8);
    AfterItem();
    Check(pump(c2_judged, 1) && g_gate.Latched() && strstr(g_gate.LatchWhy(), "had instances") && g_latchInfo.count == 3,
          "empty skip2 read-back: a skipped draw with instances: latched off at once");
    // a skip outside any vt[8] wrapper is copied at once
    Check(session() && arm(), "empty skip2 read-back: new session, armed");
    setRec(0, 0, 20);
    Check(!Answer2(true, im, 0, 0, retVf8) && c2_notInItem.load() == 1 && g_itemWant.empty(),
          "empty skip2 read-back: a skip outside a vt[8] wrapper: copied at once");
    Check(pump(c2_judged, 1) && !g_gate.Latched(), "empty skip2 read-back: ... and verified");
    // a skip whose read-back copy is issued under a predicate (W1's water block): D3D11 drops a predicated
    // CopySubresourceRegion, and the reused staging slot would keep an older frame's "count 0" (a false verify). Here
    // the record has 3 instances: only a copy that really ran can latch.
    {
      Check(session() && arm(), "empty skip2 read-back: new session, armed");
      setRec(0, 3, 20);
      ID3D11Predicate* pr = nullptr;
      D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
      W.d->CreatePredicate(&qd, &pr);
      if (pr) {
        c->Begin(pr), c->End(pr);      // nothing drawn: the predicate's data is FALSE
        c->SetPredication(pr, FALSE);  // calls are dropped while the data is FALSE
        BeforeItem();
        Answer2(true, im, 0, 0, retVf8);
        AfterItem();
        ID3D11Predicate* now = nullptr;
        BOOL nv = TRUE;
        c->GetPredication(&now, &nv);
        const bool restored = now == pr && nv == FALSE;
        if (now) now->Release();
        c->SetPredication(nullptr, FALSE);
        Check(restored && c2_rbUnpredicated.load() == 1,
              "empty skip2 read-back: under a predicate the copy runs unpredicated, the predicate put back exactly");
        Check(pump(c2_judged, 1) && g_gate.Latched() && strstr(g_gate.LatchWhy(), "had instances") && g_latchInfo.count == 3,
              "empty skip2 read-back: ... the skipped record's real count read back (3 instances): latched");
        pr->Release();
      } else QvSkip("empty skip2 read-back: no occlusion predicate on WARP\n");
    }
    ResetForTests();
    g_caller.Clear();
    g_argsOf.addRef = nullptr, g_argsOf.release = nullptr;
    for (RbSlot& s : g_rb) SafeRel(s.st);
    g_v2Ctx = nullptr;
    SafeRel(args);
  }

  eswatch::Uninstall();
  Check(!g_live.load() && !Covered(), "empty skip2 watch: uninstalled (d3d11's entries back)");
  g_onWrite = nullptr, g_onGap = nullptr;
  for (ID3D11Buffer** b : {&tab, &tabSrc, &tabDyn, &t7, &src7, &list, &cb10, &cb11, &cbSrc, &uavBuf, &other, &norm}) SafeRel(*b);
  SafeRel(app), SafeRel(tabView);
  W.Release();
}

// ---- WARP: the live table of 2026-12-08 (first EmptySkip2 flight: covered=0, refused = 2 x gaps, skipped=0) ---------
// The split filter hooks ExecuteCommandList and SwapDeviceContextState on DCS's context before the watch installs, and
// d3d11 rewrites the toggled entries between checks (a toggle inside a call the watch does not wrap) and at the toggle
// points. The watch must be covered under the split filter's hooks, repair a toggle at a toggle point without a gap,
// call a toggle or a write-back between two checks a gap (then be covered again), and still see DCS's own command
// lists through the split filter's hook as a gap.
// A caller outside this image ("DCS"): calls ctx->vtable[slot](ctx, rdx, r8) from a VirtualAlloc'd stub.
struct ForeignCaller {
  uint8_t* p = nullptr;
  bool Make(int slot) {
    p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!p) return false;
    const int32_t disp = slot * 8;
    uint8_t code[] = {0x48, 0x83, 0xec, 0x28,              // sub rsp, 28h
                      0x48, 0x8b, 0x01,                    // mov rax, [rcx]
                      0xff, 0x90, 0, 0, 0, 0,              // call [rax + disp32]
                      0x48, 0x83, 0xc4, 0x28,              // add rsp, 28h
                      0xc3};                               // ret
    memcpy(code + 9, &disp, 4);
    memcpy(p, code, sizeof code);
    DWORD old;
    VirtualProtect(p, 4096, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 4096);
    return true;
  }
  void Ecl(ID3D11DeviceContext* c, ID3D11CommandList* l, BOOL restore) {
    reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL)>(p)(c, l, restore);
  }
  ~ForeignCaller() {
    if (p) VirtualFree(p, 0, MEM_RELEASE);
  }
};
// A hook of this image the watch does not know (an unregistered co-tenant): forwards to d3d11's Swap entry.
void* volatile g_unknownSwapOrig = nullptr;
void STDMETHODCALLTYPE UnknownSwapHook(ID3D11DeviceContext1* c, ID3DDeviceContextState* s, ID3DDeviceContextState** p) {
  reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3DDeviceContextState*, ID3DDeviceContextState**)>(
      g_unknownSwapOrig)(c, s, p);
}

inline void RunLiveTable() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 live table: no WARP device\n");
    return;
  }
  using namespace eswatch;
  ID3D11DeviceContext* c = W.c;
  ID3D11Buffer* norm = W.Buf(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0);
  const uint32_t z4[4] = {};
  c->UpdateSubresource(norm, 0, nullptr, z4, 0, 0);  // d3d11's normal entries
  // the split filter's hooks as live: on DCS's context before the watch (its own state left alone: not "DCS's" here)
  sfilt::Ctx* const saveSf = sfilt::g_ctx.load();
  sfilt::g_ctx = nullptr;
  auto* const saveAfter = sfilt::g_afterEcl.load();
  auto* const saveProbe = sfilt::g_afterEclProbe.load();
  sfilt::g_afterEcl = nullptr, sfilt::g_afterEclProbe = nullptr;
  void** const vt = *reinterpret_cast<void***>(c);
  const int sE = DcsQv_ContextSlot("ExecuteCommandList"), sS = DcsQv_ContextSlot("SwapDeviceContextState");
  constexpr int hE = sfilt::kHExecuteCommandList, hS = sfilt::kHSwap;
  void* const saveOrigE = sfilt::g_orig[hE];
  void* const saveOrigS = sfilt::g_orig[hS];
  void* const d3dE = vt[sE];
  void* const d3dS = vt[sS];
  sfilt::g_orig[hE] = d3dE, sfilt::g_orig[hS] = d3dS;
  d3ds::WriteTablePointer(&vt[sE], sfilt::kHooks[hE]);
  d3ds::WriteTablePointer(&vt[sS], sfilt::kHooks[hS]);

  ResetCountersForTests();
  g_onWrite = &OnW, g_onGap = &OnG;
  g_recs.clear(), g_gaps = 0;
  Install(c);
  printf("  %s\n", Line().c_str());
  Check(g_live.load() && Covered() && c_refused.load() == 0 && vt[sE] == sfilt::kHooks[hE] &&
            sfilt::g_orig[hE] == g_thunk[wEcl] && sfilt::g_orig[hS] == g_thunk[wSwap],
        "empty skip2 live table: the split filter's ExecuteCommandList / SwapDeviceContextState hooks there first: "
        "the watch goes in under them, covered, nothing refused");
  const bool c1 = eswatch::Check(c), c2 = eswatch::Check(c);
  Check(c1 && c2 && g_gaps == 1, "empty skip2 live table: two checks in a row: covered since the last check (no gap)");

  // an empty command list of a deferred context (WARP toggles d3d11's table on Flush in one state, on
  // ExecuteCommandList in another: empty_oracle_test.h), and a buffer list watched as the chain's t9
  ID3D11DeviceContext* dc = nullptr;
  W.d->CreateDeferredContext(0, &dc);
  auto emptyList = [&]() {
    ID3D11CommandList* l = nullptr;
    return dc && SUCCEEDED(dc->FinishCommandList(FALSE, &l)) ? l : nullptr;
  };
  ID3D11Buffer* t9 = W.Srv(64, 4);
  Watch(5, t9, kList);

  // d3d11 toggles inside a toggle point we wrap (Flush, a recorder's ExecuteCommandList): repaired there, not a gap
  {
    const uint64_t rep0 = c_repairs.load();
    c->UpdateSubresource(norm, 0, nullptr, z4, 0, 0);  // some work to submit
    c->Flush();
    if (ID3D11CommandList* l = emptyList()) {
      const defrec::OwnedWritesEcl owned;
      c->ExecuteCommandList(l, TRUE), l->Release();
    }
    const bool ok = eswatch::Check(c);
    Check(ok && g_gaps == 1 && c_repairs.load() > rep0,
          "empty skip2 live table: d3d11 toggles inside Flush / a recorder's list (split filter's hooks in place): "
          "repaired, the check covered");
  }
  // d3d11 toggles inside a call the watch does not wrap (here: d3d11's own Flush / ExecuteCommandList entries, called
  // past our hooks)
  {
    c->UpdateSubresource(norm, 0, nullptr, z4, 0, 0);
    reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*)>(g_orig[wFlush])(c);
    if (Covered())
      if (ID3D11CommandList* l = emptyList())
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL)>(g_orig[wEcl])(c, l, TRUE),
            l->Release();
    const bool lostNow = !Covered();
    const std::string why = WhyUncovered();
    const bool chk = eswatch::Check(c);
    printf("  toggled between checks: lost=%d, reason \"%s\"\n", lostNow ? 1 : 0, why.c_str());
    Check(lostNow && !chk && g_gaps == 2 && c_lost[kLostToggled].load() == 1 && strstr(why.c_str(), "after-flush"),
          "empty skip2 live table: a toggle inside a call the watch does not wrap: the check says gap, reason 'after-flush'");
    Check(eswatch::Check(c) && g_gaps == 2, "empty skip2 live table: ... repaired at that check, the next check covered");
  }
  // d3d11's normal entry written back between two checks (the first call through a toggled entry)
  {
    d3ds::WriteTablePointer(&g_vt[g_slot[wCopy]], g_orig[wCopy]);
    const bool chk = eswatch::Check(c);
    Check(!chk && g_gaps == 3 && c_lost[kLostNormal].load() == 1 && eswatch::Check(c),
          "empty skip2 live table: d3d11's normal entry back between two checks: a gap, then covered");
  }
  // a toggle point that runs while an entry is lost: a gap there (never a repair counted as safe)
  {
    d3ds::WriteTablePointer(&g_vt[g_slot[wUpdate]], g_orig[wUpdate]);
    c->Flush();
    Check(g_gaps == 4 && !strcmp(g_lastGap, "a toggle point ran while an entry was lost") && Covered() &&
              eswatch::Check(c),
          "empty skip2 live table: a toggle point with an entry already lost: a gap, covered after it");
  }
  // the split filter re-hooks over us (its re-hook takes the slot's entry, our thunk, as its original)
  {
    d3ds::WriteTablePointer(&vt[sE], sfilt::g_orig[hE]);  // its withdraw: our thunk at the head
    const bool a = eswatch::Check(c);
    sfilt::g_orig[hE] = vt[sE];
    d3ds::WriteTablePointer(&vt[sE], sfilt::kHooks[hE]);
    const bool b = eswatch::Check(c);
    Check(a && b && g_gaps == 4, "empty skip2 live table: the split filter withdraws and re-hooks over the thunk: covered throughout");
  }
  // command lists through the split filter's hook. DCS's (a caller outside this image): a gap. This payload's outside
  // a recorder's scope: a gap (it may hold DCS's commands or other writes). A recorder's (tagged writes only): no gap,
  // unless a watched buffer carries the tag.
  {
    ForeignCaller dcs;
    const uint64_t f0 = c_foreignEcl.load(), o0 = c_ownedEcl.load();
    ID3D11CommandList* cl = dcs.Make(sE) ? emptyList() : nullptr;
    if (cl) dcs.Ecl(c, cl, TRUE), cl->Release();
    Check(c_foreignEcl.load() == f0 + 1 && g_gaps == 5 && sfilt::t_eclCaller == nullptr,
          "empty skip2 live table: DCS's command list through the split filter's hook: seen as DCS's, a gap");
    Check(eswatch::Check(c), "empty skip2 live table: ... covered after it");
    // a list of this payload that writes the watched t9 (as a replayed DCS upload would), executed outside any scope
    uint8_t bytes[64];
    for (int i = 0; i < 64; ++i) bytes[i] = static_cast<uint8_t>(i * 3 + 1);
    if (dc) dc->UpdateSubresource(t9, 0, nullptr, bytes, 0, 0);
    if ((cl = emptyList())) c->ExecuteCommandList(cl, TRUE), cl->Release();
    Check(c_foreignEcl.load() == f0 + 1 && g_gaps == 6 &&
              strstr(g_lastGap, "outside a recorder's scope"),
          "empty skip2 live table: this payload's command list outside a recorder's scope (it writes t9): a gap");
    Check(eswatch::Check(c), "empty skip2 live table: ... covered after it");
    // a recorder's list: it writes only a tagged ring buffer; nothing watched is tagged
    ID3D11Buffer* ring = W.Buf(256, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE);
    defrec::TagListOwned(ring);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (dc && ring && SUCCEEDED(dc->Map(ring, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) memcpy(m.pData, bytes, 64), dc->Unmap(ring, 0);
    if ((cl = emptyList())) {
      const defrec::OwnedWritesEcl owned;
      c->ExecuteCommandList(cl, TRUE), cl->Release();
    }
    Check(g_gaps == 6 && c_ownedEcl.load() == o0 + 1 && eswatch::Check(c) && defrec::t_ownedWritesEcl == 0,
          "empty skip2 live table: a recorder's command list (tagged ring writes only): not a gap, covered");
    // the same, with a watched buffer that carries the tag (a recorder's buffer bound as a chain input)
    Watch(6, ring, kCb10);
    if ((cl = emptyList())) {
      const defrec::OwnedWritesEcl owned;
      c->ExecuteCommandList(cl, TRUE), cl->Release();
    }
    Check(g_gaps == 7 && strstr(g_lastGap, "a watched buffer is one it writes"),
          "empty skip2 live table: a recorder's command list while a watched buffer is tagged: a gap");
    Watch(6, nullptr, kCb10);
    SafeRel(ring);
  }
  // a hook of this payload the watch does not know, over its Swap chain: not covered, refused, named in the log
  {
    const uint64_t r0 = c_refused.load();
    g_unknownSwapOrig = vt[sS];
    d3ds::WriteTablePointer(&vt[sS], reinterpret_cast<void*>(&UnknownSwapHook));
    const bool chk = eswatch::Check(c);
    const std::string why = WhyUncovered();
    printf("  unknown hook: reason \"%s\"\n", why.c_str());
    Check(!chk && !Covered() && c_refused.load() > r0 && c_lost[kLostOurs].load() == 1 &&
              strstr(why.c_str(), "now SwapDeviceContextState") && strstr(why.c_str(), "cannot sit under"),
          "empty skip2 live table: an unknown hook of ours over the Swap chain: refused, not covered, the reason names it");
    const int gapsThen = g_gaps;
    d3ds::WriteTablePointer(&vt[sS], g_unknownSwapOrig);  // it leaves, putting back what it found (the split filter's)
    Check(eswatch::Check(c) && g_gaps == gapsThen && Covered(),
          "empty skip2 live table: ... gone again: covered at the next check (its time was one gap)");
  }
  printf("  %s\n", Line().c_str());

  Uninstall();
  Check(vt[sE] == sfilt::kHooks[hE] && sfilt::g_orig[hE] == d3dE && vt[sS] == sfilt::kHooks[hS] && sfilt::g_orig[hS] == d3dS,
        "empty skip2 live table: uninstalled under the split filter: its hooks stay, forwarding to d3d11 again");
  // the back-off (block 2: never covered, a repair at every check for nothing): an entry that stays refused takes the
  // watch out after g_giveUpSec, for the session
  {
    ResetCountersForTests();
    const bool in = Install(c) && eswatch::Check(c);
    g_unknownSwapOrig = vt[sS];
    d3ds::WriteTablePointer(&vt[sS], reinterpret_cast<void*>(&UnknownSwapHook));
    const bool first = eswatch::Check(c);  // refused, but covered a moment ago: still installed
    const bool stillLive = g_live.load() && !g_gaveUp.load();
    g_giveUpSec = 0.0;
    const bool second = eswatch::Check(c);  // no covered check for longer than g_giveUpSec: out
    printf("  back-off: %s\n", Line().c_str());
    Check(in && !first && stillLive && !second && g_gaveUp.load() && !g_live.load() &&
              strstr(g_gaveUpWhy, "SwapDeviceContextState"),
          "empty skip2 back-off: a slot refused for longer than g_giveUpSec: the watch takes itself out, reason kept");
    Check(!Install(c) && !g_live.load() && !eswatch::Check(c) && vt[sE] == sfilt::kHooks[hE] && sfilt::g_orig[hE] == d3dE &&
              vt[g_slot[wMap]] == g_orig[wMap],
          "empty skip2 back-off: never installed again this session; d3d11's entries back (the split filter's forward too)");
    d3ds::WriteTablePointer(&vt[sS], g_unknownSwapOrig);
    // the Swap thunk under the unknown hook could not be reached: it stays, forwarding only (never observing)
    Check(sfilt::g_orig[hS] == d3dS || (sfilt::g_orig[hS] == g_thunk[wSwap] && g_orig[wSwap] == d3dS),
          "empty skip2 back-off: an unreachable thunk is left forwarding to d3d11");
    sfilt::g_orig[hS] = d3dS;
  }
  d3ds::WriteTablePointer(&vt[sE], d3dE), d3ds::WriteTablePointer(&vt[sS], d3dS);
  sfilt::g_orig[hE] = saveOrigE, sfilt::g_orig[hS] = saveOrigS;
  sfilt::g_afterEcl = saveAfter, sfilt::g_afterEclProbe = saveProbe;
  sfilt::g_ctx = saveSf;
  ResetCountersForTests();
  g_onWrite = nullptr, g_onGap = nullptr;
  SafeRel(norm), SafeRel(t9), SafeRel(dc);
  W.Release();
}

// ---- WARP: the payload's other hooks on the watch's slots (audit 2026-12-08 I1) -------------------------------------
// W1's predicated water block (w1_water.h BeginUnpred, every frame with [Water] SkipHiddenWater on) puts its
// UpdateSubresource hook over the watch's thunk. Unregistered, every check in the block was a gap (V2OnGap ->
// BumpData) and every arm was refused. GPU pass timing's copy / update hooks and the D3D meter's ExecuteCommandList /
// SwapDeviceContextState hooks (one forward variable per context table) sit there the same way.
inline void RunCotenants() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 co-tenants: no WARP device\n");
    return;
  }
  using namespace eswatch;
  ID3D11DeviceContext* c = W.c;
  ID3D11Buffer* norm = W.Buf(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0);
  const uint32_t z4[4] = {};
  c->UpdateSubresource(norm, 0, nullptr, z4, 0, 0);
  void** const vt = *reinterpret_cast<void***>(c);
  ResetCountersForTests();
  UnwatchAll();
  g_onWrite = &eolive::V2OnWrite, g_onGap = &eolive::V2OnGap;
  ID3D11Predicate* pr = nullptr;
  D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
  W.d->CreatePredicate(&qd, &pr);
  if (pr) c->Begin(pr), c->End(pr);
  w1::Ctx* const saveW1 = w1::g_ctx;
  w1::g_ctx = c;
  bool (*const standsSave)() = ptiming::g_classStands;
  ptiming::g_classStands = [] { return true; };  // W1 opens a block only with DCS's buffer classes hooked (empty_item_skip_test.h Slots)
  {
    using namespace eskiplive;
    ResetForTests();
    g_on = true, g_v2 = true, g_gate.SetOn(true), g_pass = 1, g_v2Ctx = c;
    eskiplive::FrameStepV2(c, true);  // installs the watch, the read-back slot
    const Cam cam = TestCam();
    std::vector<uint8_t> b10, b11;
    eskiplivetest::CamBytes(cam, b10, b11);
    std::vector<Obj> obj;
    std::vector<Lod> lod;
    const uint32_t l5[1] = {5};
    auto one = [](uint32_t) { return uint64_t(1); };
    g_dataGen = 7;
    g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
    // W1's block open over the watch: its hook at the head of UpdateSubresource, our thunk its original
    const bool began = pr && w1::BeginUnpred(pr);
    const int sU = DcsQv_ContextSlot("UpdateSubresource");
    const bool w1Head = began && vt[sU] == reinterpret_cast<void*>(&w1::H_Upd) && w1::g_origUpd == g_thunk[wUpdate];
    const bool chk = eswatch::Check(c);
    const int arm = ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one);
    if (began) w1::EndUnpred();
    printf("  W1 block: began=%d head=%d check=%d arm=%d gen=%llu gaps=%llu\n", began ? 1 : 0, w1Head ? 1 : 0, chk ? 1 : 0,
           arm, (unsigned long long)g_dataGen.load(), (unsigned long long)c_gaps.load());
    Check(began && w1Head && chk && arm == eskip::kArmed && g_dataGen.load() == 7,
          "empty skip2 co-tenants: W1's water block open over the watch: a covered check and an arm (no gap, generation kept)");
    Check(vt[sU] == g_thunk[wUpdate] && Covered() && eswatch::Check(c),
          "empty skip2 co-tenants: W1's block closed: our thunk back at the head, covered");
    ResetForTests();
  }
  ptiming::g_classStands = standsSave;
  // GPU pass timing's hooks over CopyResource / CopySubresourceRegion / UpdateSubresource (its re-arm takes the slot's
  // entry, our thunk, as its original)
  {
    const int ops[3] = {gpt::kCopyResource, gpt::kCopySubresourceRegion, gpt::kUpdateSubresource};
    void* saveOrig[3];
    int slot[3];
    for (int i = 0; i < 3; ++i) {
      slot[i] = DcsQv_ContextSlot(gpt::kSlotNames[ops[i]]);
      saveOrig[i] = gpt::g_orig[ops[i]];
      gpt::g_orig[ops[i]] = vt[slot[i]];
      d3ds::WriteTablePointer(&vt[slot[i]], gpt::kHooks[ops[i]]);
    }
    const uint64_t g0 = c_gaps.load();
    const bool a = eswatch::Check(c), b = eswatch::Check(c);
    ID3D11Buffer* t = W.Srv(64, 4);
    Watch(4, t, kInst);
    uint8_t bytes[64] = {};
    g_onWrite = &OnW, g_onGap = &OnG;
    g_recs.clear();
    c->UpdateSubresource(t, 0, nullptr, bytes, 0, 0);
    const bool seen = Last(4, kUpdate, 0, 64);
    Watch(4, nullptr, kInst);
    SafeRel(t);
    for (int i = 0; i < 3; ++i) {
      d3ds::WriteTablePointer(&vt[slot[i]], gpt::g_orig[ops[i]]);
      gpt::g_orig[ops[i]] = saveOrig[i];
    }
    printf("  gpu pass timing over the thunks: check %d %d, gaps %llu, upload seen %d (last gap: %s)\n", a ? 1 : 0, b ? 1 : 0,
           (unsigned long long)(c_gaps.load() - g0), seen ? 1 : 0, g_lastGap);
    Check(a && b && c_gaps.load() == g0 && seen,
          "empty skip2 co-tenants: GPU pass timing's copy / update hooks over the thunks: covered, an upload through "
          "them seen");
  }
  // the D3D meter's ExecuteCommandList / SwapDeviceContextState hooks: their forward variable is the table's own
  {
    const int n0 = d3ds::g_vtblCount.load();
    void** const v0 = d3ds::g_vtbl[0];
    void* const oE = d3ds::g_origs[0][d3ds::kExecuteCommandList];
    void* const oS = d3ds::g_origs[0][d3ds::kSwapDeviceContextState];
    const int sE = DcsQv_ContextSlot("ExecuteCommandList"), sS = DcsQv_ContextSlot("SwapDeviceContextState");
    d3ds::g_vtbl[0] = vt;
    d3ds::g_origs[0][d3ds::kExecuteCommandList] = vt[sE];
    d3ds::g_origs[0][d3ds::kSwapDeviceContextState] = vt[sS];
    d3ds::g_vtblCount = 1;
    eswatch::Check(c);  // a toggle d3d11 made since (WARP flushes on its own): repaired before this part
    d3ds::WriteTablePointer(&vt[sE], d3ds::kHooks[d3ds::kExecuteCommandList]);
    d3ds::WriteTablePointer(&vt[sS], d3ds::kHooks[d3ds::kSwapDeviceContextState]);
    const uint64_t g0 = c_gaps.load(), r0 = c_refused.load();
    const bool a = eswatch::Check(c), b = eswatch::Check(c);
    d3ds::WriteTablePointer(&vt[sE], d3ds::g_origs[0][d3ds::kExecuteCommandList]);
    d3ds::WriteTablePointer(&vt[sS], d3ds::g_origs[0][d3ds::kSwapDeviceContextState]);
    d3ds::g_vtblCount = n0, d3ds::g_vtbl[0] = v0;
    d3ds::g_origs[0][d3ds::kExecuteCommandList] = oE, d3ds::g_origs[0][d3ds::kSwapDeviceContextState] = oS;
    Check(a && b && c_gaps.load() == g0 && c_refused.load() == r0 && eswatch::Check(c),
          "empty skip2 co-tenants: the D3D meter's ExecuteCommandList / Swap hooks over the thunks (per-table forward): "
          "covered, nothing refused");
  }
  eswatch::Uninstall();
  w1::g_ctx = saveW1;
  ResetCountersForTests();
  g_onWrite = nullptr, g_onGap = nullptr;
  SafeRel(pr), SafeRel(norm);
  W.Release();
}

// ---- the recorders' convention (deferred_rec.h "List writes"): every buffer write recorded into a list goes to a
// tagged buffer. Verified by hooking the deferred context's write entries while the constant-buffer ring runs in each
// of its modes; a write into an untagged buffer is counted (and a deliberate one must be). A new write site that
// breaks the convention in the ring fails here.
namespace ringverify {
ID3D11DeviceContext* g_dc = nullptr;
int g_tagged = 0, g_untagged = 0;
enum { kMap = 0, kUpd, kUpd1, kCopy, kCopyReg, kCopyReg1, kN };
const char* const kNames[kN] = {"Map", "UpdateSubresource", "UpdateSubresource1", "CopyResource", "CopySubresourceRegion",
                                "CopySubresourceRegion1"};
int g_s[kN];
void* g_o[kN];
inline void Seen(void* c, ID3D11Resource* r) {
  if (c == g_dc) (defrec::ListOwned(r) ? g_tagged : g_untagged)++;
}
HRESULT STDMETHODCALLTYPE HMap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s, D3D11_MAP t, UINT f, D3D11_MAPPED_SUBRESOURCE* m) {
  if (t != D3D11_MAP_READ) Seen(c, r);
  return reinterpret_cast<eswatch::MapFn>(g_o[kMap])(c, r, s, t, f, m);
}
void STDMETHODCALLTYPE HUpd(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  Seen(c, r);
  reinterpret_cast<eswatch::UpdFn>(g_o[kUpd])(c, r, s, b, p, rp, dp);
}
void STDMETHODCALLTYPE HUpd1(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp,
                             UINT dp, UINT fl) {
  Seen(c, r);
  reinterpret_cast<eswatch::Upd1Fn>(g_o[kUpd1])(c, r, s, b, p, rp, dp, fl);
}
void STDMETHODCALLTYPE HCopy(ID3D11DeviceContext* c, ID3D11Resource* d, ID3D11Resource* s) {
  Seen(c, d);
  reinterpret_cast<eswatch::CopyFn>(g_o[kCopy])(c, d, s);
}
void STDMETHODCALLTYPE HCopyReg(ID3D11DeviceContext* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource* s,
                                UINT ss, const D3D11_BOX* b) {
  Seen(c, d);
  reinterpret_cast<eswatch::CopyRegFn>(g_o[kCopyReg])(c, d, ds, x, y, z, s, ss, b);
}
void STDMETHODCALLTYPE HCopyReg1(ID3D11DeviceContext1* c, ID3D11Resource* d, UINT ds, UINT x, UINT y, UINT z,
                                 ID3D11Resource* s, UINT ss, const D3D11_BOX* b, UINT fl) {
  Seen(c, d);
  reinterpret_cast<eswatch::CopyReg1Fn>(g_o[kCopyReg1])(c, d, ds, x, y, z, s, ss, b, fl);
}
void* const kH[kN] = {reinterpret_cast<void*>(&HMap),    reinterpret_cast<void*>(&HUpd),
                      reinterpret_cast<void*>(&HUpd1),   reinterpret_cast<void*>(&HCopy),
                      reinterpret_cast<void*>(&HCopyReg), reinterpret_cast<void*>(&HCopyReg1)};
}  // namespace ringverify

inline void RunRingWritesTagged() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 recorder writes: no WARP device\n");
    return;
  }
  using namespace ringverify;
  const defrec::Caps caps = defrec::QueryCaps(W.d);
  ID3D11DeviceContext* dc = nullptr;
  if (FAILED(W.d->CreateDeferredContext(0, &dc)) || !dc) {
    QvSkip("empty skip2 recorder writes: no deferred context\n");
    W.Release();
    return;
  }
  g_dc = dc, g_tagged = 0, g_untagged = 0;
  void** const vt = *reinterpret_cast<void***>(dc);
  for (int k = 0; k < kN; ++k) {
    g_s[k] = DcsQv_ContextSlot(kNames[k]);
    g_o[k] = vt[g_s[k]];
    d3ds::WriteTablePointer(&vt[g_s[k]], kH[k]);
  }
  bool listsOk = true;
  int modes = 0;
  for (defrec::CbMode mode : {defrec::CbMode::kDiscard, defrec::CbMode::kOffsets, defrec::CbMode::kUpdatePlain}) {
    defrec::CbRing ring;
    defrec::CbConfig cc;
    cc.mode = mode;
    cc.plainReserve = 8;
    ring.Init(W.d, dc, caps, cc);
    if (ring.Mode() != mode) {
      ring.Release();
      continue;  // kOffsets without ConstantBufferOffsetting on this device
    }
    ++modes;
    for (int list = 0; list < 2; ++list) {
      ring.Reset();
      uint8_t bytes[304] = {};
      for (int i = 0; i < 6; ++i) listsOk = ring.Upload(bytes, sizeof bytes) && listsOk;  // within kDiscard's perBucket
      ring.Close();
      ID3D11CommandList* cl = nullptr;
      listsOk = SUCCEEDED(dc->FinishCommandList(FALSE, &cl)) && cl && listsOk;
      SafeRel(cl);
    }
    ring.Release();
  }
  const int ringTagged = g_tagged, ringUntagged = g_untagged;
  // the checker itself: a write into an untagged buffer is counted
  ID3D11Buffer* plain = W.Buf(64, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE);
  D3D11_MAPPED_SUBRESOURCE m{};
  if (plain && SUCCEEDED(dc->Map(plain, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) dc->Unmap(plain, 0);
  const int caught = g_untagged - ringUntagged;
  for (int k = 0; k < kN; ++k)
    if (vt[g_s[k]] == kH[k]) d3ds::WriteTablePointer(&vt[g_s[k]], g_o[k]);
  printf("  recorder writes: %d ring modes, tagged %d, untagged %d, checker caught %d\n", modes, ringTagged, ringUntagged, caught);
  Check(listsOk && modes >= 2 && ringTagged > 0 && ringUntagged == 0 && caught == 1,
        "empty skip2 recorder writes: the constant-buffer ring writes only tagged buffers in every mode (checker counts an "
        "untagged write)");
  g_dc = nullptr;
  SafeRel(plain);
  SafeRel(dc);
  W.Release();
}

// Audit 2026-12-08 I2: a Present between two frames' chains. DXGI's Present flushes DCS's immediate context, which writes
// d3d11's "after flush" entries over the toggled slots inside a call the watch does not see.
struct PresentRig {
  HWND wnd = nullptr;
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  IDXGISwapChain* sc = nullptr;
  bool Make() {
    wnd = CreateWindowExW(0, L"STATIC", L"eskip2 present", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    if (!wnd) return false;
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = 64, sd.BufferDesc.Height = 64, sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1, sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, sd.BufferCount = 2;
    sd.OutputWindow = wnd, sd.Windowed = TRUE, sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    return SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                   &sd, &sc, &d, nullptr, &c)) &&
           sc && d && c;
  }
  void Release() {
    SafeRel(sc), SafeRel(c), SafeRel(d);
    if (wnd) DestroyWindow(wnd), wnd = nullptr;
  }
};
inline void RunPresentBoundary() {
  PresentRig P;
  if (!P.Make()) {
    QvSkip("empty skip2 present: no WARP swap chain\n");
    P.Release();
    return;
  }
  using namespace eskiplive;
  ID3D11DeviceContext* const c = P.c;
  ResetForTests();
  eswatch::ResetCountersForTests();
  eswatch::UnwatchAll();
  eswatch::g_onWrite = &eolive::V2OnWrite, eswatch::g_onGap = &eolive::V2OnGap;
  g_on = true, g_v2 = true, g_gate.SetOn(true), g_pass = 1, g_v2Ctx = c;
  FrameStepV2(c, true);  // the watch in
  const Cam cam = TestCam();
  std::vector<uint8_t> b10, b11;
  eskiplivetest::CamBytes(cam, b10, b11);
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  const uint32_t l5[1] = {5};
  auto one = [](uint32_t) { return uint64_t(1); };
  g_dataGen = 7;
  g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
  const int arm1 = ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one);
  g_chainList = nullptr, g_armedCascade = -1;
  // the frame ends: something drawn, then Present (DXGI flushes the context)
  ID3D11Texture2D* bb = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  if (SUCCEEDED(P.sc->GetBuffer(0, IID_PPV_ARGS(&bb))) && bb) P.d->CreateRenderTargetView(bb, nullptr, &rtv);
  const float col[4] = {0.2f, 0.3f, 0.4f, 1.0f};
  if (rtv) c->ClearRenderTargetView(rtv, col);
  void** const vt = *reinterpret_cast<void***>(c);
  void* before[eswatch::kSlots];
  for (int i = 0; i < eswatch::kSlots; ++i) before[i] = eswatch::g_slot[i] >= 0 ? vt[eswatch::g_slot[i]] : nullptr;
  const uint64_t gaps0 = eswatch::c_gaps.load();
  const HRESULT hr = P.sc->Present(0, 0);
  int changed = 0;
  for (int i = 0; i < eswatch::kSlots; ++i) changed += eswatch::g_slot[i] >= 0 && vt[eswatch::g_slot[i]] != before[i];
  // the next frame: its first top-level pass (the frame step checks), then its chain
  FrameStepV2(c, true);
  const uint64_t gaps1 = eswatch::c_gaps.load();
  const int arm2 = ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one);
  printf("  present: hr=0x%08lx, arm before %d, %d watched entries changed by Present, gaps at the next frame %llu, "
         "data generation %llu, arm after %d (lost: %s)\n",
         static_cast<unsigned long>(hr), arm1, changed, (unsigned long long)(gaps1 - gaps0),
         (unsigned long long)g_dataGen.load(), arm2, eswatch::kLostName[eswatch::g_lastLostKind]);
  // Result (WARP, 2026-12-08): Present leaves d3d11's NORMAL entries in the watched slots (it toggles and calls through
  // them inside DXGI). At the next frame that state cannot be told from DCS having written through them after the
  // Present, so the frame boundary must stay a gap: a repair there without one would be unsound. Only a hook around
  // Present itself (only DXGI / d3d11 / overlay code runs inside, never a write of DCS's terrain buffers) could make it
  // a toggle point; the payload has none. Pinned here: a Present that changes the watched entries is a gap, the arm
  // with the old proof refused.
  const bool sound = changed > 0 ? gaps1 > gaps0 && arm2 != eskip::kArmed && g_dataGen.load() > 7
                                 : gaps1 == gaps0 && arm2 == eskip::kArmed;
  Check(SUCCEEDED(hr) && arm1 == eskip::kArmed && sound,
        "empty skip2 present: a Present that changes the watched entries is a gap at the next frame (the old proof "
        "refused); none that does not");
  SafeRel(rtv), SafeRel(bb);
  eswatch::Uninstall();
  eswatch::ResetCountersForTests();
  eswatch::g_onWrite = nullptr, eswatch::g_onGap = nullptr;
  ResetForTests();
  P.Release();
}

// Audit 2026-12-08 I2: Quad Views' SwapDeviceContextState round trip inside every xrEndFrame. A state swap changes no
// buffer: no gap, and a watched write made in the swapped state is seen. Another context table (a state for another
// interface) is a gap, and so is its return.
inline void RunSwapToggle() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 swap: no WARP device\n");
    return;
  }
  ID3D11Device1* d1 = nullptr;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3DDeviceContextState* st = nullptr;
  W.d->QueryInterface(IID_PPV_ARGS(&d1));
  W.c->QueryInterface(IID_PPV_ARGS(&c1));
  const D3D_FEATURE_LEVEL fl = W.d->GetFeatureLevel();
  if (d1) d1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &st);
  if (!d1 || !c1 || !st) {
    QvSkip("empty skip2 swap: no ID3D11Device1 / context state\n");
    SafeRel(st), SafeRel(c1), SafeRel(d1);
    W.Release();
    return;
  }
  using namespace eswatch;
  ID3D11DeviceContext* const c = W.c;
  ResetCountersForTests();
  UnwatchAll();
  g_onWrite = &OnW, g_onGap = &OnG;
  g_recs.clear();
  const bool in = eswatch::Install(c) && eswatch::Check(c);
  ID3D11Buffer* t = W.Buf(64, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0);
  Watch(4, t, kInst);
  uint8_t bytes[64] = {};
  // a bare round trip (Quad Views' swap in and out): no gap, still covered
  const uint64_t g0 = c_gaps.load();
  ID3DDeviceContextState* prev = nullptr;
  c1->SwapDeviceContextState(st, &prev);
  c1->SwapDeviceContextState(prev, nullptr);
  SafeRel(prev);
  const uint64_t gBare = c_gaps.load() - g0;
  const bool bareCovered = eswatch::Check(c);
  // a watched write in the swapped state: seen (on WARP d3d11 rewrites its Map entry inside that write: the swap back
  // then finds an entry lost outside a toggle point, a gap; conservative, not counted against the round trip)
  c1->SwapDeviceContextState(st, &prev);
  c->UpdateSubresource(t, 0, nullptr, bytes, 0, 0);
  c1->SwapDeviceContextState(prev, nullptr);
  SafeRel(prev);
  const bool seen = Last(4, kUpdate, 0, 64);
  eswatch::Check(c);
  const bool covered = eswatch::Check(c);
  printf("  swap round trip: bare: gaps %llu, covered %d; with a watched write: seen %d (last gap: %s), covered after %d\n",
         (unsigned long long)gBare, bareCovered ? 1 : 0, seen ? 1 : 0, g_lastGap, covered ? 1 : 0);
  Check(in && gBare == 0 && bareCovered && seen && covered,
        "empty skip2 swap: a SwapDeviceContextState round trip is no gap; a watched write in the swapped state is seen");
  // another context table (a stand-in: a copy of the table with d3d11's own entries, as a state for another interface
  // would bring): a gap while it is in, and when ours comes back; covered at the check after that
  void** const vt = *reinterpret_cast<void***>(c);
  static void* other[200];
  memcpy(other, vt, sizeof other);
  for (int i = 0; i < kSlots; ++i) other[g_slot[i]] = g_orig[i];
  const uint64_t g1 = c_gaps.load();
  *reinterpret_cast<void***>(c) = other;
  c->UpdateSubresource(t, 0, nullptr, bytes, 0, 0);  // not seen: through the other table
  const bool awayCovered = eswatch::Check(c);
  *reinterpret_cast<void***>(c) = vt;
  const bool backCovered = eswatch::Check(c);
  const bool thenCovered = eswatch::Check(c);
  const uint64_t gAway = c_gaps.load() - g1;
  printf("  another table: covered while in %d, at its return %d, after %d; gaps %llu\n", awayCovered ? 1 : 0,
         backCovered ? 1 : 0, thenCovered ? 1 : 0, (unsigned long long)gAway);
  Check(!awayCovered && !backCovered && thenCovered && gAway >= 2,
        "empty skip2 swap: another context table: a gap while it is in and when ours comes back");
  Watch(4, nullptr, kInst);
  SafeRel(t);
  eswatch::Uninstall();
  ResetCountersForTests();
  g_onWrite = nullptr, g_onGap = nullptr;
  SafeRel(st), SafeRel(c1), SafeRel(d1);
  W.Release();
}

// Audit 2026-12-08 I2: the second give-up. Chains seen, none armed for g_noArmGiveUpSec of chain time: the watch goes,
// one log line; a chain armed in time keeps it.
inline void RunNoArmGiveUp() {
#ifdef DCSQV_ESKIP_NOARM_GIVEUP
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 no-arm give-up: no WARP device\n");
    return;
  }
  using namespace eskiplive;
  ID3D11DeviceContext* const c = W.c;
  auto fresh = [&] {
    ResetForTests();
    eswatch::Uninstall();
    eswatch::ResetCountersForTests();
    eswatch::UnwatchAll();
    eswatch::g_onWrite = &eolive::V2OnWrite, eswatch::g_onGap = &eolive::V2OnGap;
    g_on = true, g_v2 = true, g_gate.SetOn(true), g_pass = 1, g_v2Ctx = c;
    FrameStepV2(c, true);  // the watch in (the no-arm clock starts)
  };
  const Cam cam = TestCam();
  std::vector<uint8_t> b10, b11;
  eskiplivetest::CamBytes(cam, b10, b11);
  std::vector<Obj> obj;
  std::vector<Lod> lod;
  const uint32_t l5[1] = {5};
  auto one = [](uint32_t) { return uint64_t(1); };
  // 1. chains armed in time: the watch stays
  fresh();
  g_noArmGiveUpSec = 0.3;
  g_dataGen = 7;
  g_gate.Publish(0, ProofOf(cam, 7, 5, 1, obj, lod));
  int armed = 0;
  for (ULONGLONG t0 = GetTickCount64(); GetTickCount64() - t0 < 800 || (armed <= 10 && GetTickCount64() - t0 < 60000);) {
    FrameStepV2(c, true);
    armed += ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one) == eskip::kArmed;
    g_chainList = nullptr, g_armedCascade = -1;
    Sleep(20);
  }
  const bool kept = eswatch::g_live.load() && !eswatch::g_gaveUp.load() && armed > 10;
  // 2. chains seen, none armed (their inputs never whole): taken out once, one line
  fresh();
  g_noArmGiveUpSec = 0.3;
  StartReportCapture();
  int seen = 0;
  for (ULONGLONG t0 = GetTickCount64(); eswatch::g_live.load() && GetTickCount64() - t0 < 60000; ++seen) {
    (void)ArmChainV2(l5, 1, eskip::kStale, b10, b11, nullptr, one);
    Sleep(10);
  }
  const int after = ArmChainV2(l5, 1, eskip::kArmed, b10, b11, nullptr, one);
  (void)ArmChainV2(l5, 1, eskip::kStale, b10, b11, nullptr, one);
  const std::string log = StopReportCapture();
  size_t lines = 0;
  for (size_t at = log.find("no chain armed for"); at != std::string::npos; at = log.find("no chain armed for", at + 1)) ++lines;
  const bool out = !eswatch::g_live.load() && eswatch::g_gaveUp.load() && after == eskip::kCover;
  // 3. a pause without chains (a menu) does not count
  fresh();
  g_noArmGiveUpSec = 0.3;
  (void)ArmChainV2(l5, 1, eskip::kStale, b10, b11, nullptr, one);
  Sleep(1300);  // no chains
  (void)ArmChainV2(l5, 1, eskip::kStale, b10, b11, nullptr, one);
  const bool paused = eswatch::g_live.load();
  printf("  no-arm give-up: armed in time %d (kept %d); none armed: %d chains, out %d, lines %zu, stale reason %d; "
         "a pause kept %d\n", armed, kept ? 1 : 0, seen, out ? 1 : 0, lines,
         log.find("inputs not fresh=") != std::string::npos ? 1 : 0, paused ? 1 : 0);
  Check(kept, "empty skip2 no-arm give-up: chains armed in time keep the watch");
  Check(out && lines == 1 && log.find("inputs not fresh=") != std::string::npos,
        "empty skip2 no-arm give-up: chains seen, none armed for the limit: the watch out for the session, one line with "
        "the refusals");
  Check(paused, "empty skip2 no-arm give-up: a pause without chains is not counted");
  eswatch::Uninstall();
  eswatch::ResetCountersForTests();
  eswatch::g_onWrite = nullptr, eswatch::g_onGap = nullptr;
  ResetForTests();
  W.Release();
#else
  Check(false, "empty skip2 no-arm give-up: not in this build (audit 2026-12-08 I2)");
#endif
}

// Audit 2026-12-08 M4: a mission reload may render on a new thread. The hook answers only on g_rtThread, learnt at the
// first arm; the frame step takes it again, so the new render thread is the one answered.
inline void RunRenderThreadReload() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 render thread: no WARP device\n");
    return;
  }
  using namespace eskiplive;
  ResetForTests();
  g_on = true, g_v2 = true;
  DWORD oldId = 0;
  std::thread first([&] {  // the first mission's render thread: an arm (no pass open: refused) learns it
    oldId = GetCurrentThreadId();
    (void)ArmChainV2(nullptr, 0, eskip::kArmed, std::vector<uint8_t>(), std::vector<uint8_t>(), nullptr,
                     [](uint32_t) { return uint64_t(1); });
  });
  first.join();
  const DWORD learnt = g_rtThread;  // (a plain read: compiles on the old DWORD too)
  g_v2 = false;  // the frame step only (nothing installed)
  FrameStepV2(W.c, true);  // the reloaded mission's first frame, on this thread
  const DWORD now = g_rtThread;
  printf("  render thread: first %lu learnt %lu, after the reload's frame step %lu (this thread %lu)\n", oldId, learnt, now,
         GetCurrentThreadId());
  Check(learnt == oldId && now == GetCurrentThreadId(),
        "empty skip2 render thread: a mission reload on a new render thread: the frame step takes the new thread");
  ResetForTests();
  W.Release();
}

// Audit 2026-12-08 M2: EmptySkip2 turned off live. Its key off makes vbsp::Wanted() false, so early_shaders.h's boundary
// stepped nothing any more and the watch stayed in DCS's table (likewise a mission reset asked meanwhile). The pending
// take-down and reset run at the next top-level pass begin whatever Wanted() says.
inline void RunOffWithoutWanted() {
  Warp W;
  if (!W.Make()) {
    QvSkip("empty skip2 off live: no WARP device\n");
    return;
  }
  using namespace eskiplive;
  ResetForTests();
  eswatch::ResetCountersForTests();
  eswatch::UnwatchAll();
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = W.c, eshd::g_dev = W.d;
  g_on = true, g_v2 = true, g_gate.SetOn(true);
  FrameStepV2(W.c, true);  // the watch in
  const bool in = eswatch::g_live.load();
  eskiplive::Tick(false, false, false);  // the key goes off (the worker's tick): the render thread is asked to take the watch out
  const bool asked = g_v2UninstallReq.load(), wanted = vbsp::Wanted();
  static char fakePass[64] = {};
  void* const pass = fakePass;
  eshd::g_passLabel[pass] = "EmptySkip2OffTestPass";
  eshd::g_passSsao[pass] = false;
  ptiming::g_execFrame = savedFrame + 1000;
  eshd::OnBoundaryBody(pass, true, 0);
  eshd::OnBoundaryBody(pass, false, 0);
  const bool out = !eswatch::g_live.load() && !g_v2UninstallReq.load();
  eolive::g_missionReq = true;  // a mission event with nothing on
  const uint64_t m0 = eolive::c_missionResets.load();
  ptiming::g_execFrame = savedFrame + 1001;
  eshd::OnBoundaryBody(pass, true, 0);
  eshd::OnBoundaryBody(pass, false, 0);
  const bool reset = !eolive::g_missionReq.load() && eolive::c_missionResets.load() == m0 + 1;
  printf("  off live: watch in %d, take-down asked %d, Wanted %d, watch out at the next pass %d, mission reset run %d\n",
         in ? 1 : 0, asked ? 1 : 0, wanted ? 1 : 0, out ? 1 : 0, reset ? 1 : 0);
  Check(in && asked && !wanted && out,
        "empty skip2 off live: with nothing else wanting the step, the next top-level pass begin takes the watch out");
  Check(reset, "empty skip2 off live: a mission event with nothing on is reset at the next top-level pass begin");
  if (eswatch::g_live.load()) eswatch::Uninstall();
  eolive::g_missionReq = false, g_v2UninstallReq = false;
  eshd::g_passLabel.erase(pass), eshd::g_passSsao.erase(pass);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_execFrame = savedFrame;
  ResetForTests();
  W.Release();
}

inline void Run() {
  printf("-- empty skip2 ([RtMeasure] EmptySkip2, REVIEW-3 §4) --\n");
  RunCaller();
  RunPure();
  RunAnswer();
  RunDcsImage();
  RunWarp();
  RunLiveTable();
  RunCotenants();
  RunRingWritesTagged();
  // native audit 2026-12-08
  RunOtherCallers();
  RunRenderThreadReload();
  RunOffWithoutWanted();
  RunPresentBoundary();
  RunSwapToggle();
  RunNoArmGiveUp();
}

}  // namespace eskip2test