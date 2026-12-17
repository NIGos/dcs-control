// Offline tests for update-robust S7: the last developer levers and counters that found DCS by a fixed address, a
// code hash at a recorded RVA or a PE stamp, now resolved by content (resolve/manifest_gen.h, build_s7a/b/c in
// tools/gen_resolve_manifest.py). Four parts, one namespace each, run together by rs7test::Run():
//   S7a  rs7atest  task timing, join tail counter, direct upload (Scene, edCore, GraphicsCore, NGModel, dx11backend)
//   S7b  rs7btest  FX pass Apply levers, forward pass counters (dx11backend, GraphicsCore)
//   S7c  rs7ctest  terrain counters and diagnostics, empty skip, oracle items, motion probes (edterrainGraphics41,
//                  dx11backend, Visualizer), with the zone-check refusals
//   S7d  rs7dtest  g-buffer batching's build check (NGModel, dx11backend, ModelDesc)
// Included from test_main.cpp after robust_s6_test.h.
#pragma once

#include <string>
#include <vector>

// ===================================================================================================
// S7a
// ===================================================================================================
// Offline tests for update-robust S7a: the developer counters and the direct-upload lever that used fixed RVAs.
//   TaskTiming         task_timing.h: Scene's seven culling task lambdas (vtables by RTTI, _Do_call by hash), the
//                      task's group pointer learnt from them.
//   JoinTailCount      join_tail_count.h: Scene's chunk tasks, thunk, chunk body, launcher and inline call; edCore's
//                      ThreadPool try-run-one; GraphicsCore's collect wait loop (its return address).
//   DirectUploadCount  du_count.h / direct_upload.h: StructBufferManager's upload and the Page fields it reads;
//   / DirectUpload     DX11StructuredBuffer Map (layout learnt), Unmap (exact bytes), update; DX11Renderer's vtable.
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity     every place is the analysed build's (2.9.33) and every learnt value the compiled one;
//   M0 restamp;  M1 a relied-on function moved (callers, vtable pointers, .pdata follow): found there;
//   M2           a hashed or exact byte changed: refused, the line names the dependency;
//   M3           a field shifted in every use: learnt, then refused by the compare (never used); M3b in one use only:
//                refused (the uses disagree);
//   W            the grants are exactly the slots / bytes written, and a recorded write through them is no violation.
// Then the payload path on the loader-mapped modules. Included from test_main.cpp after robust_s6_test.h.


namespace rs7atest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;
using rw1btest::SetField;

void Why(const char* why) {
  if (why) printf("     %s\n", why);
}
bool Names(const char* why, const char* what) { return why && strstr(why, what); }

std::vector<void**> g_written;
bool Record(void** slot, void*, void**) {
  g_written.push_back(slot);
  return true;
}
// Ledger on, writes recorded; returns the violations after `body` ran.
template <typename F>
uint64_t WithLedger(F&& body) {
  auto* saved = resolve::ledger::g_hookSlot;
  resolve::ledger::g_hookSlot = &Record;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  g_written.clear();
  body();
  const uint64_t v = resolve::ledger::g_violations.load();
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  resolve::ledger::g_hookSlot = saved;
  return v;
}

// ---------------------------------------------------------------------------
// TaskTiming
// ---------------------------------------------------------------------------

const char* Tasks(Image& img, ttiming::Resolved* r) {
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kScene, img.p, false);
  return ttiming::ResolveIn(e, img.p, r);
}
const uint16_t kTaskCall[ttiming::kSiteCount] = {rg::SC_cullTaskCall0, rg::SC_cullTaskCall1, rg::SC_cullTaskCall2,
                                                 rg::SC_cullTaskCall3, rg::SC_cullTaskCall4, rg::SC_cullTaskCall5,
                                                 rg::SC_cullTaskCall6};

void TaskTiming() {
  {
    Image img;
    if (!img.Load(L"Scene.dll")) {
      Check(false, "S7a: Scene.dll mapped");
      return;
    }
    ttiming::Resolved r;
    const char* why = Tasks(img, &r);
    bool at = !why;
    for (int i = 0; i < ttiming::kSiteCount && at; ++i)
      at = r.vt[i] == ttiming::kHintVt[i] && r.call[i] == Hint(kTaskCall[i]) && r.slot[i].ok();
    Check(at, "S7a task timing: installed Scene.dll: the seven collectSceneObjectsInFrustum2<N> vtables by RTTI at the "
              "analysed places, each _Do_call verified by hash, the group pointer learnt +0x10");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    ttiming::Resolved r;
    Check(!Tasks(img, &r) && r.vt[0] == ttiming::kHintVt[0], "S7a task timing M0: Scene restamped: same places");
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    int ptrs = 0;
    const uint32_t cave = MoveAll(img, Hint(rg::SC_cullTaskCall3), rg::kSig_SC_cullTaskCall3, nullptr, &ptrs);
    ttiming::Resolved r;
    const char* why = Tasks(img, &r);
    Check(cave && ptrs >= 1 && !why && r.call[3] == cave,
          "S7a task timing M1: collection 3's _Do_call moved (its vtable slot follows): found at the new place");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    img.p[Hint(rg::SC_cullTaskCall5) + Unmasked(rg::kSig_SC_cullTaskCall5, 0x40)] ^= 0x01;
    ttiming::Resolved r;
    const char* why = Tasks(img, &r);
    Check(Names(why, "scene.cullTask5.doCall"), "S7a task timing M2: a hashed byte of a _Do_call changed: refused, named");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kScene, img.p, false);
    const int n = SetField(img, clean, rg::SC_cullTaskGroup, 0x18);
    ttiming::Resolved r;
    const char* why = Tasks(img, &r);
    Check(n >= 7 && Names(why, "group pointer moved"),
          "S7a task timing M3: the group pointer at +0x18 in every use: learnt, refused by the compare");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kScene, img.p, false);
    SetField(img, clean, rg::SC_cullTaskGroup, 0x18, 0);
    ttiming::Resolved r;
    const char* why = Tasks(img, &r);
    Check(Names(why, "scene.cullTask.group"), "S7a task timing M3b: the group pointer in one use only: refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"Scene.dll");
    ttiming::Resolved r;
    bool hooked = true;
    const uint64_t v = WithLedger([&] {
      if (Tasks(img, &r)) return void(hooked = false);
      void* orig = nullptr;
      for (int i = 0; i < ttiming::kSiteCount; ++i) {
        resolve::ledger::Register(r.slot[i]);
        hooked = resolve::ledger::HookSlot(r.slot[i], &orig, &orig) && hooked;
      }
    });
    bool exact = hooked && g_written.size() == ttiming::kSiteCount;
    for (int i = 0; exact && i < ttiming::kSiteCount; ++i)
      exact = g_written[i] == reinterpret_cast<void**>(img.p + ttiming::kHintVt[i] + 16) && r.slot[i].size() == 8;
    Check(exact && v == 0, "S7a task timing W: the seven writes are the vtables' slot 2 (8 bytes each), no violation");
  }
}

// ---------------------------------------------------------------------------
// JoinTailCount
// ---------------------------------------------------------------------------

struct Join {
  Image sc, ed, gc;
  bool Load() { return sc.Load(L"Scene.dll") && ed.Load(L"edCore.dll") && gc.Load(L"GraphicsCore.dll"); }
  const char* Verify(jointail::Resolved* r) {
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kScene, sc.p, false);
    e.ResolveModule(rg::kedCore, ed.p, false);
    e.ResolveModule(rg::kGraphicsCore, gc.p, false);
    return jointail::ResolveIn(e, sc.p, ed.p, gc.p, r);
  }
};
bool Analysed(const jointail::Resolved& r) {  // 2.9.33's places, where the installed build has them
  return r.chunk == rstest::Place{rg::kScene, jointail::kHintChunk} &&
         r.site == rstest::Place{rg::kScene, jointail::kHintInlineSite} &&
         r.tryRun == rstest::Place{rg::kedCore, jointail::kHintTryRun} &&
         r.spinRet == rstest::Place{rg::kGraphicsCore, jointail::kHintSpinRet};
}

void JoinTail() {
  {
    Join j;
    if (!j.Load()) {
      Check(false, "S7a: Scene, edCore and GraphicsCore mapped");
      return;
    }
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(!why && Analysed(r),
          "S7a join tail: installed build: chunk 0x17400 through both task vtables' thunk, inline call 0x10547 in the "
          "launcher, ThreadPool try-run 0x4c190, wait-loop return GraphicsCore+0xbda49 (2.9.30's 0xbda59 moved)");
    Why(why);
  }
  {
    Join j;
    j.Load();
    j.gc.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    jointail::Resolved r;
    Check(!j.Verify(&r) && Analysed(r), "S7a join tail M0: GraphicsCore restamped: same places");
  }
  {
    Join j;
    j.Load();
    int callers = 0;
    const uint32_t cave = MoveAll(j.sc, jointail::kHintChunk, rg::kSig_SC_chunk, &callers);
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(cave && callers >= 2 && !why && r.chunk == cave && r.site == jointail::kHintInlineSite,
          "S7a join tail M1: the chunk body moved (thunk jmp and inline call follow): found through the thunk, the "
          "inline call still reaches it");
    Why(why);
  }
  {
    Join j;
    j.Load();
    int ptrs = 0;
    const uint32_t cave = MoveAll(j.ed, jointail::kHintTryRun, rg::kSig_ED_poolTryRun, nullptr, &ptrs);
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(cave && ptrs >= 1 && !why && r.tryRun == cave,
          "S7a join tail M1: ThreadPool's try-run-one moved (slot 8 follows): found at the new place");
    Why(why);
  }
  {
    Join j;
    j.Load();
    j.sc.p[Hint(rg::SC_chunkThunk0) + 3] = 0x10;  // add rcx, 0x10: another capture layout
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(Names(why, "scene.chunkTask0.doCall"), "S7a join tail M2: the thunk's `add rcx, 8` changed: refused, named");
    Why(why);
  }
  {
    Join j;
    j.Load();
    j.gc.p[Hint(rg::GC_collectAggregated) + Unmasked(rg::kSig_GC_collectAggregated, 0x80)] ^= 0x01;
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(Names(why, "gc.collectRenderablesAggregated"),
          "S7a join tail M2: a hashed byte of collectRenderablesAggregated changed: refused, named");
    Why(why);
  }
  {
    Join j;
    j.Load();
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, j.gc.p, false);
    const int n = SetField(j.gc, clean, rg::GC_aggTryRunSlot, 0x48);
    jointail::Resolved r;
    const char* why = j.Verify(&r);
    Check(n == 1 && Names(why, "slot 8"), "S7a join tail M3: the wait loop calls slot 9: learnt, refused");
    Why(why);
  }
  {
    Join j;
    j.Load();
    jointail::Resolved r;
    bool hooked = true;
    const uint64_t v = WithLedger([&] {
      if (j.Verify(&r)) return void(hooked = false);
      for (const resolve::Grant* g : {&r.taskSlot[0], &r.taskSlot[1], &r.trySlot, &r.siteBytes})
        resolve::ledger::Register(*g);
      void* orig = nullptr;
      hooked = resolve::ledger::HookSlot(r.taskSlot[0], &orig, &orig) &&
               resolve::ledger::HookSlot(r.taskSlot[1], &orig, &orig) &&
               resolve::ledger::HookSlot(r.trySlot, &orig, &orig) &&
               resolve::ledger::Check(j.sc.p + jointail::kHintInlineSite, 5) &&
               !resolve::ledger::Check(j.sc.p + jointail::kHintInlineSite + 1, 5);
    });
    const bool exact = hooked && g_written.size() == 3 &&
                       g_written[0] == reinterpret_cast<void**>(j.sc.p + Hint(rg::SC_chunkTaskVtbl0) + 16) &&
                       g_written[1] == reinterpret_cast<void**>(j.sc.p + Hint(rg::SC_chunkTaskVtbl1) + 16) &&
                       g_written[2] == reinterpret_cast<void**>(j.ed.p + Hint(rg::ED_threadPoolVtbl) + 64) &&
                       r.siteBytes.data() == j.sc.p + jointail::kHintInlineSite && r.siteBytes.size() == 5;
    Check(exact && v == 1,
          "S7a join tail W: the writes are both task vtables' slot 2, ThreadPool slot 8 and the inline call's 5 "
          "bytes; a 5-byte write one byte past the call is a ledger violation");
  }
}

// ---------------------------------------------------------------------------
// DirectUploadCount / DirectUpload
// ---------------------------------------------------------------------------

struct Du {
  Image ng, dx;
  bool Load() { return ng.Load(L"NGModel.dll") && dx.Load(L"dx11backend.dll"); }
  const char* Verify(bool direct, ducount::Resolved* r) {
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kNGModel, ng.p, false);
    e.ResolveModule(rg::kdx11backend, dx.p, false);
    return ducount::ResolveIn(e, ng.p, dx.p, direct, r);
  }
};
bool Analysed(const ducount::Resolved& r) {
  return r.upload == ducount::kUploadRva && r.sbmVt == Hint(rg::NG_sbmVtbl) && r.sbVt == Hint(rg::DX_structuredBufferVtbl) &&
         r.map == Hint(rg::DX_sbMap) && r.unmap == Hint(rg::DX_sbUnmap) && r.update == Hint(rg::DX_structuredBufferUpdate) &&
         r.rendVt == Hint(rg::DX_rendererVtbl);
}

void DirectUpload() {
  {
    Du u;
    if (!u.Load()) {
      Check(false, "S7a: NGModel and dx11backend mapped");
      return;
    }
    ducount::Resolved a, b;
    const char* wa = u.Verify(false, &a);
    const char* wb = u.Verify(true, &b);
    Check(!wa && !wb && Analysed(b) && a.upload == b.upload,
          "S7a direct upload: installed build: upload NGModel+0xbdb0 (slot 8), Map 0x321e0, Unmap 0x5270, update "
          "0x32290; Page used / data / GPU buffer / stride and the buffer's usage / D3D buffer / renderer / context "
          "learnt = the compiled ones (counters and lever)");
    Why(wa);
    Why(wb);
  }
  {
    Du u;
    u.Load();
    u.dx.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    ducount::Resolved r;
    Check(!u.Verify(true, &r) && Analysed(r), "S7a direct upload M0: dx11backend restamped: same places");
  }
  {
    Du u;
    u.Load();
    int ptrs = 0;
    const uint32_t cave = MoveAll(u.dx, Hint(rg::DX_sbMap), rg::kSig_DX_sbMap, nullptr, &ptrs);
    ducount::Resolved r;
    const char* why = u.Verify(true, &r);
    Check(cave && ptrs >= 1 && !why && r.map == cave, "S7a direct upload M1: Map moved (slot 3 follows): found, same layout");
    Why(why);
  }
  {
    Du u;
    u.Load();
    int ptrs = 0;
    const uint32_t cave = MoveAll(u.ng, ducount::kUploadRva, rg::kSig_NG_sbmUpload, nullptr, &ptrs);
    ducount::Resolved r;
    const char* why = u.Verify(true, &r);
    Check(cave && ptrs >= 1 && !why && r.upload == cave &&
              r.uploadSlot.data() == u.ng.p + Hint(rg::NG_sbmVtbl) + 8 * ducount::kUploadSlot,
          "S7a direct upload M1: the upload moved (slot 8 follows): found, the slot grant unchanged");
    Why(why);
  }
  {
    Du u;
    u.Load();
    u.dx.p[Hint(rg::DX_sbUnmap) + 0x16 - 1] ^= 0x08;  // jmp [rax+0x78] -> another slot
    ducount::Resolved a, b;
    const char* wa = u.Verify(false, &a);
    const char* wb = u.Verify(true, &b);
    Check(!wa && Names(wb, "dx.structuredBuffer.unmap"),
          "S7a direct upload M2: Unmap's exact bytes changed: the lever refused (named), the counters (no Unmap) not");
    Why(wb);
  }
  {
    Du u;
    u.Load();
    u.ng.p[ducount::kUploadRva + Unmasked(rg::kSig_NG_sbmUpload, 0x30)] ^= 0x01;
    ducount::Resolved r;
    const char* why = u.Verify(false, &r);
    Check(Names(why, "ng.structBufferManager.upload"), "S7a direct upload M2: a hashed byte of the upload changed: refused");
    Why(why);
  }
  struct FieldCase {
    bool ng;
    uint16_t dep;
    int32_t value;
    const char* name;
  };
  const FieldCase shifts[] = {
      {true, rg::NG_uploadPageUsed, 0x1c, "Page layout"},
      {true, rg::NG_uploadPageGpuBuf, 0x28, "Page layout"},
      {true, rg::NG_uploadUpdateSlot, 0x18, "slot 2"},
      {false, rg::DX_sbUsage, 0x48, "DX11StructuredBuffer's layout"},
      {false, rg::DX_rendererContext, 0x38, "DX11StructuredBuffer's layout"},
  };
  for (const FieldCase& f : shifts) {
    Du u;
    u.Load();
    resolve::Engine clean(rg::kManifest);
    Image& img = f.ng ? u.ng : u.dx;
    clean.ResolveModule(f.ng ? rg::kNGModel : rg::kdx11backend, img.p, false);
    const int n = SetField(img, clean, f.dep, f.value);
    ducount::Resolved r;
    const char* why = u.Verify(false, &r);
    Check(n >= 1 && Names(why, f.name),
          (std::string("S7a direct upload M3: ") + rg::kDeps[f.dep].id + " shifted in every use: learnt, refused").c_str());
    Why(why);
  }
  {
    Du u;
    u.Load();
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kNGModel, u.ng.p, false);
    SetField(u.ng, clean, rg::NG_uploadPageUsed, 0x1c, 1);
    ducount::Resolved r;
    const char* why = u.Verify(false, &r);
    Check(Names(why, "ng.upload.page.used"), "S7a direct upload M3b: Page::used in one use only: refused");
    Why(why);
  }
  {
    Du u;
    u.Load();
    ducount::Resolved r;
    bool hooked = true;
    const uint64_t v = WithLedger([&] {
      if (u.Verify(true, &r)) return void(hooked = false);
      resolve::ledger::Register(r.uploadSlot);
      resolve::ledger::Register(r.rendVtbl);
      void* orig = nullptr;
      hooked = resolve::ledger::HookSlot(r.uploadSlot, &orig, &orig) &&
               resolve::ledger::HookSlot(r.rendVtbl.Sub(35 * 8, 8), &orig, &orig) &&
               !resolve::ledger::HookSlot(r.rendVtbl.Sub(r.rendVtbl.size(), 8), &orig, &orig);
    });
    const bool exact = hooked && g_written.size() == 2 &&
                       g_written[0] == reinterpret_cast<void**>(u.ng.p + Hint(rg::NG_sbmVtbl) + 64) &&
                       g_written[1] == reinterpret_cast<void**>(u.dx.p + Hint(rg::DX_rendererVtbl) + 35 * 8) &&
                       r.rendVtbl.size() == 8u * rg::kDeps[rg::DX_rendererVtbl].vtLen;
    Check(exact && v == 0,
          "S7a direct upload W: the upload slot (8 bytes) and the renderer's verified entries only; past the vtable "
          "nothing is granted");
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules (relocated pointers)
// ---------------------------------------------------------------------------

void Payload() {
  const wchar_t* names[] = {L"Scene.dll", L"edCore.dll", L"GraphicsCore.dll", L"NGModel.dll", L"dx11backend.dll"};
  HMODULE m[5] = {};
  bool all = true;
  for (int i = 0; i < 5; ++i) all = (m[i] = dcsinstall::LoadBinary(names[i])) != nullptr && all;
  if (all) {
    auto b = [&](int i) { return reinterpret_cast<const uint8_t*>(m[i]); };
    ttiming::Resolved t;
    jointail::Resolved j;
    ducount::Resolved d;
    const char *a, *c, *e;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      a = ttiming::ResolveIn(resolve::payload::Get(), b(0), &t);
      c = jointail::ResolveIn(resolve::payload::Get(), b(0), b(1), b(2), &j);
      e = ducount::ResolveIn(resolve::payload::Get(), b(3), b(4), true, &d);
    }
    Check(!a && !c && !e && t.vt[6] == ttiming::kHintVt[6] && Analysed(j) && Analysed(d),
          "S7a: on the loader-mapped Scene, edCore, GraphicsCore, NGModel and dx11backend the payload's engine verifies "
          "task timing, the join tail counter and direct upload (relocated vtables)");
    Why(a);
    Why(c);
    Why(e);
  } else {
    Check(false, "S7a: the five modules loaded (payload)");
  }
  for (HMODULE h : m)
    if (h) FreeLibrary(h);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7a (task timing, join tail counter, direct upload)");
  } else {
    TaskTiming();
    JoinTail();
    DirectUpload();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7atest

// ===================================================================================================
// S7b
// ===================================================================================================
// Offline tests for update-robust S7b: the FX pass Apply levers and the forward pass counters, off their fixed RVAs.
//   FxApplyCount     fx_apply_count.h: SPassBlock vt[13] Apply, ApplyPassBlock, ApplyRenderStateBlock,
//                    ApplyShaderBlock by content (fxapply::CheckIn).
//   FxApplySkip      fx_skip.h: the above plus the record evaluators, the leaves (renderer getter, CS UAV setter,
//                    call-table type map), the split filter's state sites, the SRV site, drawIndirect's Apply call
//                    (fxskip::ResolveIn).
//   ForwardPass      fwd_rec_count.h / fwd_split.h: the SimplePassData vtable, slot 19's thunk, the execute body; the
//                    learnt offsets (fwdreccount::ResolvePassIn).
//   ForwardRenderer  fwd_rec_count.h's renderer reads: vt[54] / vt[40] leaves, +0xd4 / +0x2120 (RendererIn).
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity     every place the analysed build's (2.9.33 = 2.9.32 code), every learnt value the compiled one;
//   M0 restamp;  M1 a relied-on function moved (callers, vtable slot, .pdata follow): found there; M2 one hashed or
//   leaf byte changed: refused, naming it; M3 a field shifted in every use: learnt, then refused by the compare;
//   W            the grants are exactly the slots written (8 bytes each).
// Then the payload path on the loader-mapped modules. Included from test_main.cpp after robust_s6_test.h.


namespace rs7btest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;
using rw1btest::SetField;

void Why(const char* why) {
  if (why) printf("     %s\n", why);
}

// ---------------------------------------------------------------------------
// dx11backend: the FX Apply levers
// ---------------------------------------------------------------------------

struct Fx {
  const char* count = nullptr;  // FxApplyCount's refusal
  const char* skip = nullptr;   // FxApplySkip's refusal
  std::string countLine, skipLine;
  resolve::Grant countSlot;
  uint32_t countApply = 0;
  fxskip::Resolved r;
};
void RunFx(Image& img, Fx& f) {
  {
    resolve::Engine e(rg::kManifest);
    f.count = fxapply::CheckIn(e, img.p, &f.countSlot, &f.countApply);
    if (f.count) f.count = (f.countLine = f.count).c_str();
  }
  resolve::Engine e(rg::kManifest);
  f.skip = fxskip::ResolveIn(e, img.p, &f.r);
  if (f.skip) f.skip = (f.skipLine = f.skip).c_str();
}
bool AnalysedFx(const fxskip::Resolved& r, uint32_t apply = 0x65850, uint32_t diRet = 0x14f8f) {
  return r.vt == 0xb96b0 && r.apply == apply && r.getter == 0x15da0 && r.diRet == diRet && r.sites[0] == 0x67ff1 &&
         r.sites[1] == 0x68022 && r.sites[2] == 0x6804c && r.sites[3] == 0x688b8;
}

void FxApply() {
  {
    Image img;
    if (!img.Load(L"dx11backend.dll")) {
      Check(false, "S7b: dx11backend.dll mapped");
      return;
    }
    Fx f;
    RunFx(img, f);
    Check(!f.count && f.countApply == 0x65850 && !f.skip && AnalysedFx(f.r),
          "S7b FX Apply: installed dx11backend: SPassBlock by RTTI, Apply = vt[13] (0x65850) by its hash, ApplyPassBlock "
          "/ RenderStateBlock / ShaderBlock / record evaluators by call and hash, the three leaves by their masked "
          "bytes, the state sites 0x67ff1 / 0x68022 / 0x6804c, the SRV site 0x688b8, drawIndirect's Apply return "
          "0x14f8f (= fx_skip.h's former constants)");
    Why(f.count);
    Why(f.skip);
    // W: both levers write SPassBlock vt[13] only: the grant is that slot, 8 bytes.
    Check(f.countSlot.data() == img.p + 0xb96b0 + 13 * 8 && f.countSlot.size() == 8 &&
              f.r.slot.data() == img.p + 0xb96b0 + 13 * 8 && f.r.slot.size() == 8,
          "S7b FX Apply W: the FxApplyCount and FxApplySkip grants are SPassBlock vt[13], 8 bytes, nothing else");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    Fx f;
    RunFx(img, f);
    Check(!f.count && !f.skip && AnalysedFx(f.r), "S7b FX Apply M0: dx11backend restamped: same places");
  }
  // M1: Apply (vt[13] retargeted), ApplyRenderStateBlock (its three calls), the pass record evaluator moved.
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::DX_fxApply, rg::kSig_DX_fxApply, "Apply (vt[13] retargeted)"},
      {rg::DX_fxRenderStateBlock, rg::kSig_DX_fxRenderStateBlock, "ApplyRenderStateBlock (its three calls)"},
      {rg::DX_fxPassRecords, rg::kSig_DX_fxPassRecords, "the pass record evaluator"},
  };
  for (const MoveCase& m : moves) {
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t cave = MoveAll(img, Hint(m.dep), m.sig);
    Fx f;
    RunFx(img, f);
    const bool where = m.dep != rg::DX_fxApply || (f.countApply == cave && f.r.apply == cave);
    Check(cave && !f.count && !f.skip && where &&
              AnalysedFx(f.r, m.dep == rg::DX_fxApply ? cave : 0x65850),
          (std::string("S7b FX Apply M1: ") + m.what + " moved: found there, both levers ready").c_str());
    Why(f.count);
    Why(f.skip);
  }
  // M2: one hashed byte of a relied-on function: refused, naming it.
  struct ByteCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    bool count;  // FxApplyCount rests on it too
  };
  const ByteCase bytes[] = {
      {rg::DX_fxApply, rg::kSig_DX_fxApply, true},
      {rg::DX_fxRenderStateBlock, rg::kSig_DX_fxRenderStateBlock, true},
      {rg::DX_fxStateRecords, rg::kSig_DX_fxStateRecords, false},
      {rg::DX_drawIndirect, rg::kSig_DX_drawIndirect, false},
  };
  for (const ByteCase& b : bytes) {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[Hint(b.dep) + Unmasked(b.sig, b.sig.len / 2)] ^= 0x01;
    Fx f;
    RunFx(img, f);
    const char* id = rg::kDeps[b.dep].id;
    Check(f.skip && strstr(f.skip, id) && (b.count ? f.count && strstr(f.count, id) : !f.count),
          (std::string("S7b FX Apply M2: a hashed byte of ") + id + ": refused, naming it" +
           (b.count ? " (both levers)" : " (FxApplySkip only)"))
              .c_str());
    Why(f.skip);
  }
  {
    // The leaves: the renderer getter, the UAV setter, the type map (no .pdata: their masked bytes).
    const uint32_t leaves[] = {0x15da0 + 1, 0x1a590 + 4, 0x5e210 + 0};
    int refused = 0;
    for (uint32_t at : leaves) {
      Image img;
      img.Load(L"dx11backend.dll");
      img.p[at] ^= 0x01;
      Fx f;
      RunFx(img, f);
      refused += !f.count && f.skip && strstr(f.skip, "differs") != nullptr;
      if (!f.skip) printf("     leaf 0x%x changed and not refused\n", at);
    }
    Check(refused == 3, "S7b FX Apply M2: one byte of each leaf (getter, UAV setter, type map): FxApplySkip refused, "
                        "FxApplyCount untouched");
  }
  {
    // drawIndirect's switch table: one entry pointing elsewhere (the hash masks it; the relative hash does not).
    Image img;
    img.Load(L"dx11backend.dll");
    const resolve::FnSig& s = rg::kSig_DX_drawIndirect;
    uint32_t at = 0;
    for (uint16_t i = 0; i < s.maskCount; ++i)  // the last image-relative mask: the table's last entry
      if (s.masks[i].kind == 4) at = Hint(rg::DX_drawIndirect) + s.masks[i].at;
    if (at) *reinterpret_cast<uint32_t*>(img.p + at) += 4;
    Fx f;
    RunFx(img, f);
    Check(at && f.skip && strstr(f.skip, "switch"), "S7b FX Apply M2: a drawIndirect switch-table entry moved: refused");
    Why(f.skip);
  }
  {
    // ApplyPassBlock no longer calling the verified ApplyShaderBlock at the first site: refused.
    Image img;
    img.Load(L"dx11backend.dll");
    const uint32_t call = Hint(rg::DX_applyPassBlock) + static_cast<uint32_t>(rg::kDeps[rg::DX_fxApbAsb].at);
    int32_t d;
    memcpy(&d, img.p + call + 1, 4);
    d += 0x10;
    memcpy(img.p + call + 1, &d, 4);
    Fx f;
    RunFx(img, f);
    Check(call && !f.count && f.skip != nullptr,
          "S7b FX Apply: ApplyPassBlock's ApplyShaderBlock call retargeted: FxApplySkip refused");
    Why(f.skip);
  }
}

// ---------------------------------------------------------------------------
// GraphicsCore: the SimplePassData pass
// ---------------------------------------------------------------------------

const char* Pass(Image& img, resolve::Grant* g, uint32_t* thunk, std::string* line) {
  resolve::Engine e(rg::kManifest);
  const char* why = fwdreccount::ResolvePassIn(e, img.p, static_cast<uintptr_t>(img.Nt()->OptionalHeader.ImageBase),
                                               &fwdreccount::RawSlot, g, thunk);
  return why ? (*line = why).c_str() : nullptr;
}

// 2.9.33's places, where the installed build has them.
constexpr rstest::Place kFwThunk{rg::kGraphicsCore, 0xa9ec0}, kFwVt{rg::kGraphicsCore, 0xd9fc0};

void ForwardPass() {
  {
    Image img;
    if (!img.Load(L"GraphicsCore.dll")) {
      Check(false, "S7b: GraphicsCore.dll mapped");
      return;
    }
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(!why && thunk == kFwThunk && g.data() == img.p + kFwVt + 19 * 8 && g.size() == 8,
          "S7b forward pass: installed GraphicsCore: SimplePassData vtable by RTTI (0xd9fc0), slot 19 = the verified "
          "thunk 0xa9ec0 (2.9.30's 0xa9ed0 moved: why ForwardRecCount / ForwardSplit did not start), the execute body "
          "by hash; every learnt offset the compiled one; W: the grant is vt[19], 8 bytes");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5a5au;
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    Check(!Pass(img, &g, &thunk, &line) && thunk == kFwThunk, "S7b forward pass M0: GraphicsCore restamped: same thunk");
  }
  {
    // M1: the execute body moved (the thunk's jmp follows): found there, the slot still the thunk.
    Image img;
    img.Load(L"GraphicsCore.dll");
    int callers = 0;
    const uint32_t cave = MoveAll(img, Hint(rg::GC_simplePassExec), rg::kSig_GC_simplePassExec, &callers);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(cave && callers >= 1 && !why && thunk == kFwThunk,
          "S7b forward pass M1: the execute body moved (thunk retargeted): found there, ready");
    Why(why);
  }
  {
    // The slot pointing at another thunk of the same shape (not the execute body's): refused.
    Image img;
    img.Load(L"GraphicsCore.dll");
    const uint64_t pref = img.Nt()->OptionalHeader.ImageBase;
    uint64_t v;
    memcpy(&v, img.p + kFwVt + 19 * 8, 8);
    v += 0x10;
    memcpy(img.p + kFwVt + 19 * 8, &v, 8);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "not a verified thunk") && pref,
          "S7b forward pass: slot 19 pointing elsewhere: refused (the start-failure check, by content now)");
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    img.p[Hint(rg::GC_simplePassExec) + Unmasked(rg::kSig_GC_simplePassExec, 0x100)] ^= 0x01;
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "gc.simplePass.execute"), "S7b forward pass M2: a hashed byte of the execute body: refused");
    Why(why);
  }
  struct FieldCase {
    uint16_t dep;
    int32_t value;
    const char* name;
  };
  const FieldCase shifts[] = {
      {rg::GC_spDataOffset, 0x78, "data offset is not 0x70"},
      {rg::GC_spResOffset, 0x50, "resource offset is not 0x48"},
      {rg::GC_spVectors, 0x440, "item vectors are not at 0x438"},
      {rg::GC_spWireframe, 0x5ae, "first toggle is not at 0x5ac"},
      {rg::GC_spNodeIndex, 0x3a, "node index offset is not 0x38"},
  };
  for (const FieldCase& f : shifts) {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    const int n = SetField(img, clean, f.dep, f.value);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(n >= 1 && why && strstr(why, f.name),
          (std::string("S7b forward pass M3: ") + rg::kDeps[f.dep].id + " shifted in every use: learnt, refused (" +
           f.name + ")")
              .c_str());
    Why(why);
  }
  {
    Image img;
    img.Load(L"GraphicsCore.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kGraphicsCore, img.p, false);
    SetField(img, clean, rg::GC_spWireframe, 0x5b0, 1);
    resolve::Grant g;
    uint32_t thunk = 0;
    std::string line;
    const char* why = Pass(img, &g, &thunk, &line);
    Check(why && strstr(why, "gc.simplePass.wireframe"), "S7b forward pass M3b: a toggle offset in one use only: refused");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// dx11backend: the forward counter's renderer reads
// ---------------------------------------------------------------------------

const char* Renderer(Image& img, std::string* line) {
  resolve::Engine e(rg::kManifest);
  const char* why = fwdreccount::RendererIn(e, img.p, nullptr);
  return why ? (*line = why).c_str() : nullptr;
}

void ForwardRenderer() {
  {
    Image img;
    img.Load(L"dx11backend.dll");
    std::string line;
    resolve::Engine e(rg::kManifest);
    const char* why = fwdreccount::RendererIn(e, img.p, reinterpret_cast<void* const*>(img.p + 0xb2a60));
    Check(!why && e.Dep(rg::DX_rendererFbGetter).rva == 0x15d60 && e.Dep(rg::DX_rendererVpGetter).rva == 0x17010,
          "S7b forward renderer: DX11Renderer vt[54] (0x15d60) / vt[40] (0x17010) by their exact bytes, +0xd4 / "
          "+0x2120 learnt from drawIndirect (= the former fixed checks)");
    Why(why);
    const char* other = fwdreccount::RendererIn(e, img.p, reinterpret_cast<void* const*>(img.p + 0xb2a60 + 8));
    Check(other && strstr(other, "not DX11Renderer"), "S7b forward renderer: another vtable than DX11Renderer's: refused");
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    img.p[0x15d60 + 5] ^= 0x01;  // vt[54]: the +0xc8 read
    std::string line;
    const char* why = Renderer(img, &line);
    Check(why && strstr(why, "dx.renderer.frameBufferGetter"), "S7b forward renderer M2: one byte of vt[54]: refused");
    Why(why);
  }
  {
    Image img;
    img.Load(L"dx11backend.dll");
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kdx11backend, img.p, false);
    const int n = SetField(img, clean, rg::DX_rendererFlags, 0xd8);
    std::string line;
    const char* why = Renderer(img, &line);
    Check(n == 1 && why && strstr(why, "flags are not at 0xd4"),
          "S7b forward renderer M3: drawIndirect's +0xd4 read shifted: learnt, refused");
    Why(why);
  }
}

// ---------------------------------------------------------------------------
// The payload path on the loader-mapped modules
// ---------------------------------------------------------------------------

void Payload() {
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE gc = dcsinstall::LoadBinary(L"GraphicsCore.dll");
  if (dx && gc) {
    auto* d = reinterpret_cast<uint8_t*>(dx);
    resolve::Grant slot;
    uint32_t apply = 0;
    const char* a = fxapply::Check(d, &slot, &apply);
    const std::string as = a ? a : "";
    resolve::Grant g19;
    const char* b = fwdreccount::VerifyBuild(reinterpret_cast<uint8_t*>(gc), &g19);
    const std::string bs = b ? b : "";
    const char* c;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      c = fwdreccount::RendererIn(resolve::payload::Get(), d, nullptr);
    }
    Check(!a && apply == 0x65850 && slot.data() == d + 0xb96b0 + 13 * 8 && !b &&
              g19.data() == reinterpret_cast<uint8_t*>(gc) + kFwVt + 19 * 8 && !c,
          "S7b: on the loader-mapped dx11backend and GraphicsCore the payload's engine readies FxApplyCount, "
          "ForwardPass (relocated slot 19 = the verified thunk) and ForwardRenderer; the grants are the two slots");
    if (a) Why(as.c_str());
    if (b) Why(bs.c_str());
    Why(c);
  } else {
    Check(false, "S7b: dx11backend and GraphicsCore loaded (payload)");
  }
  if (gc) FreeLibrary(gc);
  if (dx) FreeLibrary(dx);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7b (FX Apply levers, forward pass counters)");
  } else {
    FxApply();
    ForwardPass();
    ForwardRenderer();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7btest

// ===================================================================================================
// S7c
// ===================================================================================================
// Offline tests for update-robust S7c: the terrain-side developer counters found by content (slot_resolve.h).
//   TerrainCount / TerrainItems / TerrainItemsIndirect  terrain_count.h, terrain_items.h (render-stage slots)
//   TerrainPhases                                       terrain_phases.h (the update hooked, not timed)
//   EmptySkip / EmptySkipCaller / EmptyOracleItems      empty_skip_live.h, empty_live.h
//   MotionDrain / MotionMip / MotionSpatial             motion_probes.h
//
// On private copies of the installed DLLs (rstest::Image; the install is only read):
//   identity  every lever Ready, every function at the analysed place (2.9.33 = 2.9.32 code), each header's
//             ResolveIn accepts; M0 restamp: the same; M1 a hooked slot function or a callee moved (pointers, callers
//             and .pdata follow): found at its new place; M2 one hashed byte changed: refused, the line names the
//             dependency; M3 a layout value the hook reads (hasInstances' table offset, a phase store displacement, a
//             switch-table entry) changed: refused; Z the zone check's decoder anchor not found: every kWrite
//             dependency of edterrainGraphics41 is Forbidden and the terrain levers refuse (the protection never
//             depends on finding the helper), while the dx11backend / Visualizer probes still resolve;
//   W         the writes go only to the verified slots (8-byte grants); a write past them is a ledger violation.
// Then the payload path on the loader-mapped modules. Included from test_main.cpp after robust_s6_test.h.


namespace rs7ctest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;

void Why(const char* why) {
  if (why && *why) printf("     %s\n", why);
}

struct Imgs {
  Image etg, dx, vis;
  bool ok = false;
  Imgs() { ok = etg.Load(L"edterrainGraphics41.dll") && dx.Load(L"dx11backend.dll") && vis.Load(L"Visualizer.dll"); }
  void Bases(const uint8_t** b) const {
    for (uint8_t m = 0; m < rg::kModuleCount; ++m) b[m] = nullptr;
    b[rg::kedterrainGraphics41] = etg.p, b[rg::kdx11backend] = dx.p, b[rg::kVisualizer] = vis.p;
  }
};

// Every S7c header's resolution in a fresh engine; "" when all accept, else the first refusal (prefixed).
std::string All(Imgs& im, bool items = true) {
  resolve::Engine e(rg::kManifest);
  const uint8_t* b[rg::kModuleCount];
  im.Bases(b);
  slotres::Slot s;
  if (const char* w = terrcount::ResolveIn(e, im.etg.p, &s)) return std::string("terrcount: ") + w;
  if (items) {
    titem::Slots ts;
    const std::string w = titem::ResolveIn(e, im.etg.p, im.dx.p, true, &ts);
    if (!w.empty()) return "titem: " + w;
  }
  const std::string wp = tphase::ResolveIn(e, im.etg.p, &s);
  if (!wp.empty()) return "tphase: " + wp;
  if (const char* w = eolive::ItemsResolveIn(e, im.etg.p, &s)) return std::string("itemt: ") + w;
  if (const char* w = eskiplive::ResolveIn(e, im.etg.p, &s)) return std::string("eskip: ") + w;
  for (const mprobe::Probe& p : mprobe::g_probes)
    if (const char* w = mprobe::ResolveIn(e, p, b, &s)) return std::string("mprobe ") + p.name + ": " + w;
  std::string line;
  if (const char* w = slotres::Lever(e, rg::kLeverEmptySkipCaller, b, &line)) return std::string("caller: ") + w;
  return "";
}

const uint16_t kFns[] = {rg::ETG_terrRender,       rg::ETG_metaMaterialRender, rg::ETG_instancerRender,
                         rg::ETG_instancerGate,    rg::DX_rendererIndirect,    rg::ETG_im2HasInstances,
                         rg::ETG_im2ArgsEntry,     rg::ETG_terrainUpdate,      rg::ETG_terrainUpdateBody,
                         rg::ETG_terrainUpdateTail, rg::ETG_spatialCall,        rg::DX_mipFinalizeCall,
                         rg::VIS_taskDrainCall};

void Identity() {
  {
    Imgs im;
    if (!im.ok) {
      Check(false, "S7c: edterrainGraphics41 / dx11backend / Visualizer mapped");
      return;
    }
    const std::string w = All(im);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
    e.ResolveModule(rg::kdx11backend, im.dx.p, false);
    e.ResolveModule(rg::kVisualizer, im.vis.p, false);
    bool atHints = true;
    for (uint16_t d : kFns) atHints = atHints && e.Dep(d).state == resolve::State::Verified && e.Dep(d).rva == Hint(d);
    bool ready = true;
    for (uint16_t l : {rg::kLeverTerrainCount, rg::kLeverTerrainItems, rg::kLeverTerrainItemsIndirect,
                       rg::kLeverTerrainPhases, rg::kLeverEmptySkip, rg::kLeverEmptySkipCaller,
                       rg::kLeverEmptyOracleItems, rg::kLeverMotionDrain, rg::kLeverMotionMip, rg::kLeverMotionSpatial})
      ready = ready && e.Lever(l).ready;
    Check(w.empty() && atHints && ready,
          "S7c identity: installed DLLs: the ten levers Ready, the thirteen slot functions at the analysed places "
          "(vtables by RTTI, masked hashes, the two InstanceManager2 leaves byte-exact, vt[37]'s switch table, the drain "
          "thunk's import), every header's resolution accepts");
    Why(w.c_str());
  }
  {
    Imgs im;
    im.etg.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.dx.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.vis.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    const std::string w = All(im);
    Check(w.empty(), "S7c M0: the three modules restamped (the old TerrainItems / TerrainPhases gate 0x6afebe5e "
                     "would refuse): still found and verified");
    Why(w.c_str());
  }
}

void Moves() {
  struct MoveCase {
    uint16_t dep;
    const resolve::FnSig& sig;
    const char* what;
  };
  const MoveCase moves[] = {
      {rg::ETG_terrRender, rg::kSig_ETG_terrRender, "TerrainRenderable::render (slot 6)"},
      {rg::ETG_instancerRender, rg::kSig_ETG_instancerRender, "MetaMaterial_Instancer2 vt[8]"},
      {rg::ETG_terrainUpdateTail, rg::kSig_ETG_terrainUpdateTail, "the terrain update's tail (by call)"},
      {rg::ETG_spatialCall, rg::kSig_ETG_spatialCall, "the build-spatial lambda (slot 2)"},
  };
  for (const MoveCase& m : moves) {
    Imgs im;
    const uint32_t cave = MoveAll(im.etg, Hint(m.dep), m.sig);
    const std::string w = All(im);
    resolve::Engine e(rg::kManifest);
    e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
    Check(cave && w.empty() && e.Dep(m.dep).rva == cave,
          (std::string("S7c M1: ") + m.what + " moved: found at its new place, every lever verified").c_str());
    Why(w.c_str());
  }
  {
    Imgs im;
    const uint32_t cave = MoveAll(im.dx, Hint(rg::DX_mipFinalizeCall), rg::kSig_DX_mipFinalizeCall);
    const std::string w = All(im);
    Check(cave && w.empty(), "S7c M1: dx11backend's mip finalize lambda moved: found, verified");
    Why(w.c_str());
  }
}

// One mutation; the refusal must come from `who` and name `needle`.
void Refused(const char* what, const char* needle, void (*mutate)(Imgs&)) {
  Imgs im;
  mutate(im);
  const std::string w = All(im);
  Check(!w.empty() && w.find(needle) != std::string::npos, what);
  Why(w.c_str());
}

void Mutations() {
  Refused("S7c M2: a hashed byte of the terrain update body changed: TerrainPhases refused, the line names it",
          "etg.terrainGraphicsImpl4.updateBody", [](Imgs& im) {
            im.etg.p[Hint(rg::ETG_terrainUpdateBody) + Unmasked(rg::kSig_ETG_terrainUpdateBody, 0x80)] ^= 0x01;
          });
  Refused("S7c M2: a hashed byte of TerrainRenderable::render changed: refused, the line names it",
          "etg.terrainRenderable.render", [](Imgs& im) {
            im.etg.p[Hint(rg::ETG_terrRender) + Unmasked(rg::kSig_ETG_terrRender, 0x30)] ^= 0x01;
          });
  Refused("S7c M2: a hashed byte of the mip finalize lambda changed: its probe refused, named",
          "dx.decMipmapFinalize.call", [](Imgs& im) {
            im.dx.p[Hint(rg::DX_mipFinalizeCall) + Unmasked(rg::kSig_DX_mipFinalizeCall, 0x10)] ^= 0x01;
          });
  // M3: layout values the hooks read.
  Refused("S7c M3: hasInstances reads its (v, sub) table at +0xe8 instead of +0xe0: EmptySkip refused (leaf differs)",
          "etg.instanceManager2.hasInstances", [](Imgs& im) {
            uint8_t* p = im.etg.p + Hint(rg::ETG_im2HasInstances);
            for (int i = 0; i < 40; ++i)
              if (p[i] == 0x49 && p[i + 1] == 0x8b && p[i + 2] == 0x81 && p[i + 3] == 0xe0) {
                p[i + 3] = 0xe8;
                break;
              }
          });
  Refused("S7c M3: the update stores phase B's duration at another offset (+0x18f0 -> +0x18f8): TerrainPhases refused",
          "etg.terrainGraphicsImpl4.updateBody", [](Imgs& im) {
            uint8_t* p = im.etg.p + Hint(rg::ETG_terrainUpdateBody);
            const uint32_t n = rg::kSig_ETG_terrainUpdateBody.len;
            for (uint32_t i = 0; i + 9 <= n; ++i)  // movsd [r14+0x18f0], xmm0
              if (p[i] == 0xf2 && p[i + 1] == 0x41 && p[i + 2] == 0x0f && p[i + 3] == 0x11 && p[i + 5] == 0xf0 &&
                  p[i + 6] == 0x18 && p[i + 7] == 0 && p[i + 8] == 0) {
                p[i + 5] = 0xf8;
                break;
              }
          });
  Refused("S7c M3: a case of DX11Renderer vt[37]'s switch table points elsewhere: TerrainItems' indirect hook refused",
          "switch table", [](Imgs& im) {
            const resolve::FnSig& s = rg::kSig_DX_rendererIndirect;
            for (uint16_t i = s.maskCount; i-- > 0;)
              if (s.masks[i].kind == 4) {
                uint32_t v;
                memcpy(&v, im.dx.p + Hint(rg::DX_rendererIndirect) + s.masks[i].at, 4);
                v += 4;
                memcpy(im.dx.p + Hint(rg::DX_rendererIndirect) + s.masks[i].at, &v, 4);
                break;
              }
          });
  Refused("S7c M3: the drain thunk jumps through another import slot: its probe refused",
          "make_render_thread_tasks", [](Imgs& im) {
            int32_t d;
            uint8_t* p = im.vis.p + Hint(rg::VIS_taskDrainCall) + 11;
            memcpy(&d, p, 4);
            d += 8;
            memcpy(p, &d, 4);
          });
}

// Z: the zone check cannot be located (its decoder anchor's .pdata extent shortened by one byte in the private copy:
// no byte of the check itself is changed, not even here): every kWrite dependency of edterrainGraphics41 is Forbidden,
// so every terrain lever refuses; the other modules' probes are unaffected.
bool HideAnchor(Image& img, uint32_t fn) {
  const IMAGE_DATA_DIRECTORY& dd = img.Nt()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  auto* rf = reinterpret_cast<IMAGE_RUNTIME_FUNCTION_ENTRY*>(img.p + dd.VirtualAddress);
  for (size_t i = 0; i < dd.Size / sizeof(*rf); ++i)
    if (rf[i].BeginAddress == fn) {
      rf[i].EndAddress -= 1;
      return true;
    }
  return false;
}
void Zone() {
  Imgs im;
  const bool hidden = HideAnchor(im.etg, Hint(rg::ETG_zoneDecoder));
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kedterrainGraphics41, im.etg.p, false);
  bool forbidden = true;
  for (uint16_t d : {rg::ETG_terrRender, rg::ETG_metaMaterialRender, rg::ETG_instancerRender, rg::ETG_im2HasInstances,
                     rg::ETG_terrainUpdate, rg::ETG_spatialCall})
    forbidden = forbidden && e.Dep(d).state == resolve::State::Forbidden;
  const uint8_t* b[rg::kModuleCount];
  im.Bases(b);
  slotres::Slot s;
  int refused = 0;
  std::string first;
  auto note = [&](const char* w) {
    if (w && *w) {
      ++refused;
      if (first.empty()) first = w;
    }
  };
  {
    resolve::Engine x(rg::kManifest);
    note(terrcount::ResolveIn(x, im.etg.p, &s));
    titem::Slots ts;
    note(titem::ResolveIn(x, im.etg.p, im.dx.p, false, &ts).c_str());
    note(tphase::ResolveIn(x, im.etg.p, &s).c_str());
    note(eolive::ItemsResolveIn(x, im.etg.p, &s));
    note(eskiplive::ResolveIn(x, im.etg.p, &s));
    note(mprobe::ResolveIn(x, mprobe::g_probes[2], b, &s));
  }
  resolve::Engine y(rg::kManifest);
  const bool othersOk = !mprobe::ResolveIn(y, mprobe::g_probes[0], b, &s) && !mprobe::ResolveIn(y, mprobe::g_probes[1], b, &s);
  Check(hidden && forbidden && refused == 6 && first.find("forbidden") != std::string::npos && othersOk,
        "S7c Z: the zone check's decoder not found: every hooked / timed edterrainGraphics41 function Forbidden, all six "
        "terrain instruments refuse; the Visualizer / dx11backend probes still resolve");
  Why(first.c_str());
}

// W: the slots written are exactly the verified 8-byte grants (recording write path on a private image).
std::vector<void**> g_hooked;
bool RecordHook(void** slot, void*, void**) {
  g_hooked.push_back(slot);
  return true;
}
void Ledger() {
  Imgs im;
  auto* savedHook = resolve::ledger::g_hookSlot;
  resolve::ledger::g_hookSlot = &RecordHook;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  g_hooked.clear();
  resolve::Engine e(rg::kManifest);
  titem::Slots ts;
  slotres::Slot ph, has;
  const bool resolved = titem::ResolveIn(e, im.etg.p, im.dx.p, true, &ts).empty() &&
                        tphase::ResolveIn(e, im.etg.p, &ph).empty() && !eskiplive::ResolveIn(e, im.etg.p, &has);
  bool hooked = resolved;
  for (const slotres::Slot* x : {&ts.terr, &ts.mat, &ts.inst, &ts.ind, &ph, &has})
    hooked = hooked && slotres::Hook(*x, reinterpret_cast<void*>(&RecordHook), nullptr);
  const uint8_t* want[] = {
      im.etg.p + e.Dep(rg::ETG_terrRenderableVtbl).rva + 6 * 8, im.etg.p + e.Dep(rg::ETG_metaMaterialVtbl).rva + 8 * 8,
      im.etg.p + e.Dep(rg::ETG_instancerVtbl).rva + 8 * 8,      im.dx.p + e.Dep(rg::DX_rendererVtbl).rva + 37 * 8,
      im.etg.p + e.Dep(rg::ETG_terrainImplVtbl).rva + 2 * 8,    im.etg.p + e.Dep(rg::ETG_periphLodVtbl).rva + 30 * 8};
  bool exact = g_hooked.size() == 6;
  for (size_t i = 0; exact && i < 6; ++i) exact = reinterpret_cast<const uint8_t*>(g_hooked[i]) == want[i];
  const bool sized = ts.terr.grant.size() == 8 && has.grant.size() == 8 && ph.grant.size() == 8;
  const bool outside = !resolve::ledger::Check(want[0] + 8, 8);  // the next slot: no grant
  const bool emptyRefused = !slotres::Hook(slotres::Slot{}, reinterpret_cast<void*>(&RecordHook), nullptr);
  const uint64_t violations = resolve::ledger::g_violations.load();
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  resolve::ledger::g_hookSlot = savedHook;
  Check(resolved && hooked && exact && sized && outside && emptyRefused && violations == 1,
        "S7c W: the six slots written are exactly the verified vtable entries (8-byte grants); a write past them is a "
        "ledger violation, an empty slot writes nothing");
}

// The payload path on the loader-mapped modules (relocated pointers).
void Payload() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll");
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE vis = dcsinstall::LoadBinary(L"Visualizer.dll");
  if (etg && dx && vis) {
    std::string line;
    bool ready = true;
    for (uint16_t l : {rg::kLeverTerrainCount, rg::kLeverTerrainItems, rg::kLeverTerrainItemsIndirect,
                       rg::kLeverTerrainPhases, rg::kLeverEmptySkip, rg::kLeverEmptySkipCaller,
                       rg::kLeverEmptyOracleItems, rg::kLeverMotionDrain, rg::kLeverMotionMip, rg::kLeverMotionSpatial}) {
      const char* w = slotres::PayloadLever(l, &line);
      if (w) Why(w);
      ready = ready && !w;
    }
    const slotres::Slot s = slotres::PayloadAt(rg::ETG_terrRender);
    Check(ready && s.ok() && s.fn == reinterpret_cast<uint8_t*>(etg) + Hint(rg::ETG_terrRender),
          "S7c: on the loader-mapped edterrainGraphics41 / dx11backend / Visualizer the payload's engine verifies the "
          "ten levers (relocated vtables), TerrainRenderable vt[6] at its place");
  } else {
    Check(false, "S7c: edterrainGraphics41, dx11backend and Visualizer loaded (payload)");
  }
  for (HMODULE h : {etg, dx, vis})
    if (h) FreeLibrary(h);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7c (terrain counters, empty skip, motion probes)");
  } else {
    Identity();
    Moves();
    Mutations();
    Zone();
    Ledger();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7ctest

// ===================================================================================================
// S7d
// ===================================================================================================
// Offline tests for update-robust S7d: G-buffer batching's build check (gb_batch.h VerifyBuild / SetupEnv, also the
// G-buffer recorder's environment and the counters' ModelDesc classes) found by content, kLeverGBufferBatch:
//   NGModel     draw's slot helper call site, animated uniforms and texture loop (by call, masked hashes)
//   dx11backend DX11Shader vt[27] (masked leaf) and the pRenderApi import it reads, SShaderResourceGlobalVariable
//               vt[31] SetResource (leaf), the renderer getters and fields (the forward renderer's)
//   ModelDesc   the five property classes by RTTI, each vt[9] (leaf, tail jump masked), the keyframe evaluators
// On private copies of the installed DLLs: identity (the analysed places), M0 restamp, M1 the animated uniforms
// moved (found there), M2 a hashed / leaf byte changed (refused, naming it), M3 the renderer's +0xd4 read shifted and
// vt[27]'s import operand retargeted (refused), W the lever grants nothing (S7d's dependencies are read-only).
// Then the payload path on the loader-mapped modules.

namespace rs7dtest {

namespace rg = resolve::gen;
using rstest::Image;
using rstest::Unmasked;
using rw1btest::Hint;
using rw1btest::MoveAll;

void Why(const char* why) {
  if (why && *why) printf("     %s\n", why);
}

struct Imgs {
  Image ng, dx, md;
  bool ok = false;
  Imgs() { ok = ng.Load(L"NGModel.dll") && dx.Load(L"dx11backend.dll") && md.Load(L"ModelDesc.dll"); }
};

std::string Resolve(Imgs& im, gbbatch::Places* p = nullptr) {
  resolve::Engine e(rg::kManifest);
  gbbatch::Places q;
  const char* why = gbbatch::ResolveIn(e, im.ng.p, im.dx.p, im.md.p, p ? p : &q);
  return why ? why : "";
}

bool Analysed(const gbbatch::Places& p) {
  const uint32_t props[gbbatch::kPropClasses] = {0x44138, 0x441a0, 0x44208, 0x44270, 0x440d0};
  bool ok = p.globals == Hint(rg::NG_globals) && p.evalAnim == 0xeb60 && p.setResource == 0x61ca0 &&
            p.renderApi == 0xb0898 && p.shaderSb == 0x1fe70 && p.fbGetter == 0x15d60 && p.vpGetter == 0x17010 &&
            p.rendererVtbl == Hint(rg::DX_rendererVtbl);
  for (int c = 0; c < gbbatch::kPropClasses; ++c) ok = ok && p.prop[c] == props[c];
  return ok;
}

void Identity() {
  {
    Imgs im;
    gbbatch::Places p;
    const std::string w = Resolve(im, &p);
    Check(im.ok && w.empty() && Analysed(p),
          "S7d identity: installed NGModel / dx11backend / ModelDesc: GBufferBatch Ready, every place the analysed one "
          "(animated uniforms 0xeb60, SetResource 0x61ca0, pRenderApi 0xb0898, vt[27] 0x1fe70, getters 0x15d60 / "
          "0x17010, the five ModelDesc vtables) = the former fixed RVAs");
    Why(w.c_str());
  }
  {
    Imgs im;
    im.ng.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.dx.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    im.md.Nt()->FileHeader.TimeDateStamp ^= 0x5a5a5au;
    gbbatch::Places p;
    const std::string w = Resolve(im, &p);
    Check(w.empty() && Analysed(p), "S7d M0: the three modules restamped: same places");
    Why(w.c_str());
  }
  // Every kLeaves entry of the lever is a dx11backend one (ResolveIn compares them against the dx11backend image).
  bool dxOnly = true;
  const resolve::Lever& l = rg::kLevers[rg::kLeverGBufferBatch];
  for (uint16_t k = 0; k < l.count; ++k)
    for (const resolve::LeafBytes* f = rg::kLeaves; f->dep != resolve::kNoDep; ++f)
      if (f->dep == static_cast<int16_t>(l.deps[k])) dxOnly = dxOnly && rg::kDeps[l.deps[k]].module == rg::kdx11backend;
  Check(dxOnly, "S7d: the lever's exact leaves are all dx11backend's");
}

void Moves() {
  Imgs im;
  int callers = 0;
  const uint32_t cave = MoveAll(im.ng, Hint(rg::NG_gbbEvalAnim), rg::kSig_NG_gbbEvalAnim, &callers);
  gbbatch::Places p;
  const std::string w = Resolve(im, &p);
  Check(cave && callers >= 1 && w.empty() && p.evalAnim == cave,
        "S7d M1: the animated uniforms moved (draw's call follows): found at the new place");
  Why(w.c_str());
}

void Refused(const char* what, const char* needle, void (*mutate)(Imgs&)) {
  Imgs im;
  mutate(im);
  const std::string w = Resolve(im);
  Check(!w.empty() && w.find(needle) != std::string::npos, what);
  Why(w.c_str());
}

void Mutations() {
  Refused("S7d M2: a hashed byte of the animated uniforms changed: refused, the line names it", "ng.draw.evalAnimated",
          [](Imgs& im) { im.ng.p[Hint(rg::NG_gbbEvalAnim) + Unmasked(rg::kSig_NG_gbbEvalAnim, 0x20)] ^= 0x01; });
  Refused("S7d M2: a hashed byte of the texture loop changed: refused", "ng.draw.textureLoop",
          [](Imgs& im) { im.ng.p[Hint(rg::NG_gbbTexLoop) + Unmasked(rg::kSig_NG_gbbTexLoop, 0x30)] ^= 0x01; });
  Refused("S7d M2: SetResource's store changed: refused, the line names it",
          "dx.fx.shaderResourceVariable.setResource", [](Imgs& im) { im.dx.p[0x61ca0 + 1] ^= 0x01; });
  Refused("S7d M2: DX11Shader vt[27]'s +0x2120 flag test changed: refused", "dx.shader.structuredBufferSlot",
          [](Imgs& im) { im.dx.p[0x1fe7a + 4] ^= 0x01; });
  Refused("S7d M2: AnimatedProperty<Vec3f> vt[9] changed: refused", "md.prop2.evaluate",
          [](Imgs& im) { im.md.p[0xa880 + 7] ^= 0x08; });
  Refused("S7d M2: a ModelDesc keyframe leaf changed: refused", "md.prop0.keyframes",
          [](Imgs& im) { im.md.p[0xcd40 + Unmasked(rg::kSig_MD_prop0Keys, 0x10)] ^= 0x01; });
  Refused("S7d M2: the Vec4f keyframe evaluator (hashed) changed: refused", "md.prop3.keyframes",
          [](Imgs& im) { im.md.p[0xcf00 + Unmasked(rg::kSig_MD_prop3Keys, 0x40)] ^= 0x01; });
  Refused("S7d M2: a property class's RTTI gone: refused", "md.prop4.vtable", [](Imgs& im) {
    // The class name inside its type descriptor (".?AVArgumentProperty@model@@").
    const char kName[] = ".?AVArgumentProperty@model@@";
    const auto* nt = im.md.Nt();
    for (uint32_t o = 0x1000; o + sizeof(kName) < nt->OptionalHeader.SizeOfImage; ++o)
      if (memcmp(im.md.p + o, kName, sizeof(kName)) == 0) im.md.p[o + 4] = 'X';
  });
  {
    Imgs im;
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kdx11backend, im.dx.p, false);
    const int n = rw1btest::SetField(im.dx, clean, rg::DX_rendererFlags, 0xd8);
    const std::string w = Resolve(im);
    Check(n == 1 && w.find("+0xd4 / +0x2120 fields moved") != std::string::npos,
          "S7d M3: drawIndirect's +0xd4 read shifted: learnt, refused");
    Why(w.c_str());
  }
  {
    Imgs im;
    int32_t d = 0;
    memcpy(&d, im.dx.p + 0x1fe70 + 3, 4);
    d += 8;  // the next import slot
    memcpy(im.dx.p + 0x1fe70 + 3, &d, 4);
    const std::string w = Resolve(im);
    Check(w.find("does not read renderer.dll's pRenderApi") != std::string::npos,
          "S7d M3: DX11Shader vt[27] reads another import: refused");
    Why(w.c_str());
  }
}

void Ledger() {
  bool readOnly = true;
  for (uint16_t i = rg::NG_gbbSbCall; i <= rg::MD_prop4Eval; ++i) readOnly = readOnly && !(rg::kDeps[i].flags & resolve::kWrite);
  Imgs im;
  resolve::ledger::Reset();
  resolve::ledger::g_on = true;
  const bool outside = !resolve::ledger::Check(im.dx.p + 0x61ca0, 8);  // SetResource: no grant
  const uint64_t violations = resolve::ledger::g_violations.load();
  resolve::ledger::g_on = false;
  resolve::ledger::Reset();
  Check(readOnly && outside && violations == 1,
        "S7d W: the S7d dependencies carry no write flag; a write to SetResource is a ledger violation");
}

// The payload path on the loader-mapped modules (relocated pointers): the payload's engine resolves the lever. (The
// whole gbbatch::VerifyBuild also compares slots other suites of the full run hook in the shared NGModel; it runs in
// gb_batch_test.h's BuildChecks before those.)
void Payload() {
  HMODULE ng = dcsinstall::LoadBinary(L"NGModel.dll");
  HMODULE dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  HMODULE md = dcsinstall::LoadBinary(L"ModelDesc.dll");
  if (ng && dx && md) {
    auto* n = reinterpret_cast<uint8_t*>(ng);
    auto* d = reinterpret_cast<uint8_t*>(dx);
    auto* m = reinterpret_cast<uint8_t*>(md);
    gbbatch::Places p;
    const char* w;
    {
      std::lock_guard<std::mutex> lock(resolve::payload::Mu());
      w = gbbatch::ResolveIn(resolve::payload::Get(), n, d, m, &p);
    }
    const std::string ws = w ? w : "";
    const void* vt[gbbatch::kPropClasses];
    gbbatch::PropVtbls(m, vt);
    Check(!w && Analysed(p) && vt[0] == m + 0x44138 && vt[4] == m + 0x440d0,
          "S7d: on the loader-mapped NGModel / dx11backend / ModelDesc the payload's engine readies GBufferBatch, the "
          "places SetupEnv takes are the analysed ones; the counters' property vtables by RTTI");
    Why(ws.c_str());
  } else {
    Check(false, "S7d: NGModel, dx11backend and ModelDesc loaded (payload)");
  }
  for (HMODULE h : {ng, dx, md})
    if (h) FreeLibrary(h);
}

void Run() {
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;  // never the user's folder from a test
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("update-robust S7d (g-buffer batching build check)");
  } else {
    Identity();
    Moves();
    Mutations();
    Ledger();
    Payload();
  }
  resolve::cache::g_disabled = saved;
}

}  // namespace rs7dtest

namespace rs7test {
inline void Run() {
  rs7atest::Run();
  rs7btest::Run();
  rs7ctest::Run();
  rs7dtest::Run();
}
}  // namespace rs7test
