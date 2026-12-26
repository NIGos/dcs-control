// The small constant buffers of the recorders' lists on emulated command lists (deferred_rec.h CbMode::kUpdatePlain):
// one stock per D3D11 device, shared by every worker of both recorders.
//
// Why one stock. A graphics card gives each buffer memory of its own, however small it is: about 16 KB for these 512
// bytes on a Radeon (GitHub #92). A set per worker, 32 of them, is mostly idle: 2048 each were 1 GB of video memory
// for the whole run of DCS, with one in ten in use. The lists of a frame need no more buffers than they have draws.
// Why any list may take any buffer: a list writes each of its buffers (UpdateSubresource, the whole buffer) before the
// draws that read it, and the lists run one after another on the immediate context. So a buffer another list used, run
// already or not, holds this list's bytes when this list reads it. (One worker's lists of one job always shared theirs.)
// So a worker gives all of its buffers back after each job, its lists run or not. What goes back is taken again last: a
// buffer is written about once a frame, or less often.
//
// How many, so that no list has to make one (CreateBuffer: about 5 us, and threads that make them at once wait for each
// other):
//   at the start   CbConfig::plainReserve per worker (Reserve; off the frame): the first frames of a mission;
//   after a job    up to kPerJob, one worker at a time, until the most ever in use at once plus kMargin are there
//                  (TopUp): never inside a list, never on DCS's threads;
//   in a list      one by one when the stock is empty all the same (CbRing::HoldMore).
// They go back when a pool stops (Unreserve, Close), not while the recorders are paused: the first frame after a pause
// needs them all at once.
//
// Included by deferred_rec.h, which declares TagListOwned first. Log must be declared before.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace defrec {

// A constant buffer the recorders' lists write (the tag: the watch's proof, List writes in deferred_rec.h).
inline ID3D11Buffer* CreateCb(ID3D11Device* dev, UINT size, D3D11_USAGE usage) {
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = size;
  d.Usage = usage;
  d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  d.CPUAccessFlags = usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0;
  ID3D11Buffer* b = nullptr;
  if (FAILED(dev->CreateBuffer(&d, nullptr, &b)) || !b) return nullptr;  // free-threaded
  TagListOwned(b);
  return b;
}

// DCS's video memory in use on the device's adapter, in MB (DXGI, this process); negative when it cannot be read.
inline double VideoMemoryMb(ID3D11Device* dev) {
  double mb = -1;
  IDXGIDevice* x = nullptr;
  IDXGIAdapter* a = nullptr;
  IDXGIAdapter3* a3 = nullptr;
  if (dev && SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x))) && x) {
    if (SUCCEEDED(x->GetAdapter(&a)) && a) a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3));
    DXGI_QUERY_VIDEO_MEMORY_INFO i{};
    if (a3 && SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i))) mb = i.CurrentUsage / 1048576.0;
  }
  if (a3) a3->Release();
  if (a) a->Release();
  if (x) x->Release();
  return mb;
}

class PlainBuffers {
 public:
  static constexpr UINT kBytes = 512;    // per buffer (the recorders' 304-byte window)
  static constexpr UINT kBatch = 16;     // a worker takes this many at a time
  static constexpr UINT kMargin = 1024;  // ready beyond the most ever in use at once; the stock grows in such steps
  static constexpr UINT kPerJob = 8;     // made after one job at most

  // The device's stock with one more user (a ring); null when out of memory.
  static PlainBuffers* Open(ID3D11Device* dev) {
    AcquireSRWLockExclusive(&s_lock);
    PlainBuffers* p = s_first;
    while (p && p->dev_ != dev) p = p->next_;
    if (!p && (p = new (std::nothrow) PlainBuffers(dev))) p->next_ = s_first, s_first = p;
    if (p) ++p->users_;
    ReleaseSRWLockExclusive(&s_lock);
    return p;
  }
  // The user's buffers are back (Give): the last one releases them all.
  void Close() {
    AcquireSRWLockExclusive(&s_lock);
    const bool last = --users_ == 0;
    if (last) {
      PlainBuffers** at = &s_first;
      while (*at != this) at = &(*at)->next_;
      *at = next_;
    }
    ReleaseSRWLockExclusive(&s_lock);
    if (last) delete this;
  }

  // `n` more buffers kept from now on, made here (a pool's Start, off the frame). How many were made; a failed create
  // stops there, the rest come on demand.
  UINT Reserve(UINT n) {
    reserve_.fetch_add(n);
    UINT made = 0;
    while (made_.load() < reserve_.load() && MakeOne()) ++made;
    logged_ = made_.load();
    return made;
  }
  // The other way round, with the user's buffers back: what no pool needs any more is released.
  void Unreserve(UINT n) {
    AcquireSRWLockExclusive(&lock_);
    reserve_.fetch_sub(n);
    peak_ = InUse();
    const UINT keep = Target();
    while (count_ && made_.load(std::memory_order_relaxed) > keep) {
      Pop()->Release();
      made_.fetch_sub(1);
    }
    target_ = keep;
    logged_ = made_.load();
    ReleaseSRWLockExclusive(&lock_);
  }

  // Up to `n` buffers for a worker's list, those that rested longest first.
  UINT Take(ID3D11Buffer** out, UINT n) {
    AcquireSRWLockExclusive(&lock_);
    if (n > count_) n = count_;
    for (UINT i = 0; i < n; ++i) out[i] = Pop();
    NoteUse();
    ReleaseSRWLockExclusive(&lock_);
    return n;
  }
  // The stock was empty: one made inside a list (the caller holds it).
  ID3D11Buffer* TakeNew() {
    ID3D11Buffer* b = CreateCb(dev_, kBytes, D3D11_USAGE_DEFAULT);
    if (!b) return nullptr;
    AcquireSRWLockExclusive(&lock_);
    made_.fetch_add(1);
    madeInLists_.fetch_add(1);
    NoteUse();
    ReleaseSRWLockExclusive(&lock_);
    return b;
  }
  // Back to the stock; the entries are nulled.
  void Give(ID3D11Buffer** b, UINT n) {
    AcquireSRWLockExclusive(&lock_);
    for (UINT i = 0; i < n; ++i) {
      if (b[i] && !Push(b[i])) b[i]->Release(), made_.fetch_sub(1);  // no memory for the table
      b[i] = nullptr;
    }
    ReleaseSRWLockExclusive(&lock_);
  }

  // After a job (its done event is set): a few more while fewer are there than wanted. `stop`: the worker has its next
  // job, which waits for this. How many were made. One relaxed load when there are enough.
  template <class Stop>
  UINT TopUp(const Stop& stop) {
    if (!Short() || toppingUp_.exchange(true)) return 0;
    UINT n = 0;
    while (n < kPerJob && Short() && !stop()) {
      if (!MakeOne()) {
        failed_ = true;  // out of memory: no more tries after jobs
        break;
      }
      ++n;
    }
    toppingUp_ = false;
    return n;
  }
  // No more tries after jobs, for good: TopUp faulted. False: so it was already.
  bool StopTopUps() { return !failed_.exchange(true); }

  UINT Ready() {  // without a CreateBuffer in a list
    AcquireSRWLockShared(&lock_);
    const UINT n = count_;
    ReleaseSRWLockShared(&lock_);
    return n;
  }
  UINT Made() const { return made_.load(); }
  UINT Wanted() const { return target_.load(); }  // TopUp makes them until so many are there
  UINT MadeInLists() const { return madeInLists_.load(); }

  // The buffers there are now, over every device.
  static UINT Total() {
    UINT n = 0;
    AcquireSRWLockShared(&s_lock);
    for (PlainBuffers* p = s_first; p; p = p->next_) n += p->Made();
    ReleaseSRWLockShared(&s_lock);
    return n;
  }
  // The payload's worker (every 50 ms): a line for each step the stock grew by. Two relaxed loads when it did not.
  static void Tick() {
    AcquireSRWLockShared(&s_lock);
    for (PlainBuffers* p = s_first; p; p = p->next_) {
      const UINT made = p->Made(), was = p->logged_;
      if (made <= was || p->Short()) continue;
      p->logged_ = made;
      AcquireSRWLockShared(&p->lock_);
      const UINT peak = p->peak_;
      ReleaseSRWLockShared(&p->lock_);
      Log("recorders: more small constant buffers for their emulated lists: %u, %u before (%u made inside a list; at most %u in "
          "use at once); DCS uses %.0f MB of video memory",
          made, was, p->MadeInLists(), peak, VideoMemoryMb(p->dev_));
    }
    ReleaseSRWLockShared(&s_lock);
  }

 private:
  explicit PlainBuffers(ID3D11Device* dev) : dev_(dev) {}
  ~PlainBuffers() {
    while (count_) Pop()->Release();
    free(q_);
  }
  PlainBuffers(const PlainBuffers&) = delete;
  PlainBuffers& operator=(const PlainBuffers&) = delete;

  UINT InUse() const { return made_.load(std::memory_order_relaxed) - count_; }
  // The most ever in use plus the margin, in whole steps; the reserve at least.
  UINT Target() const {
    const UINT want = (peak_ + 2 * kMargin - 1) / kMargin * kMargin, least = reserve_.load(std::memory_order_relaxed);
    return peak_ && want > least ? want : least;
  }
  void NoteUse() {  // under lock_
    if (InUse() > peak_) peak_ = InUse();
    target_.store(Target(), std::memory_order_relaxed);
  }
  bool Short() const {
    return made_.load(std::memory_order_relaxed) < target_.load(std::memory_order_relaxed) && !failed_.load(std::memory_order_relaxed);
  }
  bool MakeOne() {
    ID3D11Buffer* b = CreateCb(dev_, kBytes, D3D11_USAGE_DEFAULT);
    if (!b) return false;
    AcquireSRWLockExclusive(&lock_);
    const bool ok = Push(b);
    if (ok) made_.fetch_add(1);
    ReleaseSRWLockExclusive(&lock_);
    if (!ok) b->Release();
    return ok;
  }

  // The stock: a ring of q_ entries, first in first out (under lock_).
  ID3D11Buffer* Pop() {
    ID3D11Buffer* b = q_[head_];
    head_ = (head_ + 1) % cap_;
    --count_;
    return b;
  }
  bool Push(ID3D11Buffer* b) {
    if (count_ == cap_) {
      const UINT cap = cap_ ? cap_ * 2 : 4096;
      auto** q = static_cast<ID3D11Buffer**>(malloc(cap * sizeof(ID3D11Buffer*)));
      if (!q) return false;
      for (UINT i = 0; i < count_; ++i) q[i] = q_[(head_ + i) % cap_];
      free(q_);
      q_ = q, cap_ = cap, head_ = 0;
    }
    q_[(head_ + count_++) % cap_] = b;
    return true;
  }

  inline static SRWLOCK s_lock = SRWLOCK_INIT;  // the devices' stocks and their users
  inline static PlainBuffers* s_first = nullptr;

  ID3D11Device* const dev_;  // not owned: a pool holds it while its rings are users
  PlainBuffers* next_ = nullptr;
  int users_ = 0;
  SRWLOCK lock_ = SRWLOCK_INIT;
  ID3D11Buffer** q_ = nullptr;
  UINT cap_ = 0, head_ = 0, count_ = 0;
  UINT peak_ = 0;                  // the most in use at once (under lock_)
  UINT logged_ = 0;                // made_ in the last line about it (the payload's worker, as Reserve and Unreserve)
  std::atomic<UINT> made_{0};      // there are
  std::atomic<UINT> madeInLists_{0};
  std::atomic<UINT> reserve_{0}, target_{0};
  std::atomic<bool> toppingUp_{false}, failed_{false};
};

}  // namespace defrec
