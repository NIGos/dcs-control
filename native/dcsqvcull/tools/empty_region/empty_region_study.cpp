// Offline study for REVIEW-2 2026-12-07 §1.1 (routes V1, V4, V5) on the live EmptyOracleDump chains
// (Saved Games\DCS\Scripts\DcsQvCull\empty_oracle_dump\<session>\p<pass>_<n>\). Read-only on the dumps.
//   empty_region_study.exe <dump root>
// Per chain: draws proven empty by the one-camera proof (empty_oracle.h EvalRec) and by the region proof
// (empty_region.h) for a grid of margins; LOD-band-only proofs (no frustum test) by margin; false empties (must be 0).
// Cross-chain (V1 validity): for every ordered pair (A, B) of chains of the same pass, is B's camera inside A's region,
// is B's block list inside A's, are B's blocks A's blocks, and does A's region proof call any of B's non-empty draws
// empty (a false empty)? V4: per G-buffer chain, the buckets whose final count exceeds the Parse's own records and
// that no child closure explains (written by the aux kernels), by type. V5: per session, views sharing lodZeroPos.
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <chrono>
#include "../../src/empty_region.h"
using namespace eoracle;
using eregion::Region;

static std::vector<uint8_t> ReadAll(const std::string& p) {
  std::vector<uint8_t> v;
  FILE* f = nullptr;
  if (fopen_s(&f, p.c_str(), "rb") || !f) return v;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  v.resize(n > 0 ? n : 0);
  if (n > 0 && fread(v.data(), 1, n, f) != static_cast<size_t>(n)) v.clear();
  fclose(f);
  return v;
}
static void FindMetas(const std::string& dir, int depth, std::vector<std::string>& out) {
  WIN32_FIND_DATAA fd{};
  HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == "..") continue;
    const std::string p = dir + "\\" + n;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (depth < 3) FindMetas(p, depth + 1, out);
    } else if (n == "meta.txt") out.push_back(dir);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}

struct Summ {
  Block blk{};
  std::vector<Rec> recs;
  std::vector<uint32_t> words;  // the block's instance words (content identity)
};
struct Chain {
  std::string dir, session, name;
  int pass = -1, aux = -1, var = -1;
  unsigned x = 0, parseRecs = 0;
  std::vector<uint8_t> t3, t4, t8, t9, sub, c10, c11, mainb, argsb;
  Tables tb;
  Cam cam;
  std::vector<uint32_t> list;                // t9[0, x)
  std::unordered_map<uint32_t, Summ> summ;  // by block
  bool missing = false;
  std::vector<std::pair<uint32_t, uint32_t>> draws;  // (count, bucket)
  std::unordered_map<uint32_t, uint32_t> parseCount;  // bucket -> Parse records
};

static bool Load(const std::string& dir, Chain& c) {
  auto rd = [&](const char* n) { return ReadAll(dir + "\\" + n); };
  const std::vector<uint8_t> meta = rd("meta.txt");
  std::string ms(meta.begin(), meta.end());
  unsigned end = 0;
  if (sscanf_s(ms.c_str(), "x=%u variant=%d pass=%d parseRecords=%u end=%u aux=%d", &c.x, &c.var, &c.pass, &c.parseRecs, &end,
               &c.aux) != 6)
    return false;
  c.dir = dir;
  const size_t s1 = dir.find_last_of('\\');
  c.name = dir.substr(s1 + 1);
  const size_t s0 = dir.find_last_of('\\', s1 - 1);
  c.session = dir.substr(s0 + 1, s1 - s0 - 1);
  c.t3 = rd("t3.bin"), c.t4 = rd("t4.bin"), c.t8 = rd("t8.bin"), c.t9 = rd("t9.bin"), c.sub = rd("sub.bin");
  c.c10 = rd("cb10.bin"), c.c11 = rd("cb11.bin"), c.mainb = rd("main.bin"), c.argsb = rd("args.bin");
  const std::vector<uint8_t> blk = rd("blocks.bin");
  std::unordered_map<uint32_t, std::vector<uint32_t>> blocks;
  for (size_t o = 0; o + 8 <= blk.size();) {
    uint32_t b, n;
    memcpy(&b, &blk[o], 4), memcpy(&n, &blk[o + 4], 4);
    o += 8;
    if (o + n * 4ull > blk.size()) break;
    blocks[b].assign(reinterpret_cast<const uint32_t*>(&blk[o]), reinterpret_cast<const uint32_t*>(&blk[o]) + n);
    o += n * 4ull;
  }
  c.tb.obj = reinterpret_cast<const Obj*>(c.t3.data()), c.tb.nObj = c.t3.size() / 64;
  c.tb.lod = reinterpret_cast<const Lod*>(c.t4.data()), c.tb.nLod = c.t4.size() / 48;
  c.tb.sub = c.sub.empty() ? nullptr : reinterpret_cast<const SubObj*>(c.sub.data()), c.tb.nSub = c.sub.size() / 76;
  if (!CamFrom(c.c10.data(), c.c10.size(), c.c11.data(), c.c11.size(), c.cam)) return false;
  const auto* t8p = reinterpret_cast<const Block*>(c.t8.data());
  const size_t n8 = c.t8.size() / 20;
  const auto* t9p = reinterpret_cast<const uint32_t*>(c.t9.data());
  for (uint32_t g = 0; g < c.x && g < c.t9.size() / 4; ++g) {
    const uint32_t b = t9p[g];
    c.list.push_back(b);
    if (c.summ.count(b)) continue;
    Summ s{};
    s.blk = b < n8 ? t8p[b] : Block{};
    if (s.blk.count) {
      auto it = blocks.find(b);
      if (it == blocks.end() || it->second.size() < (std::min)(s.blk.count, 128u) * 8ull) c.missing = true;
      else {
        BuildBlockW(static_cast<Variant>(c.var), it->second.data(), s.blk, s.recs);
        s.words = it->second;
      }
    }
    c.summ.emplace(b, std::move(s));
  }
  const uint32_t* aw = reinterpret_cast<const uint32_t*>(c.argsb.data());
  for (size_t k = 0; k < c.argsb.size() / 32; ++k) c.draws.push_back({aw[k * 8 + 1], aw[k * 8 + 7]});
  const uint32_t* mw = reinterpret_cast<const uint32_t*>(c.mainb.data());
  for (unsigned i = 0; i < c.parseRecs && (i + 1) * 64ull <= c.mainb.size(); ++i) c.parseCount[mw[i * 16] & 0xffffff]++;
  return true;
}

// The proof of chain A (its blocks, its tables) for camera region g, tests `use`.
static Result Prove(const Chain& a, const Region& g, eregion::Tests use = {}, bool children = true) {
  Result r;
  if (a.missing) {
    r.all = true;
    return r;
  }
  std::unordered_set<uint32_t> done;
  for (uint32_t b : a.list) {
    if (!done.insert(b).second) continue;  // a block listed twice adds nothing new
    const Summ& s = a.summ.at(b);
    for (const Rec& rec : s.recs) eregion::EvalRecRegion(a.tb, a.cam, g, s.blk, rec, r, use);
  }
  if (children && !r.parent.empty()) CloseChildren(a.tb, r);
  return r;
}
static size_t Proven(const Chain& c, const Result& r, size_t* falseEmpty) {
  size_t n = 0, fe = 0;
  for (const auto& d : c.draws) {
    const bool p = r.Possible(d.second);
    n += !p;
    fe += !p && d.first != 0;
  }
  for (const auto& kv : c.parseCount) fe += !r.Possible(kv.first) ? 1 : 0;
  if (falseEmpty) *falseEmpty = fe;
  return n;
}

int main(int argc, char** argv) {
  const char* root = argc > 1 ? argv[1] : ".";
  std::vector<std::string> dirs;
  FindMetas(root, 0, dirs);
  std::sort(dirs.begin(), dirs.end());
  std::vector<Chain> ch;
  ch.reserve(dirs.size());
  for (const std::string& d : dirs) {
    Chain c;
    if (Load(d, c)) ch.push_back(std::move(c));
    else printf("unreadable: %s\n", d.c_str());
  }
  printf("chains: %zu\n", ch.size());
  constexpr double kDeg = 3.14159265358979323846 / 180.0;
  const double moves[] = {0.0, 0.5, 5.0, 25.0};
  const double rots[] = {0.0, 5.0, 15.0};
  // ---- V1: per chain, proven draws by margin --------------------------------------------------------------------
  printf("\n== V1 region proof: draws proven empty (of draws; really empty) by move m (metres) x rotation (deg); sunEps 0.01\n");
  printf("%-28s pass aux draws empty0 | point |", "chain");
  for (double m : moves)
    for (double r : rots) printf(" m%g/r%g", m, r);
  printf(" | lod-only m0 m0.5 m5 m25 | fe\n");
  for (const Chain& c : ch) {
    size_t real = 0;
    for (const auto& d : c.draws) real += d.first == 0;
    size_t fe = 0, feAll = 0;
    const Result p0 = Prove(c, Region{});
    const size_t pt = Proven(c, p0, &fe);
    feAll += fe;
    printf("%-15s %-12s c%-2d %d %5zu %5zu | %5zu |", c.session.c_str(), c.name.c_str(), c.pass - 1, c.aux, c.draws.size(), real, pt);
    for (double m : moves)
      for (double r : rots) {
        const Result rr = Prove(c, Region{m, r * kDeg, 0.01});
        printf(" %5zu", Proven(c, rr, &fe));
        feAll += fe;
      }
    printf(" |");
    for (double m : moves) {
      eregion::Tests lodOnly;
      lodOnly.frustum = false;
      const Result rr = Prove(c, Region{m, 0, 0.01}, lodOnly);
      printf(" %4zu", Proven(c, rr, &fe));
      feAll += fe;
    }
    printf(" | %zu\n", feAll);
  }
  // ---- V1 validity across chains ---------------------------------------------------------------------------------
  printf("\n== V1 cross-chain: A's region proof applied to B (same pass); inside = B's camera in A's region\n");
  for (const Chain& a : ch)
    for (const Chain& b : ch) {
      if (&a == &b || a.pass != b.pass) continue;
      std::unordered_set<uint32_t> la(a.list.begin(), a.list.end());
      size_t notListed = 0, changed = 0;
      for (uint32_t blk : b.list) {
        if (!la.count(blk)) {
          ++notListed;
          continue;
        }
        const Summ& sa = a.summ.at(blk);
        const Summ& sb = b.summ.at(blk);
        if (memcmp(&sa.blk, &sb.blk, sizeof(Block)) || sa.words != sb.words) ++changed;
      }
      const bool tablesSame = a.t3 == b.t3 && a.t4 == b.t4 && a.sub == b.sub;
      for (double m : {0.5, 5.0}) {
        const Region g{m, 5.0 * kDeg, 0.01};
        const bool in = eregion::Inside(a.cam, b.cam, g);
        const Result r = Prove(a, g);
        size_t fe = 0;
        const size_t pv = Proven(b, r, &fe);
        if (m == 0.5 || in)
          printf("A %s/%s -> B %s/%s c%d: m%g/r5 inside=%d blocks notListed=%zu changed=%zu tables=%s | proven on B %zu/%zu "
                 "falseEmpty %zu%s\n",
                 a.session.c_str(), a.name.c_str(), b.session.c_str(), b.name.c_str(), a.pass - 1, m, in ? 1 : 0, notListed,
                 changed, tablesSame ? "same" : "DIFF", pv, b.draws.size(), fe,
                 (in && !notListed && !changed && tablesSame) ? " (valid use)" : "");
      }
    }
  // ---- V5: views sharing lodZeroPos ------------------------------------------------------------------------------
  printf("\n== V5 cameras per chain (lodZeroPos, factor, origin)\n");
  for (const Chain& c : ch)
    printf("%s/%s c%d lodZero=(%.4f %.4f %.4f) factor=%.4f origin=(%.0f %.0f %.0f) ortho=%d x=%u\n", c.session.c_str(), c.name.c_str(),
           c.pass - 1, c.cam.lodZero[0], c.cam.lodZero[1], c.cam.lodZero[2], c.cam.factor, c.cam.origin[0], c.cam.origin[1],
           c.cam.origin[2], c.cam.ortho, c.x);
  // V5 consequence on the G-buffer pairs that share lodZeroPos: LOD-band proof (no frustum) equal?
  for (size_t i = 0; i < ch.size(); ++i)
    for (size_t j = i + 1; j < ch.size(); ++j) {
      const Chain &a = ch[i], &b = ch[j];
      if (a.pass != b.pass || a.session != b.session || memcmp(a.cam.lodZero, b.cam.lodZero, 12)) continue;
      eregion::Tests lodOnly;
      lodOnly.frustum = false;
      const Result ra = Prove(a, Region{}, lodOnly), rb = Prove(b, Region{}, lodOnly);
      size_t onlyA = 0, onlyB = 0, both = 0;
      const size_t nb = (std::max)(ra.bucket.size(), rb.bucket.size());
      for (size_t k = 0; k < nb; ++k) {
        const bool pa = ra.Possible(static_cast<uint32_t>(k)), pb = rb.Possible(static_cast<uint32_t>(k));
        onlyA += pa && !pb, onlyB += pb && !pa, both += pa && pb;
      }
      std::set<uint32_t> sa(a.list.begin(), a.list.end()), sb(b.list.begin(), b.list.end());
      size_t common = 0;
      for (uint32_t x : sa) common += sb.count(x);
      printf("V5 pair %s %s/%s c%d: same lodZero, planes %s, lists %zu/%zu common %zu; LOD-band possible buckets both %zu onlyA %zu "
             "onlyB %zu\n",
             a.session.c_str(), a.name.c_str(), b.name.c_str(), a.pass - 1, memcmp(a.cam.planes, b.cam.planes, 96) ? "differ" : "same",
             sa.size(), sb.size(), common, both, onlyA, onlyB);
    }
  // ---- V4: aux-written buckets ------------------------------------------------------------------------------------
  printf("\n== V4 buckets written by non-Parse producers (final count > Parse records), split by child closure\n");
  for (const Chain& c : ch) {
    if (c.pass > 1 && !c.aux) continue;
    // bucket -> type (LOD table), child buckets (sub-object types of any parent-capable type, transitively)
    std::unordered_map<uint32_t, int32_t> bucketType;
    for (size_t ty = 0; ty < c.tb.nObj; ++ty) {
      const Obj& o = c.tb.obj[ty];
      for (int l = 0; l < (std::min)(o.lodCount, kMaxLods); ++l) {
        const int64_t li = static_cast<int64_t>(o.lodStart) + l;
        if (li >= 0 && static_cast<size_t>(li) < c.tb.nLod) bucketType[c.tb.lod[li].iFragment & 0xffffff] = static_cast<int32_t>(ty);
      }
    }
    std::unordered_set<uint32_t> childB;
    for (size_t si = 0; si < c.tb.nSub; ++si) {
      const int32_t chd = c.tb.sub[si].subobject;
      if (chd < 0 || static_cast<size_t>(chd) >= c.tb.nObj) continue;
      const Obj& o = c.tb.obj[chd];
      for (int l = 0; l < (std::min)(o.lodCount, kMaxLods); ++l) {
        const int64_t li = static_cast<int64_t>(o.lodStart) + l;
        if (li >= 0 && static_cast<size_t>(li) < c.tb.nLod) childB.insert(c.tb.lod[li].iFragment & 0xffffff);
      }
    }
    // types present in the Parse's listed instances
    std::unordered_set<int32_t> listedTypes;
    for (const auto& kv : c.summ)
      for (const Rec& r : kv.second.recs) listedTypes.insert(r.type);
    const Result p0 = Prove(c, Region{});
    size_t extraB = 0, extraChild = 0, extraOther = 0, extraOtherListedType = 0, extraOtherProven = 0, extraRecs = 0;
    std::map<int32_t, size_t> otherTypes;
    std::map<uint32_t, uint32_t> drawCount;
    for (const auto& d : c.draws) drawCount[d.second] = (std::max)(drawCount[d.second], d.first);
    for (const auto& kv : drawCount) {
      const auto pc = c.parseCount.find(kv.first);
      const uint32_t parse = pc == c.parseCount.end() ? 0 : pc->second;
      if (kv.second <= parse) continue;
      ++extraB, extraRecs += kv.second - parse;
      if (childB.count(kv.first)) {
        ++extraChild;
        continue;
      }
      ++extraOther;
      const auto bt = bucketType.find(kv.first);
      const int32_t ty = bt == bucketType.end() ? -1 : bt->second;
      otherTypes[ty]++;
      if (listedTypes.count(ty)) ++extraOtherListedType;
      if (!p0.Possible(kv.first)) ++extraOtherProven;
    }
    printf("%s/%s c%d aux=%d: draws %zu, buckets with extra records %zu (records %zu): child-type %zu, other %zu (type also in the "
           "Parse's list %zu; proven empty by the Parse-only proof = false empty without aux exclusion %zu); other types:",
           c.session.c_str(), c.name.c_str(), c.pass - 1, c.aux, c.draws.size(), extraB, extraRecs, extraChild, extraOther,
           extraOtherListedType, extraOtherProven);
    for (const auto& kv : otherTypes) printf(" %d(x%zu)", kv.first, kv.second);
    printf("\n");
  }
  // ---- timing of the region proof (worker cost) -------------------------------------------------------------------
  printf("\n== proof time per chain (median of 200, one thread), m0.5/r5\n");
  for (const Chain& c : ch) {
    std::vector<double> ts;
    for (int i = 0; i < 200; ++i) {
      const auto t0 = std::chrono::high_resolution_clock::now();
      volatile size_t s = Prove(c, Region{0.5, 5 * kDeg, 0.01}).bucket.size();
      (void)s;
      ts.push_back(std::chrono::duration<double, std::micro>(std::chrono::high_resolution_clock::now() - t0).count());
    }
    std::sort(ts.begin(), ts.end());
    printf("%s/%s c%d: %.1f us\n", c.session.c_str(), c.name.c_str(), c.pass - 1, ts[ts.size() / 2]);
  }
  return 0;
}
