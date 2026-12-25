// Small RT 2 (2026-12-06, artifacts\final-audit-2026-12-06\SMALL_RT2.md): each lever of config.inc kSr2* (a bit of
// [D3D] RtLeanOff) against the code it replaced (the same code with its bit set).
//  512 kSr2ClRelease: deferred_rec.h's retire queue on counting fake command lists (each released exactly once, by a
//      pool worker after its job or by a drain; the caller's pointers nulled; a full queue and a faulting Release fall
//      back to the old release on the caller's thread), a stress run (a "render thread" retiring while pool jobs and a
//      tick drain), and a WARP pass: lists recorded on the pool, executed, retired or released, the same image.
// 1024 kSr2ObsLane: shadow_inst.h's selection counts from NoteSelectionGuarded / GbObserver on fake SceneRenderables
//      (randomized passes and flags) equal a reference count with the bit set, clear and toggled mid-run, from 12
//      threads (more than the lanes); the drain: threads calling GbObserver while the main thread stops it as Shutdown
//      does (g_stop, FlushProcessWriteBuffers, lanes and shared count to 0): no counted work after the drain.
// 2048 kSr2VbCount: vb_spread.h's CountRt / TakeRt: a writer thread and a reader taking differences lose nothing (the
//      old exchange reader against a plain-store writer would); the WARP path tests (vb_spread_test.h) again with the
//      bit set (the old counters): the same checks pass in both arms.
// 4096 kSr2TexFlags: tex_bind.h's HookOne against Hook on randomized binds (sizes that fit and that do not, repeats,
//      flag changes between calls, timer cache on and off): the same return values, the same calls through to
//      dx11backend, the same g_passed and the same table bytes; HookTimed forwards the same; ApplyVariant swaps only
//      our own variants; the flag word follows every flag's writes.
// Plus the keys: the bits distinct from the earlier rounds and kept by the key's load, each bit holding only its own
// lever off, the wiring and the "small rt2:" line.
// QV_SRT2_ONLY=1: only these.
#pragma once

namespace srt2test {

uint32_t g_rng = 0x9e3779b9u;
uint32_t Next() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 17, g_rng ^= g_rng << 5;
  return g_rng;
}

// ==== 512: the retire queue =========================================================================================
// A command list that counts its references and records the thread of its last Release. fault: Release raises an
// access violation (a corrupt object).
struct FakeList : ID3D11CommandList {
  std::atomic<long> refs{1};
  std::atomic<int> releases{0};
  std::atomic<DWORD> releaseTid{0};
  bool fault = false;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** p) override {
    *p = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs); }
  ULONG STDMETHODCALLTYPE Release() override {
    if (fault) *reinterpret_cast<volatile int*>(static_cast<uintptr_t>(8)) = 1;  // AV
    releases.fetch_add(1);
    releaseTid.store(GetCurrentThreadId());
    return static_cast<ULONG>(--refs);
  }
  void STDMETHODCALLTYPE GetDevice(ID3D11Device** d) override { *d = nullptr; }
  HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
  UINT STDMETHODCALLTYPE GetContextFlags() override { return 0; }
};

bool MakeWarp(ID3D11Device** dev, ID3D11DeviceContext** ctx) {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, dev, nullptr,
                                     ctx));
}

// A job that records nothing (FinishCommandList gives an empty list).
bool EmptyJob(defrec::Worker&, void*) { return true; }

void RetireTests() {
  printf("-- small rt2: recorder command lists released off the render thread (RtLeanOff 512) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  const bool closed0 = defrec::g_retireClosed.load();
  defrec::OpenRetire();  // an earlier recorder test's Shutdown closed it
  defrec::DrainRetired(defrec::kDrainStop);  // whatever an earlier test left
  // 1. The pass-end release, bit set (the old code) and clear: same lists, each released once; with the bit clear on
  //    a drain, not before; the caller's pointers nulled in both arms.
  bool armsOk = true;
  for (int arm = 0; arm < 2; ++arm) {
    SetSmallRtOff(arm == 0 ? kSr2ClRelease : 0);
    FakeList f[5];
    ID3D11CommandList* cl[6] = {&f[0], nullptr, &f[1], &f[2], &f[3], &f[4]};
    const uint64_t r0 = defrec::g_retired.load();
    shrec::ReleasePassLists(cl, 6);
    bool nulled = true, before = true;
    for (auto* p : cl) nulled = nulled && !p;
    for (FakeList& x : f) before = before && x.releases.load() == (arm == 0 ? 1 : 0);
    const bool queued = arm == 0 ? defrec::RetiredQueued() == 0 : defrec::RetiredQueued() == 5;
    const int drained = defrec::DrainRetired(defrec::kDrainTick);
    bool once = true;
    for (FakeList& x : f) once = once && x.releases.load() == 1 && x.refs.load() == 0;
    armsOk = armsOk && nulled && before && queued && once && drained == (arm == 0 ? 0 : 5) &&
             defrec::g_retired.load() - r0 == (arm == 0 ? 0u : 5u) && defrec::RetiredQueued() == 0;
  }
  Check(armsOk, "small rt2 (512): a pass's lists are released once each, on the spot with the bit set (old code), by "
                "a drain with it clear; the pass's pointers nulled either way");
  SetSmallRtOff(0);
  // 2. A full queue refuses the hand-over: the caller releases (old code), nothing is lost.
  {
    std::vector<FakeList> fill(defrec::RetireQueue::kCap);
    std::vector<ID3D11CommandList*> ptr;
    for (FakeList& x : fill) ptr.push_back(&x);
    const bool filled = defrec::Retire(ptr.data(), static_cast<int>(ptr.size()));
    FakeList more[3];
    ID3D11CommandList* cl[3] = {&more[0], &more[1], &more[2]};
    const uint64_t ref0 = defrec::g_retireRefused.load();
    shrec::ReleasePassLists(cl, 3);
    bool onSpot = !cl[0] && !cl[1] && !cl[2];
    for (FakeList& x : more) onSpot = onSpot && x.releases.load() == 1 && x.releaseTid.load() == GetCurrentThreadId();
    const int d = defrec::DrainRetired(defrec::kDrainStop);
    bool all = true;
    for (FakeList& x : fill) all = all && x.releases.load() == 1;
    Check(filled && onSpot && defrec::g_retireRefused.load() == ref0 + 1 && d == defrec::RetireQueue::kCap && all,
          "small rt2 (512): a full retire queue refuses a pass's lists; they are released on the spot (old code), the "
          "queued ones by the drain, each once");
  }
  // 3. A Release that faults inside a drain: contained, latched; from then on the pass releases on the spot.
  {
    FakeList bad, good;
    bad.fault = true;
    ID3D11CommandList* cl[2] = {&good, &bad};
    shrec::ReleasePassLists(cl, 2);
    const int d = defrec::DrainRetired(defrec::kDrainTick);  // good released, bad faults
    FakeList after;
    ID3D11CommandList* cl2[1] = {&after};
    shrec::ReleasePassLists(cl2, 1);
    const bool spot = after.releases.load() == 1 && !cl2[0] && defrec::RetiredQueued() == 0;
    Check(d == 1 && good.releases.load() == 1 && defrec::g_retireFault.load() && spot,
          "small rt2 (512): a Release that faults in a drain is contained and latches the queue off; later passes "
          "release their lists on the spot");
    defrec::g_retireFault = false;  // the tests' own latch
  }
  // 3b. A closed queue (a recorder's Shutdown: CloseRetire) refuses; the pass releases on the spot; reopened at install.
  {
    FakeList q1, q2;
    ID3D11CommandList* a[1] = {&q1};
    shrec::ReleasePassLists(a, 1);  // queued
    defrec::CloseRetire();          // drains it
    ID3D11CommandList* b[1] = {&q2};
    shrec::ReleasePassLists(b, 1);  // refused: on the spot
    const bool closedOk = q1.releases.load() == 1 && q2.releases.load() == 1 &&
                          q2.releaseTid.load() == GetCurrentThreadId() && !b[0] && defrec::RetiredQueued() == 0;
    defrec::OpenRetire();
    FakeList q3;
    ID3D11CommandList* c[1] = {&q3};
    shrec::ReleasePassLists(c, 1);
    const bool reopened = q3.releases.load() == 0 && defrec::RetiredQueued() == 1;
    defrec::DrainRetired(defrec::kDrainStop);
    Check(closedOk && reopened && q3.releases.load() == 1,
          "small rt2 (512): Shutdown's CloseRetire releases the queue and refuses later hand-overs (released on the "
          "spot); a recorder install opens it again");
  }
  // 4. A pool worker releases them after its next job (not the submitting thread), and the job's list is the pool's.
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  if (!MakeWarp(&dev, &ctx)) {
    QvSkip("small rt2 (512): no WARP device\n");
    g_smallRtOff = off0;
    return;
  }
  {
    defrec::Pool pool;
    defrec::PoolConfig pc;
    pc.workers = 2;
    pc.name = "small rt2 test pool";
    if (!pool.Start(dev, pc)) {
      QvSkip("small rt2 (512): the pool did not start on WARP\n");
    } else {
      DWORD tids[2] = {};
      const int nt = pool.ThreadIds(tids, 2);
      FakeList f[4];
      ID3D11CommandList* cl[4] = {&f[0], &f[1], &f[2], &f[3]};
      const uint64_t j0 = defrec::g_drainedJob.load();
      shrec::ReleasePassLists(cl, 4);
      const bool sub = pool.Submit(0, &EmptyJob, nullptr, nullptr);
      const bool waited = pool.Wait(60000);
      for (const ULONGLONG until = GetTickCount64() + 60000; defrec::g_drainedJob.load() - j0 < 4 && GetTickCount64() < until;)
        Sleep(1);
      bool byWorker = true;
      for (FakeList& x : f) {
        const DWORD t = x.releaseTid.load();
        byWorker = byWorker && x.releases.load() == 1 && t != GetCurrentThreadId() && (t == tids[0] || (nt > 1 && t == tids[1]));
      }
      if (ID3D11CommandList* l = pool.TakeList(0)) l->Release();
      Check(sub && waited && byWorker && defrec::g_drainedJob.load() - j0 == 4,
            "small rt2 (512): a retired pass's lists are released by the pool worker after its next job, once each");
      // 5. Stress: a "render thread" retiring batches while both workers run jobs back to back and a tick drains.
      constexpr int kLists = 60000;
      std::vector<FakeList> many(kLists);
      std::atomic<bool> stop{false};
      std::thread tick([&] {
        while (!stop.load()) {
          defrec::DrainRetired(defrec::kDrainTick);
          Sleep(1);
        }
      });
      std::thread jobs([&] {
        while (!stop.load()) {
          for (int w = 0; w < 2; ++w) pool.Submit(w, &EmptyJob, nullptr, nullptr);
          pool.Wait(5000);
          for (int w = 0; w < 2; ++w)
            if (ID3D11CommandList* l = pool.TakeList(w)) l->Release();
        }
      });
      int i = 0;
      while (i < kLists) {
        ID3D11CommandList* cl2[7] = {};
        const int n = 1 + static_cast<int>(Next() % 7);
        for (int k = 0; k < n && i < kLists; ++k) cl2[k] = &many[i++];
        shrec::ReleasePassLists(cl2, 7);
        if ((i & 1023) == 0) SwitchToThread();
      }
      stop = true;
      jobs.join();
      tick.join();
      defrec::DrainRetired(defrec::kDrainStop);
      int bad = 0, offRt = 0;
      for (FakeList& x : many) {
        bad += x.releases.load() != 1 || x.refs.load() != 0;
        offRt += x.releaseTid.load() != GetCurrentThreadId();
      }
      printf("     stress: %d lists, %d released off the retiring thread, refused %llu, queue %d\n", kLists, offRt,
             static_cast<unsigned long long>(defrec::g_retireRefused.load()), defrec::RetiredQueued());
      Check(bad == 0 && defrec::RetiredQueued() == 0,
            "small rt2 (512): stress (a retiring thread, two pool workers ending jobs, a tick drain): every list "
            "released exactly once, the queue empty after the stop drain");
      pool.Stop();
    }
  }
  // 6. WARP, real lists: recorded on the pool (a clear each), executed on the immediate context, then retired (bit
  //    clear) or released (bit set); the next pass's clears and a draw-free copy read back: the same bytes.
  {
    auto run = [&](bool retire, std::vector<uint8_t>& out) -> bool {
      SetSmallRtOff(retire ? 0 : kSr2ClRelease);
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = 8;
      td.MipLevels = td.ArraySize = 1;
      td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1;
      td.BindFlags = D3D11_BIND_RENDER_TARGET;
      ID3D11Texture2D* tex[4] = {};
      ID3D11RenderTargetView* rtv[4] = {};
      for (int k = 0; k < 4; ++k) {
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex[k])) || FAILED(dev->CreateRenderTargetView(tex[k], nullptr, &rtv[k])))
          return false;
      }
      td.BindFlags = 0;
      td.Usage = D3D11_USAGE_STAGING;
      td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ID3D11Texture2D* stage = nullptr;
      dev->CreateTexture2D(&td, nullptr, &stage);
      defrec::Pool pool;
      defrec::PoolConfig pc;
      pc.workers = 2;
      pc.name = "small rt2 test pool";
      bool ok = stage && pool.Start(dev, pc);
      struct Arg {
        ID3D11RenderTargetView* rtv;
        float c;
      };
      auto job = [](defrec::Worker& w, void* u) -> bool {
        const Arg& a = *static_cast<Arg*>(u);
        const float col[4] = {a.c, 1.0f - a.c, 0.25f, 1.0f};
        w.dc->ClearRenderTargetView(a.rtv, col);
        return true;
      };
      Arg args[4];
      for (int frame = 0; ok && frame < 6; ++frame) {
        for (int k = 0; k < 2; ++k) {
          args[k] = {rtv[(frame + k) & 3], static_cast<float>((frame * 2 + k) % 9) / 8.0f};
          ok = ok && pool.Submit(k, job, &args[k], nullptr);
        }
        ok = ok && pool.Wait(5000);
        ID3D11CommandList* cl[2] = {pool.TakeList(0), pool.TakeList(1)};
        ok = ok && cl[0] && cl[1];
        for (auto* l : cl)
          if (l) ctx->ExecuteCommandList(l, TRUE);
        shrec::ReleasePassLists(cl, 2);
        ok = ok && !cl[0] && !cl[1];
      }
      for (int k = 0; ok && k < 4; ++k) {
        ctx->CopyResource(stage, tex[k]);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) {
          ok = false;
          break;
        }
        for (UINT y = 0; y < 8; ++y) {
          const uint8_t* row = static_cast<const uint8_t*>(m.pData) + y * m.RowPitch;
          out.insert(out.end(), row, row + 32);
        }
        ctx->Unmap(stage, 0);
      }
      pool.Stop();
      defrec::DrainRetired(defrec::kDrainStop);
      for (int k = 0; k < 4; ++k) {
        if (rtv[k]) rtv[k]->Release();
        if (tex[k]) tex[k]->Release();
      }
      if (stage) stage->Release();
      return ok;
    };
    std::vector<uint8_t> a, b;
    const bool okA = run(false, a), okB = run(true, b);
    Check(okA && okB && a.size() == 4 * 8 * 32 && a == b && defrec::RetiredQueued() == 0,
          "small rt2 (512): WARP, real command lists recorded on the pool and executed: retired (bit clear) or "
          "released on the spot (bit set), the targets' bytes are identical and the queue drains to empty");
  }
  ctx->Release();
  dev->Release();
  g_smallRtOff = off0;
  defrec::g_retireClosed = closed0;
}

// ==== 1024: the G-buffer observer's lanes ============================================================================
namespace si = ::shadowinst;
// A fake SceneRenderable / item / material / properties for SelectionOf (offsets as in shadow_inst.h).
struct FakeItem {
  alignas(16) uint8_t r[0x80] = {};
  alignas(16) uint8_t item[0x80] = {};
  alignas(16) uint8_t mat[0x300] = {};
  alignas(16) uint8_t props[0x140] = {};
  alignas(16) uint8_t flirQ[0x20] = {};
  void Init(void* vtbl) {
    *reinterpret_cast<uint8_t**>(r + 0x10) = item;
    *reinterpret_cast<uint8_t**>(item + 0x10) = mat;
    *reinterpret_cast<void**>(mat) = vtbl;
    *reinterpret_cast<uint8_t**>(mat + 0x28) = props;
    *reinterpret_cast<uint8_t**>(item + 0x50) = flirQ;
  }
  // pass: SceneRenderable's model pass; the other bytes from v (randomized)
  void Set(uint32_t pass, uint32_t v) {
    *reinterpret_cast<uint32_t*>(r + 0x60) = pass;
    r[0x64] = (v & 1) ? 1 : 0;
    r[0x65] = (v & 2) ? 1 : 0;
    r[0x68] = static_cast<uint8_t>((v >> 2) & 3);
    props[0x33] = (v & 16) ? 1 : 0;
    props[0x12d] = (v & 32) ? 1 : 0;
    *reinterpret_cast<int64_t*>(mat + 0x220) = (v & 64) ? -1 : 5;
    *reinterpret_cast<int64_t*>(mat + 0x240) = (v & 128) ? -1 : 7;
    *reinterpret_cast<float*>(flirQ + 0x18) = (v & 256) ? 2.0f : 0.5f;
  }
};
uint8_t g_fakeModelVtbl[64];

struct SelRef {
  std::vector<uint64_t> cell = std::vector<uint64_t>(si::kSelModelPasses * si::kSelSlots * si::kSelPassIdx);
  uint64_t other = 0;
};
// Every count since the suite reset, from the counters the suite reads.
SelRef Counted() {
  SelRef s;
  for (int p = 0; p < si::kSelModelPasses; ++p)
    for (int t = 0; t < si::kSelSlots; ++t)
      for (int i = 0; i < si::kSelPassIdx; ++i)
        s.cell[(p * si::kSelSlots + t) * si::kSelPassIdx + i] = si::SelCount(p, t, i);
  s.other = si::SelOtherCount();
  return s;
}

void ObserverTests() {
  printf("-- small rt2: G-buffer observer lanes (RtLeanOff 1024) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  void* const mv0 = si::g_modelVtbl;
  const bool selOk0 = si::g_selOk, cgb0 = si::g_collectGb.load(), stop0 = si::g_stop.load(), tc0 = si::g_texCountOn.load();
  const bool dst0 = si::g_deviceSingleThreaded;
  si::g_modelVtbl = g_fakeModelVtbl;
  si::g_selOk = true;
  si::g_selCounting = true;  // as SuitePhaseGb while it measures ([D3D] PayloadLean)
  si::g_collectGb = true;
  si::g_stop = false;
  si::g_texCountOn = false;
  si::g_deviceSingleThreaded = false;
  // Passes the observer test feeds (never 1 or 2: those queue shader compiles); 16+ count as "other".
  const uint32_t kPasses[] = {0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 21};
  // 1. Equivalence: 12 threads (more than the lanes), each feeding a seeded sequence through GbObserver (and
  //    NoteSelectionGuarded directly with passes 1 and 2), with the bit set, clear, or toggled by the main thread
  //    while they run. The counts the suite reads equal a reference computed from SelectionOf on the same items.
  bool allEq = true;
  for (int mode = 0; mode < 3; ++mode) {
    SetSmallRtOff(mode == 0 ? kSr2ObsLane : 0);
    si::SelReset();
    SelRef ref;
    std::mutex refMu;
    std::atomic<bool> done{false};
    std::vector<std::thread> th;
    for (int t = 0; t < 12; ++t)
      th.emplace_back([&, t] {
        uint32_t rng = 0x1234567u + t * 7919u + mode * 104729u;
        auto nx = [&] {
          rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
          return rng;
        };
        FakeItem f;
        f.Init(g_fakeModelVtbl);
        SelRef local;
        for (int k = 0; k < 20000; ++k) {
          const uint32_t v = nx();
          const bool direct = (v >> 12) % 5 == 0;
          const uint32_t pass = direct ? 1 + ((v >> 15) & 1) : kPasses[(v >> 16) % 16];
          f.Set(pass, v);
          if (pass < static_cast<uint32_t>(si::kSelModelPasses)) {
            const si::Selection s = si::SelectionOf(f.r, f.item, f.mat);
            ++local.cell[(pass * si::kSelSlots + s.slot) * si::kSelPassIdx + s.pass];
          } else {
            ++local.other;
          }
          if (direct)
            si::NoteSelectionGuarded(f.r, f.item, f.mat, SmallRt(kSr2ObsLane) ? si::ObsLaneOfThread() : nullptr);
          else
            si::GbObserver(f.r, nullptr);
        }
        std::lock_guard<std::mutex> lock(refMu);
        for (size_t c = 0; c < local.cell.size(); ++c) ref.cell[c] += local.cell[c];
        ref.other += local.other;
      });
    std::thread toggler;
    if (mode == 2)
      toggler = std::thread([&] {
        bool on = false;
        while (!done.load()) {
          SetSmallRtOff(on ? 0 : kSr2ObsLane);
          on = !on;
          Sleep(0);
        }
      });
    for (auto& x : th) x.join();
    done = true;
    if (toggler.joinable()) toggler.join();
    const SelRef got = Counted();
    const bool eq = got.cell == ref.cell && got.other == ref.other && si::ObsLanesInFlight() == 0 &&
                    si::g_inObserver.load() == 0;
    uint64_t total = ref.other;
    for (uint64_t c : ref.cell) total += c;
    printf("     mode %s: %llu items counted, equal %s\n", mode == 0 ? "bit set (old)" : mode == 1 ? "bit clear" : "toggled",
           static_cast<unsigned long long>(total), eq ? "yes" : "NO");
    allEq = allEq && eq && total == 12u * 20000u;
  }
  int lanesUsed = 0;
  for (const si::ObsLane& l : si::g_obsLanes) lanesUsed += l.tid.load() != 0;
  Check(allEq && lanesUsed == si::kObsLanes,
        "small rt2 (1024): the observer's selection counts (shared counters + per-thread lanes) equal SelectionOf's "
        "reference with the bit set, clear and toggled mid-run, 12 threads (lanes full, the rest on the shared path)");
  si::g_modelVtbl = mv0;
  si::g_selOk = selOk0;
  si::g_collectGb = cgb0;
  si::g_selCounting = false;
  si::g_stop = stop0;
  si::g_texCountOn = tc0;
  si::g_deviceSingleThreaded = dst0;
  si::SelReset();
  g_smallRtOff = off0;
}

// The drain, as Shutdown does it: 6 threads (kept across the rounds, so the lanes they took stay theirs) calling
// GbObserver; g_stop, FlushProcessWriteBuffers, then the lanes and the shared count read until 0. No item may be
// counted after that (a count is work after the check). Runs before ObserverTests (which uses up the lanes).
void ObserverDrainTests() {
  printf("-- small rt2: G-buffer observer drain (RtLeanOff 1024) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  void* const mv0 = si::g_modelVtbl;
  const bool selOk0 = si::g_selOk, cgb0 = si::g_collectGb.load(), stop0 = si::g_stop.load(), tc0 = si::g_texCountOn.load();
  const bool dst0 = si::g_deviceSingleThreaded;
  si::g_modelVtbl = g_fakeModelVtbl;
  si::g_selOk = true;
  si::g_selCounting = true;  // as SuitePhaseGb while it measures ([D3D] PayloadLean)
  si::g_collectGb = true;
  si::g_texCountOn = false;
  si::g_deviceSingleThreaded = false;
  SetSmallRtOff(0);
  const int free0 = (std::max)(0, si::kObsLanes - si::g_obsLaneNext.load());
  const uint32_t kPasses[] = {0, 3, 4, 5, 6, 7};
  std::atomic<int> round{-1}, ready{0};
  std::atomic<bool> inRound{false}, exitAll{false};
  std::atomic<int> withLane{0};
  std::vector<std::thread> th;
  for (int t = 0; t < 6; ++t)
    th.emplace_back([&, t] {
      FakeItem f;
      f.Init(g_fakeModelVtbl);
      f.Set(kPasses[t], static_cast<uint32_t>(t) * 977u);
      int seen = -1;
      bool laneNoted = false;
      while (!exitAll.load()) {
        const int r = round.load();
        if (r == seen || !inRound.load()) {
          SwitchToThread();
          continue;
        }
        seen = r;
        ready.fetch_add(1);
        // (also leaves when the next round began before this thread saw the end of this one)
        while (inRound.load(std::memory_order_relaxed) && round.load(std::memory_order_relaxed) == r)
          si::GbObserver(f.r, nullptr);
        if (!laneNoted && si::t_obsLane >= 0) laneNoted = true, withLane.fetch_add(1);
      }
    });
  bool drainOk = true;
  for (int rep = 0; rep < 20 && drainOk; ++rep) {
    SetSmallRtOff(rep % 4 == 3 ? kSr2ObsLane : 0);
    si::g_stop = false;
    ready = 0;
    round = rep;
    inRound = true;
    while (ready.load() < 6) SwitchToThread();
    Sleep(2);
    si::g_stop = true;
    FlushProcessWriteBuffers();
    bool drained = false;
    for (int i = 0; i < 100000 && !drained; ++i) {
      drained = si::g_inObserver.load() == 0 && si::ObsLanesInFlight() == 0;
      if (!drained) SwitchToThread();
    }
    const SelRef at = Counted();
    Sleep(5);  // the threads keep calling: every call now sees g_stop
    const SelRef later = Counted();
    inRound = false;
    drainOk = drained && at.cell == later.cell && at.other == later.other;
  }
  exitAll = true;
  for (auto& x : th) x.join();
  printf("     drain: %d of 6 threads on a lane (%d lanes were free)\n", withLane.load(), free0);
  Check(drainOk && withLane.load() == (std::min)(6, free0),
        "small rt2 (1024): Shutdown's drain (g_stop, FlushProcessWriteBuffers, lanes + shared count at 0) with "
        "threads inside GbObserver: no item counted after it, 20 rounds, lanes and the shared path");
  if (free0 == 0) QvSkip("small rt2 (1024): no free lane left for the drain test (only the shared path drained)\n");
  si::g_modelVtbl = mv0;
  si::g_selOk = selOk0;
  si::g_collectGb = cgb0;
  si::g_selCounting = false;
  si::g_stop = stop0;
  si::g_texCountOn = tc0;
  si::g_deviceSingleThreaded = dst0;
  si::SelReset();
  g_smallRtOff = off0;
}

// ==== 2048: DrawPre's counters =======================================================================================
void VbCountTests() {
  printf("-- small rt2: billboard DrawPre counters (RtLeanOff 2048) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  const bool ow0 = vbsp::g_rt.oneWriter;
  // 1. One writer (the render thread's plain load and store) and the worker taking differences: nothing lost, with
  //    the writer in either mode; the old reader (exchange 0) loses counts against the plain store (shown, not used).
  bool exact = true;
  for (int mode = 0; mode < 2; ++mode) {
    std::atomic<uint64_t> c{0};
    uint64_t base = 0, taken = 0;
    std::atomic<bool> done{false};
    constexpr uint64_t kN = 3000000;
    std::thread w([&] {
      vbsp::g_rt.oneWriter = mode == 1;  // g_rt is the writer thread's (as on the render thread)
      for (uint64_t i = 0; i < kN; ++i) vbsp::CountRt(c);
      done = true;
    });
    while (!done.load()) taken += vbsp::TakeRt(c, base);
    w.join();
    taken += vbsp::TakeRt(c, base);
    exact = exact && taken == kN;
  }
  uint64_t lost = 0;
  {
    std::atomic<uint64_t> c{0};
    std::atomic<bool> done{false};
    uint64_t taken = 0;
    constexpr uint64_t kN = 3000000;
    std::thread w([&] {
      for (uint64_t i = 0; i < kN; ++i) c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
      done = true;
    });
    while (!done.load()) taken += c.exchange(0);
    w.join();
    taken += c.exchange(0);
    lost = kN > taken ? kN - taken : taken - kN;
  }
  printf("     (the old exchange reader against a plain-store writer: %llu of 3000000 off)\n",
         static_cast<unsigned long long>(lost));
  Check(exact, "small rt2 (2048): DrawPre's counters, one writer (plain or locked) and a reader taking differences: "
               "3,000,000 counted, 3,000,000 read, in both modes");
  vbsp::g_rt.oneWriter = ow0;
  // 2. The latch: PassBegin takes the bit live (stride 0 and no timing: it returns right after, nothing armed).
  const int stride0 = vbsp::g_stride.load(), timing0 = vbsp::g_timing.load();
  vbsp::g_stride = 0, vbsp::g_timing = 0;
  SetSmallRtOff(kSr2VbCount);
  vbsp::g_rt.oneWriter = true;
  vbsp::PassBegin(nullptr, "x", nullptr, nullptr);
  const bool setOld = !vbsp::g_rt.oneWriter;
  SetSmallRtOff(0);
  vbsp::PassBegin(nullptr, "x", nullptr, nullptr);
  const bool setNew = vbsp::g_rt.oneWriter;
  vbsp::g_rt.oneWriter = ow0;
  vbsp::g_stride = stride0, vbsp::g_timing = timing0;
  Check(setOld && setNew, "small rt2 (2048): PassBegin latches the bit for the pass (set: locked adds, clear: plain)");
  // 3. The WARP path tests of vb_spread_test.h again with the bit set (the old counters): the same checks pass (they
  //    ran with the bit clear in the suite already).
  SetSmallRtOff(kSr2VbCount);
  printf("     vb_spread WARP path tests with RtLeanOff 2048 (the old counters):\n");
  vbsptest::WarpPathTests();
  g_smallRtOff = off0;
}

// ==== 4096: the texture-bind hook's one flag load =====================================================================
uint64_t g_binds = 0;
std::vector<std::pair<void*, uint64_t>> g_bindLog;
uint64_t __fastcall FakeBind(void* t, uint64_t s) {
  ++g_binds;
  g_bindLog.emplace_back(t, s);
  return 0x5000 + (s & 0xff);
}

void TexFlagTests() {
  printf("-- small rt2: texture-bind hook, one flag load (RtLeanOff 4096) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  const texbind::Fn orig0 = texbind::g_orig;
  const bool on0 = timercache::g_on.load(), dd0 = texbind::g_dedupe.load(), meas0 = texbind::g_measure.load();
  const uint64_t r0 = timercache::g_refreshes.load(), passed0 = texbind::g_passed;
  const double tsc0 = texbind::g_tscPerMs;
  // 1. The flag word follows every write of the three flags (each byte its flag).
  bool word = true;
  for (int m = 0; m < 8; ++m) {
    g_texDedupeOn = (m & 1) != 0;
    g_hookMeasure = (m & 2) != 0;
    timercache::g_on = (m & 4) != 0;
    const uint32_t w = HookFlagsWord();
    word = word && ((w & kHfDedupe) != 0) == ((m & 1) != 0) && ((w & kHfMeasure) != 0) == ((m & 2) != 0) &&
           ((w & kHfTimerCache) != 0) == ((m & 4) != 0) && &texbind::g_dedupe == &g_hookFlags.texDedupe &&
           &texbind::g_measure == &g_hookFlags.hookMeasure && &timercache::g_on == &g_hookFlags.timerCache;
  }
  Check(word, "small rt2 (4096): dedupe, measure and timer-cache flags share one word; the word follows every write");
  // 2. HookOne = Hook: the same randomized sequence from the same table, flags changed between calls (measure off:
  //    HookMeasured keeps its own per-thread table), timer cache on (refresh count ticks) and off (TSC tick: 0 here).
  g_hookMeasure = false;
  texbind::g_orig = &FakeBind;
  texbind::g_tscPerMs = 0;
  static texbind::FastEntry start[4096];
  memcpy(start, texbind::g_fast, sizeof(start));
  alignas(16) static uint8_t texs[64][16];
  struct Out {
    std::vector<uint64_t> ret;
    std::vector<std::pair<void*, uint64_t>> binds;
    uint64_t passed = 0;
    std::vector<uint8_t> table;
  };
  auto run = [&](texbind::Fn hook, uint32_t seed) {
    Out o;
    g_rng = seed;
    memcpy(texbind::g_fast, start, sizeof(start));
    texbind::g_passed = 0;
    g_bindLog.clear();
    uint64_t refresh = 100;
    for (int k = 0; k < 200000; ++k) {
      const uint32_t v = Next();
      if ((v & 0xff) == 0) g_texDedupeOn = !g_texDedupeOn.load();
      if ((v & 0x3ff) == 1) timercache::g_on = !timercache::g_on.load();
      if ((v >> 8) % 7 == 0) ++refresh;
      timercache::g_refreshes = refresh;
      void* t = texs[(v >> 12) % 64];
      uint64_t size;
      switch ((v >> 20) % 8) {
        case 0: size = 70000ull | (64ull << 32); break;               // width does not fit 16 bits
        case 1: size = 64ull | (0x9000ull << 32); break;              // height does not fit (negative as int16)
        default: size = (16ull << ((v >> 24) % 6)) | ((16ull << ((v >> 27) % 6)) << 32); break;
      }
      o.ret.push_back(hook(t, size));
    }
    o.binds = g_bindLog;
    o.passed = texbind::g_passed;
    o.table.assign(reinterpret_cast<uint8_t*>(texbind::g_fast), reinterpret_cast<uint8_t*>(texbind::g_fast) + sizeof(start));
    return o;
  };
  bool same = true;
  uint64_t skipped = 0;
  for (uint32_t seed : {0x1u, 0xabcdefu, 0x13579bdu}) {
    g_texDedupeOn = true;
    timercache::g_on = true;
    const Out a = run(&texbind::Hook, seed);
    g_texDedupeOn = true;
    timercache::g_on = true;
    const Out b = run(&texbind::HookOne, seed);
    g_texDedupeOn = true;
    timercache::g_on = true;
    SetSmallRtOff(kSr2TexFlags);
    const Out c = run(&texbind::HookTimed, seed);  // the timed wrapper over Hook
    SetSmallRtOff(0);
    g_texDedupeOn = true;
    timercache::g_on = true;
    const Out d = run(&texbind::HookTimed, seed);  // ... over HookOne
    same = same && a.ret == b.ret && a.binds == b.binds && a.passed == b.passed && a.table == b.table && a.ret == c.ret &&
           a.binds == c.binds && a.table == c.table && a.ret == d.ret && a.binds == d.binds && a.table == d.table;
    skipped += a.ret.size() - a.binds.size();
  }
  printf("     3 x 200000 binds, %llu skipped as repeats\n", static_cast<unsigned long long>(skipped));
  Check(same && skipped > 0,
        "small rt2 (4096): HookOne = Hook on randomized binds with flags changing between calls: the same returns, "
        "the same calls through, g_passed and table bytes; HookTimed forwards the same over either");
  // 3. With measure on, HookOne takes HookMeasured (its counters move) as Hook does.
  {
    g_hookMeasure = true;
    g_texDedupeOn = true;
    const texbind::Totals t0 = texbind::Snapshot();
    texbind::HookOne(texs[0], 64ull | (64ull << 32));
    const texbind::Totals t1 = texbind::Snapshot();
    texbind::Hook(texs[0], 64ull | (64ull << 32));
    const texbind::Totals t2 = texbind::Snapshot();
    g_hookMeasure = false;
    Check(t1.calls == t0.calls + 1 && t2.calls == t1.calls + 1,
          "small rt2 (4096): with [suite] measuring on, HookOne goes through HookMeasured as Hook does");
  }
  // 4. ApplyVariant: our three variants swapped by the bit and the timing key; another value in the slot left alone.
  {
    void** const slot0 = texbind::g_slot;
    const bool att0 = texbind::g_attached.load();
    static void* fakeSlot[1];
    const resolve::Grant grant0 = texbind::g_grant;  // the resolver's grant for the real slot; here the stand-in's
    texbind::g_slot = fakeSlot;
    texbind::g_grant = resolve::GrantMaker::Make(reinterpret_cast<uint8_t*>(fakeSlot), sizeof(fakeSlot), "srt2 stand-in slot");
    texbind::g_attached = true;
    auto is = [&](void* f) { return fakeSlot[0] == f; };
    fakeSlot[0] = reinterpret_cast<void*>(&texbind::Hook);
    SetSmallRtOff(0);
    texbind::ApplyVariant();
    const bool a = is(reinterpret_cast<void*>(&texbind::HookOne));
    SetSmallRtOff(kSr2TexFlags);
    texbind::ApplyVariant();
    const bool b = is(reinterpret_cast<void*>(&texbind::Hook));
    srt2::g_timing = true;
    texbind::ApplyVariant();
    const bool c = is(reinterpret_cast<void*>(&texbind::HookTimed));
    srt2::g_timing = false;
    SetSmallRtOff(0);
    texbind::ApplyVariant();
    const bool d = is(reinterpret_cast<void*>(&texbind::HookOne));
    fakeSlot[0] = reinterpret_cast<void*>(&FakeBind);  // dx11backend's own (detached) or another hook
    texbind::ApplyVariant();
    const bool e = is(reinterpret_cast<void*>(&FakeBind));
    texbind::g_attached = false;
    fakeSlot[0] = reinterpret_cast<void*>(&texbind::Hook);
    texbind::ApplyVariant();
    const bool f = is(reinterpret_cast<void*>(&texbind::Hook));
    texbind::g_slot = slot0;
    texbind::g_grant = grant0;
    texbind::g_attached = att0;
    Check(a && b && c && d && e && f,
          "small rt2 (4096): ApplyVariant puts HookOne (bit clear), Hook (bit set) or HookTimed (SmallRt2Timing) in "
          "the slot; a slot not holding one of them, or a detached hook, is left alone");
  }
  memcpy(texbind::g_fast, start, sizeof(start));
  texbind::g_orig = orig0;
  timercache::g_on = on0;
  texbind::g_dedupe = dd0;
  texbind::g_measure = meas0;
  timercache::g_refreshes = r0;
  texbind::g_passed = passed0;
  texbind::g_tscPerMs = tsc0;
  g_smallRtOff = off0;
}

// ==== keys, wiring, the line =========================================================================================
void KeyTests() {
  printf("-- small rt2: keys and the line --\n");
  const uint32_t earlier = 1u | 2u | 4u | 8u | 16u | kSrAll;
  const uint32_t bits[] = {kSr2ClRelease, kSr2ObsLane, kSr2VbCount, kSr2TexFlags};
  uint32_t all = 0;
  bool distinct = true;
  for (uint32_t b : bits) {
    distinct = distinct && b && !(b & (b - 1)) && !(b & earlier) && !(b & all);
    all |= b;
  }
  const uint32_t off0 = g_smallRtOff.load();
  bool each = true;
  for (uint32_t b : bits) {
    SetSmallRtOff(b);
    for (uint32_t o : bits) each = each && SmallRt(o) == (o != b);
    for (uint32_t o : {kSrMaskSave, kSrTexPrefetch, kSrPassRec, kSrPassIs}) each = each && SmallRt(o);
  }
  SetSmallRtOff(kRtLeanOffMask);
  for (uint32_t o : bits) each = each && !SmallRt(o);
  g_smallRtOff = off0;
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  const std::string pt = invtest::ReadText(invtest::SrcDir() + L"main\\perception_tick.inc");
  const std::string wk = invtest::ReadText(invtest::SrcDir() + L"main\\worker.inc");
  const bool wired = cl.find("L\"SmallRt2Timing\"") != std::string::npos &&
                     pt.find("srt2::g_timing.store(g_cfg.smallRt2Timing") != std::string::npos &&
                     pt.find("texbind::ApplyVariant();") != std::string::npos &&
                     wk.find("srt2::Tick(g_cfg.smallExactLogSec") != std::string::npos &&
                     wk.find("defrec::DrainRetired(defrec::kDrainTick)") != std::string::npos;
  Check(distinct && all == kSr2All && (earlier | kSr2All | kSr3All | kSr4All | kSr5All) == kRtLeanOffMask && each && wired,
        "small rt2: RtLeanOff bits 512 / 1024 / 2048 / 4096 distinct from the earlier rounds, kept by the key's mask, "
        "each holding only its own lever off; SmallRt2Timing read and wired; the tick drain and the line in the worker");
  // The line (pure): per-frame figures from a window's counters.
  srt2::Counters a, b;
  b.frames = 100;
  b.clTicks = 1000000, b.clPasses = 300, b.clLists = 2000, b.retired = 2000, b.drainJob = 1900, b.drainTick = 100;
  b.obsRtTicks = 2000000, b.obsRtCalls = 900000, b.vbTicks = 500000, b.vbCalls = 390000;
  b.tbCalls = 19000000, b.tbTicks = 593750, b.tbTimed = 593750;  // 1 tick per timed call
  const srt2::Counters d = srt2::Delta(a, b);
  const std::string line = srt2::Line(30.0, 7, kSr2ObsLane, true, false, 3, d, 1000.0);  // 1000 ticks per us
  const bool text = line.find("small rt2: 30.0 s block=7 RtLeanOff=1024") == 0 && line.find("observer lanes OFF") != std::string::npos &&
                    line.find("cl release rt_us/f=10.00 passes/f=3.0 lists/f=20.0") != std::string::npos &&
                    line.find("drained job/tick/stop=1900/100/0") != std::string::npos &&
                    line.find("observer rt_us/f=20.00 rt calls/f=9000") != std::string::npos &&
                    line.find("DrawPre rt_us/f=5.00 calls/f=3900") != std::string::npos &&
                    line.find("texture binds calls/f=190000 ns/call=1.00") != std::string::npos &&
                    line.find("est_us/f=190.00") != std::string::npos && line.find("queued=3") != std::string::npos;
  if (!text) printf("     line: %s\n", line.c_str());
  Check(text, "small rt2: the \"small rt2:\" line reports each lever's render-thread us per frame and calls per frame");
}

// ==== CPU timings (QV_SRT2_PERF=1): ns per call, old (bit set) and new, interleaved repetitions, medians ===========
double NsPer(uint64_t ticks, uint64_t n) {
  const double hz = ::fixdepth::ckipd::TscPerSec();
  return n && hz > 0 ? static_cast<double>(ticks) * 1e9 / hz / static_cast<double>(n) : 0;
}
void PerfLine(const char* what, double oldNs, double newNs) {
  printf("%-72s old %8.2f ns  new %8.2f ns  (%+.2f ns, %+.0f%%)\n", what, oldNs, newNs, newNs - oldNs,
         oldNs > 0 ? 100.0 * (newNs - oldNs) / oldNs : 0.0);
}
void Perf() {
  printf("-- small rt2: CPU timings (ns per call, median of 9 interleaved runs) --\n");
  const uint32_t off0 = g_smallRtOff.load();
  // 1024: GbObserver on a fake item (pass 3: the selection is counted, no compile queued), one thread.
  {
    void* const mv0 = si::g_modelVtbl;
    const bool selOk0 = si::g_selOk, cgb0 = si::g_collectGb.load();
    si::g_modelVtbl = g_fakeModelVtbl, si::g_selOk = true, si::g_collectGb = true;
    FakeItem f;
    f.Init(g_fakeModelVtbl);
    f.Set(3, 0x55);
    constexpr int kN = 2000000;
    auto one = [&](uint32_t bits) {
      SetSmallRtOff(bits);
      const uint64_t t0 = __rdtsc();
      for (int i = 0; i < kN; ++i) si::GbObserver(f.r, nullptr);
      return NsPer(__rdtsc() - t0, kN);
    };
    std::vector<double> vo, vn;
    for (int r = 0; r < 9; ++r) vo.push_back(one(kSr2ObsLane)), vn.push_back(one(0));
    std::sort(vo.begin(), vo.end()), std::sort(vn.begin(), vn.end());
    PerfLine(si::t_obsLane >= 0 ? "GbObserver (pass 3, selection counted; this thread on a lane)"
                                : "GbObserver (pass 3; NO lane left for this thread: both arms shared)",
             vo[4], vn[4]);
    si::g_modelVtbl = mv0, si::g_selOk = selOk0, si::g_collectGb = cgb0;
    si::SelReset();
  }
  // 2048: one per-draw counter, locked add against load + store.
  {
    std::atomic<uint64_t> c{0};
    constexpr int kN = 20000000;
    auto one = [&](bool plain) {
      vbsp::g_rt.oneWriter = plain;
      const uint64_t t0 = __rdtsc();
      for (int i = 0; i < kN; ++i) vbsp::CountRt(c);
      return NsPer(__rdtsc() - t0, kN);
    };
    std::vector<double> vo, vn;
    for (int r = 0; r < 9; ++r) vo.push_back(one(false)), vn.push_back(one(true));
    std::sort(vo.begin(), vo.end()), std::sort(vn.begin(), vn.end());
    PerfLine("DrawPre counter (CountRt)", vo[4], vn[4]);
    vbsp::g_rt.oneWriter = false;
  }
  // 4096: Hook against HookOne, repeats within the tick (the common case: skipped) and new binds.
  {
    const texbind::Fn orig0 = texbind::g_orig;
    const bool on0 = timercache::g_on.load(), dd0 = texbind::g_dedupe.load();
    texbind::g_orig = &FakeBind;
    timercache::g_on = true, texbind::g_dedupe = true;
    alignas(16) static uint8_t texs[256][16];
    constexpr int kN = 4000000;
    auto one = [&](texbind::Fn h) {
      g_bindLog.clear();
      g_bindLog.reserve(kN / 8 + 1024);
      const uint64_t t0 = __rdtsc();
      for (int i = 0; i < kN; ++i) {
        if ((i & 4095) == 0) timercache::g_refreshes.fetch_add(1);
        h(texs[(i * 7) & 255], 64ull | (64ull << 32));
      }
      return NsPer(__rdtsc() - t0, kN);
    };
    std::vector<double> vo, vn;
    for (int r = 0; r < 9; ++r) vo.push_back(one(&texbind::Hook)), vn.push_back(one(&texbind::HookOne));
    std::sort(vo.begin(), vo.end()), std::sort(vn.begin(), vn.end());
    PerfLine("texture bind hook (256 textures, repeats within the tick)", vo[4], vn[4]);
    texbind::g_orig = orig0, timercache::g_on = on0, texbind::g_dedupe = dd0;
    g_bindLog.clear();
  }
  // 512: the pass-end release on the render thread: WARP command lists (emulated) released, against handed over.
  {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    if (MakeWarp(&dev, &ctx)) {
      ID3D11DeviceContext* dc = nullptr;
      dev->CreateDeferredContext(0, &dc);
      static constexpr int kLists = 7, kPasses = 400;
      auto one = [&](bool retire) {
        SetSmallRtOff(retire ? 0 : kSr2ClRelease);
        uint64_t ticks = 0;
        for (int p = 0; p < kPasses; ++p) {
          ID3D11CommandList* cl[kLists] = {};
          for (auto*& l : cl) {
            dc->FinishCommandList(FALSE, &l);
            ctx->ExecuteCommandList(l, TRUE);
          }
          const uint64_t t0 = __rdtsc();
          shrec::ReleasePassLists(cl, kLists);
          ticks += __rdtsc() - t0;
          if (retire && (p & 3) == 3) defrec::DrainRetired(defrec::kDrainTick);  // a worker's share, not timed
        }
        defrec::DrainRetired(defrec::kDrainStop);
        return NsPer(ticks, kPasses);
      };
      std::vector<double> vo, vn;
      for (int r = 0; r < 9; ++r) vo.push_back(one(false)), vn.push_back(one(true));
      std::sort(vo.begin(), vo.end()), std::sort(vn.begin(), vn.end());
      PerfLine("pass-end release of 7 executed lists (WARP's emulated lists)", vo[4], vn[4]);
      dc->Release();
      ctx->Release();
      dev->Release();
    }
  }
  g_smallRtOff = off0;
}

void Run() {
  KeyTests();
  ObserverDrainTests();  // first: it wants free observer lanes (ObserverTests takes the rest)
  ObserverTests();
  RetireTests();
  VbCountTests();
  TexFlagTests();
}

}  // namespace srt2test
