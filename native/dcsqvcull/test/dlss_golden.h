// Golden hashes of the DLSS repair / injection outputs on WARP (and of the compiled shaders): each DLSS test feeds the
// bytes it reads back into a named FNV-1a 64 hash, prints it as "  golden <name> <hash>" and checks it against the
// checked-in reference (dlss_golden_ref.h; blob.* only with QV_DLSS_GOLDEN_BLOBS=1). Deterministic: WARP, fixed scenes.
#pragma once
#include <map>
#include <string>
#include "dlss_golden_ref.h"

namespace dlssgold {

struct Hash {
  uint64_t h = 1469598103934665603ull;
  uint64_t n = 0;
  void Add(const void* p, size_t len) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < len; ++i) h = (h ^ b[i]) * 1099511628211ull;
    n += len;
  }
};
inline std::map<std::string, Hash>& All() {
  static std::map<std::string, Hash> m;
  return m;
}
inline void Add(const std::string& name, const void* p, size_t len) {
  Hash& h = All()[name];
  const uint64_t l = len;
  h.Add(&l, sizeof(l));  // the length too: an empty read differs from a missing one
  if (len) h.Add(p, len);
}
template <class T>
void AddV(const std::string& name, const std::vector<T>& v) {
  Add(name, v.data(), v.size() * sizeof(T));
}
inline const Ref* FindRef(const std::string& name) {
  for (const Ref& r : kRefs)
    if (name == r.name) return &r;
  return nullptr;
}
// Prints, checks against the reference and forgets the hashes whose name starts with prefix.
inline void Print(const std::string& prefix) {
  auto& m = All();
  const bool blobs = getenv("QV_DLSS_GOLDEN_BLOBS") != nullptr;
  for (auto it = m.begin(); it != m.end();) {
    if (it->first.compare(0, prefix.size(), prefix) == 0) {
      printf("  golden %s %016llx (%llu bytes)\n", it->first.c_str(), static_cast<unsigned long long>(it->second.h),
             static_cast<unsigned long long>(it->second.n));
      if (it->first.compare(0, 5, "blob.") != 0 || blobs) {
        const Ref* r = FindRef(it->first);
        if (r && (r->hash != it->second.h || r->bytes != it->second.n))
          printf("    reference %016llx (%llu bytes)\n", static_cast<unsigned long long>(r->hash), static_cast<unsigned long long>(r->bytes));
        Check(r && r->hash == it->second.h && r->bytes == it->second.n,
              ("DLSS golden: " + it->first + " equals the reference (test/dlss_golden_ref.h)").c_str());
      }
      it = m.erase(it);
    } else {
      ++it;
    }
  }
}

}  // namespace dlssgold
