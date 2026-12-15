// [Suite] CbShareCount (cb_share_count.h): the buffer walk, repeats per frame, the timer's way in and out of the context
// table, the lines. QV_CBSHARE_ONLY=1: only these.
#pragma once

namespace cbsharetest {

// An FX pass with a VS and a PS block; block b holds the buffers cb[b][..]. Layout: fx_apply_count.h.
struct Rig {
  uint8_t pass[0x100] = {}, blk[2][0x100] = {}, dep[2][0x20] = {}, cb[4][0x60] = {}, bytes[4][256] = {};
  void* list[2][3] = {};
  void* table[160] = {};
  void** ctx = table;
  int real = 0;
  bool toggle = false;
  template <typename T>
  static void W(uint8_t* p, size_t off, T v) { memcpy(p + off, &v, sizeof(v)); }
  void Dirty(int i, uint8_t flags = 1) { cb[i][0x5c] = flags; }
  Rig() {
    for (int i = 0; i < 4; ++i) W(cb[i], 0x10, static_cast<void*>(cb[i])), W(cb[i], 0x20, static_cast<void*>(bytes[i])), W(cb[i], 0x28, 144u);
    list[0][0] = cb[0], list[0][1] = cb[1], list[1][0] = cb[1], list[1][1] = cb[2], list[1][2] = cb[3];
    for (int b = 0; b < 2; ++b) {
      W(pass, b ? 0xc8 : 0xc0, static_cast<void*>(blk[b]));
      W(blk[b], 0x20, 1u), W(blk[b], 0x28, static_cast<void*>(dep[b]));
      W(dep[b], 4, b ? 3u : 2u), W(dep[b], 8, static_cast<void*>(list[b]));
    }
    table[cbshare::kUsSlot] = reinterpret_cast<void*>(&Us);
  }
  static Rig* cur;
  static void STDMETHODCALLTYPE Us(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT) {
    ++cur->real;
    if (cur->toggle) cur->table[cbshare::kUsSlot] = reinterpret_cast<void*>(&Us);  // d3d11 writing its own entry back
  }
  static uint64_t __fastcall Apply(uint8_t* pass, uint64_t, void* ctx, uint64_t) {  // DCS's: every dirty buffer once
    cbshare::Up up[cbshare::kMaxUp];
    const int n = cbshare::ScanRaw(pass, up);
    for (int i = 0; i < n; ++i) {
      auto fn = reinterpret_cast<cbshare::UsFn>((*static_cast<void***>(ctx))[cbshare::kUsSlot]);
      fn(static_cast<ID3D11DeviceContext*>(ctx), nullptr, 0, nullptr, up[i].bytes, up[i].size, up[i].size);
      static_cast<uint8_t*>(up[i].cb)[0x5c] &= 0xfe;
    }
    return 77;
  }
};
Rig* Rig::cur = nullptr;

void Run() {
  using namespace cbshare;
  printf("constant upload count:\n");
  auto rig = std::make_unique<Rig>();
  Rig& r = *rig;
  Rig::cur = &r;
  Up up[kMaxUp];
  Check(Scan(r.pass, up) == 0, "cb share: a clean buffer is no upload");
  r.Dirty(0), r.Dirty(1), r.Dirty(2), r.Dirty(3, 0x81);
  Check(Scan(r.pass, up) == 3 && up[0].cb == r.cb[0] && up[1].cb == r.cb[1] && up[2].cb == r.cb[2] && up[1].size == 144,
        "cb share: the dirty buffers once each, a user-managed one not, in Apply's order");
  Check(Scan(reinterpret_cast<const uint8_t*>(16), up) == -1, "cb share: an unreadable pass is a read failure");

  g_acc = Acc{};
  g_last.clear();
  r.bytes[1][3] = 9;  // 0 and 2 equal, 1 differs
  NewFrame(3);
  CountHash(r.pass);
  Check(g_kind == kHash && g_acc.uploads == 3 && g_acc.repeats == 1 && g_acc.repeatBytes == 144 && g_acc.own == 0 &&
            g_acc.sizes[1] == 3 && r.cb[0][0x5c] == 1 && r.real == 0,
        "cb share: the same bytes in another buffer are a repeat; nothing uploaded or written by the count");
  NewFrame(11);
  CountHash(r.pass);
  Check(g_acc.hashFrames == 2 && g_acc.uploads == 6 && g_acc.repeats == 2 && g_acc.own == 3,
        "cb share: a new frame forgets the contents; the buffers' own last contents are kept");
  bool full = false;
  Seen s;
  s.NewFrame();
  for (uint64_t k = 1; k <= kTable; ++k) s.Put(k * 0x9e3779b97f4a7c15ull, 64, &full);
  Check(full && s.Put(0x9e3779b97f4a7c15ull, 64, &full) && !s.Put(0x9e3779b97f4a7c15ull, 65, &full),
        "cb share: a full table says so and still ends; the size is part of the content");

  g_orig = &Rig::Apply, g_rt = GetCurrentThreadId(), g_acc = Acc{};
  const bool armed = fixdepth::g_usArmed;
  fixdepth::g_usArmed = false;
  void* const us = r.table[kUsSlot];
  const uint64_t ret = TimedApply(r.pass, 0, &r.ctx, 0, 1e9);
  Check(ret == 77 && r.real == 3 && g_acc.timed == 3 && g_acc.lost == 0 && r.table[kUsSlot] == us,
        "cb share: a timed Apply makes every upload once, each timed, and the context entry is back after it");
  r.Dirty(0), r.Dirty(1), r.toggle = true, r.real = 0;
  TimedApply(r.pass, 0, &r.ctx, 0, 1e9);
  Check(r.real == 2 && g_acc.timed == 3 && g_acc.lost == 2 && r.table[kUsSlot] == us,
        "cb share: d3d11 writing its entry back inside the Apply: uploads made, the Apply left out of the time");
  r.Dirty(0), r.toggle = false, r.real = 0, fixdepth::g_usArmed = true;
  TimedApply(r.pass, 0, &r.ctx, 0, 1e9);
  fixdepth::g_usArmed = armed;
  Check(r.real == 1 && g_acc.armed == 1 && g_acc.timed == 3, "cb share: not timed while fixation depth holds the entry");
  g_orig = nullptr;

  Acc a;
  a.hashFrames = 2, a.uploads = 16000, a.repeats = 12000, a.timeFrames = 1, a.timeUploads = 8000, a.timed = 8000, a.ticks = 8000 * 60;
  a.hist[10] = 8000;
  const auto l = FormatLines(a, 10, 1e9, 10);
  Check(l.size() == 2 && l[0].find(" uploads=8000.0 ") != std::string::npos && l[0].find(" repeats=6000.0 ") != std::string::npos &&
            l[1].find(" ns_mean=50.0 ns_p50=52.5 ") != std::string::npos && l[1].find(" upload_ms=0.400 net_ms=0.168") != std::string::npos,
        "cb share: lines: per frame, the clock taken off, net = repeats x (ns - 22)");
  int kinds[3] = {};
  for (uint64_t f = 0; f < 16; ++f) ++kinds[KindOf(f)];
  Check(kinds[kPass] == 13 && kinds[kHash] == 2 && kinds[kTime] == 1, "cb share: of 16 frames 2 hashed, 1 timed, 13 passed");
  Check(!Config{}.suiteCbShareCount && !g_slot && !g_on.load(), "cb share: off by default, no slot taken");
}

}  // namespace cbsharetest
