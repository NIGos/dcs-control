// [Diag] VertItems (vert_items.h, vert_slot.h): the slot on the installed DCS, and the counter on WARP with real argument buffers behind stand-ins for
// DCS's objects. QV_VERT_ONLY=1: only these.
#pragma once

namespace verttest {

using namespace vitem;
namespace rg = resolve::gen;

struct BufObj {  // DCS's buffer object: D3D's at +0x20
  uint8_t pad[0x20] = {};
  ID3D11Buffer* b = nullptr;
};
constexpr uint32_t kRecs = 96, kBuckets = 200;
struct Rig;
Rig* g_r = nullptr;
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11Query* end = nullptr;
  ID3D11Texture2D* tex[4] = {};
  ID3D11DepthStencilView* dsv[4] = {};
  BufObj args, bucketOf, count;
  alignas(8) uint8_t mgr[0x400] = {}, mat[0x240] = {}, dctx[0x380] = {};
  void *mgrVt[1] = {}, *dispVt[12] = {}, *rcVt[1] = {};
  void *disp[1] = {}, *rc[1] = {};
  struct Item { alignas(8) uint8_t raw[0x110] = {}; };
  std::vector<Item> items = std::vector<Item>(kRecs / 2);
  std::vector<uint8_t> loaded = std::vector<uint8_t>(kRecs, 1);
  std::function<bool(uint32_t rec, int col)> filled = [](uint32_t r, int) { return r % 3 == 0; };
  bool wrongBucket = false, oddWord = false;
  int wrongCol = -1;  // -1: in every run
  uint64_t frame = 64 * 50 + 10, made = 0, asked = 0;
  int tech = 0;
  int wasCur = dpass::g_cur;
  DWORD wasRt = dpass::g_rt.load();
  uint64_t wasFrames = perfgov::g_frames.load();
  bool ok = false;
  static int __fastcall Tech(const void*) { return g_r->tech; }
  static void* __fastcall Mgr(const void*) { return g_r->mgr; }
  static void* Disp() { return g_r->disp; }
  static bool __fastcall Loaded(const void*, int number, int, int lod) { return number >= 0 && g_r->loaded[static_cast<size_t>(number) * 2 + lod]; }
  static void* const* __fastcall Args(const void* m, int number, int, uint32_t* place, int* type, int lod) {
    *place = static_cast<uint32_t>(number * 2 + lod) * 8, *type = 7;
    return reinterpret_cast<void* const*>(static_cast<const uint8_t*>(m) + 0x3b0);
  }
  static void __fastcall Draw(void* mat, void* item, void* ctx, void* r) {
    g_r->made += mat == g_r->mat && ctx == g_r->dctx && r == g_r;
    (void)item;
    const uint64_t t = __rdtsc();
    while (__rdtsc() - t < 3000) {}
  }
  Rig() {
    g_r = this;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return;
    const UINT wd[4] = {64, 64, 128, 128};
    for (int i = 0; i < 4; ++i) {
      CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_D32_FLOAT, wd[i], wd[i], 1, 1, D3D11_BIND_DEPTH_STENCIL);
      dev->CreateTexture2D(&td, nullptr, &tex[i]), dev->CreateDepthStencilView(tex[i], nullptr, &dsv[i]);
    }
    CD3D11_BUFFER_DESC bd(kRecs * 32, 0);
    bd.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    dev->CreateBuffer(&bd, nullptr, &args.b);
    CD3D11_BUFFER_DESC sd(kRecs * 4, D3D11_BIND_SHADER_RESOURCE);
    dev->CreateBuffer(&sd, nullptr, &bucketOf.b), sd.ByteWidth = kBuckets * 4, dev->CreateBuffer(&sd, nullptr, &count.b);
    auto put = [](uint8_t* o, size_t at, const void* p) { memcpy(o + at, &p, 8); };
    dispVt[11] = reinterpret_cast<void*>(&Mgr), rcVt[0] = reinterpret_cast<void*>(&Tech);
    disp[0] = dispVt, rc[0] = rcVt;
    put(mgr, 0, mgrVt), put(mgr, 0x3b0, &args), put(mgr, 0x3c0, &bucketOf), put(mgr, 0x320, &count), put(dctx, 0x370, rc);
    for (size_t i = 0; i < items.size(); ++i) {
      const int n = static_cast<int>(i), patches = 1;
      memcpy(items[i].raw + 0x108, &n, 4), memcpy(items[i].raw + 0xb8, &patches, 4);
    }
    Free();
    vitem::g_dev = dev, vitem::g_ctx = ctx, dev->AddRef(), ctx->AddRef();
    vitem::g_slots.vtMgr = mgrVt, vitem::g_slots.loaded = reinterpret_cast<void*>(&Loaded), vitem::g_slots.args = reinterpret_cast<void*>(&Args), vitem::g_dispatch = &Disp;
    vslot::g_orig = &Draw, vslot::g_tap = &Tap;
    dpass::g_rt = GetCurrentThreadId();
    vitem::g_on = true, ok = args.b && bucketOf.b && count.b && dsv[3];
  }
  ~Rig() {
    vitem::g_on = false, vslot::g_tap = nullptr, vslot::g_orig = nullptr, vitem::g_dispatch = nullptr, vitem::g_slots = vslot::Slots{};
    Free();
    dpass::g_cur = wasCur, dpass::g_rt = wasRt, perfgov::g_frames = wasFrames;
    for (auto* x : dsv) if (x) x->Release();
    for (auto* x : tex) if (x) x->Release();
    for (auto* x : {args.b, bucketOf.b, count.b}) if (x) x->Release();
    if (end) end->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    g_r = nullptr;
  }
  void Run(int bucket, int view, int cascade) {  // one pass, its chain's arguments first
    dpass::g_cur = bucket, vitem::g_cascade = cascade, ++vitem::g_pass;
    ctx->OMSetRenderTargets(0, nullptr, dsv[view]);
    const int col = ColOf(bucket, view, cascade);
    std::vector<uint32_t> a(kRecs * 8), n(kBuckets, 0);
    std::vector<int32_t> f(kRecs);
    for (uint32_t r = 0; r < kRecs; ++r) {
      const bool on = filled(r, col);
      f[r] = r % 7 == 6 && !on ? -1 : static_cast<int32_t>(r + 50);
      a[r * 8] = on ? 36 : 0, a[r * 8 + 1] = on, a[r * 8 + 7] = 0xdead;
      if (on) n[r + 50] = 2;
    }
    if (wrongBucket && (wrongCol < 0 || wrongCol == col)) n[50] = 0;
    if (oddWord) a[0] = 0;
    ctx->UpdateSubresource(args.b, 0, nullptr, a.data(), 0, 0), ctx->UpdateSubresource(bucketOf.b, 0, nullptr, f.data(), 0, 0), ctx->UpdateSubresource(count.b, 0, nullptr, n.data(), 0, 0);
    for (Item& it : items) vslot::Hook(mat, it.raw, dctx, this), ++asked;
  }
  void Frame() {
    perfgov::g_frames = frame;
    for (int c = 0; c < 4; ++c) Run(dpass::kCascade, 0, c);
    Run(dpass::kFlat, 0, -1);
    for (int v = 0; v < 4; ++v) Run(dpass::kGBuffer, v, -1);
    Done(), ++frame;
  }
  void Done() {  // the copies of a frame are there for the next one: on a busy PC the clean one of the part before came into the planted part (night of 2026-12-23)
    if (!end) {
      const D3D11_QUERY_DESC d{D3D11_QUERY_EVENT, 0};
      if (FAILED(dev->CreateQuery(&d, &end))) return;
    }
    ctx->End(end), ctx->Flush();
    while (ctx->GetData(end, nullptr, 0, 0) == S_FALSE) Sleep(0);
  }
  void Settle(int frames) {
    for (int i = 0; i < frames; ++i) Frame(), Sleep(0);
  }
};

void Pure() {
  Check(ColOf(dpass::kGBuffer, 2, -1) == 2 && ColOf(dpass::kGBuffer, 4, -1) == 4 && ColOf(dpass::kCascade, 0, 3) == 8 && ColOf(dpass::kCascade, 0, -1) == 9 && ColOf(dpass::kFlat, 0, -1) == 10 && ColOf(dpass::kOther, 0, 2) == 11 &&
            Sampled(128) && Sampled(131) && !Sampled(129),
        "vert items: columns and read frames");
  std::vector<uint32_t> w(4 * 8, 0);
  w[8] = 36, w[9] = 1;  // record 1 draws
  const std::vector<Rec> items = {{{0, 1}, 2}, {{0, 2}, 2}, {{3, 0}, 1}, {{0, 0}, 0}, {{9, 0}, 1}};
  Known k;
  Col c;
  Acc a;
  Read(w.data(), w.size(), items, 64, k, c, a);
  Check(c.readItems == 3 && c.emptyItems == 2 && c.draws == 5 && c.emptyDraws == 4 && a.outside == 1 && !a.odd && !c.was[0], "vert items: an item is empty when none of its levels draws; a record outside the buffer is counted, not judged");
  Check(KindOf(items[0], k) == kFilled && KindOf(items[1], k) == kEmpty && KindOf(items[3], k) == kIdle && KindOf(items[4], k) == kUnknown, "vert items: a call's kind by the last read");
  w[16] = 12, w[17] = 1;  // record 2 too, 3 frames later
  Read(w.data(), w.size(), items, 67, k, c, a);
  Check(c.was[0] == 2 && c.refilled[0] == 1 && !c.was[1], "vert items: empty 3 frames before and drawn now");
  Read(w.data(), w.size(), items, 128, k, c, a);
  Check(c.was[1] == 1 && !c.refilled[1], "vert items: ... and 61 frames before");
  w[25] = 1;  // an instance without vertices
  Read(w.data(), w.size(), items, 200, k, c, a);
  Check(a.odd == 1, "vert items: the instance word that does not follow the vertices is counted");
  const int32_t of[4] = {-1, 5, 6, 7};
  const uint32_t n[8] = {0, 0, 0, 0, 0, 1, 0, 3};
  Acc b;
  w[25] = 0;
  Against(w.data(), w.size(), of, 4, n, 8, b);
  Check(b.bothEmpty == 1 && b.bothFilled == 1 && b.against == 1 && b.wider == 1 && !b.outside, "vert items: a record that draws though its bucket is empty is told from one that is only wider");
  Against(w.data(), w.size(), of, 1, n, 8, b);
  Check(b.outside == 2 && b.checks == 2, "vert items: records drawn beyond the end of record -> bucket are counted, not passed over");
}

void Live() {
  Rig r;
  if (!r.ok) return Check(false, "vert items: the WARP rig");
  r.loaded[1] = 0, r.loaded[2] = r.loaded[3] = 0;  // item 0 has one level, item 1 none
  r.Settle(64 * 3);
  Acc a = vitem::g_acc;
  Check(r.made == r.asked && r.asked == 192ull * 9 * kRecs / 2, "vert items: every call reaches DCS once, with its arguments");
  bool cols = true, share = true;
  for (int i = 0; i < kCols; ++i) {
    const bool has = i != 4 && i != 9 && i != 11;
    if (i != 4) cols = cols && (a.c[i].items != 0) == has;  // gbuffer-x: before the views are learnt
    if (!has || i == 4) continue;
    share = share && a.c[i].reads >= 4 && a.c[i].idle * 48 == a.c[i].items && a.c[i].draws && a.c[i].was[0] && a.c[i].was[1] && !a.c[i].refilled[0] && !a.c[i].refilled[1];
    uint64_t empty = 0;
    for (uint32_t n = 0; n < kRecs / 2; ++n) {
      const bool l0 = r.loaded[n * 2], l1 = r.loaded[n * 2 + 1];
      empty += (l0 || l1) && !(l0 && n * 2 % 3 == 0) && !(l1 && (n * 2 + 1) % 3 == 0);
    }
    share = share && a.c[i].emptyItems == empty * a.c[i].reads && a.c[i].readItems == 47 * a.c[i].reads;
    share = share && a.c[i].n[kEmpty] && a.c[i].n[kFilled] && a.c[i].n[kIdle] && a.c[i].ticks[kEmpty] >= 3000 * a.c[i].n[kEmpty];
  }
  Check(cols && share, "vert items: by column: the items, the empty ones, none filled again, each kind timed");
  Check(!a.odd && !a.outside && !a.fault && !a.against && !a.wider && a.checks == 6 && a.bothEmpty && a.bothFilled && !a.noCopy && !a.lost, "vert items: no complaint, the records agree with their buckets");
  for (const std::string& l : Lines(a, 10, 3e9, 20)) printf("  %s\n", l.c_str());
  vitem::g_acc = Acc{}, r.wrongBucket = true;
  r.Settle(70);
  Check(vitem::g_acc.against == vitem::g_acc.checks && vitem::g_acc.checks, "vert items: planted: a record that draws under an empty bucket is seen");
  if (vitem::g_acc.against != vitem::g_acc.checks || !vitem::g_acc.checks) printf("   checks=%llu against=%llu lost=%llu\n", static_cast<unsigned long long>(vitem::g_acc.checks), static_cast<unsigned long long>(vitem::g_acc.against), static_cast<unsigned long long>(vitem::g_acc.lost));
  // in one pass or view only: each has its turn
  bool turn = true;
  for (const int col : {0, 1, 2, 3, 5, 6, 7, 8, 10}) {
    vitem::g_acc = Acc{}, r.wrongCol = col;
    r.Settle(64 * 6);
    const Acc& p = vitem::g_acc;
    turn = turn && p.against && p.against == p.c[col].against && p.c[col].against == p.c[col].checks;
    for (const int o : {0, 1, 2, 3, 5, 6, 7, 8, 10}) turn = turn && p.c[o].checks;
  }
  Check(turn, "vert items: planted in one pass or view only: seen there, and every other one was asked");
  vitem::g_acc = Acc{}, r.wrongCol = -1, r.wrongBucket = false, r.oddWord = true;
  r.Settle(70);
  Check(vitem::g_acc.odd > 0, "vert items: planted: instances without vertices are seen");
  r.oddWord = false;
  uint64_t f0 = r.frame;
  r.filled = [&](uint32_t q, int col) { return q % 3 == 0 || (col == 2 && q == 4 && r.frame % 64 >= 2); };
  (void)f0, vitem::g_acc = Acc{};
  r.Settle(130);
  Check(vitem::g_acc.c[2].refilled[0] && !vitem::g_acc.c[1].refilled[0] && !vitem::g_acc.c[5].refilled[0], "vert items: planted: an item filled again within 3 frames is seen, in its view only");
  vitem::g_acc = Acc{}, r.tech = -1;
  r.Settle(4);
  Check(vitem::g_acc.c[5].idle == vitem::g_acc.c[5].items && vitem::g_acc.c[5].items && !vitem::g_acc.fault, "vert items: a pass without a technique draws nothing");
  r.tech = 0, NoteMission();
  r.Frame();
  Check(!vitem::g_mission.load() && vitem::g_known[5].v.empty(), "vert items: a mission event forgets the records");
  r.mgrVt[0] = nullptr, vitem::g_slots.vtMgr = nullptr, vitem::g_acc = Acc{};
  r.Settle(2);
  Check(vitem::g_acc.fault && r.made == r.asked, "vert items: another manager class is counted, DCS's call is made");
}

void Installed() {
  if (!dcsinstall::Found()) return dcsinstall::Skip("vert items: the slot");
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;
  {
    rstest::Image etg;
    vslot::Slots s;
    std::string keep;
    const bool in = etg.Load(L"edterrainGraphics41.dll");
    resolve::Engine e(rg::kManifest);
    const char* why = in ? vslot::ResolveIn(e, etg.p, &s, &keep) : "not mapped";
    Check(!why && s.item.fn == etg.p + 0xb2970 && s.item.grant.size() == 8 && s.loaded == etg.p + 0xa1db0 && s.args == etg.p + 0xa0200, "vert items: the installed DCS: the slot and the two getters at the analysed places");
    if (why) printf("     %s\n", why);
  }
  {
    rstest::Image etg;
    etg.Load(L"edterrainGraphics41.dll");
    etg.p[0xb2970 + rstest::Unmasked(rg::kSig_ETG_vertInstancerRender, 0x40)] ^= 1;
    vslot::Slots s;
    std::string keep;
    resolve::Engine e(rg::kManifest);
    const char* why = vslot::ResolveIn(e, etg.p, &s, &keep);
    Check(why && strstr(why, "etg.metaMaterialVertInstancer2.render"), "vert items: a changed item call is refused by name");
  }
  {
    rstest::Image etg;
    etg.Load(L"edterrainGraphics41.dll");
    const bool hidden = rs7ctest::HideAnchor(etg, rw1btest::Hint(rg::ETG_zoneDecoder));
    vslot::Slots s;
    std::string keep;
    resolve::Engine e(rg::kManifest);
    const char* why = vslot::ResolveIn(e, etg.p, &s, &keep);
    Check(hidden && why && strstr(why, "forbidden"), "vert items: without the zone check's anchors the slot is forbidden");
  }
  resolve::cache::g_disabled = saved;
}

void Run() {
  printf("\n[vert items]\n");
  Check(!Config{}.diagVertItems && !vslot::Installed(), "vert items: off by default, nothing installed");
  Pure(), Live(), Installed();
}

}  // namespace verttest
