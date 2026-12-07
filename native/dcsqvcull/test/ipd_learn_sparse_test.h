// Extended IPD dormancy ([D3D] CockpitIpdLearnSparse, src/ipd_learn_sparse.h): the learner frame decision on a
// synthetic learner table, the key's default and its load.
#pragma once

namespace ipdsparsetest {

namespace ck = fixdepth::ckipd;

struct Table {
  int used = 40, keysT = 30, keysB = 10;
  uint64_t commits = 40, flips = 0, mixed = 0, contradictions = 0, resets = 1;
};

// Feeds frames f0.. (every frame; only OvlLearnFrameH0's frames reach the step, as in OvlBegin) and counts the
// learner frames kept.
struct Fed {
  int learnerFrames = 0, kept = 0;
};
Fed Feed(uint64_t& f, int frames, bool on, const Table& t) {
  Fed r;
  for (int i = 0; i < frames; ++i, ++f) {
    if (!ck::OvlLearnFrameH0(f)) continue;
    ++r.learnerFrames;
    const bool a = ck::LearnSparseStep(f, on, t.used, t.keysT, t.keysB, t.commits, t.flips, t.mixed, t.contradictions,
                                       t.resets);
    const bool b = ck::LearnSparseStep(f, on, t.used, t.keysT, t.keysB, t.commits, t.flips, t.mixed, t.contradictions,
                                       t.resets);  // a second overlay pass of the same frame: the same answer
    if (a != b) return Fed{-1, -1};
    r.kept += a ? 1 : 0;
  }
  return r;
}

void Run() {
  const ck::LearnSparseState saved{};
  ck::g_ls.frame = ~0ull, ck::g_ls.stable = 0, ck::g_ls.sparse = false, ck::g_ls.keep = true;
  uint64_t f = 1000;
  Table t;
  // Off: every learner frame kept, whatever the table.
  Fed r = Feed(f, 20000, false, t);
  Check(r.learnerFrames > 4000 && r.kept == r.learnerFrames && !ck::g_ls.sparse,
        "ipd learn sparse: key off: every learner frame (one in 4) kept");
  // On: dense until kSparseStable learner frames with the table complete and unchanged, then one in four of them.
  r = Feed(f, 4 * static_cast<int>(ck::kSparseStable) - 400, true, t);
  Check(r.kept == r.learnerFrames && !ck::g_ls.sparse, "ipd learn sparse: on, table not yet stable long enough: all kept");
  Feed(f, 2000, true, t);
  Check(ck::g_ls.sparse, "ipd learn sparse: after 512 stable learner frames: sparse");
  r = Feed(f, 40000, true, t);
  const double share = r.learnerFrames ? double(r.kept) / r.learnerFrames : 0;
  Check(ck::g_ls.sparse && share > 0.20 && share < 0.30,
        "ipd learn sparse: sparse keeps about one in four learner frames (one frame in 16)");
  printf("     ipd learn sparse: kept %d of %d learner frames (%.1f %%) over 40000 frames\n", r.kept, r.learnerFrames,
         100.0 * share);
  // A new key (a record seen in a replay): dense at once, stable again only after another 512 learner frames.
  Table t2 = t;
  t2.used = 41;  // one key not committed yet
  r = Feed(f, 4000, true, t2);
  Check(!ck::g_ls.sparse && r.kept == r.learnerFrames, "ipd learn sparse: a key not committed: dense, every learner frame kept");
  t2.keysT = 31, t2.commits = 41;  // committed
  r = Feed(f, 1000, true, t2);
  Check(!ck::g_ls.sparse && r.kept == r.learnerFrames, "ipd learn sparse: after the commit dense until stable again");
  Feed(f, 4 * static_cast<int>(ck::kSparseStable) + 400, true, t2);
  Check(ck::g_ls.sparse, "ipd learn sparse: sparse again after 512 stable learner frames");
  // A flip, a mixed key, a contradiction, a reset: each one dense again.
  const char* what[] = {"flip", "mixed key", "contradiction", "learner reset"};
  for (int k = 0; k < 4; ++k) {
    Table t3 = t2;
    (k == 0 ? t3.flips : k == 1 ? t3.mixed : k == 2 ? t3.contradictions : t3.resets) += 1;
    Feed(f, 64, true, t3);
    char msg[120];
    snprintf(msg, sizeof(msg), "ipd learn sparse: a %s: dense again at the next learner frame", what[k]);
    Check(!ck::g_ls.sparse, msg);
    Feed(f, 4 * static_cast<int>(ck::kSparseStable) + 400, true, t3);
    t2 = t3;
  }
  // An empty table (mission start) never goes sparse.
  Table e;
  e.used = e.keysT = e.keysB = 0;
  Feed(f, 8000, true, e);
  Check(!ck::g_ls.sparse, "ipd learn sparse: an empty table stays dense");
  // The key turned off while sparse: dense at the next learner frame.
  Feed(f, 4 * static_cast<int>(ck::kSparseStable) + 400, true, t);
  Check(ck::g_ls.sparse, "ipd learn sparse: sparse before the key goes off");
  r = Feed(f, 4000, false, t);
  Check(!ck::g_ls.sparse && r.kept == r.learnerFrames, "ipd learn sparse: key off while sparse: every learner frame kept again");
  // LearnFrameH0 with the key off is OvlLearnFrameH0 (no bookkeeping).
  ck::SetLearnSparse(false);
  bool same = true;
  for (uint64_t g = 0; g < 5000; ++g) same = same && ck::LearnFrameH0(g) == ck::OvlLearnFrameH0(g);
  Check(same, "ipd learn sparse: key off: LearnFrameH0 is OvlLearnFrameH0 on every frame");
  // The key: off by default, read from [D3D].
  ::Config d;
  Check(!d.cockpitIpdLearnSparse && d.billboardPrefilterCache == 0,
        "ipd learn sparse / R2 prefilter cache keys: off by default");
  ck::g_ls.frame = saved.frame, ck::g_ls.stable = 0, ck::g_ls.sparse = false, ck::g_ls.keep = true;
}

// Called by invariants_test.h after it loaded this ini.
const char kKeysIni[] = "[D3D]\r\nCockpitIpdLearnSparse=1\r\nBillboardPrefilterCache=1\r\n";
void CheckKeys(const ::Config& c) {
  Check(c.cockpitIpdLearnSparse && c.billboardPrefilterCache == 1,
        "ipd learn sparse / R2 prefilter cache keys: read from [D3D]");
}

}  // namespace ipdsparsetest
