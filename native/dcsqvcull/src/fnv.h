// The one FNV-1a 64 of the module (2026-12-08): the copies that were byte for byte this loop call it, with the offset
// they always had. Chain two buffers by passing the first result as the seed: Fnv64(b, nb, Fnv64(a, na)) is
// Fnv64 over a followed by b. Known answers per call site: test/fnv_test.h.
#pragma once

#include <cstddef>
#include <cstdint>

namespace qvfnv {

constexpr uint64_t kOffset = 0xcbf29ce484222325ull;  // FNV-1a 64's offset basis
constexpr uint64_t kPrime = 0x100000001b3ull;
// 1469598103934665603: the offset basis with its last digit missing (the real one is 14695981039346656037). empty_skip.h
// and rt_measure.h's qtwalk have always hashed with it, and what they hash is only compared with itself, so it stays;
// they pass it as the seed.
constexpr uint64_t kOffsetShort = 1469598103934665603ull;

inline uint64_t Fnv64(const void* p, size_t n, uint64_t seed = kOffset) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  uint64_t h = seed;
  for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * kPrime;
  return h;
}

}  // namespace qvfnv