// EmptySkip v2 ([RtMeasure] EmptySkip2, default 0): the pure pieces. No D3D call, no hook, no DCS memory beyond the
// image bytes handed in. The glue is empty_skip_live.h (v2 parts), the write watch empty_skip_watch.h.
//
// What v2 changes against v1 (REVIEW-3 2026-12-07 §4; facts from the Hermes corpus audit 1, PLAN.md 2026-12-08):
//   - only DCS's MetaMaterial_Instancer2 vt[8] is ever answered "no": the caller is recognised by the return address of
//     the vt[30] call (Caller: the function that holds it, from the module's own .pdata, and the call instruction
//     before it, `call [reg+0xf0]`). vt[6] (the whole-item gate) and every other caller get DCS's own answer.
//   - the skipped draw's bucket is read from its OWN args record: the location (DCS's args buffer, byte offset =
//     4 x the manager's entry +0xc) is learnt at the sub's own draw (ArgsOf: the D3D offset must equal 4 x the entry,
//     exactly), its bucket (record word 7) from a read-back of that record (LocMap). No pairing is learnt statistically.
//   - every skipped record is copied right after DCS's vt[8] returns and read back frames later without waiting: an
//     instance count other than 0 or a bucket other than the one used latches the skip off for the session (Judge).
//   - inputs are fresh by construction: shadows of DCS's uploads with byte coverage and the write watch's epoch
//     (Shadow), per-block write sequences of the instance buffer (BlockSeq), real block signatures (BlockSig).
#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace eskip2 {

// ---------------------------------------------------------------------------------------------------------------------
// Caller: which DCS function made the vt[30] call
// ---------------------------------------------------------------------------------------------------------------------
// The .pdata entry of an RVA, followed to its primary function (UNW_FLAG_CHAININFO): [begin, end) of that primary
// entry. base: a mapped image (loaded, or LOAD_LIBRARY_AS_IMAGE_RESOURCE: sections at their RVAs). False: no entry.
inline bool PrimaryOf(const uint8_t* base, uint32_t rva, uint32_t& begin, uint32_t& end) {
  if (!base) return false;
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
  const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  const uint32_t size = nt->OptionalHeader.SizeOfImage;
  if (!dd.VirtualAddress || dd.Size < sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY) || dd.VirtualAddress + dd.Size > size) return false;
  const auto* rf = reinterpret_cast<const IMAGE_RUNTIME_FUNCTION_ENTRY*>(base + dd.VirtualAddress);
  const size_t n = dd.Size / sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY);
  for (int hop = 0; hop < 8; ++hop) {
    size_t lo = 0, hi = n;  // sorted by BeginAddress
    const IMAGE_RUNTIME_FUNCTION_ENTRY* e = nullptr;
    while (lo < hi) {
      const size_t mid = (lo + hi) / 2;
      if (rf[mid].EndAddress <= rva) lo = mid + 1;
      else if (rf[mid].BeginAddress > rva) hi = mid;
      else {
        e = &rf[mid];
        break;
      }
    }
    if (!e) return false;
    const uint32_t ui = e->UnwindInfoAddress;
    if (ui & 1) {  // an indirect entry (rare): the low bit marks a pointer to another RUNTIME_FUNCTION
      const uint32_t at = ui & ~1u;
      if (at + sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY) > size) return false;
      rva = reinterpret_cast<const IMAGE_RUNTIME_FUNCTION_ENTRY*>(base + at)->BeginAddress;
      continue;
    }
    if (ui + 4 > size) return false;
    const uint8_t* u = base + ui;
    const uint8_t flags = u[0] >> 3, codes = u[2];
    if (!(flags & 0x4)) {  // UNW_FLAG_CHAININFO not set: this is the primary entry
      begin = e->BeginAddress, end = e->EndAddress;
      return true;
    }
    const uint32_t chain = ui + 4 + ((codes + 1u) & ~1u) * 2;  // the parent RUNTIME_FUNCTION after the (even) codes
    if (chain + sizeof(IMAGE_RUNTIME_FUNCTION_ENTRY) > size) return false;
    rva = reinterpret_cast<const IMAGE_RUNTIME_FUNCTION_ENTRY*>(base + chain)->BeginAddress;
  }
  return false;
}

// The 6 bytes before a return address are `call qword ptr [reg+0xf0]` (FF /2, mod 10, disp32 0x000000f0; any base
// register but rsp, which needs a SIB byte): the virtual call of slot 30.
inline bool CallsSlot30(const uint8_t* ret) {
  const uint8_t* p = ret - 6;
  if (p[0] != 0xff) return false;
  const uint8_t modrm = p[1];
  if ((modrm & 0xf8) != 0x90 || (modrm & 7) == 4) return false;
  uint32_t disp;
  memcpy(&disp, p + 2, 4);
  return disp == 30u * 8u;
}

enum Cls : int { kOther = 0, kVf8 = 1, kVf6 = 2 };
// The caller gate. Set from the module image: the primary .pdata ranges of MetaMaterial_Instancer2's vt[8] and vt[6].
// Classify is called for every vt[30] call DCS makes: a small cache of return addresses keeps it to a few compares.
class Caller {
 public:
  // vf8 / vf6: the functions' addresses (the vtable's original slots). False: no .pdata range for one of them.
  bool Set(const uint8_t* base, const void* vf8, const void* vf6) {
    Clear();
    if (!base || !vf8 || !vf6) return false;
    uint32_t b8, e8, b6, e6;
    const uint32_t r8 = static_cast<uint32_t>(static_cast<const uint8_t*>(vf8) - base);
    const uint32_t r6 = static_cast<uint32_t>(static_cast<const uint8_t*>(vf6) - base);
    if (!PrimaryOf(base, r8, b8, e8) || b8 != r8 || !PrimaryOf(base, r6, b6, e6) || b6 != r6) return false;
    base_ = base, b8_ = b8, b6_ = b6, e8_ = e8, e6_ = e6;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    size_ = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew)->OptionalHeader.SizeOfImage;
    return true;
  }
  void Clear() {
    base_ = nullptr, size_ = 0;
    b8_ = e8_ = b6_ = e6_ = 0;
    for (auto& c : cache_) c = Slot{};
  }
  bool Ready() const { return base_ != nullptr; }
  uint32_t Vf8Begin() const { return b8_; }
  uint32_t Vf8End() const { return e8_; }
  uint32_t Vf6Begin() const { return b6_; }
  uint32_t Vf6End() const { return e6_; }
  int Classify(const void* ret) {
    if (!base_ || !ret) return kOther;
    for (const Slot& s : cache_)
      if (s.ret == ret) return s.cls;
    const int c = ClassifySlow(ret);
    cache_[next_++ & 7] = Slot{ret, c};
    return c;
  }
  int ClassifySlow(const void* ret) const {
    const auto* r = static_cast<const uint8_t*>(ret);
    // another module's address (or this one's headers): never truncated into an RVA of this image
    const uintptr_t a = reinterpret_cast<uintptr_t>(r), b0 = reinterpret_cast<uintptr_t>(base_);
    if (a < b0 + 0x1000 || a - b0 >= size_) return kOther;
    const uint32_t rva = static_cast<uint32_t>(a - b0);
    uint32_t b, e;
    if (!PrimaryOf(base_, rva - 1, b, e)) return kOther;  // rva - 1: the call itself (a call can end a function)
    if (!CallsSlot30(r)) return kOther;
    if (b == b8_) return kVf8;
    if (b == b6_) return kVf6;
    return kOther;
  }

 private:
  struct Slot {
    const void* ret = nullptr;
    int cls = kOther;
  };
  const uint8_t* base_ = nullptr;
  uintptr_t size_ = 0;  // SizeOfImage
  uint32_t b8_ = 0, e8_ = 0, b6_ = 0, e6_ = 0;
  Slot cache_[8];
  uint32_t next_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------------
// Locations: (DCS's args buffer, byte offset) -> bucket, from read-backs of that very record
// ---------------------------------------------------------------------------------------------------------------------
struct LocKey {
  const void* buf = nullptr;
  uint32_t off = 0;
  bool operator==(const LocKey& o) const { return buf == o.buf && off == o.off; }
};
struct LocKeyHash {
  size_t operator()(const LocKey& k) const { return std::hash<const void*>()(k.buf) ^ (size_t(k.off) * 0x9e3779b97f4a7c15ull); }
};
constexpr uint32_t kMaxBucket = 0xffffff;  // mainBuffer's record type field is 24 bits
class LocMap {
 public:
  // A read-back of the record at (buf, off): word 7 = its bucket. A location seen with two buckets is never used.
  void Learn(const void* buf, uint32_t off, uint32_t bucket) {
    if (!buf) return;
    if (m_.size() > kMax) m_.clear();
    E& e = m_[LocKey{buf, off}];
    if (bucket > kMaxBucket) e.bad = true;
    if (e.seen && e.bucket != bucket && !e.bad) e.bad = true, ++conflicts_;
    if (!e.seen) e.bucket = bucket;
    ++e.seen;
  }
  bool Bucket(const void* buf, uint32_t off, uint32_t& b) const {
    auto it = m_.find(LocKey{buf, off});
    if (it == m_.end() || it->second.bad || !it->second.seen) return false;
    b = it->second.bucket;
    return true;
  }
  bool Known(const void* buf, uint32_t off) const { return m_.count(LocKey{buf, off}) != 0; }
  void MarkBad(const void* buf, uint32_t off) { m_[LocKey{buf, off}].bad = true; }
  void ForgetBuf(const void* buf) {
    for (auto it = m_.begin(); it != m_.end();) it = it->first.buf == buf ? m_.erase(it) : std::next(it);
  }
  void Forget() { m_.clear(); }
  uint64_t Conflicts() const { return conflicts_; }
  size_t Size() const { return m_.size(); }

 private:
  struct E {
    uint32_t bucket = 0, seen = 0;
    bool bad = false;
  };
  static constexpr size_t kMax = 200000;
  std::unordered_map<LocKey, E, LocKeyHash> m_;
  uint64_t conflicts_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------------
// ArgsOf: (manager, its args handle at +0x370) -> DCS's args buffer, learnt at the drawn sub's own draw
// ---------------------------------------------------------------------------------------------------------------------
// The draw that follows a vt[8] "yes" inside the same vt[8] call is that sub's drawIndirect [Hermes audit 1: vt[30] yes
// -> technique, 3 effect sets, vt[33] -> drawIndirect]. Its D3D byte offset must be 4 x the entry's +0xc exactly; the
// buffer becomes the manager's (one reference held through addRef / release, so a released buffer can never be read).
// A manager seen with another buffer for the same handle, or an offset that is not 4 x the entry, is never used.
class ArgsOf {
 public:
  using RefFn = void (*)(void*);
  // addRef: the first manager maps to a buffer; release: the last one no longer does (the glue forgets the buffer's
  // locations there, then releases it: a later buffer at the same address starts with nothing learnt)
  RefFn addRef = nullptr, release = nullptr;
  enum Note : int { kNew = 0, kSame, kOffMismatch, kConflict, kBad };
  int Learn(const void* im, uint64_t handle, void* buf, uint32_t d3dOff, int32_t entryOff) {
    if (!im || !buf) return kBad;
    if (m_.size() > kMax) Forget();
    E& e = m_[Key{im, handle}];
    if (e.bad) return kBad;
    if (entryOff < 0 || static_cast<uint64_t>(entryOff) * 4 != d3dOff) {
      ++offMismatch_;
      Drop(e);
      return kOffMismatch;
    }
    if (!e.buf) {
      e.buf = buf;
      if (held_[buf]++ == 0 && addRef) addRef(buf);
      return kNew;
    }
    if (e.buf != buf) {
      ++conflicts_;
      Drop(e);
      return kConflict;
    }
    return kSame;
  }
  void* BufOf(const void* im, uint64_t handle) const {
    auto it = m_.find(Key{im, handle});
    return it == m_.end() || it->second.bad ? nullptr : it->second.buf;
  }
  bool Holds(const void* buf) const { return held_.count(const_cast<void*>(buf)) != 0; }
  void Forget() {
    for (auto& kv : held_)
      if (release) release(kv.first);
    held_.clear();
    m_.clear();
  }
  uint64_t OffMismatch() const { return offMismatch_; }
  uint64_t Conflicts() const { return conflicts_; }
  size_t Size() const { return m_.size(); }

 private:
  struct Key {
    const void* im;
    uint64_t handle;
    bool operator==(const Key& o) const { return im == o.im && handle == o.handle; }
  };
  struct KeyHash {
    size_t operator()(const Key& k) const { return std::hash<const void*>()(k.im) ^ (k.handle * 0x9e3779b97f4a7c15ull); }
  };
  struct E {
    void* buf = nullptr;
    bool bad = false;
  };
  void Drop(E& e) {
    if (e.buf) {
      auto it = held_.find(e.buf);
      if (it != held_.end() && --it->second == 0) {
        held_.erase(it);
        if (release) release(e.buf);
      }
    }
    e.buf = nullptr;
    e.bad = true;
  }
  static constexpr size_t kMax = 16384;
  std::unordered_map<Key, E, KeyHash> m_;
  std::unordered_map<void*, int> held_;  // buffer -> managers mapped to it
  uint64_t offMismatch_ = 0, conflicts_ = 0;
};

// ---------------------------------------------------------------------------------------------------------------------
// Read-back: what is copied and how it is judged
// ---------------------------------------------------------------------------------------------------------------------
constexpr uint32_t kRec = 32;  // one args record: 8 words (word 1 InstanceCount, word 7 bucket)
enum WantKind : uint8_t { kSkip = 0, kSeed = 1 };
struct Want {
  const void* buf = nullptr;  // DCS's args buffer (a key; the reference is ArgsOf's)
  uint32_t off = 0;           // byte offset of the record
  uint32_t bucket = 0;        // kSkip: the bucket the skip used
  int8_t cascade = -1;
  uint8_t kind = kSkip;
  uint32_t dst = 0;           // byte offset in the staging buffer
};
struct CopyOp {
  const void* buf = nullptr;
  uint32_t src = 0, bytes = 0, dst = 0;
};
// The copies for a batch of wanted records: records of one buffer whose ranges touch are one copy. dst: the staging
// offset to start at; every Want gets its own dst. Returns the bytes used.
inline uint32_t Plan(std::vector<Want>& w, uint32_t dst, std::vector<CopyOp>& ops) {
  ops.clear();
  if (w.empty()) return 0;
  std::sort(w.begin(), w.end(), [](const Want& a, const Want& b) { return a.buf != b.buf ? a.buf < b.buf : a.off < b.off; });
  uint32_t used = 0;
  for (size_t i = 0; i < w.size();) {
    size_t j = i;
    uint32_t end = w[i].off + kRec;
    while (j + 1 < w.size() && w[j + 1].buf == w[i].buf && w[j + 1].off <= end) end = (std::max)(end, w[++j].off + kRec);
    CopyOp op{w[i].buf, w[i].off, end - w[i].off, dst + used};
    for (size_t k = i; k <= j; ++k) w[k].dst = op.dst + (w[k].off - w[i].off);
    used += (op.bytes + 15) & ~15u;
    ops.push_back(op);
    i = j + 1;
  }
  return used;
}
enum Verdict : int { kOk = 0, kCount, kWrongBucket, kLearnt };
// One read-back record (8 words) against what was wanted. A seed teaches the location's bucket.
inline int Judge(const Want& w, const uint32_t* rec, LocMap& m) {
  if (w.kind == kSeed) {
    m.Learn(w.buf, w.off, rec[7]);
    return kLearnt;
  }
  if (rec[1] != 0) return kCount;
  if (rec[7] != w.bucket) {
    m.MarkBad(w.buf, w.off);
    return kWrongBucket;
  }
  return kOk;
}

// ---------------------------------------------------------------------------------------------------------------------
// Shadow: DCS's last writes into one small buffer (the list, b10, b11), with byte coverage
// ---------------------------------------------------------------------------------------------------------------------
// The shadow is the GPU's content only when every byte read was written since the write watch's current epoch began
// (a gap in the watch starts a new epoch: what was written before may have been overwritten unseen) and no write of
// unknown content (a copy into it, a discard) came since: such a write clears the coverage (Unknown), a later full
// upload makes the shadow whole again.
struct Shadow {
  const void* buf = nullptr;
  std::vector<uint8_t> bytes;
  std::vector<uint64_t> have;  // one bit per byte
  uint64_t epoch = 0;
  uint64_t seq = 0;            // the glue's upload counter at the last write
  void Reset(const void* b, size_t n) {
    buf = b;
    bytes.assign(n, 0);
    have.assign((n + 63) / 64, 0);
    epoch = 0, seq = 0;
  }
  // bytes [x0, x1) of the buffer written with p (p = the new content of byte x0)
  void Write(size_t x0, size_t x1, const void* p, uint64_t ep, uint64_t sq) {
    if (ep != epoch) std::fill(have.begin(), have.end(), 0), epoch = ep;
    x1 = (std::min)(x1, bytes.size());
    if (x1 <= x0) return;
    memcpy(bytes.data() + x0, p, x1 - x0);
    for (size_t i = x0; i < x1;) {
      if ((i & 63) == 0 && i + 64 <= x1) {
        have[i >> 6] = ~0ull;
        i += 64;
      } else {
        have[i >> 6] |= 1ull << (i & 63);
        ++i;
      }
    }
    seq = sq;
  }
  // a write whose content is not known here (a GPU copy into the buffer, a discard): nothing of it is known any more
  void Unknown() { std::fill(have.begin(), have.end(), 0); }
  bool Covers(size_t need) const {
    if (need > bytes.size()) return false;
    size_t i = 0;
    for (; i + 64 <= need; i += 64)
      if (have[i >> 6] != ~0ull) return false;
    for (; i < need; ++i)
      if (!(have[i >> 6] >> (i & 63) & 1)) return false;
    return true;
  }
  bool Valid(uint64_t curEpoch, size_t need) const { return buf && epoch == curEpoch && Covers(need); }
};

// ---------------------------------------------------------------------------------------------------------------------
// BlockSeq: per 4096-byte block of the instance buffer, the sequence number of the last write seen there
// ---------------------------------------------------------------------------------------------------------------------
// A block fetched at sequence s (the copy was issued after every write numbered <= s) is fresh while no write into
// it, and no write of unknown range, has a larger number. The render thread writes; the worker and the fast proof read.
class BlockSeq {
 public:
  explicit BlockSeq(uint64_t bytes = 0) { Resize(bytes); }
  void Resize(uint64_t bytes) {
    n_ = static_cast<size_t>((bytes + 4095) / 4096);
    blk_.reset(n_ ? new std::atomic<uint32_t>[n_] : nullptr);
    for (size_t i = 0; i < n_; ++i) blk_[i].store(0, std::memory_order_relaxed);
  }
  uint32_t Now() const { return ctr_.load(std::memory_order_acquire); }
  // a write into bytes [b0, b1)
  void Write(uint64_t b0, uint64_t b1) {
    const uint32_t s = ctr_.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (b1 <= b0) return;
    const size_t k0 = static_cast<size_t>(b0 / 4096), k1 = static_cast<size_t>((b1 - 1) / 4096);
    if (k0 >= n_ || k1 >= n_) return WriteAllAt(s);
    for (size_t k = k0; k <= k1; ++k) blk_[k].store(s, std::memory_order_release);
  }
  void WriteAll() { WriteAllAt(ctr_.fetch_add(1, std::memory_order_acq_rel) + 1); }
  bool Fresh(uint32_t block, uint32_t issued) const {
    if (all_.load(std::memory_order_acquire) > issued) return false;
    return block < n_ && blk_[block].load(std::memory_order_acquire) <= issued;
  }
  size_t Blocks() const { return n_; }

 private:
  void WriteAllAt(uint32_t s) { all_.store(s, std::memory_order_release); }
  size_t n_ = 0;
  std::unique_ptr<std::atomic<uint32_t>[]> blk_;
  std::atomic<uint32_t> ctr_{0}, all_{0};
};

// A block's content signature: FNV-1a over its t8 entry (20 bytes) and its instance words. Never 0 (0 = unknown).
inline uint64_t BlockSig(const void* entry20, const uint32_t* words, size_t nWords) {
  uint64_t h = 1469598103934665603ull;
  const uint8_t* e = static_cast<const uint8_t*>(entry20);
  for (size_t i = 0; i < 20; ++i) h = (h ^ e[i]) * 1099511628211ull;
  const uint8_t* w = reinterpret_cast<const uint8_t*>(words);
  for (size_t i = 0; i < nWords * 4; ++i) h = (h ^ w[i]) * 1099511628211ull;
  return h ? h : 1;
}

}  // namespace eskip2
