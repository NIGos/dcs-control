// [RtMeasure] EmptyItemsSkip's live guard: is what the proof read still what DCS's culling reads? (notes/empty-items.md, "The saving, measured".)
// The offline proof refuses a chain whose tables, parser layout, block contents or other producers differ from the recorded ones. This is the same test
// while DCS runs: every write DCS makes into those buffers is seen at its source, and each producer of a chain is looked at when it is dispatched.
//
// The source: dx11backend's classes. These functions of 2.9.33's dx11backend write a structured or constant buffer (every call and jump through D3D's Map,
// UpdateSubresource and Copy* slots in its whole code listed 2026-12-17, also in functions without unwind data; the others write textures, vertex, index
// and plain buffers), and all of them are hooked:
//   DX11StructuredBuffer::update (slot 2) and ::map (slot 3)    the tables, the instances, the block list, the list of 52-byte objects
//   DX11ConstantBuffer::update (slot 2) and ::map (slot 3)      b10 and b11 (Visualizer 0x13346f, edterrainGraphics41 0x118113)
//   DX11Renderer's copies of structured buffers (slots 17, 18, 21, 22: whole and in part) and into a constant buffer (19)    into a watched one: content not known
//   DX11StructuredBuffer 11 and 12 (a counter's value into a buffer)                                                        the same
// The capture of D3D's UpdateSubresource (asub_grid.h) is not enough: it missed writes to the block table in 5 of 6 older flights, and the camera's
// constants in about one chain in 40, because d3d11 swaps its table behind it. It is kept as a cross-check: an update it sees of a watched buffer that
// did not come through these functions ends the proof (Direct). No function of dx11backend is protected; the buffer classes' slots give out sizes and
// the CPU's pointer of a map, never D3D's object. Not covered: a Map or copy at D3D by code that has the pointer from elsewhere; a copy made through one
// of this payload's own copies of the renderer's vtable (shadow and G-buffer recorders, inside their passes only), if that was taken before these hooks.
//
// GPU writes: refused by the buffer's flags. In round 20261210-0810 (2.9.33.31054) the write watch of EmptySkip2 found none of t3, t4, t8, sub, t7, t9,
// b10, b11 writable in 59,926 looks. The ground details' list was not among them; DCS's only writable one of 32 bytes is the grass's (0x2e7f2).
//
// Begin: when EmptyItemsCount starts a folder. From there on a block written to, in the block table or in the instances, is no longer known until its new
// entry and all its instances were seen and the proof's own test says that they can fill no proven place (Judge, worker; in round 20261217-1316 DCS
// rewrote 8 far blocks, and cascade 3 was lost); a table written to, another buffer in its place or a mission event ends the proof. All recordings of the folder are made of copies issued
// after Begin, so a block never written to is the recorded one to the byte.
//
// Render thread but for Install / Uninstall / Request (worker); the hooks may run on any thread. Included by empty_live.h before namespace eolive.
#pragma once
#include "empty_item_list.h"

namespace eiguard {

enum Role : int { kObj = 0, kLod, kBlk, kInst, kSub, kGround, kRoles };  // t3, t4, t8, t7; addsubobjects' t1; the ground details' list
const char* const kRoleNames[kRoles] = {"objects", "levels", "blocks", "instances", "sub-objects", "ground details"};

using SbUpdateFn = bool(__fastcall*)(void* self, uint32_t off, const void* data, int32_t size);
using SbMapFn = void*(__fastcall*)(void* self, int flags);
using CbUpdateFn = bool(__fastcall*)(void* self, const void* data, int32_t size);
SbUpdateFn g_sbUpdate = nullptr;
SbMapFn g_sbMap = nullptr;
CbUpdateFn g_cbUpdate = nullptr;
using CbMapFn = void*(__fastcall*)(void* self, void*, void*, void*);
using CopyFn = void(__fastcall*)(void* self, const void* from, const void* to);
using CopyPartFn = void(__fastcall*)(void* self, const void* from, const void* to, int, int, int);
using CountFn = bool(__fastcall*)(void* self, const void* to, uint32_t at);  // 0x320f0 hands r8 on to D3D as it came: the offset
CbMapFn g_cbMap = nullptr;
CopyFn g_copy = nullptr, g_copyCb = nullptr;
CopyPartFn g_copyPart = nullptr;
CountFn g_countTo = nullptr;
constexpr size_t kSbBuf = 0x20, kCbBuf = 0x28;  // their ID3D11Buffer*

struct Up {  // DCS's last upload into one buffer
  ID3D11Buffer* buf = nullptr;
  std::vector<uint8_t> bytes;
  uint64_t seq = 0;
  bool ok = false;
  bool dyn = false;  // a write throws the rest away
};
// A list of 52-byte objects: the types of its last upload (0xb183e writes it whole, from its start), behind them what earlier uploads left there.
struct Objs {
  ID3D11Buffer* buf = nullptr;
  std::vector<int32_t> types;
  uint32_t n = 0;  // of the last upload
  bool ok = false;
  uint64_t used = 0;
  bool fresh = false;  // written to since its last dispatch was looked at
};
constexpr size_t kObjsMax = 48;
constexpr int32_t kUnknownType = INT32_MIN;

SRWLOCK g_lock = SRWLOCK_INIT;
std::atomic<bool> g_live{false};            // between Begin and the end of the hooks
std::atomic<bool> g_lightReq{false}, g_light{false};  // the next Begin's; the one that stands is light: only the camera is followed (the lever rests), no chain is ever good
std::atomic<uint32_t> g_req{0}, g_gen{0};   // asked for by the worker; begun by the render thread
qvbusy::InFlight g_inHook;                  // busy_lanes.h: two locked adds per call, or with [D3D] PayloadLean (kPlGuard) this thread's lane
std::atomic<uint64_t> g_passes{0};          // calls of the three hooks (a lost count under two threads does not matter)
std::atomic<bool> g_hooked{false};
// under g_lock
ID3D11Buffer* g_buf[kRoles] = {};
ID3D11Buffer* g_old[kRoles] = {};           // of the watch before, until this one has seen its own: their writes still count
std::vector<uint32_t> g_bad;                // a bit for each block written to
using WordsP = std::shared_ptr<std::vector<uint32_t>>;
struct New {                                // what DCS wrote into a block since Begin
  eoracle::Block blk{};
  WordsP w;                                 // its instances from the first on; shared with a list maker's copy (Marked), never changed while it is
  bool entry = false;                       // its entry is known
  bool entryW = false, instW = false;       // its entry, its instances were written to (what was not is still the recorded one)
  uint64_t ver = 0;
  uint64_t instVer = 0;                     // ver of the last write to its instances
};
std::unordered_map<uint32_t, New> g_new;
// Contents kept here: full blocks of 4 KB, at most 96 MB. A list along the way takes them over (empty_item_proof.h MakeList), so in flight they are what keeps
// the recordings current; once the lever has them they go from here (Release), and only what was written since counts: before 2026-12-22 the room was full for
// good after 13 minutes of flight (round 20261222-1504). A block with no room stays unknown (c_full), and the chains that list it are DCS's until it is
// written to again or the next recordings. What was written of a block (its flags, its entry) is kept whatever the room: it says what is not as recorded.
constexpr size_t kNewMax = 24576, kJudgeMost = 64;  // of them judged at once
uint64_t g_newSeq = 0;
std::atomic<size_t> g_kept{0};
size_t g_relAt = 0;             // blocks of g_new with contents; up to which of g_marks they were let go (Release)
std::deque<uint32_t> g_marks;               // every block written to since Begin, in order: a list says up to which of them it has the contents (List::markAt)
constexpr size_t kMarksMost = 4u << 20;     // 16 MB: some hours of flight
// What one list says of the blocks written to. Two: the lever checks a new list while the one before is still used, and each is asked with its own.
struct Judged {
  uint64_t id = ~0ull;                      // the list ([D3D] EmptyItemSkip's own id; 0 for the measurement's one list)
  size_t at = 0;                            // up to which of g_marks it has judged them
  std::vector<uint32_t> fits;               // a bit for each block of them that the proof covers
  std::vector<uint32_t> fitsView;           // ... and that the list's view part covers too (empty_item_view.h); cleared wherever fits is
  std::vector<uint32_t> fitsCells;          // ... and its cascade part (empty_item_cells.h), the same
};
Judged g_judged[2] = {{0, 0, {}, {}}, {}};
const Judged g_noneJudged;
inline const Judged& JudgedFor(uint64_t id) {  // of a list that was not taken: nothing fits
  for (const Judged& j : g_judged)
    if (j.id == id) return j;
  return g_noneJudged;
}
std::atomic<uint64_t> g_listId{0};          // the list taken last
std::atomic<bool> g_adoptReq{false};        // another list was taken: its judgments begin (TakeAdopted, under the lock)
std::string g_broken;
std::atomic<bool> g_brokeOff{false};       // g_broken is set: read without the lock by the skip, which then leaves nothing more out of the chain it took before (Codex review 2026-12-21)
std::string g_seen;                        // the buffers taken, for the log
Up g_list, g_cb10, g_cb11;
std::vector<Objs> g_objs;
std::vector<int32_t> g_past;                // types uploaded in this chain and replaced before any dispatch of them was seen
uint64_t g_seq = 0, g_listSeen = 0, g_frame = 0;
std::atomic<uint32_t> g_tid{0};             // the thread Begin ran on: DCS's context is its own
std::atomic<uint64_t> c_fits{0}, c_fitsNot{0};  // blocks judged
std::atomic<uint64_t> c_lowered{0}, c_unknown{0}, c_full{0};  // blocks that fit after places were given back to DCS; whose content is not known whole; no room to keep one
std::atomic<HANDLE> g_judgeEv{nullptr};         // the lever's judge sleeps on it (empty_item_lever.h)
std::atomic<uint64_t> c_blocks{0}, c_tables{0}, c_lists{0}, c_cbs{0};
eoracle::Cam g_cam;                         // of the chain that runs
bool g_haveCam = false;
const void* g_main = nullptr;               // its records (a key only)
// what the hooks look for; any thread reads it without the lock
constexpr size_t kKeys = kRoles + 3 + kObjsMax;
std::atomic<const void*> g_keys[kKeys] = {};
std::atomic<int> g_nKeys{0};
std::atomic<uint64_t> g_sieve[4] = {};      // a bit per key: most of DCS's buffers end here
inline uint32_t SieveBit(const void* b) {
  const auto v = reinterpret_cast<uintptr_t>(b);
  return static_cast<uint32_t>(v >> 4 ^ v >> 12 ^ v >> 20) & 255;
}

struct Lock {
  Lock() { AcquireSRWLockExclusive(&g_lock); }
  ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
};
// The same for the payload's own threads. A fault that ends one of them skips the destructors (exit_guard.h), and DCS's render thread takes this lock at
// each upload: so it is known who holds it, and LetGo gives it back.
std::atomic<DWORD> g_lockBy{0}, g_adoptBy{0};
struct OwnLock {
  OwnLock() { AcquireSRWLockExclusive(&g_lock), g_lockBy = GetCurrentThreadId(); }
  ~OwnLock() { g_lockBy = 0, ReleaseSRWLockExclusive(&g_lock); }
};
inline ID3D11Buffer* Keep(ID3D11Buffer* b) {  // held: its address cannot come back as another buffer
  if (b) b->AddRef();
  return b;
}
inline void Drop(ID3D11Buffer*& b) {
  if (b) b->Release();
  b = nullptr;
}
void Keys() {
  int n = 0;
  for (int r = 0; r < kRoles; ++r) g_keys[n++] = g_buf[r] ? g_buf[r] : g_old[r];  // never both (Adopt): one place, so that a write during a change of watch finds it
  for (const Up* u : {&g_list, &g_cb10, &g_cb11}) g_keys[n++] = u->buf;
  for (const Objs& o : g_objs) g_keys[n++] = o.buf;
  g_nKeys = n;
  uint64_t s[4] = {};
  for (int i = 0; i < n; ++i)
    if (const void* k = g_keys[i].load()) s[SieveBit(k) >> 6] |= 1ull << (SieveBit(k) & 63);
  for (int i = 0; i < 4; ++i) g_sieve[i] = s[i];
}
inline bool Watched(const void* b) {
  const uint32_t h = SieveBit(b);
  if (!(g_sieve[h >> 6].load(std::memory_order_relaxed) >> (h & 63) & 1)) return false;
  const int n = g_nKeys.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_keys[i].load(std::memory_order_relaxed) == b) return b != nullptr;
  return false;
}
void Break(const std::string& why) {
  if (g_broken.empty()) g_broken = why;
  g_brokeOff.store(true);
}
void Put(Up& u, uint32_t off, const void* data, size_t n, bool whole) {
  if (!off) u.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + n), u.ok = true;
  else if (!whole && !u.dyn && off <= u.bytes.size()) {
    if (u.bytes.size() < off + n) u.bytes.resize(off + n);
    memcpy(&u.bytes[off], data, n);
  } else u.ok = false;
  u.seq = ++g_seq;
}
void TakeAdopted();
void MarkBlocks(uint64_t a, uint64_t b) {  // [a, b)
  for (uint64_t i = a; i < b; ++i) {
    if (i >> 5 >= g_bad.size()) return Break("a write past the blocks");
    g_bad[i >> 5] |= 1u << (i & 31);
    for (Judged& j : g_judged) {
      if (i >> 5 < j.fits.size()) j.fits[i >> 5] &= ~(1u << (i & 31));
      if (i >> 5 < j.fitsView.size()) j.fitsView[i >> 5] &= ~(1u << (i & 31));
      if (i >> 5 < j.fitsCells.size()) j.fitsCells[i >> 5] &= ~(1u << (i & 31));
    }
    if (g_marks.size() >= kMarksMost) return Break("more writes into the blocks than are followed");
    g_marks.push_back(static_cast<uint32_t>(i));
  }
  c_blocks.fetch_add(b - a, std::memory_order_relaxed);
}
// Keeps what was written: [off, off + n) of a buffer with `each` bytes a block. A part that does not follow on what is known makes the rest unknown.
void KeepNew(bool entries, uint64_t off, const uint8_t* p, uint64_t n, uint64_t each) {
  for (uint64_t at = off; at < off + n;) {
    const uint64_t b = at / each, in = at - b * each, len = (std::min)(each - in, off + n - at);
    at += len;
    const uint8_t* const from = p + (at - len - off);
    New& x = g_new[static_cast<uint32_t>(b)];
    x.ver = ++g_newSeq;
    if (entries) {
      x.entryW = true;
      if (x.entry = !in && len == each; x.entry) memcpy(&x.blk, from, sizeof(x.blk));
      continue;
    }
    x.instW = true, x.instVer = x.ver;
    const size_t had = x.w ? x.w->size() : 0;
    if (in % 4 || len % 4 || in / 4 > had) g_kept -= x.w != nullptr, x.w.reset();
    else if (!x.w && g_kept >= kNewMax) c_full.fetch_add(1, std::memory_order_relaxed);  // it stays unknown
    else {
      g_kept += !x.w;
      if (!x.w || x.w.use_count() > 1) x.w = std::make_shared<std::vector<uint32_t>>(!in && len == each || !x.w ? std::vector<uint32_t>{} : *x.w);  // a list maker reads the old one
      else std::atomic_thread_fence(std::memory_order_acquire);
      if (x.w->size() < (in + len) / 4) x.w->resize((in + len) / 4);
      memcpy(x.w->data() + in / 4, from, len);
    }
  }
}
// data null: the new content is not known.
void Past(const Objs& o) {
  if (!o.ok || g_past.size() > (1u << 20)) g_past.push_back(kUnknownType);
  else g_past.insert(g_past.end(), o.types.begin(), o.types.end());
}
// A predicated block of [Water] SkipHiddenWater (w1_water.h; render thread): what DCS wrote in it is issued once more behind it, from here on
// and not from DCS's classes. That is no strange write: the bytes are the ones Wrote and WroteCb were told.
bool g_blkOpen = false, g_blkAgain = false;
std::vector<const void*> g_blkWrote;  // the watched buffers written to in it
std::atomic<uint64_t> c_again{0}, c_againOther{0};  // such writes; of those, with other bytes than known here
inline void InBlock(const void* b) {
  if (g_blkOpen && std::find(g_blkWrote.begin(), g_blkWrote.end(), b) == g_blkWrote.end()) g_blkWrote.push_back(b);
}
std::atomic<uint64_t> g_lists{0};   // uploads of the block list: a new chain comes, whether or not its parser is seen
std::atomic<uint64_t> g_writes{0};  // of watched buffers: two dispatches with one between them are not the same one seen twice (empty_live.h ObsDispatch)
void Wrote(ID3D11Buffer* b, uint32_t off, const void* data, int32_t size) {
  const eiskip::Watch watch;
  g_writes.fetch_add(1, std::memory_order_relaxed);
  Lock lock;
  InBlock(b);
  if (b == g_list.buf) {
    c_lists.fetch_add(1, std::memory_order_relaxed), g_lists.fetch_add(1, std::memory_order_relaxed);
    if (data && size > 0) Put(g_list, off, data, static_cast<size_t>(size), false);
    else g_list.ok = false;
  }
  for (Objs& o : g_objs) {
    if (o.buf != b) continue;
    if (o.fresh) Past(o);
    o.fresh = true;
    o.ok = data && !off && size >= 0 && size % 52 == 0 && size <= (4 << 20);
    o.n = o.ok ? static_cast<uint32_t>(size) / 52 : 0;
    if (!o.ok) std::fill(o.types.begin(), o.types.end(), kUnknownType);  // until an upload as long as any before it, a later one covers only its own
    if (o.ok && o.types.size() < o.n) o.types.resize(o.n);
    for (uint32_t i = 0; i < o.n; ++i) memcpy(&o.types[i], static_cast<const uint8_t*>(data) + i * 52ull + 36, 4);
  }
  for (int r = 0; r < kRoles; ++r) {
    if (g_old[r] == b) (r == kBlk || r == kInst ? c_blocks : c_tables).fetch_add(1, std::memory_order_relaxed);
    if (g_buf[r] != b) continue;
    if ((r == kBlk || r == kInst) && data) {
      if (size <= 0) continue;
      const uint64_t each = r == kBlk ? sizeof(eoracle::Block) : 4096;
      MarkBlocks(off / each, (static_cast<uint64_t>(off) + static_cast<uint32_t>(size) + each - 1) / each);
      KeepNew(r == kBlk, off, static_cast<const uint8_t*>(data), static_cast<uint32_t>(size), each);
      if (const HANDLE ev = g_judgeEv.load(std::memory_order_relaxed)) SetEvent(ev);
    } else c_tables.fetch_add(1, std::memory_order_relaxed), Break(std::string("the table of ") + kRoleNames[r] + " was written to");
  }
}

// ---------------------------------------------------------------------------
// The hooks (vtable slots; DCS's function is always called)
// ---------------------------------------------------------------------------
// Both who wait on the count write first what a hook reads after it counted itself in (busy_lanes.h's order): Uninstall g_live, Adopt the keys.
struct InHook {
  qvbusy::Scope in;
  InHook() : in(g_inHook, PayloadLean(kPlGuard)) {
    if (!in.OnLane() || !eilist::g_lean.load(std::memory_order_relaxed)) g_passes.store(g_passes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);  // for the log's watch_ms; several threads write it, beside what every upload reads
  }
};
// The calls so far. Lean: those on a lane are counted there already.
inline uint64_t Passes(bool lean) { return g_passes.load(std::memory_order_relaxed) + (lean ? g_inHook.Entered() : 0); }
thread_local bool t_inUpdate = false;  // inside one of the two updates: a dynamic buffer's maps itself, and both end in D3D's
// A second listener ([D3D] ComputeCull, compute_cull_lever.h): told of every buffer these functions write to, before the write and (after) behind it,
// on whatever thread. The hooks stay in while either needs them.
std::atomic<void (*)(ID3D11Buffer* b, bool after)> g_also{nullptr};
// A third ([Water] SkipHiddenWater, w1_water.h): while one of its predicated blocks is open it is told of each write before it is made.
bool g_forWater = false;  // worker: it needs the hooks
// A fourth ([Views] LampLight, view_fix.h): what a constant buffer's update sends. It gives back the data itself or a copy of its own with a value changed.
using UploadFn = const void* (*)(const void* data, int32_t size);
std::atomic<UploadFn> g_upload{nullptr};
int BlockRole(const ID3D11Buffer* b, bool constants) {
  Lock lock;
  if (b == g_cb10.buf || b == g_cb11.buf) return ptiming::kBrCamera;
  if (constants) return ptiming::kBrConst;
  return Watched(b) ? ptiming::kBrTerrain : ptiming::kBrStruct;
}
struct Also {
  void (*const f)(ID3D11Buffer*, bool) = g_also.load(std::memory_order_acquire);
  ID3D11Buffer* const b;
  explicit Also(ID3D11Buffer* x, bool constants = false, uint32_t off = 0, const void* data = nullptr, int32_t size = 0) : b(x) {
    if (const auto w = ptiming::g_blockWrite.load(std::memory_order_relaxed)) w(b, BlockRole(b, constants), off, data, size);
    if (f) f(b, false);
  }
  ~Also() { if (f) f(b, true); }
};
struct InUpdate {
  const bool was = t_inUpdate;
  InUpdate() { t_inUpdate = true; }
  ~InUpdate() { t_inUpdate = was; }
};
// A watched buffer written to by another thread: its order with the dispatches is not known. The marks of the write are made as well.
void Foreign() {
  if (GetCurrentThreadId() == g_tid.load(std::memory_order_relaxed)) return;
  Lock lock;
  Break("a watched buffer was written to by another thread");
}
inline ID3D11Buffer* At(const void* self, size_t off) {
  ID3D11Buffer* b;
  memcpy(&b, static_cast<const uint8_t*>(self) + off, sizeof(b));
  return b;
}
bool __fastcall SbUpdate(void* self, uint32_t off, const void* data, int32_t size) {
  InHook in;
  const InUpdate up;
  const Also also(At(self, kSbBuf), false, off, data, size);
  ID3D11Buffer* b = g_live.load(std::memory_order_relaxed) ? At(self, kSbBuf) : nullptr;
  if (!Watched(b)) b = nullptr;
  if (b) Foreign(), Wrote(b, off, data, size);
  const bool r = g_sbUpdate(self, off, data, size);
  if (b && !r) Wrote(b, off, nullptr, size);  // refused by DCS: what the buffer holds is not known
  return r;
}
void* __fastcall SbMap(void* self, int flags) {
  InHook in;
  const Also also(At(self, kSbBuf));
  if (!t_inUpdate && g_live.load(std::memory_order_relaxed))
    if (ID3D11Buffer* b = At(self, kSbBuf); Watched(b)) Foreign(), Wrote(b, 0, nullptr, 0);
  return g_sbMap(self, flags);
}
void WroteCb(ID3D11Buffer* b, const void* data, int32_t size) {  // data null: not known
  const eiskip::Watch watch;
  g_writes.fetch_add(1, std::memory_order_relaxed);
  Lock lock;
  InBlock(b);
  for (Up* u : {&g_cb10, &g_cb11}) {
    if (u->buf != b) continue;
    if (data && size > 0) Put(*u, 0, data, static_cast<size_t>(size), true), c_cbs.fetch_add(1, std::memory_order_relaxed);
    else u->ok = false;
  }
}
bool __fastcall CbUpdate(void* self, const void* data, int32_t size) {
  InHook in;
  if (const UploadFn f = g_upload.load(std::memory_order_acquire)) data = f(data, size);  // first: the guard and the listeners see what the buffer gets
  const InUpdate up;
  const Also also(At(self, kCbBuf), true, 0, data, size);
  ID3D11Buffer* b = g_live.load(std::memory_order_relaxed) ? At(self, kCbBuf) : nullptr;
  if (!Watched(b)) b = nullptr;
  if (b) Foreign(), WroteCb(b, data, size);
  const bool r = g_cbUpdate(self, data, size);
  if (b && !r) WroteCb(b, nullptr, 0);
  return r;
}
void* __fastcall CbMap(void* self, void* a, void* b, void* c) {
  InHook in;
  const Also also(At(self, kCbBuf), true);
  if (!t_inUpdate && g_live.load(std::memory_order_relaxed))
    if (ID3D11Buffer* x = At(self, kCbBuf); Watched(x)) Foreign(), WroteCb(x, nullptr, 0);
  return g_cbMap(self, a, b, c);
}
// DCS lets the GPU copy into a buffer: what it holds from here on is not known.
void CopiedTo(const void* to) {
  if (!to || !g_live.load(std::memory_order_relaxed)) return;
  if (ID3D11Buffer* b = At(to, kSbBuf); Watched(b)) Foreign(), Wrote(b, 0, nullptr, 0), WroteCb(b, nullptr, 0);
}
void __fastcall Copy(void* self, const void* from, const void* to) {
  InHook in;
  const Also also(to ? At(to, kSbBuf) : nullptr);
  CopiedTo(to), g_copy(self, from, to);
}
void __fastcall CopyPart(void* self, const void* from, const void* to, int a, int b, int c) {
  InHook in;
  const Also also(to ? At(to, kSbBuf) : nullptr);
  CopiedTo(to), g_copyPart(self, from, to, a, b, c);
}
bool __fastcall CountTo(void* self, const void* to, uint32_t at) {
  InHook in;
  const Also also(to ? At(to, kSbBuf) : nullptr);
  return CopiedTo(to), g_countTo(self, to, at);
}
void __fastcall CopyCb(void* self, const void* from, const void* to) {
  InHook in;
  const Also also(to ? At(to, kCbBuf) : nullptr, true);
  if (to && g_live.load(std::memory_order_relaxed))
    if (ID3D11Buffer* b = At(to, kCbBuf); Watched(b)) Foreign(), WroteCb(b, nullptr, 0);
  g_copyCb(self, from, to);
}
// ptiming::g_blockTell. An upload that may have been lost: what was written in the block is not known until DCS writes it again; a table ends the proof.
void Block(ptiming::BlockStep s) {
  std::vector<const void*> lost;
  {
    Lock lock;
    g_blkOpen = s == ptiming::kBlockBegin, g_blkAgain = s == ptiming::kBlockAgain || s == ptiming::kBlockAgainLost;
    if (s == ptiming::kBlockBegin || s == ptiming::kBlockEnd) g_blkWrote.clear();
    if (s == ptiming::kBlockAgainLost && g_live.load(std::memory_order_relaxed)) lost = g_blkWrote;
  }
  for (const void* const p : lost) {
    auto* const b = static_cast<ID3D11Buffer*>(const_cast<void*>(p));
    Wrote(b, 0, nullptr, 0), WroteCb(b, nullptr, 0);
  }
}
const bool g_blockNamed = (ptiming::g_blockTell = &Block, true);
bool Again(const ID3D11Resource* r, const D3D11_BOX* box, const void* p) {  // under the lock
  if (!g_blkAgain || std::find(g_blkWrote.begin(), g_blkWrote.end(), static_cast<const void*>(r)) == g_blkWrote.end()) return false;
  c_again.fetch_add(1, std::memory_order_relaxed);
  for (Up* const u : {&g_list, &g_cb10, &g_cb11}) {
    if (u->buf != r || !u->ok) continue;
    const size_t off = box ? box->left : 0, most = u->bytes.size() > off ? u->bytes.size() - off : 0, n = box ? (std::min<size_t>)(most, box->right - box->left) : most;
    if (!p || memcmp(u->bytes.data() + off, p, n)) u->ok = false, c_againOther.fetch_add(1, std::memory_order_relaxed);
  }
  return true;
}
std::string Named(const ID3D11Resource* r) {  // under the lock: which of the watched buffers
  for (int i = 0; i < kRoles; ++i)
    if (r == g_buf[i] || r == g_old[i]) return std::string("the ") + kRoleNames[i] + (r == g_buf[i] ? "" : " of the watch before");
  return r == g_list.buf ? "the block list" : r == g_cb10.buf ? "the camera constants b10" : r == g_cb11.buf ? "the camera constants b11" : "a list of objects";
}
std::string Callers() {  // the code that made the call, the nearest first
  void* at[12];
  const USHORT n = CaptureStackBackTrace(2, 12, at, nullptr);
  std::string s;
  for (USHORT i = 0; i < n && i < 7; ++i) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = "", one[96];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(at[i]), &m)) GetModuleFileNameA(m, path, MAX_PATH);
    const char* const name = strrchr(path, '\\');
    snprintf(one, sizeof(one), "%s%.60s+0x%llx", i ? " < " : "", m ? (name ? name + 1 : "?") : "?", static_cast<unsigned long long>(static_cast<const char*>(at[i]) - reinterpret_cast<const char*>(m)));
    s += one;
  }
  return s;
}
// The capture at D3D's UpdateSubresource (empty_live.h ObsUpload) saw an update: of a watched buffer it must have come through the functions above.
void Direct(ID3D11Resource* r, const D3D11_BOX* box = nullptr, const void* p = nullptr) {
  if (t_inUpdate || !g_live.load(std::memory_order_relaxed) || !Watched(r)) return;
  Lock lock;
  if (Again(r, box, p) || !g_broken.empty()) return;
  D3D11_BUFFER_DESC d{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&d);
  char at[96];
  snprintf(at, sizeof(at), " (%u bytes, %s %u to %u), called from ", d.ByteWidth, box ? "written" : "whole,", box ? box->left : 0, box ? box->right : d.ByteWidth);
  Break("a watched buffer was written to past DCS's buffer classes: " + Named(r) + at + Callers());
}
struct SlotHook {
  void** slot = nullptr;
  void* orig = nullptr;
  void* hook = nullptr;
};
SlotHook g_slots[16];
int g_nSlots = 0;
std::atomic<bool> g_in{false};  // worker: the guard itself uses the hooks
bool g_slotsIn = false;         // worker: they are in the slots (for it or for g_also)
inline bool InSlots() {
  for (int i = 0; i < g_nSlots; ++i)
    if (!g_slots[i].slot || *g_slots[i].slot != g_slots[i].hook) return false;
  return g_nSlots > 0;
}
void Clear();
void SlotsOut() {
  for (SlotHook& s : g_slots)
    if (s.slot && s.orig) UnhookSlot(s.slot, s.orig), s.slot = nullptr;
  g_slotsIn = false;
}
bool Left(int waitMs) {  // false: a call is still inside
  for (int i = 0; g_inHook.Count(); ++i) {
    if (i >= waitMs) return false;
    Sleep(1);
  }
  return true;
}
bool Uninstall(int waitMs) {  // false: a call is still inside
  g_hooked = false, g_live = false;
  if (!g_also.load() && !g_forWater && !g_upload.load()) SlotsOut();
  if (!Left(waitMs)) return false;
  Lock lock;
  Clear(), Keys();
  g_in = false, g_req = 0, g_gen = 0, g_lightReq = g_light = false;
  return true;
}
// The first bytes of one of DCS's functions hold all of these: it is the one read in 2.9.33, with the same place of D3D's buffer.
bool Holds(const void* fn, std::initializer_list<std::string_view> all) {
  uint8_t at[64];
  if (!fn || !allocslab::ReadBytes(fn, at, sizeof(at))) return false;
  const std::string_view code(reinterpret_cast<const char*>(at), sizeof(at));
  return std::all_of(all.begin(), all.end(), [&](std::string_view x) { return code.find(x) != code.npos; });
}
// Worker. "" when every write is seen from now on.
std::string SlotsPut() {
  if (g_slotsIn) return InSlots() ? "" : "another hook is over the buffer classes' slots";
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  auto* ng = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"NGModel.dll"));
  if (!dx || !ng) return "a module is missing";
  ducount::Resolved r;
  if (const char* why = ducount::Resolve(ng, dx, false, &r)) return why;
  namespace rg = resolve::gen;
  const uint32_t cbVt = resolve::payload::Ready(rg::kLeverConstantUpload) ? resolve::payload::Rva(rg::DX_constantBufferVtbl) : 0;
  const uint32_t sbUp = resolve::payload::Ready(rg::kLeverParallelUpload) ? resolve::payload::Rva(rg::DX_structuredBufferUpdate) : 0;
  const uint32_t cbUp = cbVt ? resolve::payload::Rva(rg::DX_constantBufferUpdate) : 0;
  if (!cbUp || !sbUp) return "the buffer classes do not match this build";
  struct Want {
    uint16_t dep;
    uint32_t vt;
    void* fn;
    int slot;
    void* hook;
  };
  using namespace std::string_view_literals;
  const auto entry = [&](uint32_t vt, int slot) { return reinterpret_cast<void**>(dx + vt)[slot]; };
  void *const cbMap = entry(cbVt, 3), *const count = entry(r.sbVt, 11);
  std::vector<Want> want = {{rg::DX_structuredBufferVtbl, r.sbVt, dx + sbUp, 2, reinterpret_cast<void*>(&SbUpdate)},
                            {rg::DX_structuredBufferVtbl, r.sbVt, dx + r.map, 3, reinterpret_cast<void*>(&SbMap)},
                            {rg::DX_constantBufferVtbl, cbVt, dx + cbUp, 2, reinterpret_cast<void*>(&CbUpdate)},
                            {rg::DX_constantBufferVtbl, cbVt, cbMap, 3, reinterpret_cast<void*>(&CbMap)},
                            {rg::DX_structuredBufferVtbl, r.sbVt, count, 11, reinterpret_cast<void*>(&CountTo)},
                            {rg::DX_structuredBufferVtbl, r.sbVt, count, 12, reinterpret_cast<void*>(&CountTo)}};
  if (!Holds(cbMap, {"\x48\x8b\x51\x28"sv, "\xff\x50\x70"sv}) || !Holds(count, {"\x48\x8b\x52\x20"sv, "\xff\x90\x88\x01\x00\x00"sv})) return "another hook is in the buffer classes' slots";
  const struct {
    const char* name;
    void* hook;
    std::initializer_list<std::string_view> code;
  } copies[3] = {{"?copyStructuredBuffer@DX11Renderer@RenderAPI@@UEAAXPEBUIStructuredBuffer@2@0@Z", reinterpret_cast<void*>(&Copy), {"\x49\x8b\x51\x20"sv}},
                 {"?copyStructuredBuffer@DX11Renderer@RenderAPI@@UEAAXPEBUIStructuredBuffer@2@0HHH@Z", reinterpret_cast<void*>(&CopyPart), {"\x4d\x8b\x48\x20"sv}},
                 {"?copyStructuredToConstantBuffer@DX11Renderer@RenderAPI@@UEAAXPEBUIStructuredBuffer@2@PEBUIConstantBuffer@2@@Z", reinterpret_cast<void*>(&CopyCb), {"\x49\x8b\x51\x28"sv}}};
  void* copy[3];
  for (int i = 0; i < 3; ++i) {
    copy[i] = reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(dx), copies[i].name));
    const size_t was = want.size();
    for (int s = 0; copy[i] && s < static_cast<int>(r.rendVtbl.size() / sizeof(void*)); ++s)
      if (entry(r.rendVt, s) == copy[i]) want.push_back({rg::DX_rendererVtbl, r.rendVt, copy[i], s, copies[i].hook});
    if (want.size() == was || !Holds(copy[i], copies[i].code)) return "the renderer's copies into a buffer are not where this build knows them";
  }
  if (want.size() > std::size(g_slots)) return "more slots than expected";
  for (const auto& w : want)
    if (entry(w.vt, w.slot) != w.fn) return "another hook is in the buffer classes' slots";
  g_cbMap = reinterpret_cast<CbMapFn>(cbMap), g_countTo = reinterpret_cast<CountFn>(count);
  g_copy = reinterpret_cast<CopyFn>(copy[0]), g_copyPart = reinterpret_cast<CopyPartFn>(copy[1]), g_copyCb = reinterpret_cast<CopyFn>(copy[2]);
  g_sbUpdate = reinterpret_cast<SbUpdateFn>(dx + sbUp), g_sbMap = reinterpret_cast<SbMapFn>(dx + r.map), g_cbUpdate = reinterpret_cast<CbUpdateFn>(dx + cbUp);
  g_slotsIn = true;
  g_nSlots = static_cast<int>(want.size());
  for (int i = 0; i < g_nSlots; ++i) {
    const resolve::Grant g = resolve::payload::GrantFor(want[i].dep, static_cast<size_t>(want[i].slot) * 8, 8);
    resolve::ledger::Register(g);
    g_slots[i] = SlotHook{reinterpret_cast<void**>(dx + want[i].vt) + want[i].slot, want[i].fn, want[i].hook};
    if (!g.ok() || !resolve::ledger::HookSlot(g, want[i].hook, nullptr)) {
      g_slots[i].slot = nullptr;
      SlotsOut(), Left(1000);
      return "a buffer class's slot could not be written";
    }
  }
  return "";
}
std::string Install() {
  const std::string why = SlotsPut();
  if (why.empty()) g_in = true, g_hooked = true;
  return why;
}
// Worker. The second listener in ("" or why not) and out (false: a call may still be in it).
std::string AlsoStart(void (*f)(ID3D11Buffer*, bool)) {
  const std::string why = SlotsPut();
  if (why.empty()) g_also = f;
  return why;
}
bool AlsoStop(int waitMs) {
  g_also = nullptr;
  if (!g_in && !g_forWater && !g_upload.load()) SlotsOut();
  return Left(waitMs);
}
std::string ForWater(bool in) {  // worker: ptiming::g_classWant
  if (in) {
    const std::string why = SlotsPut();
    g_forWater = why.empty();
    return why;
  }
  g_forWater = false;
  if (!g_in && !g_also.load() && !g_upload.load()) SlotsOut();
  return Left(1000) ? "" : "a call is still inside";
}
std::string ForUpload(UploadFn f) {  // worker: vfix::Tick; null: out
  if (f) {
    const std::string why = SlotsPut();
    if (why.empty()) g_upload = f;
    return why;
  }
  if (!g_upload.exchange(nullptr)) return "";
  if (!g_in && !g_also.load() && !g_forWater) SlotsOut();
  return Left(1000) ? "" : "a call is still inside";
}
const bool g_forWaterNamed = (ptiming::g_classWant = &ForWater, ptiming::g_classStands = &InSlots, true);
std::string (*g_install)() = &Install;  // the tests put their own in

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------
void Clear() {  // under g_lock
  for (ID3D11Buffer*& b : g_buf) Drop(b);
  for (ID3D11Buffer*& b : g_old) Drop(b);
  for (Up* u : {&g_list, &g_cb10, &g_cb11}) Drop(u->buf), *u = Up{};
  for (Objs& o : g_objs) Drop(o.buf);
  g_objs.clear(), g_past.clear(), g_bad.clear(), g_broken.clear(), g_brokeOff.store(false), g_seen.clear(), g_new.clear(), g_marks.clear(), g_kept = g_relAt = 0;
  for (Judged& j : g_judged) j.at = 0, j.fits.clear(), j.fitsView.clear(), j.fitsCells.clear();
  g_haveCam = false, g_main = nullptr, g_listSeen = 0;
}
std::atomic<uint64_t> g_before{0};  // blocks and tables written to under the watch that ended with the last Begin; one more when that had broken off
void Begin(uint32_t gen) {
  OwnLock lock;
  ID3D11Buffer* was[kRoles];
  for (int r = 0; r < kRoles; ++r) {  // held over the gap to the first chain of the new watch
    if (!g_buf[r]) std::swap(g_buf[r], g_old[r]);
    was[r] = std::exchange(g_buf[r], nullptr);
  }
  const bool live = gen != 0 && g_hooked.load();  // without the hooks no mission event would let go of them
  const bool light = live && g_lightReq.load(), wasLight = g_light.exchange(light);
  const bool lost = g_live.load() && !g_broken.empty();  // the watch before broke off: a write after that was not seen, and may have been one of these
  std::vector<Objs> objs;
  if (live && !light && !wasLight && g_live.load() && !lost) objs.swap(g_objs);  // every upload was seen so far: what is known of them stays known
  Clear();
  g_objs.swap(objs);
  for (int r = 0; r < kRoles; ++r) live && !light ? g_old[r] = was[r] : (Drop(was[r]), nullptr);
  Keys();
  g_before = c_blocks.exchange(0) + c_tables.exchange(0) + lost;
  c_lists = c_cbs = c_fits = c_fitsNot = c_lowered = c_unknown = c_full = 0;
  g_tid = GetCurrentThreadId();
  g_gen = gen, g_live = live;
}
void Tick() {  // worker, each second: every write is still seen
  if (!g_live.load() || InSlots()) return;
  OwnLock lock;
  Break("another hook is over the buffer classes' slots");
}
// The render thread takes another list (empty_item_skip.h LeverFrame): what was judged for the one before says nothing of it (Codex review 2026-12-21).
// Without the lock: LeverFrame may run inside OnParse's callback. The judgments go at the next locked step (TakeAdopted), before any is used again.
// A list made from the contents of the blocks written to up to its markAt (Marked) brings its own: those are in its proof, unless written to again since.
SRWLOCK g_adoptLock = SRWLOCK_INIT;  // of these two only
std::shared_ptr<const std::vector<uint32_t>> g_adoptFits;
size_t g_adoptMark = 0;
uint64_t g_adoptKeep = ~0ull;
// keep: the list that is still used beside it; its judgments stay.
void Adopted(uint64_t id, std::shared_ptr<const std::vector<uint32_t>> fits = nullptr, size_t markAt = 0, uint64_t keep = ~0ull) {
  AcquireSRWLockExclusive(&g_adoptLock), g_adoptBy = GetCurrentThreadId();
  g_adoptFits = std::move(fits), g_adoptMark = markAt, g_adoptKeep = keep;
  g_listId = id;
  g_adoptReq = true;
  g_adoptBy = 0, ReleaseSRWLockExclusive(&g_adoptLock);
}
void TakeAdopted() {  // under the lock
  if (!g_adoptReq.load(std::memory_order_relaxed)) return;
  AcquireSRWLockExclusive(&g_adoptLock), g_adoptBy = GetCurrentThreadId();
  g_adoptReq = false;
  const auto fits = std::move(g_adoptFits);
  const size_t at = g_adoptMark;
  const uint64_t id = g_listId.load(), keep = g_adoptKeep;
  g_adoptFits.reset();
  g_adoptBy = 0, ReleaseSRWLockExclusive(&g_adoptLock);
  const bool second = g_judged[0].id == keep && keep != ~0ull;
  Judged& j = g_judged[second];
  if (!second && g_judged[1].id != keep) g_judged[1] = Judged{};
  j.id = id, j.fits.clear(), j.fitsView.clear(), j.fitsCells.clear();
  j.at = (std::min)(at, g_marks.size());
  if (!fits || at > g_marks.size()) return void(j.at = 0);
  j.fits = *fits;
  for (size_t i = j.at; i < g_marks.size(); ++i)
    if (const uint32_t b = g_marks[i]; b >> 5 < j.fits.size()) j.fits[b >> 5] &= ~(1u << (b & 31));
  j.fitsView = j.fitsCells = j.fits;  // its view and cascade parts were made over the same blocks
}
// The calling thread ends by a fault. Its half-made changes are not looked at any more: the hooks only pass on, and no chain is held for good.
void LetGo() {
  g_hooked = false, g_live = false, g_brokeOff = true;
  const DWORD me = GetCurrentThreadId();
  if (g_adoptBy.load() == me) g_adoptBy = 0, ReleaseSRWLockExclusive(&g_adoptLock);
  if (g_lockBy.load() == me) g_lockBy = 0, ReleaseSRWLockExclusive(&g_lock);
}
size_t MarksNow() {
  OwnLock lock;
  return g_marks.size();
}
// The blocks written to since `from`, each once, as DCS left them: for the list maker (worker). Their contents are shared, not copied. Returns where it is through.
// In parts: an upload of DCS's waits for the lock, and there are thousands of them. A block written to again behind its part is marked again, further on.
// seq: every content with a ver up to it is in `out` or was handed out before (Release).
size_t Marked(size_t from, std::unordered_map<uint32_t, New>& out, uint64_t* seq = nullptr) {
  constexpr size_t kPart = 128;
  const uint32_t gen = g_gen.load();
  for (size_t i = from;;) {
    OwnLock lock;
    if (!g_live.load() || !g_broken.empty() || g_gen.load() != gen) return from;
    for (const size_t end = (std::min)(i + kPart, g_marks.size()); i < end; ++i) {
      const auto it = g_new.find(g_marks[i]);
      out[g_marks[i]] = it == g_new.end() ? New{{}, nullptr, false, true, true, 0, 0} : it->second;  // not kept: written to, and nothing known of it
    }
    if (i >= g_marks.size()) {
      if (seq) *seq = g_newSeq;
      return i;
    }
  }
}
// The blocks written to since the last call, by the proof's own test (the lever's judge thread, else the worker). One written to meanwhile is judged the next
// time. A list along the way gives the places such a block could fill back to DCS, up to the distance they are still proven for (eilist::Lower), and the block
// then fits: that is the reach a list made with this block would have. most: how many at once. Returns whether there are more.
Judged* Mine(uint64_t id) {
  for (Judged& j : g_judged)
    if (j.id == id) return &j;
  return nullptr;
}
// The lever has the contents of every block written to up to `upTo` of the writes and `seq` (Marked): they go from here. Not while a list in use (a, b; ~0:
// none) has still to judge one of them. A block written to again since keeps what it has. Of the ones let go only the content is gone: a later write to the
// entry alone leaves the instances unknown here, and the lever puts them back by their instVer.
void Release(size_t upTo, uint64_t seq, uint64_t a, uint64_t b) {
  constexpr size_t kPart = 128;
  const uint32_t gen = g_gen.load();
  for (;;) {
    OwnLock lock;
    if (!g_live.load() || g_gen.load() != gen || g_adoptReq.load()) return;
    for (const uint64_t id : {a, b})
      if (const Judged* const j = id == ~0ull ? nullptr : Mine(id); id != ~0ull && (!j || j->at < upTo)) return;
    if (upTo > g_marks.size()) return;
    for (const size_t end = (std::min)(g_relAt + kPart, upTo); g_relAt < end; ++g_relAt)
      if (const auto it = g_new.find(g_marks[g_relAt]); it != g_new.end() && it->second.w && it->second.ver <= seq) it->second.w.reset(), --g_kept;
    if (g_relAt >= upTo) return;
  }
}
bool Judge(const eilist::List& l, size_t most = kJudgeMost) {
  struct Todo {
    uint32_t b;
    New x;
  };
  std::vector<Todo> todo;
  bool more;
  {
    OwnLock lock;
    TakeAdopted();
    Judged* const j = Mine(l.id);
    if (!g_live.load() || !g_broken.empty() || l.gen != g_gen.load() || !j) return false;
    for (; j->at < g_marks.size() && todo.size() < most; ++j->at) {
      const uint32_t b = g_marks[j->at];
      if (b >> 5 < j->fits.size() && j->fits[b >> 5] >> (b & 31) & 1) continue;
      const auto it = g_new.find(b);
      if (it == g_new.end()) continue;
      const New& x = it->second;
      if (!x.entry || (x.blk.count && (!x.w || x.w->size() < (std::min)(x.blk.count, 128u) * 8ull))) {  // its other half may follow, and is marked too
        c_unknown.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      bool had = false;  // its entry and its instances are two writes
      for (const Todo& t : todo) had = had || t.b == b;
      if (!had) todo.push_back({b, x});
    }
    more = j->at < g_marks.size();
  }
  for (const Todo& t : todo) {
    const uint32_t* const w = t.x.w ? t.x.w->data() : nullptr;
    const size_t n = t.x.w ? t.x.w->size() : 0;
    bool ok = eilist::Fits(l, t.x.blk, w, n);
    const bool lowered = !ok && l.lower && eilist::Lower(l, t.x.blk, w, n);  // the reach goes down first: whoever sees the block as fitting sees that too
    ok = ok || lowered;
    const bool view = ok && eilist::FitsView(l, t.x.blk, w, n), cells = ok && eilist::FitsCells(l, t.x.blk, w, n);
    OwnLock lock;
    const auto it = g_new.find(t.b);
    TakeAdopted();  // one for the other list takes nothing from this one
    Judged* const j = Mine(l.id);
    if (it == g_new.end() || it->second.ver != t.x.ver || l.gen != g_gen.load() || !j) continue;
    (ok ? c_fits : c_fitsNot).fetch_add(1, std::memory_order_relaxed);
    if (!ok) continue;
    if (lowered) c_lowered.fetch_add(1, std::memory_order_relaxed);
    if (j->fits.size() <= t.b >> 5) j->fits.resize((t.b >> 5) + 1, 0);
    j->fits[t.b >> 5] |= 1u << (t.b & 31);
    for (const auto& [part, fits] : {std::pair{view, &j->fitsView}, std::pair{cells, &j->fitsCells}}) {
      if (!part) continue;
      if (fits->size() <= t.b >> 5) fits->resize((t.b >> 5) + 1, 0);
      (*fits)[t.b >> 5] |= 1u << (t.b & 31);
    }
  }
  return more;
}
// A chain whose Parse with blocks does not come (empty_live.h: the near cascades of an aircraft in flight): its records are not known to anyone here.
void NoBlocks() {
  Lock lock;
  g_main = nullptr;
}
void Mission() {  // DCS's objects are released: so are these
  if (!g_live.load()) return;
  Lock lock;
  Clear(), Keys(), Break("a mission event");
}
// The camera of the last chain (the lever's worker: has the aircraft stopped moving?). False: none known.
bool CamNow(eoracle::Cam& c) {
  Lock lock;
  if (!g_live.load() || !g_haveCam) return false;
  c = g_cam;
  return true;
}
// For the log while recordings are made: "" = nothing to say yet.
std::string Says() {
  Lock lock;
  if (!g_live.load()) return "";
  if (!g_broken.empty()) return "ended: " + g_broken;
  return g_buf[kObj] && g_buf[kLod] && g_buf[kBlk] && g_buf[kInst] && g_buf[kSub] ? "stands: " + g_seen : "";
}
std::string Broken() {
  Lock lock;
  return g_live.load() ? g_broken : "no recording was started";
}
// A buffer the proof depends on: kept at its first sight after Begin, the only one allowed from then on.
void Adopt(Role r, ID3D11Buffer* b) {
  if (b && g_buf[r] == b) return;
  if (!b || g_buf[r]) return Break(std::string("another buffer of ") + kRoleNames[r]);
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  char is[64];
  snprintf(is, sizeof(is), " (usage %d, bind 0x%x, %u bytes)", static_cast<int>(d.Usage), d.BindFlags, d.ByteWidth);
  if (d.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_RENDER_TARGET)) return Break(std::string("the GPU may write the ") + kRoleNames[r] + is);
  if (d.Usage == D3D11_USAGE_DYNAMIC) return Break(std::string("each write throws away the rest of the ") + kRoleNames[r] + is);
  if (g_old[r] && g_old[r] != b) c_tables.fetch_add(1, std::memory_order_relaxed);  // another one than before: as good as rewritten
  Drop(g_old[r]);
  g_buf[r] = Keep(b);
  g_seen += std::string(g_seen.empty() ? "" : ", ") + kRoleNames[r] + is;
  if (r == kInst) g_bad.assign((static_cast<size_t>(d.ByteWidth / 4096) + 63) / 32, 0);
  Keys();
  if (g_inHook.Count()) Break("an upload of another thread ran while a buffer was taken");  // it may not have seen the new key
}
void Learn(Up& u, ID3D11Buffer* b) {
  if (u.buf == b) return;
  Drop(u.buf);
  u = Up{};
  u.buf = Keep(b);
  if (b) {
    D3D11_BUFFER_DESC d{};
    b->GetDesc(&d);
    u.dyn = d.Usage == D3D11_USAGE_DYNAMIC;
  }
  Keys();
}
struct Chain {  // what a chain starts from, as DCS uploaded it
  eilist::Why why = eilist::kNoInput;
  uint32_t gen = 0;
  const uint32_t* list = nullptr;
  size_t n = 0;
  const std::vector<uint8_t>*cb10 = nullptr, *cb11 = nullptr;
  const std::vector<uint32_t>*bad = nullptr;  // what a list says of those: JudgedFor, under the same lock
};
// The Parse is about to run over x blocks. cb: b10, b11. use(Chain) is called with the lock held: an upload of another thread waits.
template <class F>
void OnParse(uint64_t frame, uint32_t x, ID3D11Buffer* t3, ID3D11Buffer* t4, ID3D11Buffer* t7, ID3D11Buffer* t8, ID3D11Buffer* t9, ID3D11Buffer* const* cb, const void* main, F use) {
  Chain c;
  if (!g_live.load()) return use(c);
  Lock lock;
  TakeAdopted();
  g_main = main, g_haveCam = false, g_past.clear();
  if (!g_live.load() || !g_broken.empty()) return c.why = eilist::kTables, use(c);
  g_frame = frame;
  if (g_light.load(std::memory_order_relaxed)) {
    Learn(g_cb10, cb[0]), Learn(g_cb11, cb[1]);
    g_haveCam = g_cb10.ok && g_cb11.ok && eoracle::CamFrom(g_cb10.bytes.data(), g_cb10.bytes.size(), g_cb11.bytes.data(), g_cb11.bytes.size(), g_cam);
    return c.why = eilist::kTables, use(c);
  }
  Adopt(kInst, t7), Adopt(kObj, t3), Adopt(kLod, t4), Adopt(kBlk, t8);
  Learn(g_list, t9), Learn(g_cb10, cb[0]), Learn(g_cb11, cb[1]);
  c.gen = g_gen.load(), c.cb10 = &g_cb10.bytes, c.cb11 = &g_cb11.bytes, c.bad = &g_bad;
  const bool fresh = g_list.ok && g_list.seq > g_listSeen && g_list.bytes.size() >= static_cast<size_t>(x) * 4;
  g_listSeen = g_seq;
  g_haveCam = g_cb10.ok && g_cb11.ok && eoracle::CamFrom(g_cb10.bytes.data(), g_cb10.bytes.size(), g_cb11.bytes.data(), g_cb11.bytes.size(), g_cam);
  if (!g_broken.empty()) c.why = eilist::kTables;
  else if (fresh && x && g_haveCam) c.why = eilist::kOk, c.list = reinterpret_cast<const uint32_t*>(g_list.bytes.data()), c.n = x;
  use(c);
}
inline bool SameCam(const eoracle::Cam& a, const eoracle::Cam& b) {
  return !memcmp(a.origin, b.origin, 12) && !memcmp(a.lodZero, b.lodZero, 12) && !memcmp(&a.factor, &b.factor, 4) && a.ortho == b.ortho && !memcmp(&a.orthoDist, &b.orthoDist, 4) &&
         a.rtLights == b.rtLights;
}
// Another producer of the same chain: its groups of 128 objects, stride and first element of its list (t7). l: null while only recordings are made.
int32_t g_partType[2] = {-1, -1};  // render thread, for the log: the last type that ended the view part, the cascade part
inline bool PartHarmless(const eilist::List& l, bool casc, int32_t t) {
  const bool ok = casc ? l.cells.Harmless(static_cast<uint32_t>(t)) : l.view.Harmless(static_cast<uint32_t>(t));
  if (!ok) g_partType[casc] = t;
  return ok;
}
// view: set to false when one of its objects could fill a place of the list's view part (casc: of its cascade part). bird: the type in b0 of the birds' producer (empty_item_skip.h
// CsGlobals, as DCS's Apply uploaded it for this very dispatch); null: not known.
eilist::Why OnAux(uint32_t x, uint32_t stride, uint32_t first, ID3D11Buffer* t3, ID3D11Buffer* t4, ID3D11Buffer* t7, ID3D11Buffer* const* cb, const eilist::List* l, bool* view = nullptr, const int32_t* bird = nullptr, bool casc = false) {
  if (!g_live.load() || g_light.load(std::memory_order_relaxed)) return eilist::kTables;
  Lock lock;
  if (!g_live.load() || !g_broken.empty()) return eilist::kTables;
  Adopt(kObj, t3), Adopt(kLod, t4);
  if (stride == 32 && !first) Adopt(kGround, t7);
  if (stride == 52 && t7) {
    Objs* o = nullptr;
    for (Objs& x : g_objs)
      if (x.buf == t7) o = &x;
    if (!o) {
      if (g_objs.size() >= kObjsMax) {
        auto old = std::min_element(g_objs.begin(), g_objs.end(), [](const Objs& a, const Objs& b) { return a.used < b.used; });
        if (old->fresh) Past(*old);
        Drop(old->buf), g_objs.erase(old);
      }
      g_objs.push_back(Objs{Keep(t7), {}, 0, false, g_frame});
      Keys();
      o = &g_objs.back();
    }
    o->used = g_frame, o->fresh = false;
    if (!o->ok || x > (o->n + 127) / 128) return eilist::kProducer;  // its content was not seen yet, or it reads past the last upload
    if (l)
      for (int32_t t : o->types) {
        if (t == kUnknownType || (t >= 0 && !l->Harmless(static_cast<uint32_t>(t)))) return eilist::kProducer;
        if (view && t >= 0 && !PartHarmless(*l, casc, t)) *view = false;
      }
  } else if (stride == eilist::kBirdStride) {  // the proof's rule (empty_item_proof.h FromAux): all levels of its one type
    if (l && (!bird || *bird < 0 || !l->Harmless(static_cast<uint32_t>(*bird)))) return eilist::kProducer;
    if (l && view && !PartHarmless(*l, casc, *bird)) *view = false;
  } else if (stride != 32) return eilist::kProducer;  // a shape nobody has read
  else if (l && !(l->roles & eilist::kGroundSeen)) return eilist::kProducer;  // the recordings had none: nothing is proven of it
  if (first) return eilist::kProducer;
  eoracle::Cam cam;
  if (!g_haveCam || !g_cb10.ok || !g_cb11.ok || cb[0] != g_cb10.buf || cb[1] != g_cb11.buf || !eoracle::CamFrom(g_cb10.bytes.data(), g_cb10.bytes.size(), g_cb11.bytes.data(), g_cb11.bytes.size(), cam) ||
      !SameCam(cam, g_cam))
    return eilist::kProducer;
  return g_broken.empty() ? eilist::kOk : eilist::kTables;
}
// Objects uploaded whose dispatch was not seen, and which the list does not know as harmless: that dispatch may have gone past the hook.
bool Unjudged(const eilist::List& l, bool* view = nullptr, bool casc = false) {  // view: as OnAux
  Lock lock;
  const auto look = [&](int32_t t) { if (view && t >= 0 && !PartHarmless(l, casc, t)) *view = false; };
  const auto harm = [&](int32_t t) { return t == kUnknownType || (t >= 0 && !l.Harmless(static_cast<uint32_t>(t))); };
  if (std::any_of(g_past.begin(), g_past.end(), harm)) return true;
  std::for_each(g_past.begin(), g_past.end(), look);
  for (const Objs& o : g_objs) {
    if (!o.fresh) continue;
    std::for_each(o.types.begin(), o.types.end(), look);
    if (!o.ok || std::any_of(o.types.begin(), o.types.end(), harm)) return true;
  }
  return false;
}
// Types of the objects uploaded in this chain whose dispatch was not seen: for the recordings, which are judged later by the same rule (tools/empty_items/count.h OthersOk).
std::vector<int32_t> Open() {
  Lock lock;
  std::vector<int32_t> v = g_past;
  for (const Objs& o : g_objs) {
    if (o.fresh && !o.ok) v.push_back(kUnknownType);
    else if (o.fresh) v.insert(v.end(), o.types.begin(), o.types.end());
  }
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
  return v;
}
eilist::Why OnSub(ID3D11Buffer* t1, const eilist::List* l) {
  if (!g_live.load() || g_light.load(std::memory_order_relaxed)) return eilist::kTables;
  Lock lock;
  if (!g_live.load() || !g_broken.empty()) return eilist::kTables;
  Adopt(kSub, t1);
  if (l && !(l->roles & eilist::kSubSeen)) return eilist::kProducer;
  return g_broken.empty() ? eilist::kOk : eilist::kTables;
}

}  // namespace eiguard
