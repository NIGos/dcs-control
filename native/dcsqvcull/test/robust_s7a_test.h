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
#pragma once

#include <string>
#include <vector>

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
bool Analysed(const jointail::Resolved& r) {
  return r.chunk == jointail::kHintChunk && r.site == jointail::kHintInlineSite && r.tryRun == jointail::kHintTryRun &&
         r.spinRet == jointail::kHintSpinRet;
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
