// DXBC containers: reading, building and their checksum. No device, no hook, no log line.
// Included once from main.cpp (main/features.inc) before bb_pack.h and compute_cull_lever.h.
#pragma once

namespace pep {

// ---------------------------------------------------------------------------
// DXBC container
// ---------------------------------------------------------------------------
constexpr uint32_t FourCc(char a, char b, char c, char d) {
  return static_cast<uint32_t>(static_cast<uint8_t>(a)) | static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8 |
         static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16 | static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24;
}
inline uint32_t Rd32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}
inline void Wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

inline void Md5Block(uint32_t st[4], const uint8_t* blk) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const uint8_t S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t m[16];
  memcpy(m, blk, 64);
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  for (uint32_t i = 0; i < 64; ++i) {
    uint32_t f, g;
    if (i < 16)
      f = (b & c) | (~b & d), g = i;
    else if (i < 32)
      f = (d & b) | (~d & c), g = (5 * i + 1) & 15;
    else if (i < 48)
      f = b ^ c ^ d, g = (3 * i + 5) & 15;
    else
      f = c ^ (b | ~d), g = (7 * i) & 15;
    const uint32_t x = a + f + K[i] + m[g];
    a = d, d = c, c = b;
    b = b + ((x << S[i]) | (x >> (32 - S[i])));
  }
  st[0] += a, st[1] += b, st[2] += c, st[3] += d;
}
// The container's checksum: MD5 over the bytes after the checksum field, with DXBC's own final block (the bit
// count first, `bits / 4 | 1` last, instead of MD5's length suffix).
inline void DxbcChecksum(const uint8_t* blob, size_t size, uint8_t out[16]) {
  uint32_t st[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  if (size < 20) {
    memset(out, 0, 16);
    return;
  }
  const uint8_t* p = blob + 20;
  const size_t n = size - 20;
  const size_t full = n / 64, left = n % 64;
  for (size_t i = 0; i < full; ++i) Md5Block(st, p + 64 * i);
  const uint32_t bits = static_cast<uint32_t>(n * 8), bits2 = (bits >> 2) | 1;
  uint8_t blk[64] = {};
  if (left >= 56) {
    memcpy(blk, p + 64 * full, left);
    blk[left] = 0x80;
    Md5Block(st, blk);
    memset(blk, 0, 64);
    Wr32(blk, bits);
    Wr32(blk + 60, bits2);
    Md5Block(st, blk);
  } else {
    Wr32(blk, bits);
    if (left) memcpy(blk + 4, p + 64 * full, left);
    blk[4 + left] = 0x80;
    Wr32(blk + 60, bits2);
    Md5Block(st, blk);
  }
  memcpy(out, st, 16);
}

struct Chunk {
  uint32_t fourcc = 0, off = 0, size = 0;  // off: the chunk's data
};
// The declared size of a DXBC container at b (0: not one).
inline uint32_t ContainerSize(const uint8_t* b, size_t avail) {
  if (avail < 32 || memcmp(b, "DXBC", 4) != 0) return 0;
  const uint32_t one = Rd32(b + 20), size = Rd32(b + 24), n = Rd32(b + 28);
  if (one != 1 || size < 32 || size > (8u << 20) || size > avail || n == 0 || n > 64 || 32 + 4ull * n > size) return 0;
  return size;
}
inline bool ParseContainer(const uint8_t* b, size_t avail, std::vector<Chunk>& out) {
  out.clear();
  const uint32_t size = ContainerSize(b, avail);
  if (!size) return false;
  const uint32_t n = Rd32(b + 28);
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t o = Rd32(b + 32 + 4 * i);
    if (o < 32 + 4 * n || o + 8ull > size) return false;
    Chunk c;
    c.fourcc = Rd32(b + o), c.size = Rd32(b + o + 4), c.off = o + 8;
    if (c.off + static_cast<uint64_t>(c.size) > size) return false;
    out.push_back(c);
  }
  return true;
}
inline bool ChecksumOk(const uint8_t* b, size_t size) {
  uint8_t sum[16];
  DxbcChecksum(b, size, sum);
  return memcmp(sum, b + 4, 16) == 0;
}
struct ChunkData {
  uint32_t fourcc = 0;
  std::vector<uint8_t> data;
};
inline std::vector<uint8_t> BuildContainer(const std::vector<ChunkData>& chunks) {
  size_t size = 32 + 4 * chunks.size();
  for (const ChunkData& c : chunks) size += 8 + ((c.data.size() + 3) & ~size_t{3});
  std::vector<uint8_t> b(size, 0);
  memcpy(b.data(), "DXBC", 4);
  Wr32(b.data() + 20, 1);
  Wr32(b.data() + 24, static_cast<uint32_t>(size));
  Wr32(b.data() + 28, static_cast<uint32_t>(chunks.size()));
  size_t o = 32 + 4 * chunks.size();
  for (size_t i = 0; i < chunks.size(); ++i) {
    const size_t padded = (chunks[i].data.size() + 3) & ~size_t{3};
    Wr32(b.data() + 32 + 4 * i, static_cast<uint32_t>(o));
    Wr32(b.data() + o, chunks[i].fourcc);
    Wr32(b.data() + o + 4, static_cast<uint32_t>(padded));
    if (!chunks[i].data.empty()) memcpy(b.data() + o + 8, chunks[i].data.data(), chunks[i].data.size());
    o += 8 + padded;
  }
  DxbcChecksum(b.data(), b.size(), b.data() + 4);
  return b;
}

inline bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, uint64_t maxBytes) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER sz{};
  bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && static_cast<uint64_t>(sz.QuadPart) <= maxBytes;
  if (ok) {
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t got = 0;
    while (ok && got < out.size()) {
      DWORD n = 0;
      const DWORD want = static_cast<DWORD>(out.size() - got > (16u << 20) ? (16u << 20) : out.size() - got);
      ok = ReadFile(h, out.data() + got, want, &n, nullptr) && n > 0;
      got += n;
    }
  }
  CloseHandle(h);
  return ok;
}

}  // namespace pep
