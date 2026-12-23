// The count of threads inside our hooks, without a locked instruction per call ([D3D] PayloadLean, kPlBusy; the pattern
// of shadow_inst.h ObsLane). A hook counts itself in on entry and out on exit; an uninstall stops its work, waits for
// the count to reach 0 and only then releases what the hooks use. With one shared atomic that is two locked adds per
// call; here each thread has a lane of its own (one writer: plain loads and stores).
//
// Why the drain still sees every thread. The drain writes its stop flag (D1), then Count() interrupts every processor
// that runs a thread of this process (FlushProcessWriteBuffers, D2) and reads the lanes (D3). A hook stores its enter
// count (H1), then, never moved before it by the compiler, reads the stop flag (H2).
//   - H1 retired before that processor took D2's interrupt: the interrupt drains its store buffer, so D3 sees the
//     enter. The thread is counted until its exit store. (A thread that was not running had its stores drained when it
//     was switched out.)
//   - H1 had not retired: H2 comes after H1 in program order, so it runs (again) after the interrupt, and after D1 was
//     made visible: the hook sees the stop flag and only forwards.
// So at D2 each hook is either counted or sees the flag, which is what the locked add gave at the instant of the read. A
// hook that enters later sees the flag in both versions. Count() interrupts again at every call, so each poll of the
// drain's wait is as good as a read of the shared atomic.
// The exit is a release store and the lanes' exits are read (acquire) before their enters: an exit that is seen brings
// its own enter and everything the hook wrote. A hook still running is never missed; one that just left may be counted
// once more, and the next poll corrects it.
//
// A Scope remembers the lane it counted in on, so the key may change while hooks run. More threads than lanes: the rest
// use the shared atomic, as before. A thread that ends leaves its lane balanced (the lane is not handed out again).
// No dependency on the payload's globals (test/payload_lean_test.h runs it alone).
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace qvbusy {

constexpr int kLanes = 16;

#pragma warning(push)
#pragma warning(disable : 4324)  // padded to a cache line on purpose
struct alignas(64) Lane {
  std::atomic<uint64_t> enter{0}, exit{0};
};
#pragma warning(pop)

std::atomic<int> g_laneNext{0};
thread_local int t_lane = -1;  // this thread's lane index, the same in every InFlight; -1 not asked yet, -2 none left
inline int LaneIndex() {
  const int ix = t_lane;
  if (ix != -1) return ix;
  const int k = g_laneNext.load(std::memory_order_relaxed) < kLanes ? g_laneNext.fetch_add(1) : kLanes;
  return t_lane = k < kLanes ? k : -2;
}

struct InFlight {
  Lane lane[kLanes];
  std::atomic<int> shared{0};

  // Calls that came in on a lane, ever. No order with anything: for a count in a log.
  uint64_t Entered() const {
    uint64_t n = 0;
    for (const Lane& l : lane) n += l.enter.load(std::memory_order_relaxed);
    return n;
  }

  // Threads inside now. flush = false only in the tests (they show what the interrupt is for).
  int64_t Count(bool flush = true) {
    if (flush) FlushProcessWriteBuffers();
    uint64_t out = 0, in = 0;
    for (const Lane& l : lane) out += l.exit.load(std::memory_order_acquire);
    for (const Lane& l : lane) in += l.enter.load(std::memory_order_acquire);
    return static_cast<int64_t>(in - out) + shared.load();
  }
};

class Scope {
 public:
  Scope(InFlight& f, bool lanes) : f_(f), l_(nullptr) {
    const int ix = lanes ? LaneIndex() : -2;
    if (ix >= 0) {
      l_ = &f.lane[ix];
      l_->enter.store(l_->enter.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
      std::atomic_signal_fence(std::memory_order_seq_cst);  // H1 before H2: the compiler; the processor: Count()
    } else {
      f.shared.fetch_add(1);
    }
  }
  ~Scope() {
    if (l_)
      l_->exit.store(l_->exit.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    else
      f_.shared.fetch_sub(1);
  }
  bool OnLane() const { return l_ != nullptr; }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  InFlight& f_;
  Lane* l_;
};

// A statistic of several threads: each adds on its own lane, the reader sums. `lanes` may change between adds.
struct LaneCount {
  Lane lane[kLanes];
  std::atomic<uint64_t> shared{0};
  void Add(bool lanes) {
    const int ix = lanes ? LaneIndex() : -2;
    if (ix >= 0) lane[ix].enter.store(lane[ix].enter.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    else shared.fetch_add(1, std::memory_order_relaxed);
  }
  uint64_t Sum() const {
    uint64_t n = shared.load(std::memory_order_relaxed);
    for (const Lane& l : lane) n += l.enter.load(std::memory_order_relaxed);
    return n;
  }
};

}  // namespace qvbusy
