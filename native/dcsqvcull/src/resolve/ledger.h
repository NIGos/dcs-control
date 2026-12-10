// Content-gated resolution (update-robust plan §2.4 step 3): what a lever may write, and the write ledger.
//
// A Grant is the only thing the resolver's write path accepts: it names a Verified dependency's extent (or a runtime
// object reached through one, Derive) and only resolver.h can make one from scratch, so a raw RVA cannot reach a
// write (compile time). Every write through HookSlot / WriteBytes is checked against its grant; with the ledger on
// (tests, debug runs) every write is also recorded and any write outside every registered grant counts as a
// violation (the W check of the mutation suite). Header-only, C++17.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace resolve {

class Grant {
 public:
  Grant() = default;  // empty: grants nothing
  bool ok() const { return p_ != nullptr && n_ != 0; }
  uint8_t* data() const { return p_; }
  size_t size() const { return n_; }
  const char* dep() const { return dep_ ? dep_ : "?"; }
  bool Covers(const void* p, size_t n) const {
    auto* q = static_cast<const uint8_t*>(p);
    return ok() && q >= p_ && n <= n_ && static_cast<size_t>(q - p_) <= n_ - n;
  }
  // A sub-range of this grant; empty when it leaves it.
  Grant Sub(size_t off, size_t len) const { return off <= n_ && len <= n_ - off ? Grant(p_ + off, len, dep_) : Grant(); }
  // A runtime object reached through this verified dependency (the OpenXR dispatch table read through the verified
  // instance static, say): the caller states its extent; it keeps the dependency's name. Empty from an empty grant.
  Grant Derive(void* p, size_t len) const { return ok() && p ? Grant(static_cast<uint8_t*>(p), len, dep_) : Grant(); }

 private:
  friend struct GrantMaker;
  Grant(uint8_t* p, size_t n, const char* dep) : p_(p), n_(n), dep_(dep) {}
  uint8_t* p_ = nullptr;
  size_t n_ = 0;
  const char* dep_ = nullptr;
};
// resolver.h only.
struct GrantMaker {
  static Grant Make(uint8_t* p, size_t n, const char* dep) { return Grant(p, n, dep); }
};

namespace ledger {

inline std::atomic<bool> g_on{false};  // tests / debug runs: record and check every write
inline std::atomic<uint64_t> g_writes{0}, g_violations{0};
struct Entry {
  const uint8_t* begin;
  const uint8_t* end;
  const char* dep;
};
inline std::mutex g_mu;
inline std::vector<Entry> g_granted;

// A lever's write set (it registers each grant it will write through, before the write).
inline void Register(const Grant& g) {
  if (!g.ok() || !g_on.load()) return;
  std::lock_guard<std::mutex> lock(g_mu);
  g_granted.push_back({g.data(), g.data() + g.size(), g.dep()});
}
inline void Reset() {
  std::lock_guard<std::mutex> lock(g_mu);
  g_granted.clear();
  g_writes = 0;
  g_violations = 0;
}
// True when [p, p + n) lies inside a registered grant (ledger on), or always (ledger off).
inline bool Check(const void* p, size_t n) {
  if (!g_on.load()) return true;
  g_writes++;
  auto* q = static_cast<const uint8_t*>(p);
  std::lock_guard<std::mutex> lock(g_mu);
  for (const Entry& e : g_granted)
    if (q >= e.begin && q + n <= e.end) return true;
  g_violations++;
  return false;
}

// The write path: the payload sets g_hookSlot to its HookSlot (the loader's registry); tests to a recorder.
inline bool (*g_hookSlot)(void** slot, void* hook, void** original) = nullptr;

// Hooks the pointer slot `slot` covers. Refused (false, nothing written) when the grant does not cover it or the
// ledger finds it outside every registered grant.
inline bool HookSlot(const Grant& slot, void* hook, void** original) {
  void** p = reinterpret_cast<void**>(slot.data());
  if (!slot.Covers(p, sizeof(void*)) || !Check(p, sizeof(void*)) || !g_hookSlot) return false;
  return g_hookSlot(p, hook, original);
}

}  // namespace ledger
}  // namespace resolve
