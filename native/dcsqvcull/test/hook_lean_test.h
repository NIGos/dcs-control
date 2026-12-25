// [D3D] HookLean (config.inc kHl*): the set against the code it replaces, on WARP. In QV_PLEAN_ONLY=1.
// QV_HOOK_LEAN=n (test_main.cpp): the whole suite on the HookLean=n paths.
#pragma once

namespace hleantest {

using Microsoft::WRL::ComPtr;

// What the empty items watch is told of, in order.
std::vector<uint64_t> g_told;
ID3D11Resource* g_bufs[4] = {};  // the run's buffers: told by number, an address differs from run to run
void Told(ID3D11DeviceContext*, ID3D11Resource* r, const D3D11_BOX* b, const void* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  g_told.push_back(uint64_t(std::find(g_bufs, g_bufs + 4, r) - g_bufs) * 31 + v + (b ? uint64_t(b->left) << 40 : 0));
}
struct Out {
  std::vector<uint8_t> bytes;   // every buffer at the end
  std::vector<uint64_t> told;
  std::vector<int> table;       // after each step: who holds the upload entry
  uint64_t arms = 0, refused = 0;
  bool operator==(const Out& o) const { return bytes == o.bytes && told == o.told && table == o.table && arms == o.arms; }
};
// DCS's uploads through fixation depth's hook over the watch's hook over d3d11, with Flushes (d3d11 swaps its entries) and the outer
// hook going out and in. mode 0: the old code, 1: the set, 2: the key changes all the time.
Out Chain(ID3D11Device* d, ID3D11DeviceContext* c, int mode) {
  namespace fd = ::fixdepth;
  Out o;
  void** vt = *reinterpret_cast<void***>(c);
  fd::UsSlots();
  ComPtr<ID3D11Buffer> b[4], st;
  for (auto& x : b) {
    const D3D11_BUFFER_DESC bd{1024, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
    d->CreateBuffer(&bd, nullptr, &x);
  }
  const D3D11_BUFFER_DESC sd{1024, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  d->CreateBuffer(&sd, nullptr, &st);
  for (int i = 0; i < 4; ++i) g_bufs[i] = b[i].Get();
  c->Flush();
  uint32_t zero[256] = {};
  for (auto& x : b) c->UpdateSubresource(x.Get(), 0, nullptr, zero, 0, 0);
  g_told.clear();
  const uint64_t a0 = asubg::c_upArms.load(), r0 = asubg::c_upRefused.load();
  uint32_t rng = 12345;
  const auto next = [&] { return rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5; };
  SetHookLean(mode == 1 ? kHlAll : 0);
  asubg::ArmUpload(c);
  bool outer = false;
  for (int i = 0; i < 3000; ++i) {
    if (mode == 2) SetHookLean(i % 8);
    const uint32_t k = next() % 40;
    if (k == 0) c->Flush();
    else if (k == 1) {
      if (!outer) fd::g_armTable = vt, outer = fd::ArmUsEntries(vt);
      else fd::DisarmUsEntries(vt), fd::g_armTable = nullptr, outer = false;
    } else if (k == 2 && !outer) asubg::ArmUpload(c);
    else {
      uint32_t data[256];
      for (auto& x : data) x = next();
      const UINT at = (next() % 60) * 16, n = 16 * (1 + next() % 4);
      const D3D11_BOX box{at, 0, 0, at + n, 1, 1};
      c->UpdateSubresource(b[k % 4].Get(), 0, k & 4 ? &box : nullptr, data, 0, 0);
    }
    void* const e = vt[fd::g_usSlot];
    o.table.push_back(e == reinterpret_cast<void*>(&fd::UsHook) ? 2 : e == reinterpret_cast<void*>(&asubg::H_TpUpdate) ? 1 : 0);
  }
  if (outer) fd::DisarmUsEntries(vt), fd::g_armTable = nullptr;
  asubg::WithdrawUpload();
  o.arms = asubg::c_upArms.load() - a0, o.refused = asubg::c_upRefused.load() - r0;
  o.told = g_told;
  for (auto& x : b) {
    c->CopyResource(st.Get(), x.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(c->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return Out{};
    const auto* p = static_cast<const uint8_t*>(m.pData);
    o.bytes.insert(o.bytes.end(), p, p + 1024);
    c->Unmap(st.Get(), 0);
  }
  return o;
}
void ChainTests() {
  namespace fd = ::fixdepth;
  ComPtr<ID3D11Device> d;
  ComPtr<ID3D11DeviceContext> c;
  const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1};
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, want, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) return QvSkip("hook lean: no WARP device\n");
  // The state the hooks read, put back afterwards.
  const fd::State was = fd::g_s;
  void* const armWas = fd::g_armTable;
  const bool stop = fd::g_fault.Stopped(), wanted = asubg::g_upWanted;
  auto* const ctxWas = chainfast::g_ctx;
  void** const tpVt = asubg::g_tpVt;
  void* const seen = asubg::g_tpSeen[asubg::kTpUpdate];
  void* const orig = asubg::g_tpOrig[asubg::kTpUpdate];
  void* const normal = fd::g_usNormal;
  void* const normal1 = fd::g_us1Normal;
  const auto obs = asubg::g_obsUpload.exchange(&Told);
  const DWORD tid = ptiming::g_topTid.exchange(GetCurrentThreadId());
  fd::g_s = fd::State{};
  fd::g_s.ctx = c.Get(), chainfast::g_ctx = c.Get();
  fd::g_fault.SetStop(false);
  asubg::g_tpVt = nullptr, asubg::g_tpSeen[asubg::kTpUpdate] = nullptr, fd::g_usNormal = fd::g_us1Normal = nullptr;
  const bool own = d3dsub::Installed() && *reinterpret_cast<void***>(c.Get()) == d3dsub::g_own;  // the submit variant: d3d11 never swaps the private table's entries
  const Out a = Chain(d.Get(), c.Get(), 0), b = Chain(d.Get(), c.Get(), 1), m = Chain(d.Get(), c.Get(), 2);
  int by[3] = {};
  for (int x : a.table) ++by[x];
  printf("  uploads told %zu; entry held by d3d11 / watch / fixation depth after %d / %d / %d steps; arms %llu; refusals off %llu, on %llu, changing %llu\n", a.told.size(), by[0], by[1], by[2],
         (unsigned long long)a.arms, (unsigned long long)a.refused, (unsigned long long)b.refused, (unsigned long long)m.refused);
  for (const Out* o : {&b, &m})
    if (!(a == *o)) printf("  differs: bytes %d told %d table %d arms %d\n", a.bytes != o->bytes, a.told != o->told, a.table != o->table, a.arms != o->arms);
  Check(!a.bytes.empty() && a.told.size() > 500 && by[1] > 100 && by[2] > 100 && (own ? !by[0] && a.arms == 1 : by[0] > 100 && a.arms > 1),
        own ? "hook lean: the scene has both hooks in the entry; the submission thread's table is never swapped" : "hook lean: the scene has both hooks in the entry and d3d11's swaps");
  Check(a == b, "hook lean: the set on: the same bytes in every buffer, the same uploads told, the same table after every step, the same arms");
  Check(a == m, "hook lean: ... and with the key changing at every call");
  Check(a.refused > 200 && b.refused * 10 < a.refused && m.refused < a.refused, "hook lean: the entry another hook of ours holds is not asked for again");
  fd::g_s = was, fd::g_armTable = static_cast<void**>(armWas), chainfast::g_ctx = ctxWas;
  fd::g_fault.SetStop(stop);
  asubg::g_tpVt = tpVt, asubg::g_tpSeen[asubg::kTpUpdate] = seen, asubg::g_tpOrig[asubg::kTpUpdate] = orig, asubg::g_upWanted = wanted;
  asubg::g_obsUpload = obs, fd::g_usNormal = normal, fd::g_us1Normal = normal1;
  ptiming::g_topTid = tid;
}

// The marks and statistics: nothing lost whatever the key does, and a reader sees every mark of the compute UAV setter.
void CountTests() {
  std::atomic<uint64_t> n{0};
  qvbusy::LaneCount l;
  const uint64_t t0 = d3ds::OmTouches();
  bool moved = true;
  std::vector<std::thread> th;
  for (int t = 0; t < qvbusy::kLanes + 4; ++t) th.emplace_back([&, t] { for (int i = 0; i < 20000; ++i) l.Add((i + t) & 3); });
  for (int i = 0; i < 100000; ++i) {
    SetHookLean(i & kHlAll);
    LeanAdd(n, kHlCounts);
    const uint64_t b = d3ds::OmTouches();
    d3ds::OmTouched((i & 1) != 0);
    moved = moved && d3ds::OmTouches() == b + 1;
  }
  for (auto& t : th) t.join();
  Check(n.load() == 100000 && l.Sum() == uint64_t(qvbusy::kLanes + 4) * 20000 && moved && d3ds::OmTouches() == t0 + 100000,
        "hook lean: no count lost while the key changes; the setter's mark is seen at once");
}

// The two pass boundaries: a thread inside is waited for, key off, on and changed meanwhile.
void BoundaryTests() {
  namespace fd = ::fixdepth;
  bool held = fd::g_busy.Count() == 0, left = true;
  for (int mode = 0; mode < 4; ++mode) {
    SetHookLean(mode & 1 ? kHlLocks : 0);
    std::atomic<int> in{0};
    std::atomic<bool> go{false};
    std::thread t([&] {
      const qvbusy::Scope s(fd::g_busy, HookLean(kHlLocks));
      in = 1;
      while (!go.load()) Sleep(0);
    });
    while (!in.load()) Sleep(0);
    if (mode & 2) SetHookLean(mode & 1 ? 0 : kHlLocks);
    held = held && fd::g_busy.Count() == 1;
    go = true, t.join();
    left = left && fd::g_busy.Count() == 0;
  }
  Check(held && left, "hook lean: fixation depth's uninstall sees a boundary under way, key off, on and changed meanwhile");
}

// Early shaders' stop against its boundary, as OnBoundary and Drained order them: once Drained() says none is inside, no boundary still works.
void BoundaryStress() {
  const bool stop0 = eshd::g_stopping.load();
  int late = 0, ran = 0;
  for (int r = 0; r < 400; ++r) {
    SetHookLean(kHlLocks);
    eshd::g_stopping = false;
    std::atomic<bool> gone{false}, end{false};
    std::atomic<int> bad{0}, n{0};
    std::thread t([&] {
      while (!end.load(std::memory_order_relaxed)) {
        const bool outer = eshd::EnterBoundary();
        if (!eshd::g_stopping.load()) {
          if (gone.load(std::memory_order_relaxed)) bad.fetch_add(1);
          n.fetch_add(1, std::memory_order_relaxed);
        }
        if (outer) eshd::g_inBoundary.store(false, std::memory_order_release);
      }
    });
    while (n.load() < 50) Sleep(0);
    eshd::g_stopping = true;
    if (eshd::Drained()) gone = true;
    for (int i = 0; i < 200; ++i) _mm_pause();
    end = true, t.join();
    late += bad.load(), ran += n.load() > 0;
  }
  eshd::g_stopping = stop0;
  Check(late == 0 && ran == 400, "hook lean: early shaders' stop: no boundary works after the drain said none is inside (400 races)");
}

void Run() {
  printf("-- hook lean ([D3D] HookLean) --\n");
  const uint32_t was = g_hookLean.load();
  Check(HookLeanBits(0) == 0 && HookLeanBits(1) == kHlAll && HookLeanBits(255) == kHlAll && HookLeanBits(256) == 0 && HookLeanBits(256 + kHlChain) == kHlChain,
        "hook lean: the key's values and the parts they stand for");
  CountTests();
  BoundaryTests();
  BoundaryStress();
  ChainTests();
  g_hookLean = was;
}

}  // namespace hleantest
